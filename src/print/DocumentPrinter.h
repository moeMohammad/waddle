#pragma once

#include <QString>
#include <QVector>

#include <functional>
#include <memory>

class Document;
class QPrinter;
class QWidget;

namespace DocumentPrinter {

enum class Result { Printed, Cancelled, Failed };

// Returns the 0-based page indices to send to the printer, honoring the dialog's
// range, page order and (when the printer driver cannot) copy count / collation.
QVector<int> collectPages(const QPrinter& printer, int pageCount, int currentPage);

// Caps preview DPI according to page count so large documents stay fast and bounded in memory.
double previewRenderDpi(int pageCount);

// Applies document title and initial paper orientation (landscape when page 0 is wider than tall).
void configurePrinter(QPrinter& printer, const Document& doc, const QString& title);

// Renders and paints the requested 0-based pages onto `printer`.
// Annotations print; dark mode never does. Pages are fitted to the printable area
// and auto-rotated when that fills the paper better.
// If `onProgress` returns false, the job is aborted and the function returns false
// with `error` left empty.
bool printPages(Document* doc, QPrinter& printer, const QVector<int>& pages,
                const std::function<bool(int done, int total)>& onProgress = {}, QString* error = nullptr,
                double maxRenderDpi = 300.0);

// Shows the native print dialog and prints with a cancelable progress dialog.
Result printWithDialog(const std::shared_ptr<Document>& doc, int currentPage, const QString& title, QWidget* parent,
                       QString* error = nullptr);

// Shows the native print dialog using an already-configured `printer` (e.g. from print preview).
Result printWithDialog(const std::shared_ptr<Document>& doc, QPrinter& printer, int currentPage, const QString& title,
                       QWidget* parent, QString* error = nullptr);

// Shows the print preview dialog, from which the user can adjust layout and print.
Result printPreview(const std::shared_ptr<Document>& doc, int currentPage, const QString& title, QWidget* parent,
                    QString* error = nullptr);

} // namespace DocumentPrinter
