#include "DocumentPrinter.h"

#include "PrintPreviewDialog.h"
#include "mupdf/Document.h"
#include "render/RenderQueue.h"

#include <QAbstractPrintDialog>
#include <QCoreApplication>
#include <QImage>
#include <QPageLayout>
#include <QPaintEngine>
#include <QPainter>
#include <QPrintDialog>
#include <QPrinter>
#include <QProgressDialog>
#include <QRectF>

#include <algorithm>
#include <cmath>

namespace DocumentPrinter {

namespace {
constexpr double kPointsPerInch = 72.0;
constexpr double kMaxRenderDpi = 300.0;       // finer printers need huge images for no visible gain
constexpr double kMaxPreviewDpi = 150.0;      // sharp in the preview pane without slowing down rendering
constexpr double kMinPreviewDpi = 72.0;
constexpr double kFullDpiPreviewPages = 25.0; // above this, scale DPI down to bound preview memory
} // namespace

double previewRenderDpi(int pageCount)
{
    if (pageCount <= int(kFullDpiPreviewPages)) return kMaxPreviewDpi;
    return std::clamp(kMaxPreviewDpi * std::sqrt(kFullDpiPreviewPages / double(pageCount)), kMinPreviewDpi,
                      kMaxPreviewDpi);
}

void configurePrinter(QPrinter& printer, const Document& doc, const QString& title)
{
    printer.setDocName(title);
    if (doc.pageCount() > 0) {
        const QRectF firstBounds = doc.pageBounds(0);
        if (firstBounds.width() > firstBounds.height()) printer.setPageOrientation(QPageLayout::Landscape);
    }
}

QVector<int> collectPages(const QPrinter& printer, int pageCount, int currentPage)
{
    if (pageCount <= 0) return {};

    QVector<int> base;
    switch (printer.printRange()) {
    case QPrinter::CurrentPage: {
        const int page = std::clamp(currentPage, 0, pageCount - 1);
        base.append(page);
        break;
    }
    case QPrinter::PageRange: {
        int first = printer.fromPage() > 0 ? printer.fromPage() - 1 : 0;
        int last = printer.toPage() > 0 ? printer.toPage() - 1 : pageCount - 1;
        first = std::clamp(first, 0, pageCount - 1);
        last = std::clamp(last, 0, pageCount - 1);
        if (first <= last) {
            for (int p = first; p <= last; ++p) base.append(p);
        } else {
            for (int p = first; p >= last; --p) base.append(p);
        }
        break;
    }
    case QPrinter::AllPages:
    case QPrinter::Selection:
    default:
        base.reserve(pageCount);
        for (int p = 0; p < pageCount; ++p) base.append(p);
        break;
    }

    if (printer.pageOrder() == QPrinter::LastPageFirst) std::reverse(base.begin(), base.end());

    const int copies = (!printer.supportsMultipleCopies() && printer.copyCount() > 1) ? printer.copyCount() : 1;
    if (copies == 1) return base;

    QVector<int> expanded;
    expanded.reserve(base.size() * copies);
    if (printer.collateCopies()) {
        for (int c = 0; c < copies; ++c) expanded += base;
    } else {
        for (int p : base)
            for (int c = 0; c < copies; ++c) expanded.append(p);
    }
    return expanded;
}

bool printPages(Document* doc, QPrinter& printer, const QVector<int>& pages,
                const std::function<bool(int done, int total)>& onProgress, QString* error, double maxRenderDpi)
{
    if (error) error->clear();
    if (!doc || pages.isEmpty()) {
        if (error) *error = QCoreApplication::translate("DocumentPrinter", "There are no pages to print.");
        return false;
    }

    QPainter painter;
    if (!painter.begin(&printer)) {
        if (error) *error = QCoreApplication::translate("DocumentPrinter", "Could not start the print job.");
        return false;
    }
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

    const bool isPreview = painter.paintEngine() && painter.paintEngine()->type() == QPaintEngine::Picture;
    auto abortJob = [&] {
        if (isPreview)
            painter.end();
        else
            printer.abort();
    };

    const int total = int(pages.size());
    const int dpi = std::max(1, printer.resolution());
    const double dpiCap = maxRenderDpi > 0.0 ? maxRenderDpi : kMaxRenderDpi;

    for (int i = 0; i < total; ++i) {
        if (onProgress && !onProgress(i, total)) {
            abortJob();
            return false;
        }
        if (i > 0 && !printer.newPage()) {
            abortJob();
            if (error) *error = QCoreApplication::translate("DocumentPrinter", "The printer refused the next page.");
            return false;
        }

        const int page = pages[i];
        const QRectF bounds = doc->pageBounds(page);
        const QRect area = painter.viewport();
        const double pageW = bounds.width();
        const double pageH = bounds.height();
        if (pageW <= 0 || pageH <= 0 || area.width() <= 0 || area.height() <= 0) continue;

        const double paperPtW = area.width() * kPointsPerInch / dpi;
        const double paperPtH = area.height() * kPointsPerInch / dpi;
        const bool turn = pageW != pageH && (pageW > pageH) != (paperPtW > paperPtH);
        const double shownW = turn ? pageH : pageW;
        const double shownH = turn ? pageW : pageH;
        const double fit = std::min(paperPtW / shownW, paperPtH / shownH);

        const double renderDpi = std::min(dpiCap, double(dpi));
        const double scale = fit * renderDpi / kPointsPerInch;
        const int rotation = turn ? 90 : 0;

        const QImage img = RenderQueue::render(doc, page, bounds, scale, rotation, false, {});
        if (img.isNull()) {
            abortJob();
            if (error) {
                *error = QCoreApplication::translate("DocumentPrinter", "Could not render page %1 for printing.")
                             .arg(page + 1);
            }
            return false;
        }

        const double destW = shownW * fit * dpi / kPointsPerInch;
        const double destH = shownH * fit * dpi / kPointsPerInch;
        const QRectF dest((area.width() - destW) / 2.0, (area.height() - destH) / 2.0, destW, destH);
        painter.drawImage(dest, img);
    }

    if (onProgress && !onProgress(total, total)) {
        abortJob();
        return false;
    }

    if (!painter.end()) {
        if (error) *error = QCoreApplication::translate("DocumentPrinter", "The printer did not finish the document.");
        return false;
    }
    return true;
}

Result printWithDialog(const std::shared_ptr<Document>& doc, QPrinter& printer, int currentPage, const QString& title,
                       QWidget* parent, QString* error)
{
    if (error) error->clear();
    if (!doc || doc->pageCount() <= 0) {
        if (error) *error = QCoreApplication::translate("DocumentPrinter", "The document has no pages.");
        return Result::Failed;
    }

    QPrintDialog dlg(&printer, parent);
    dlg.setWindowTitle(QCoreApplication::translate("DocumentPrinter", "Print"));
    dlg.setOptions(QAbstractPrintDialog::PrintToFile | QAbstractPrintDialog::PrintPageRange |
                   QAbstractPrintDialog::PrintCurrentPage | QAbstractPrintDialog::PrintCollateCopies |
                   QAbstractPrintDialog::PrintShowPageSize);
    dlg.setMinMax(1, doc->pageCount());
    dlg.setFromTo(1, doc->pageCount());
    if (dlg.exec() != QDialog::Accepted) return Result::Cancelled;

    const QVector<int> pages = collectPages(printer, doc->pageCount(), currentPage);
    if (pages.isEmpty()) return Result::Cancelled;

    QProgressDialog progress(QCoreApplication::translate("DocumentPrinter", "Printing %1…").arg(title),
                             QCoreApplication::translate("DocumentPrinter", "Cancel"), 0, int(pages.size()), parent);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(400);

    QString err;
    const bool ok = printPages(
        doc.get(), printer, pages,
        [&](int done, int total) {
            progress.setMaximum(total);
            progress.setValue(done);
            QCoreApplication::processEvents();
            return !progress.wasCanceled();
        },
        &err);

    if (ok) return Result::Printed;
    if (progress.wasCanceled() && err.isEmpty()) return Result::Cancelled;
    if (error) *error = err;
    return Result::Failed;
}

Result printWithDialog(const std::shared_ptr<Document>& doc, int currentPage, const QString& title, QWidget* parent,
                       QString* error)
{
    if (error) error->clear();
    if (!doc || doc->pageCount() <= 0) {
        if (error) *error = QCoreApplication::translate("DocumentPrinter", "The document has no pages.");
        return Result::Failed;
    }

    QPrinter printer(QPrinter::HighResolution);
    configurePrinter(printer, *doc, title);
    return printWithDialog(doc, printer, currentPage, title, parent, error);
}

Result printPreview(const std::shared_ptr<Document>& doc, int currentPage, const QString& title, QWidget* parent,
                    QString* error)
{
    if (error) error->clear();
    if (!doc || doc->pageCount() <= 0) {
        if (error) *error = QCoreApplication::translate("DocumentPrinter", "The document has no pages.");
        return Result::Failed;
    }

    PrintPreviewDialog dlg(doc, currentPage, title, parent);
    dlg.exec();
    if (error) *error = dlg.errorString();
    return dlg.printResult();
}

} // namespace DocumentPrinter
