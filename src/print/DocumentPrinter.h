#pragma once

#include <QMarginsF>
#include <QPageSize>
#include <QPrinter>
#include <QPrinterInfo>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QVector>

#include <functional>
#include <memory>

class Document;
class QPageLayout;
class QWidget;

namespace DocumentPrinter {

enum class OrientationMode { Auto, Portrait, Landscape };

enum class ScaleMode { Fit, ActualSize };

struct PrintOptions {
    OrientationMode orientation = OrientationMode::Auto;
    ScaleMode scale = ScaleMode::Fit;
    bool grayscale = false;
};

struct PagePlacement {
    QSizeF paperPt;       // full sheet size in points
    QRectF printablePt;   // printable area in sheet points
    QRectF destPt;        // destination rect in sheet points (may extend past printablePt in ActualSize)
    int rotation = 0;     // 0 or 90 degrees clockwise
    double scale = 1.0;   // PDF points -> paper points
};

struct PrinterEntry {
    QPrinterInfo info;
    QString name;
    QString description;
    bool isDefault = false;
    QList<QPageSize> pageSizes;
    QPageSize defaultPageSize;
    QList<QPrinter::DuplexMode> duplexModes;
    QPrinter::DuplexMode defaultDuplex = QPrinter::DuplexNone;
};

// Returns the 0-based page indices to send to the printer, honoring the dialog's
// range, page order and (when the printer driver cannot) copy count / collation.
// Takes over the page selection that the system dialog leaves to CUPS.
QVector<int> collectPages(QPrinter& printer, int pageCount, int currentPage);

// The page sequence of `copies` copies: 1 2 1 2 if collated, else 1 1 2 2.
QVector<int> repeatPages(const QVector<int>& pages, int copies, bool collate);

// Parses a 1-based page specification like "1-3, 5, 8-10" into 0-based indices.
// Returns false and fills `error` if the specification is empty or invalid.
bool parsePageRange(const QString& spec, int pageCount, QVector<int>& outPages, QString* error);

// Pure layout math shared by both live preview and actual printing. `paperPt` is the sheet as it
// is printed, already turned to its orientation; with OrientationMode::Auto, pages turn to fit it.
PagePlacement computePageLayout(const QRectF& pageBoundsPt, const QSizeF& paperPt, const QMarginsF& marginsPt,
                                OrientationMode orientation, ScaleMode scaleMode);

// Returns cached CUPS printers (empty until the first async discovery completes).
QVector<PrinterEntry> cachedPrinters();

// Refreshes available CUPS printers on a background thread without blocking the UI.
// Calls `onDone` on the main thread when complete (always safe to call from the UI thread).
void discoverPrintersAsync(const std::function<void(const QVector<PrinterEntry>&)>& onDone);

// Applies document title and initial paper orientation (landscape when page 0 is wider than tall).
void configurePrinter(QPrinter& printer, const Document& doc, const QString& title);

// Renders and paints the requested 0-based pages onto `printer`.
// Annotations print; dark mode never does.
// If `onProgress` returns false, nothing is printed and the function returns false
// with `error` left empty.
bool printPages(Document* doc, QPrinter& printer, const QVector<int>& pages, const PrintOptions& options,
                const std::function<bool(int done, int total)>& onProgress, QString* error);

// printPages behind a progress dialog. Cancelling returns false with `error` left empty.
bool printWithProgress(Document* doc, QPrinter& printer, const QVector<int>& pages, const PrintOptions& options,
                       const QString& label, QWidget* parent, QString* error);

// The same into a PDF file, without asking CUPS for printers as every QPrinter does.
bool savePdfWithProgress(Document* doc, const QString& path, const QPageLayout& layout, const QString& title,
                         const QVector<int>& pages, const PrintOptions& options, const QString& label,
                         QWidget* parent, QString* error);

// Both dialogs return what happened, for the status bar, or an empty string if nothing was printed.

// Shows Waddle's fast unified print dialog with live preview.
QString printWithDialog(const std::shared_ptr<Document>& doc, int currentPage, const QString& title, QWidget* parent);

// Shows Qt's native CUPS system print dialog (for printer-specific PPD options). `error` stays
// empty if the user cancelled.
QString printWithSystemDialog(const std::shared_ptr<Document>& doc, int currentPage, const QString& title,
                              QWidget* parent, QString* error);

// Status bar messages.
QString sentMessage(const QString& title);
QString savedMessage(const QString& path);

} // namespace DocumentPrinter
