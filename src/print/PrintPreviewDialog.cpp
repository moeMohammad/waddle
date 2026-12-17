#include "PrintPreviewDialog.h"

#include "mupdf/Document.h"

#include <QAction>
#include <QActionGroup>
#include <QComboBox>
#include <QCoreApplication>
#include <QIcon>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPageSetupDialog>
#include <QPrintPreviewWidget>
#include <QProgressDialog>
#include <QSizePolicy>
#include <QSpinBox>
#include <QToolBar>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace {

QIcon themeIcon(std::initializer_list<const char*> names)
{
    for (const char* name : names) {
        QIcon icon = QIcon::fromTheme(QString::fromLatin1(name));
        if (!icon.isNull()) return icon;
    }
    return {};
}

} // namespace

PrintPreviewDialog::PrintPreviewDialog(const std::shared_ptr<Document>& doc, int currentPage, const QString& title,
                                       QWidget* parent)
    : QDialog(parent),
      m_doc(doc),
      m_initialPage(std::max(0, currentPage)),
      m_title(title),
      m_printer(QPrinter::HighResolution)
{
    setWindowTitle(title.isEmpty() ? tr("Print Preview") : tr("Print Preview — %1").arg(title));
    resize(980, 760);

    if (m_doc && m_doc->pageCount() > 0) DocumentPrinter::configurePrinter(m_printer, *m_doc, m_title);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* tb = new QToolBar(tr("Print Preview"), this);
    tb->setMovable(false);
    tb->setIconSize(QSize(20, 20));
    layout->addWidget(tb);

    m_preview = new QPrintPreviewWidget(&m_printer, this);
    m_preview->setZoomMode(QPrintPreviewWidget::FitInView);
    layout->addWidget(m_preview, 1);

    auto* printAct = new QAction(themeIcon({"document-print"}), tr("&Print…"), this);
    printAct->setShortcut(QKeySequence::Print);
    printAct->setToolTip(tr("Print (%1)").arg(QKeySequence(QKeySequence::Print).toString(QKeySequence::NativeText)));
    connect(printAct, &QAction::triggered, this, &PrintPreviewDialog::openPrintDialog);
    addAction(printAct);
    tb->addAction(printAct);

    auto* pageSetupAct = new QAction(themeIcon({"document-properties", "preferences-system"}), tr("Page &Setup…"), this);
    pageSetupAct->setToolTip(tr("Page Setup"));
    connect(pageSetupAct, &QAction::triggered, this, &PrintPreviewDialog::openPageSetup);
    tb->addAction(pageSetupAct);

    tb->addSeparator();

    auto* orientGroup = new QActionGroup(this);
    m_portrait = new QAction(themeIcon({"page-portrait", "view-page-portrait"}), tr("Portrait"), orientGroup);
    m_portrait->setCheckable(true);
    m_portrait->setToolTip(tr("Portrait orientation"));
    connect(m_portrait, &QAction::triggered, m_preview, &QPrintPreviewWidget::setPortraitOrientation);

    m_landscape = new QAction(themeIcon({"page-landscape", "view-page-landscape"}), tr("Landscape"), orientGroup);
    m_landscape->setCheckable(true);
    m_landscape->setToolTip(tr("Landscape orientation"));
    connect(m_landscape, &QAction::triggered, m_preview, &QPrintPreviewWidget::setLandscapeOrientation);
    tb->addAction(m_portrait);
    tb->addAction(m_landscape);

    tb->addSeparator();

    m_fitWidth = new QAction(themeIcon({"zoom-fit-width"}), tr("Fit Width"), this);
    m_fitWidth->setCheckable(true);
    m_fitWidth->setToolTip(tr("Fit page width"));
    connect(m_fitWidth, &QAction::triggered, m_preview, &QPrintPreviewWidget::fitToWidth);

    m_fitPage = new QAction(themeIcon({"zoom-fit-best", "zoom-fit-page"}), tr("Fit Page"), this);
    m_fitPage->setCheckable(true);
    m_fitPage->setToolTip(tr("Fit entire page"));
    connect(m_fitPage, &QAction::triggered, m_preview, &QPrintPreviewWidget::fitInView);

    auto* zoomOutAct = new QAction(themeIcon({"zoom-out"}), tr("Zoom Out"), this);
    zoomOutAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Minus));
    connect(zoomOutAct, &QAction::triggered, this, [this] { m_preview->zoomOut(); });
    addAction(zoomOutAct);

    m_zoomBox = new QComboBox(tb);
    m_zoomBox->setEditable(true);
    m_zoomBox->setInsertPolicy(QComboBox::NoInsert);
    m_zoomBox->setMinimumContentsLength(6);
    for (int z : {25, 50, 75, 100, 125, 150, 200, 300, 400}) m_zoomBox->addItem(QStringLiteral("%1%").arg(z), z);
    connect(m_zoomBox, &QComboBox::activated, this, [this] { applyZoomText(); });
    connect(m_zoomBox->lineEdit(), &QLineEdit::returnPressed, this, &PrintPreviewDialog::applyZoomText);

    auto* zoomInAct = new QAction(themeIcon({"zoom-in"}), tr("Zoom In"), this);
    zoomInAct->setShortcuts({QKeySequence(Qt::CTRL | Qt::Key_Equal), QKeySequence(Qt::CTRL | Qt::Key_Plus),
                             QKeySequence::ZoomIn});
    connect(zoomInAct, &QAction::triggered, this, [this] { m_preview->zoomIn(); });
    addAction(zoomInAct);

    tb->addAction(m_fitWidth);
    tb->addAction(m_fitPage);
    tb->addAction(zoomOutAct);
    tb->addWidget(m_zoomBox);
    tb->addAction(zoomInAct);

    tb->addSeparator();

    auto* viewGroup = new QActionGroup(this);
    m_singlePage = new QAction(themeIcon({"view-pages-single"}), tr("Single Page"), viewGroup);
    m_singlePage->setCheckable(true);
    m_singlePage->setToolTip(tr("Show single page"));
    connect(m_singlePage, &QAction::triggered, m_preview, &QPrintPreviewWidget::setSinglePageViewMode);

    m_facingPages = new QAction(themeIcon({"view-pages-facing"}), tr("Facing Pages"), viewGroup);
    m_facingPages->setCheckable(true);
    m_facingPages->setToolTip(tr("Show facing pages"));
    connect(m_facingPages, &QAction::triggered, m_preview, &QPrintPreviewWidget::setFacingPagesViewMode);

    m_allPages = new QAction(themeIcon({"view-pages-overview", "view-grid"}), tr("Overview"), viewGroup);
    m_allPages->setCheckable(true);
    m_allPages->setToolTip(tr("Show overview of all pages"));
    connect(m_allPages, &QAction::triggered, m_preview, &QPrintPreviewWidget::setAllPagesViewMode);

    tb->addAction(m_singlePage);
    tb->addAction(m_facingPages);
    tb->addAction(m_allPages);

    tb->addSeparator();

    m_firstPage = new QAction(themeIcon({"go-first"}), tr("First Page"), this);
    connect(m_firstPage, &QAction::triggered, this, [this] { m_preview->setCurrentPage(1); });

    m_prevPage = new QAction(themeIcon({"go-previous"}), tr("Previous Page"), this);
    connect(m_prevPage, &QAction::triggered, this, [this] {
        m_preview->setCurrentPage(std::max(1, m_preview->currentPage() - 1));
    });

    m_pageSpin = new QSpinBox(tb);
    m_pageSpin->setMinimum(1);
    m_pageSpin->setMaximum(std::max(1, m_doc ? m_doc->pageCount() : 1));
    m_pageSpin->setAlignment(Qt::AlignRight);
    connect(m_pageSpin, &QSpinBox::valueChanged, this, [this](int page) {
        if (!m_syncing) m_preview->setCurrentPage(page);
    });

    m_pageCountLabel = new QLabel(tb);
    m_pageCountLabel->setContentsMargins(4, 0, 6, 0);

    m_nextPage = new QAction(themeIcon({"go-next"}), tr("Next Page"), this);
    connect(m_nextPage, &QAction::triggered, this, [this] {
        m_preview->setCurrentPage(std::min(m_preview->pageCount(), m_preview->currentPage() + 1));
    });

    m_lastPage = new QAction(themeIcon({"go-last"}), tr("Last Page"), this);
    connect(m_lastPage, &QAction::triggered, this, [this] { m_preview->setCurrentPage(m_preview->pageCount()); });

    tb->addAction(m_firstPage);
    tb->addAction(m_prevPage);
    tb->addWidget(m_pageSpin);
    tb->addWidget(m_pageCountLabel);
    tb->addAction(m_nextPage);
    tb->addAction(m_lastPage);

    auto* spacer = new QWidget(tb);
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    tb->addWidget(spacer);

    auto* closeAct = new QAction(themeIcon({"window-close"}), tr("Close"), this);
    closeAct->setToolTip(tr("Close preview (Esc)"));
    connect(closeAct, &QAction::triggered, this, &QDialog::reject);
    tb->addAction(closeAct);

    connect(m_preview, &QPrintPreviewWidget::paintRequested, this, &PrintPreviewDialog::renderPreview);
    connect(m_preview, &QPrintPreviewWidget::previewChanged, this, &PrintPreviewDialog::syncControls);

    syncControls();
}

void PrintPreviewDialog::renderPreview(QPrinter* printer)
{
    if (m_rendering || !m_doc || !printer) return;
    const int pageCount = m_doc->pageCount();
    if (pageCount <= 0) return;

    m_rendering = true;

    QVector<int> pages;
    pages.reserve(pageCount);
    for (int p = 0; p < pageCount; ++p) pages.append(p);

    QProgressDialog progress(tr("Rendering print preview…"), tr("Cancel"), 0, pageCount, this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(400);

    QString err;
    const double maxDpi = DocumentPrinter::previewRenderDpi(pageCount);
    DocumentPrinter::printPages(
        m_doc.get(), *printer, pages,
        [&](int done, int total) {
            progress.setMaximum(total);
            progress.setValue(done);
            QCoreApplication::processEvents();
            return !progress.wasCanceled();
        },
        &err, maxDpi);

    m_rendering = false;

    if (!err.isEmpty()) m_error = err;
}

void PrintPreviewDialog::syncControls()
{
    if (m_syncing) return;
    m_syncing = true;

    const int count = std::max(0, m_preview->pageCount());
    if (!m_initialPageApplied && count > 0) {
        m_initialPageApplied = true;
        const int target = std::clamp(m_initialPage + 1, 1, count);
        if (m_preview->currentPage() != target) m_preview->setCurrentPage(target);
    }

    const bool landscape = m_preview->orientation() == QPageLayout::Landscape;
    m_portrait->setChecked(!landscape);
    m_landscape->setChecked(landscape);

    const auto zoomMode = m_preview->zoomMode();
    m_fitWidth->setChecked(zoomMode == QPrintPreviewWidget::FitToWidth);
    m_fitPage->setChecked(zoomMode == QPrintPreviewWidget::FitInView);
    m_zoomBox->setCurrentText(QStringLiteral("%1%").arg(qRound(m_preview->zoomFactor() * 100.0)));

    const auto viewMode = m_preview->viewMode();
    m_singlePage->setChecked(viewMode == QPrintPreviewWidget::SinglePageView);
    m_facingPages->setChecked(viewMode == QPrintPreviewWidget::FacingPagesView);
    m_allPages->setChecked(viewMode == QPrintPreviewWidget::AllPagesView);

    const int cur = count > 0 ? std::clamp(m_preview->currentPage(), 1, count) : 1;
    m_pageSpin->setEnabled(count > 0);
    m_pageSpin->setMaximum(std::max(1, count));
    m_pageSpin->setValue(cur);
    m_pageCountLabel->setText(tr("/ %1").arg(count));

    m_firstPage->setEnabled(count > 1 && cur > 1);
    m_prevPage->setEnabled(count > 1 && cur > 1);
    m_nextPage->setEnabled(count > 1 && cur < count);
    m_lastPage->setEnabled(count > 1 && cur < count);

    m_syncing = false;
}

void PrintPreviewDialog::openPageSetup()
{
    QPageSetupDialog dlg(&m_printer, this);
    if (dlg.exec() == QDialog::Accepted) m_preview->updatePreview();
}

void PrintPreviewDialog::openPrintDialog()
{
    if (!m_doc || m_doc->pageCount() <= 0) return;

    const int previewPage = m_preview->pageCount() > 0
                                ? std::clamp(m_preview->currentPage() - 1, 0, m_doc->pageCount() - 1)
                                : m_initialPage;
    QString err;
    const auto res = DocumentPrinter::printWithDialog(m_doc, m_printer, previewPage, m_title, this, &err);
    if (res == DocumentPrinter::Result::Printed) {
        m_result = DocumentPrinter::Result::Printed;
        m_error.clear();
        accept();
    } else if (res == DocumentPrinter::Result::Failed) {
        QMessageBox::critical(this, tr("Printing Failed"), err.isEmpty() ? tr("Could not print the document.") : err);
    }
}

void PrintPreviewDialog::applyZoomText()
{
    QString text = m_zoomBox->currentText().trimmed();
    if (text.endsWith('%')) text.chop(1);
    bool ok = false;
    const double pct = text.toDouble(&ok);
    if (ok && pct >= 10.0 && pct <= 800.0) {
        m_preview->setZoomFactor(pct / 100.0);
    } else {
        syncControls();
    }
}
