#include "DocumentPrinter.h"

#include "PrintDialog.h"
#include "mupdf/Document.h"
#include "mupdf/MuError.h"
#include "mupdf/ReplacementFile.h"
#include "render/RenderQueue.h"

#include <QAbstractPrintDialog>
#include <QCoreApplication>
#include <QFile>
#include <QImage>
#include <QMetaObject>
#include <QPageLayout>
#include <QPaintEngine>
#include <QPainter>
#include <QPrintDialog>
#include <QPrinter>
#include <QPrinterInfo>
#include <QProgressDialog>
#include <QRectF>
#include <QThreadPool>

#include <algorithm>
#include <cmath>
#include <mutex>

namespace DocumentPrinter {

namespace {
constexpr double kPointsPerInch = 72.0;
constexpr double kMaxRenderDpi = 300.0;   // finer printers need huge images for no visible gain

struct DiscoveryState {
    std::mutex mutex;
    QVector<PrinterEntry> cached;
    bool inFlight = false;
    QVector<std::function<void(const QVector<PrinterEntry>&)>> waiters;
};

DiscoveryState& discoveryState()
{
    static DiscoveryState state;
    return state;
}

QVector<PrinterEntry> queryPrintersBlocking()
{
    QVector<PrinterEntry> result;
    const QList<QPrinterInfo> infos = QPrinterInfo::availablePrinters();
    result.reserve(infos.size());
    for (const QPrinterInfo& info : infos) {
        if (info.isNull() || info.printerName().isEmpty()) continue;
        PrinterEntry e;
        e.info = info;
        e.name = info.printerName();
        e.description = info.description();
        e.isDefault = info.isDefault();
        e.pageSizes = info.supportedPageSizes();
        e.defaultPageSize = info.defaultPageSize();
        e.duplexModes = info.supportedDuplexModes();
        e.defaultDuplex = info.defaultDuplexMode();
        result.append(std::move(e));
    }
    return result;
}
} // namespace

QVector<PrinterEntry> cachedPrinters()
{
    auto& s = discoveryState();
    std::lock_guard lock(s.mutex);
    return s.cached;
}

void discoverPrintersAsync(const std::function<void(const QVector<PrinterEntry>&)>& onDone)
{
    auto& s = discoveryState();
    bool start = false;
    {
        std::lock_guard lock(s.mutex);
        if (onDone) s.waiters.append(onDone);
        if (!s.inFlight) {
            s.inFlight = true;
            start = true;
        }
    }
    if (!start) return;

    QThreadPool::globalInstance()->start([] {
        QVector<PrinterEntry> found = queryPrintersBlocking();
        QVector<std::function<void(const QVector<PrinterEntry>&)>> callbacks;
        {
            auto& st = discoveryState();
            std::lock_guard lock(st.mutex);
            st.cached = found;
            st.inFlight = false;
            callbacks.swap(st.waiters);
        }
        if (qApp && !callbacks.isEmpty()) {
            QMetaObject::invokeMethod(
                qApp,
                [callbacks = std::move(callbacks), found = std::move(found)] {
                    for (const auto& cb : callbacks) cb(found);
                },
                Qt::QueuedConnection);
        }
    });
}

void configurePrinter(QPrinter& printer, const Document& doc, const QString& title)
{
    printer.setDocName(title);
    if (doc.pageCount() > 0) {
        const QRectF firstBounds = doc.pageBounds(0);
        if (firstBounds.width() > firstBounds.height()) printer.setPageOrientation(QPageLayout::Landscape);
    }
}

bool parsePageRange(const QString& spec, int pageCount, QVector<int>& outPages, QString* error)
{
    outPages.clear();
    if (error) error->clear();
    if (pageCount <= 0) {
        if (error) *error = QCoreApplication::translate("DocumentPrinter", "The document has no pages.");
        return false;
    }

    const QString trimmed = spec.trimmed();
    if (trimmed.isEmpty()) {
        if (error) *error = QCoreApplication::translate("DocumentPrinter", "Enter pages, e.g. 1-3, 5.");
        return false;
    }

    const QStringList parts = trimmed.split(',', Qt::KeepEmptyParts);
    for (const QString& raw : parts) {
        const QString part = raw.trimmed();
        if (part.isEmpty()) {
            if (error) *error = QCoreApplication::translate("DocumentPrinter", "Invalid page range syntax.");
            return false;
        }
        const int dash = part.indexOf('-');
        if (dash < 0) {
            bool ok = false;
            const int p = part.toInt(&ok);
            if (!ok || p < 1 || p > pageCount) {
                if (error) {
                    *error = QCoreApplication::translate("DocumentPrinter", "Page must be between 1 and %1.")
                                 .arg(pageCount);
                }
                return false;
            }
            outPages.append(p - 1);
        } else {
            if (part.indexOf('-', dash + 1) >= 0) {
                if (error) *error = QCoreApplication::translate("DocumentPrinter", "Invalid range \"%1\".").arg(part);
                return false;
            }
            const QString left = part.left(dash).trimmed();
            const QString right = part.mid(dash + 1).trimmed();
            bool okA = true, okB = true;
            const int a = left.isEmpty() ? 1 : left.toInt(&okA);
            const int b = right.isEmpty() ? pageCount : right.toInt(&okB);
            if ((left.isEmpty() && right.isEmpty()) || !okA || !okB || a < 1 || a > pageCount || b < 1 ||
                b > pageCount) {
                if (error) {
                    *error = QCoreApplication::translate("DocumentPrinter", "Pages must be between 1 and %1.")
                                 .arg(pageCount);
                }
                return false;
            }
            if (a <= b) {
                for (int p = a; p <= b; ++p) outPages.append(p - 1);
            } else {
                for (int p = a; p >= b; --p) outPages.append(p - 1);
            }
        }
    }
    return !outPages.isEmpty();
}

PagePlacement computePageLayout(const QRectF& pageBoundsPt, const QSizeF& basePaperPt, const QMarginsF& marginsPt,
                                OrientationMode orientation, ScaleMode scaleMode,
                                QPageLayout::Orientation autoBaseOrientation)
{
    PagePlacement out;
    const double minSide = std::min(basePaperPt.width(), basePaperPt.height());
    const double maxSide = std::max(basePaperPt.width(), basePaperPt.height());

    bool landscapePaper = false;
    switch (orientation) {
    case OrientationMode::Portrait:
        landscapePaper = false;
        break;
    case OrientationMode::Landscape:
        landscapePaper = true;
        break;
    case OrientationMode::Auto:
    default:
        landscapePaper = (autoBaseOrientation == QPageLayout::Landscape);
        break;
    }

    out.paperPt = landscapePaper ? QSizeF(maxSide, minSide) : QSizeF(minSide, maxSide);
    const double availW = std::max(1.0, out.paperPt.width() - marginsPt.left() - marginsPt.right());
    const double availH = std::max(1.0, out.paperPt.height() - marginsPt.top() - marginsPt.bottom());
    out.printablePt = QRectF(marginsPt.left(), marginsPt.top(), availW, availH);

    const double pageW = pageBoundsPt.width();
    const double pageH = pageBoundsPt.height();
    if (pageW <= 0 || pageH <= 0) return out;

    const bool turn = (orientation == OrientationMode::Auto) && pageW != pageH &&
                      ((pageW > pageH) != (availW > availH));
    out.rotation = turn ? 90 : 0;
    const double shownW = turn ? pageH : pageW;
    const double shownH = turn ? pageW : pageH;

    out.scale = (scaleMode == ScaleMode::ActualSize) ? 1.0 : std::min(availW / shownW, availH / shownH);
    const double destW = shownW * out.scale;
    const double destH = shownH * out.scale;
    out.destPt = QRectF(out.printablePt.left() + (availW - destW) / 2.0,
                        out.printablePt.top() + (availH - destH) / 2.0, destW, destH);
    return out;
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

static bool paintPages(Document* doc, QPrinter& printer, const QVector<int>& pages, const PrintOptions& options,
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
    const QPageLayout::Orientation paperOrient = printer.pageLayout().orientation();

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

        const QSizeF areaPt(area.width() * kPointsPerInch / dpi, area.height() * kPointsPerInch / dpi);
        const PagePlacement place =
            computePageLayout(bounds, areaPt, QMarginsF(0, 0, 0, 0), options.orientation, options.scale, paperOrient);

        const double renderDpi = std::min(dpiCap, double(dpi));
        const double scale = place.scale * renderDpi / kPointsPerInch;

        QImage img = RenderQueue::render(doc, page, bounds, scale, place.rotation, false, {});
        if (img.isNull()) {
            abortJob();
            if (error) {
                *error = QCoreApplication::translate("DocumentPrinter", "Could not render page %1 for printing.")
                             .arg(page + 1);
            }
            return false;
        }
        if (options.grayscale) img = img.convertToFormat(QImage::Format_Grayscale8);

        const double pxPerPt = double(dpi) / kPointsPerInch;
        const QRectF dest(place.destPt.left() * pxPerPt, place.destPt.top() * pxPerPt, place.destPt.width() * pxPerPt,
                          place.destPt.height() * pxPerPt);
        painter.save();
        painter.setClipRect(area);
        painter.drawImage(dest, img);
        painter.restore();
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

bool printPages(Document* doc, QPrinter& printer, const QVector<int>& pages, const PrintOptions& options,
                const std::function<bool(int done, int total)>& onProgress, QString* error, double maxRenderDpi)
{
    const QString target = printer.outputFileName();
    if (target.isEmpty()) return paintPages(doc, printer, pages, options, onProgress, error, maxRenderDpi);
    try {
        ReplacementFile file(target);
        printer.setOutputFileName(file.path());
        const bool ok = paintPages(doc, printer, pages, options, onProgress, error, maxRenderDpi);
        printer.setOutputFileName(target);
        if (!ok) return false;
        // Qt doesn't report failed writes, so look for the end of the file.
        QFile written(file.path());
        if (!written.open(QIODevice::ReadOnly) || !written.seek(written.size() - 16) ||
            !written.readAll().trimmed().endsWith("%%EOF"))
            throw MuError("The PDF could not be written completely. The disk may be full.");
        file.commit();
        return true;
    } catch (const MuError& e) {
        if (error) *error = QString::fromUtf8(e.what());
        return false;
    }
}

bool printPages(Document* doc, QPrinter& printer, const QVector<int>& pages,
                const std::function<bool(int done, int total)>& onProgress, QString* error, double maxRenderDpi)
{
    return printPages(doc, printer, pages, PrintOptions{}, onProgress, error, maxRenderDpi);
}

Result printWithDialog(const std::shared_ptr<Document>& doc, int currentPage, const QString& title, QWidget* parent,
                       QString* error)
{
    if (error) error->clear();
    if (!doc || doc->pageCount() <= 0) {
        if (error) *error = QCoreApplication::translate("DocumentPrinter", "The document has no pages.");
        return Result::Failed;
    }

    PrintDialog dlg(doc, currentPage, title, parent);
    dlg.exec();
    if (error) *error = dlg.errorString();
    return dlg.printResult();
}

Result printWithSystemDialog(const std::shared_ptr<Document>& doc, int currentPage, const QString& title,
                             QWidget* parent, QString* error)
{
    if (error) error->clear();
    if (!doc || doc->pageCount() <= 0) {
        if (error) *error = QCoreApplication::translate("DocumentPrinter", "The document has no pages.");
        return Result::Failed;
    }

    QPrinter printer(QPrinter::HighResolution);
    configurePrinter(printer, *doc, title);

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
        doc.get(), printer, pages, PrintOptions{},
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

} // namespace DocumentPrinter
