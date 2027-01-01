// Printing through GDI: the fallback when PrintManager.IsSupported() is false (see
// DocumentPrinter.cs), and the headless path for PrintingTests. Each page is rendered by
// MuPDF and sent as an image, which is how every printer gets the same result.
#include "Print.h"

#include "Document.h"
#include "FileOps.h"
#include "MuContext.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <ole2.h>      // commdlg.h only declares PrintDlgEx after this
#include <commdlg.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <vector>

struct wdl_print_job {
    HDC dc = nullptr;
    std::wstring outputFile;
    std::vector<std::pair<int, int>> ranges;   // first and last page, from 0. Empty means all.

    ~wdl_print_job()
    {
        if (dc) DeleteDC(dc);
    }
    std::atomic<bool> cancelled = false;
};

namespace waddle::print {
namespace {

constexpr double kPointsPerInch = 72;
constexpr double kMaxRenderDpi = 300;   // finer printers would need huge images for no visible gain
constexpr int kBytesPerSourcePixel = 4;
constexpr int kBytesPerPrinterPixel = 3;
constexpr int kMaxDialogRanges = 16;

// Sends one rendered page. 24-bit images because some printer drivers refuse 32-bit ones.
void sendImage(HDC dc, const std::vector<uint8_t>& bgra, int width, int height, int left, int top, int destWidth, int destHeight)
{
    const int stride = (width * kBytesPerPrinterPixel + 3) & ~3;
    std::vector<uint8_t> rows(size_t(stride) * size_t(height));
    for (int y = 0; y < height; ++y) {
        const uint8_t* from = bgra.data() + size_t(y) * size_t(width) * kBytesPerSourcePixel;
        uint8_t* to = rows.data() + size_t(y) * size_t(stride);
        for (int x = 0; x < width; ++x, from += kBytesPerSourcePixel, to += kBytesPerPrinterPixel) {
            to[0] = from[0];
            to[1] = from[1];
            to[2] = from[2];
        }
    }

    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;   // top-down
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 24;
    info.bmiHeader.biCompression = BI_RGB;

    SetStretchBltMode(dc, HALFTONE);
    if (StretchDIBits(dc, left, top, destWidth, destHeight, 0, 0, width, height, rows.data(), &info,
                      DIB_RGB_COLORS, SRCCOPY) == int(GDI_ERROR))
        throw MuError("The printer refused the page");
}

// Fits the page on the paper, turning it if that fills the paper better.
void printPage(HDC dc, Document& document, int page)
{
    const int paperWidth = GetDeviceCaps(dc, HORZRES);
    const int paperHeight = GetDeviceCaps(dc, VERTRES);
    const int dpiX = GetDeviceCaps(dc, LOGPIXELSX);
    const int dpiY = GetDeviceCaps(dc, LOGPIXELSY);
    const double paperPointsWide = paperWidth * kPointsPerInch / dpiX;
    const double paperPointsHigh = paperHeight * kPointsPerInch / dpiY;

    const wdl_rect bounds = document.pageBounds(page);
    const double pageWide = bounds.x1 - bounds.x0;
    const double pageHigh = bounds.y1 - bounds.y0;
    const bool turn = pageWide != pageHigh && (pageWide > pageHigh) != (paperPointsWide > paperPointsHigh);
    const double shownWide = turn ? pageHigh : pageWide;
    const double shownHigh = turn ? pageWide : pageHigh;
    const double fit = std::min(paperPointsWide / shownWide, paperPointsHigh / shownHigh);

    wdl_render_request request{};
    request.bounds = bounds;
    request.scale = fit * std::min(kMaxRenderDpi, double(std::max(dpiX, dpiY))) / kPointsPerInch;
    request.rotation = turn ? 90 : 0;
    fz_irect full;
    pageMatrix(bounds, request.scale, request.rotation, &full);
    const int width = full.x1, height = full.y1;

    std::vector<uint8_t> pixels(size_t(width) * size_t(height) * kBytesPerSourcePixel);
    document.render(page, request, pixels.data(), width, height, width * kBytesPerSourcePixel);

    const int destWidth = int(std::lround(shownWide * fit * dpiX / kPointsPerInch));
    const int destHeight = int(std::lround(shownHigh * fit * dpiY / kPointsPerInch));
    if (StartPage(dc) <= 0) throw MuError("The printer refused the page");
    sendImage(dc, pixels, width, height, (paperWidth - destWidth) / 2, (paperHeight - destHeight) / 2, destWidth, destHeight);
    if (EndPage(dc) <= 0) throw MuError("The printer refused the page");
}

} // namespace

wdl_print_job* showDialog(void* owner, int pageCount, int currentPage)
{
    PRINTPAGERANGE ranges[kMaxDialogRanges] = {};
    PRINTDLGEXW dialog{};
    dialog.lStructSize = sizeof dialog;
    dialog.hwndOwner = static_cast<HWND>(owner);
    dialog.Flags = PD_RETURNDC | PD_NOSELECTION | PD_USEDEVMODECOPIESANDCOLLATE;
    dialog.nMaxPageRanges = kMaxDialogRanges;
    dialog.lpPageRanges = ranges;
    dialog.nMinPage = 1;
    dialog.nMaxPage = DWORD(pageCount);
    dialog.nCopies = 1;
    dialog.nStartPage = START_PAGE_GENERAL;

    const HRESULT result = PrintDlgExW(&dialog);
    if (dialog.hDevMode) GlobalFree(dialog.hDevMode);
    if (dialog.hDevNames) GlobalFree(dialog.hDevNames);
    if (FAILED(result)) throw MuError("Cannot show the print dialog. Is a printer installed?");
    if (dialog.dwResultAction != PD_RESULT_PRINT) {
        if (dialog.hDC) DeleteDC(dialog.hDC);
        return nullptr;
    }

    auto job = std::make_unique<wdl_print_job>();
    job->dc = dialog.hDC;
    if (dialog.Flags & PD_CURRENTPAGE) {
        job->ranges.emplace_back(currentPage, currentPage);
    } else if (dialog.Flags & PD_PAGENUMS) {
        for (DWORD i = 0; i < dialog.nPageRanges; ++i)
            job->ranges.emplace_back(int(ranges[i].nFromPage) - 1, int(ranges[i].nToPage) - 1);
    }
    return job.release();
}

wdl_print_job* open(const std::string& printer, const std::string& outputFile, int firstPage, int lastPage)
{
    auto job = std::make_unique<wdl_print_job>();
    job->dc = CreateDCW(L"WINSPOOL", files::widen(printer).c_str(), nullptr, nullptr);
    if (!job->dc) throw MuError("Cannot open the printer");
    job->outputFile = files::widen(outputFile);
    if (firstPage >= 0) job->ranges.emplace_back(firstPage, lastPage);
    return job.release();
}

bool printDocument(wdl_print_job& job, Document& document, const std::string& title, int pageCount)
{
    const std::wstring name = files::widen(title);
    DOCINFOW info{};
    info.cbSize = sizeof info;
    info.lpszDocName = name.c_str();
    if (!job.outputFile.empty()) info.lpszOutput = job.outputFile.c_str();
    if (StartDocW(job.dc, &info) <= 0) throw MuError("The printer refused the document");

    std::vector<std::pair<int, int>> ranges = job.ranges;
    if (ranges.empty()) ranges.emplace_back(0, pageCount - 1);
    try {
        for (const auto& [first, last] : ranges)
            for (int page = std::max(first, 0); page <= std::min(last, pageCount - 1); ++page) {
                if (job.cancelled) {
                    AbortDoc(job.dc);
                    return false;
                }
                printPage(job.dc, document, page);
            }
    } catch (...) {
        AbortDoc(job.dc);
        throw;
    }
    if (EndDoc(job.dc) <= 0) throw MuError("The printer didn't finish the document");
    return true;
}

void cancel(wdl_print_job& job)
{
    job.cancelled = true;
}

void close(wdl_print_job* job)
{
    delete job;
}

} // namespace waddle::print
