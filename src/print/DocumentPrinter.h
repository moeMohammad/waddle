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

// Renders and paints the requested 0-based pages onto `printer`.
// Annotations print; dark mode never does. Pages are fitted to the printable area
// and auto-rotated when that fills the paper better.
// If `onProgress` returns false, the job is aborted and the function returns false
// with `error` left empty.
bool printPages(Document* doc, QPrinter& printer, const QVector<int>& pages,
                const std::function<bool(int done, int total)>& onProgress = {}, QString* error = nullptr);

// Shows the native print dialog and prints with a cancelable progress dialog.
Result printWithDialog(const std::shared_ptr<Document>& doc, int currentPage, const QString& title, QWidget* parent,
                       QString* error = nullptr);

} // namespace DocumentPrinter
