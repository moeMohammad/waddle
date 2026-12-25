#include "DocumentPrinter.h"

#include "PrintDialog.h"
#include "mupdf/Document.h"
#include "mupdf/MuError.h"
#include "mupdf/ReplacementFile.h"
#include "render/RenderQueue.h"

#include <QAbstractPrintDialog>
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QMetaObject>
#include <QPageLayout>
#include <QPageRanges>
#include <QPainter>
#include <QPdfWriter>
#include <QPrintEngine>
#include <QPrintDialog>
#include <QPrinter>
#include <QPrinterInfo>
#include <QProgressDialog>
#include <QRectF>
#include <QThreadPool>
#include <QTransform>

#include <algorithm>
#include <mutex>

namespace DocumentPrinter {

namespace {
constexpr double kPointsPerInch = 72.0;
constexpr double kMaxRenderDpi = 300.0;   // finer printers need huge images for no visible gain
// Extra options for CUPS: names and values in turn. PPK_CupsOptions in Qt's private qcups_p.h.
constexpr auto kCupsOptions = QPrintEngine::PrintEnginePropertyKey(0xfe00);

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
        s.waiters.append(onDone);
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
        if (qApp) {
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
    const QRectF firstBounds = doc.pageBounds(0);
    if (firstBounds.width() > firstBounds.height()) printer.setPageOrientation(QPageLayout::Landscape);
}

bool parsePageRange(const QString& spec, int pageCount, QVector<int>& outPages, QString* error)
{
    outPages.clear();
    error->clear();

    const QString trimmed = spec.trimmed();
    if (trimmed.isEmpty()) {
        *error = QCoreApplication::translate("DocumentPrinter", "Enter pages, e.g. 1-3, 5.");
        return false;
    }

    const QStringList parts = trimmed.split(',', Qt::KeepEmptyParts);
    for (const QString& raw : parts) {
        const QString part = raw.trimmed();
        if (part.isEmpty()) {
            *error = QCoreApplication::translate("DocumentPrinter", "Invalid page range syntax.");
            return false;
        }
        const int dash = part.indexOf('-');
        if (dash < 0) {
            bool ok = false;
            const int p = part.toInt(&ok);
            if (!ok || p < 1 || p > pageCount) {
                *error = QCoreApplication::translate("DocumentPrinter", "Page must be between 1 and %1.").arg(pageCount);
                return false;
            }
            outPages.append(p - 1);
        } else {
            if (part.indexOf('-', dash + 1) >= 0) {
                *error = QCoreApplication::translate("DocumentPrinter", "Invalid range \"%1\".").arg(part);
                return false;
            }
            const QString left = part.left(dash).trimmed();
            const QString right = part.mid(dash + 1).trimmed();
            bool okA = true, okB = true;
            const int a = left.isEmpty() ? 1 : left.toInt(&okA);
            const int b = right.isEmpty() ? pageCount : right.toInt(&okB);
            if ((left.isEmpty() && right.isEmpty()) || !okA || !okB || a < 1 || a > pageCount || b < 1 ||
                b > pageCount) {
                *error = QCoreApplication::translate("DocumentPrinter", "Pages must be between 1 and %1.").arg(pageCount);
                return false;
            }
            if (a <= b) {
                for (int p = a; p <= b; ++p) outPages.append(p - 1);
            } else {
                for (int p = a; p >= b; --p) outPages.append(p - 1);
            }
        }
    }
    return true;
}

PagePlacement computePageLayout(const QRectF& pageBoundsPt, const QSizeF& paperPt, const QMarginsF& marginsPt,
                                OrientationMode orientation, ScaleMode scaleMode)
{
    PagePlacement out;
    out.paperPt = paperPt;
    const double availW = std::max(1.0, paperPt.width() - marginsPt.left() - marginsPt.right());
    const double availH = std::max(1.0, paperPt.height() - marginsPt.top() - marginsPt.bottom());
    out.printablePt = QRectF(marginsPt.left(), marginsPt.top(), availW, availH);

    const double pageW = pageBoundsPt.width();
    const double pageH = pageBoundsPt.height();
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

// Removes an option the system dialog set for CUPS and returns its value.
static QString takeCupsOption(QPrinter& printer, const QString& name)
{
    QStringList options = printer.printEngine()->property(kCupsOptions).toStringList();
    const qsizetype i = options.indexOf(name);
    if (i < 0) return {};
    const QString value = options.value(i + 1);
    options.remove(i, 2);
    printer.printEngine()->setProperty(kCupsOptions, options);
    return value;
}

QVector<int> collectPages(QPrinter& printer, int pageCount, int currentPage)
{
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
        for (int p = first; p <= last; ++p) base.append(p);
        break;
    }
    case QPrinter::AllPages:
    case QPrinter::Selection:
    default:
        base.reserve(pageCount);
        for (int p = 0; p < pageCount; ++p) base.append(p);
        break;
    }

    // CUPS would apply the dialog's "Pages" and "Page Set" to the pages of the job, which aren't
    // those of the document once some are left out or the order is reversed.
    const QPageRanges ranges = QPageRanges::fromString(takeCupsOption(printer, QStringLiteral("page-ranges")));
    if (!ranges.isEmpty()) {
        base.clear();
        for (int p = 0; p < pageCount; ++p)
            if (ranges.contains(p + 1)) base.append(p);
    }
    const QString pageSet = takeCupsOption(printer, QStringLiteral("page-set"));
    if (pageSet == QLatin1String("odd") || pageSet == QLatin1String("even")) {
        // Qt swaps the two for a range that starts on an even page, as CUPS would count from there.
        const bool swapped = printer.printRange() == QPrinter::PageRange && printer.fromPage() % 2 == 0;
        const bool odd = (pageSet == QLatin1String("odd")) != swapped;
        base.removeIf([odd](int p) { return ((p + 1) % 2 == 1) != odd; });
    }

    if (printer.pageOrder() == QPrinter::LastPageFirst) std::reverse(base.begin(), base.end());

    return printer.supportsMultipleCopies() ? base : repeatPages(base, printer.copyCount(), printer.collateCopies());
}

QVector<int> repeatPages(const QVector<int>& pages, int copies, bool collate)
{
    QVector<int> repeated;
    repeated.reserve(pages.size() * copies);
    if (collate) {
        for (int c = 0; c < copies; ++c) repeated += pages;
    } else {
        for (int p : pages)
            for (int c = 0; c < copies; ++c) repeated.append(p);
    }
    return repeated;
}

// Ends the painter only once every page is on it.
static bool paintPages(QPainter& painter, QPagedPaintDevice& device, Document* doc, const QVector<int>& pages,
                       const PrintOptions& options, const std::function<bool(int done, int total)>& onProgress,
                       QString* error)
{
    error->clear();
    if (!doc || pages.isEmpty()) {
        *error = QCoreApplication::translate("DocumentPrinter", "There are no pages to print.");
        return false;
    }

    if (!painter.begin(&device)) {
        *error = QCoreApplication::translate("DocumentPrinter", "Could not start the print job.");
        return false;
    }
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

    const int total = int(pages.size());
    const int dpi = std::max(1, device.logicalDpiX());
    const double renderDpi = std::min(kMaxRenderDpi, double(dpi));
    const double pxPerPt = double(dpi) / kPointsPerInch;

    for (int i = 0; i < total; ++i) {
        if (onProgress && !onProgress(i, total)) return false;
        if (i > 0 && !device.newPage()) {
            *error = QCoreApplication::translate("DocumentPrinter", "The printer refused the next page.");
            return false;
        }

        const int page = pages[i];
        const QRectF bounds = doc->pageBounds(page);
        const QRect area = painter.viewport();
        if (area.width() <= 0 || area.height() <= 0) continue;

        const QSizeF areaPt(area.width() * kPointsPerInch / dpi, area.height() * kPointsPerInch / dpi);
        const PagePlacement place =
            computePageLayout(bounds, areaPt, QMarginsF(0, 0, 0, 0), options.orientation, options.scale);

        const double scale = place.scale * renderDpi / kPointsPerInch;

        QImage img = RenderQueue::render(doc, page, bounds, scale, place.rotation, false, {});
        if (img.isNull()) {
            *error = QCoreApplication::translate("DocumentPrinter", "Could not render page %1 for printing.").arg(page + 1);
            return false;
        }
        if (options.grayscale) img = img.convertToFormat(QImage::Format_Grayscale8);

        painter.save();
        painter.setClipRect(area);
        painter.drawImage(QTransform::fromScale(pxPerPt, pxPerPt).mapRect(place.destPt), img);
        painter.restore();
    }

    if (onProgress && !onProgress(total, total)) return false;

    if (!painter.end()) {
        *error = QCoreApplication::translate("DocumentPrinter", "The printer did not finish the document.");
        return false;
    }
    return true;
}

// Replaces `target` with the PDF that `paint` writes to the path it gets.
static bool writePdf(const QString& target, QString* error, const std::function<bool(const QString& path)>& paint)
{
    try {
        ReplacementFile file(target);
        if (!paint(file.path())) return false;
        // Qt doesn't report failed writes, so look for the end of the file.
        QFile written(file.path());
        if (!written.open(QIODevice::ReadOnly) || !written.seek(written.size() - 16) ||
            !written.readAll().trimmed().endsWith("%%EOF"))
            throw MuError("The PDF could not be written completely. The disk may be full.");
        file.commit();
        return true;
    } catch (const MuError& e) {
        *error = QString::fromUtf8(e.what());
        return false;
    }
}

bool printPages(Document* doc, QPrinter& printer, const QVector<int>& pages, const PrintOptions& options,
                const std::function<bool(int done, int total)>& onProgress, QString* error)
{
    const QString target = printer.outputFileName();
    if (!target.isEmpty()) {
        return writePdf(target, error, [&](const QString& path) {
            printer.setOutputFileName(path);
            QPainter painter;
            const bool ok = paintPages(painter, printer, doc, pages, options, onProgress, error);
            if (!ok) painter.end();
            printer.setOutputFileName(target);
            return ok;
        });
    }
    QPainter painter;
    if (paintPages(painter, printer, doc, pages, options, onProgress, error)) return true;
    // Ending the painter still submits the pages painted so far, and QPrinter::abort() doesn't
    // change that. CUPS refuses a job with a page range that runs backwards.
    printer.printEngine()->setProperty(kCupsOptions,
                                       QStringList{QStringLiteral("page-ranges"), QStringLiteral("2-1")});
    return false;
}

namespace {
// Progress dialog, called as the `onProgress` of printPages.
class Progress {
public:
    Progress(const QString& label, int pages, QWidget* parent)
        : m_parent(parent), m_dialog(label, QCoreApplication::translate("DocumentPrinter", "Cancel"), 0, pages, parent)
    {
        m_dialog.setWindowModality(Qt::WindowModal);
        m_dialog.setMinimumDuration(400);
        // Until then the dialog doesn't block its parent, where a second click would print again.
        m_parent->setEnabled(false);
        m_dialog.setEnabled(true);   // was disabled along with its parent
    }
    ~Progress() { m_parent->setEnabled(true); }
    bool operator()(int done, int)
    {
        m_dialog.setValue(done);
        QCoreApplication::processEvents();
        return !m_dialog.wasCanceled();
    }

private:
    QWidget* m_parent;
    QProgressDialog m_dialog;
};
} // namespace

bool printWithProgress(Document* doc, QPrinter& printer, const QVector<int>& pages, const PrintOptions& options,
                       const QString& label, QWidget* parent, QString* error)
{
    Progress progress(label, int(pages.size()), parent);
    return printPages(doc, printer, pages, options, std::ref(progress), error);
}

bool savePdfWithProgress(Document* doc, const QString& path, const QPageLayout& layout, const QString& title,
                         const QVector<int>& pages, const PrintOptions& options, const QString& label,
                         QWidget* parent, QString* error)
{
    Progress progress(label, int(pages.size()), parent);
    return writePdf(path, error, [&](const QString& temp) {
        QPdfWriter writer(temp);
        writer.setTitle(title);
        writer.setPageLayout(layout);
        QPainter painter;
        return paintPages(painter, writer, doc, pages, options, std::ref(progress), error);
    });
}

QString sentMessage(const QString& title)
{
    return QCoreApplication::translate("DocumentPrinter", "Sent %1 to the printer").arg(title);
}

QString savedMessage(const QString& path)
{
    return QCoreApplication::translate("DocumentPrinter", "Saved %1").arg(QFileInfo(path).fileName());
}

QString printWithDialog(const std::shared_ptr<Document>& doc, int currentPage, const QString& title, QWidget* parent)
{
    PrintDialog dlg(doc, currentPage, title, parent);
    return dlg.exec() == QDialog::Accepted ? dlg.statusMessage() : QString();
}

QString printWithSystemDialog(const std::shared_ptr<Document>& doc, int currentPage, const QString& title,
                             QWidget* parent, QString* error)
{
    error->clear();
    QPrinter printer(QPrinter::HighResolution);
    configurePrinter(printer, *doc, title);

    QPrintDialog dlg(&printer, parent);
    dlg.setWindowTitle(QCoreApplication::translate("DocumentPrinter", "Print"));
    dlg.setOptions(QAbstractPrintDialog::PrintToFile | QAbstractPrintDialog::PrintPageRange |
                   QAbstractPrintDialog::PrintCurrentPage | QAbstractPrintDialog::PrintCollateCopies |
                   QAbstractPrintDialog::PrintShowPageSize);
    dlg.setMinMax(1, doc->pageCount());
    dlg.setFromTo(1, doc->pageCount());
    if (dlg.exec() != QDialog::Accepted) return {};

    const QVector<int> pages = collectPages(printer, doc->pageCount(), currentPage);
    const QString label = QCoreApplication::translate("DocumentPrinter", "Printing %1…").arg(title);
    if (!printWithProgress(doc.get(), printer, pages, PrintOptions{}, label, parent, error)) return {};
    const QString file = printer.outputFileName();
    return file.isEmpty() ? sentMessage(title) : savedMessage(file);
}

} // namespace DocumentPrinter
