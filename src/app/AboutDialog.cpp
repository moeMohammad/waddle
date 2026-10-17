#include "AboutDialog.h"

#include <mupdf/fitz/version.h>

#include <QApplication>
#include <QDialogButtonBox>
#include <QLabel>
#include <QVBoxLayout>

AboutDialog::AboutDialog(QWidget* parent) : QDialog(parent)
{
    setWindowTitle(tr("About Waddle"));
    auto* layout = new QVBoxLayout(this);
    layout->setSpacing(10);

    auto* icon = new QLabel(this);
    icon->setPixmap(QApplication::windowIcon().pixmap(128));
    icon->setAlignment(Qt::AlignCenter);
    layout->addWidget(icon);

    auto* text = new QLabel(this);
    text->setTextFormat(Qt::RichText);
    text->setAlignment(Qt::AlignCenter);
    text->setOpenExternalLinks(true);
    text->setText(tr("<h2>Waddle %1</h2>"
                     "<p>A Wayland-native PDF reader with tabs,<br>annotations and presentation mode.</p>"
                     "<p>Licensed under the GNU AGPL-3.0-or-later.</p>"
                     "<p><a href=\"https://github.com/moeMohammad/waddle\">github.com/moeMohammad/waddle</a></p>"
                     "<p><small>Built with <a href=\"https://mupdf.com\">MuPDF</a> %2 (© Artifex Software, AGPL-3.0)"
                     "<br>and <a href=\"https://www.qt.io\">Qt</a> %3 (LGPL-3.0).</small></p>")
                      .arg(QStringLiteral(WADDLE_VERSION), QStringLiteral(FZ_VERSION), QString::fromLatin1(qVersion())));
    layout->addWidget(text);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}
