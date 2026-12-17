#include "PrintDialog.h"

#include "mupdf/Document.h"
#include "render/RenderQueue.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QImage>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QMetaObject>
#include <QPainter>
#include <QPointer>
#include <QPrinterInfo>
#include <QProgressDialog>
#include <QPushButton>
#include <QSpinBox>
#include <QStandardPaths>
#include <QThreadPool>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace {

constexpr double kPointsPerInch = 72.0;
constexpr double kMaxPreviewDpi = 180.0;
constexpr int kSaveAsPdfIndexSentinel = -1;

QIcon themeIcon(std::initializer_list<const char*> names)
{
    for (const char* name : names) {
        QIcon icon = QIcon::fromTheme(QString::fromLatin1(name));
        if (!icon.isNull()) return icon;
    }
    return {};
}

QList<QPageSize> defaultPaperSizes()
{
    return {
        QPageSize(QPageSize::A4),
        QPageSize(QPageSize::Letter),
        QPageSize(QPageSize::Legal),
        QPageSize(QPageSize::A3),
        QPageSize(QPageSize::A5),
        QPageSize(QPageSize::JisB5),
        QPageSize(QPageSize::Executive),
    };
}

QPageSize systemDefaultPaperSize()
{
    const auto ms = QLocale::system().measurementSystem();
    return QPageSize(ms == QLocale::ImperialUSSystem ? QPageSize::Letter : QPageSize::A4);
}

QString paperSizeLabel(const QPageSize& ps)
{
    if (!ps.name().isEmpty()) return ps.name();
    const QSizeF mm = ps.size(QPageSize::Millimeter);
    return QStringLiteral("%1 × %2 mm").arg(qRound(mm.width())).arg(qRound(mm.height()));
}

} // namespace

// Async single-page live print preview canvas. Renders only the visible page on a worker thread,
// so opening Print on a 500-page PDF stays instant (~15ms) and uses minimal memory.
class PrintPreviewCanvas : public QWidget {
    Q_OBJECT
public:
    explicit PrintPreviewCanvas(QWidget* parent = nullptr) : QWidget(parent)
    {
        setMinimumSize(360, 420);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setFocusPolicy(Qt::WheelFocus);
    }

    void setPreview(const std::shared_ptr<Document>& doc, int docPage, const QSizeF& basePaperPt,
                    const QMarginsF& marginsPt, DocumentPrinter::OrientationMode orient,
                    DocumentPrinter::ScaleMode scaleMode, QPageLayout::Orientation autoBaseOrient, bool grayscale)
    {
        const bool samePage = (m_doc == doc && m_docPage == docPage);
        m_doc = doc;
        m_docPage = docPage;
        m_basePaperPt = basePaperPt;
        m_marginsPt = marginsPt;
        m_orient = orient;
        m_scaleMode = scaleMode;
        m_autoBaseOrient = autoBaseOrient;
        m_grayscale = grayscale;

        if (!samePage) m_image = {};

        if (m_doc && m_docPage >= 0 && m_docPage < m_doc->pageCount()) {
            m_pageBounds = m_doc->pageBounds(m_docPage);
            m_placement = DocumentPrinter::computePageLayout(m_pageBounds, m_basePaperPt, m_marginsPt, m_orient,
                                                             m_scaleMode, m_autoBaseOrient);
            requestRender();
        } else {
            m_placement = {};
            m_image = {};
        }
        update();
    }

    void zoomIn()
    {
        m_zoom = std::clamp(m_zoom * 1.2, 0.5, 3.0);
        requestRender();
        update();
    }

    void zoomOut()
    {
        m_zoom = std::clamp(m_zoom / 1.2, 0.5, 3.0);
        requestRender();
        update();
    }

    void resetZoom()
    {
        m_zoom = 1.0;
        requestRender();
        update();
    }

    double zoomFactor() const { return m_zoom; }
    bool hasRenderedImage() const { return !m_image.isNull(); }
    QImage renderedImage() const { return m_image; }
    DocumentPrinter::PagePlacement placement() const { return m_placement; }

signals:
    void wheelPageStep(int delta);

protected:
    void resizeEvent(QResizeEvent* e) override
    {
        QWidget::resizeEvent(e);
        if (m_doc && m_docPage >= 0) requestRender();
    }

    void wheelEvent(QWheelEvent* e) override
    {
        const int dy = e->angleDelta().y();
        if (dy == 0) {
            QWidget::wheelEvent(e);
            return;
        }
        if (e->modifiers() & (Qt::ControlModifier | Qt::MetaModifier)) {
            if (dy > 0)
                zoomIn();
            else
                zoomOut();
        } else {
            emit wheelPageStep(dy > 0 ? -1 : 1);
        }
        e->accept();
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        p.setRenderHint(QPainter::Antialiasing, true);

        const QColor bg = palette().color(QPalette::Window).darker(128);
        p.fillRect(rect(), bg);

        if (m_placement.paperPt.width() <= 0 || m_placement.paperPt.height() <= 0) {
            p.setPen(palette().color(QPalette::PlaceholderText));
            p.drawText(rect(), Qt::AlignCenter, tr("No pages selected"));
            return;
        }

        const QRectF paperRect = computePaperWidgetRect();

        // Subtle drop shadow under the sheet
        const QRectF shadowRect = paperRect.translated(3.0, 4.0);
        p.fillRect(shadowRect, QColor(0, 0, 0, 70));

        // White paper sheet
        p.fillRect(paperRect, Qt::white);
        p.setPen(QPen(QColor(0, 0, 0, 55), 1.0));
        p.drawRect(paperRect);

        const double ptToPx = paperRect.width() / m_placement.paperPt.width();
        const QRectF printablePx(paperRect.left() + m_placement.printablePt.left() * ptToPx,
                                 paperRect.top() + m_placement.printablePt.top() * ptToPx,
                                 m_placement.printablePt.width() * ptToPx, m_placement.printablePt.height() * ptToPx);
        const QRectF destPx(paperRect.left() + m_placement.destPt.left() * ptToPx,
                            paperRect.top() + m_placement.destPt.top() * ptToPx, m_placement.destPt.width() * ptToPx,
                            m_placement.destPt.height() * ptToPx);

        if (!m_image.isNull()) {
            p.save();
            p.setClipRect(printablePx);
            p.drawImage(destPx, m_image);
            p.restore();
        } else {
            p.setPen(QColor(130, 130, 130));
            p.drawText(paperRect, Qt::AlignCenter, tr("Rendering preview…"));
        }
    }

private:
    QRectF computePaperWidgetRect() const
    {
        const double pad = 24.0;
        const double availW = std::max(40.0, width() - 2.0 * pad);
        const double availH = std::max(40.0, height() - 2.0 * pad);
        const double pw = m_placement.paperPt.width();
        const double ph = m_placement.paperPt.height();
        const double fitScale = std::min(availW / pw, availH / ph) * m_zoom;
        const double drawW = pw * fitScale;
        const double drawH = ph * fitScale;
        return QRectF((width() - drawW) / 2.0, (height() - drawH) / 2.0, drawW, drawH);
    }

    void requestRender()
    {
        if (!m_doc || m_docPage < 0 || m_docPage >= m_doc->pageCount()) return;
        if (m_placement.paperPt.width() <= 0 || m_placement.paperPt.height() <= 0) return;

        const uint64_t gen = ++m_gen;
        const QRectF paperRect = computePaperWidgetRect();
        const double dpr = std::max(1.0, devicePixelRatioF());
        const double ptToPhysPx = (paperRect.width() / m_placement.paperPt.width()) * dpr;
        const double maxScale = (m_placement.scale * kMaxPreviewDpi) / kPointsPerInch;
        const double renderScale = std::clamp(m_placement.scale * ptToPhysPx, 0.25, std::max(0.25, maxScale));

        auto doc = m_doc;
        const int page = m_docPage;
        const QRectF bounds = m_pageBounds;
        const int rotation = m_placement.rotation;
        const bool grayscale = m_grayscale;
        QPointer<PrintPreviewCanvas> self(this);

        QThreadPool::globalInstance()->start([doc, page, bounds, renderScale, rotation, grayscale, gen, self] {
            QImage img = RenderQueue::render(doc.get(), page, bounds, renderScale, rotation, false, {});
            if (!img.isNull() && grayscale) img = img.convertToFormat(QImage::Format_Grayscale8);
            if (!qApp) return;
            QMetaObject::invokeMethod(
                qApp,
                [self, gen, img = std::move(img)]() mutable {
                    if (!self || self->m_gen != gen) return;
                    self->m_image = std::move(img);
                    self->update();
                },
                Qt::QueuedConnection);
        });
    }

    std::shared_ptr<Document> m_doc;
    int m_docPage = -1;
    QRectF m_pageBounds;
    QSizeF m_basePaperPt;
    QMarginsF m_marginsPt;
    DocumentPrinter::OrientationMode m_orient = DocumentPrinter::OrientationMode::Auto;
    DocumentPrinter::ScaleMode m_scaleMode = DocumentPrinter::ScaleMode::Fit;
    QPageLayout::Orientation m_autoBaseOrient = QPageLayout::Portrait;
    bool m_grayscale = false;
    double m_zoom = 1.0;

    DocumentPrinter::PagePlacement m_placement;
    QImage m_image;
    uint64_t m_gen = 0;
};

// ---------------------------------------------------------------- PrintDialog

PrintDialog::PrintDialog(const std::shared_ptr<Document>& doc, int currentPage, const QString& title, QWidget* parent)
    : QDialog(parent), m_doc(doc), m_initialPage(std::max(0, currentPage)), m_title(title)
{
    setWindowTitle(title.isEmpty() ? tr("Print") : tr("Print — %1").arg(title));
    resize(980, 680);

    if (m_doc && m_doc->pageCount() > 0) {
        const QRectF b = m_doc->pageBounds(0);
        m_autoBaseOrient = b.width() > b.height() ? QPageLayout::Landscape : QPageLayout::Portrait;
    }

    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // ---- Left column: live preview + navigation bar ----
    auto* previewPane = new QWidget(this);
    auto* previewLayout = new QVBoxLayout(previewPane);
    previewLayout->setContentsMargins(0, 0, 0, 0);
    previewLayout->setSpacing(0);

    m_canvas = new PrintPreviewCanvas(previewPane);
    previewLayout->addWidget(m_canvas, 1);

    auto* navBar = new QWidget(previewPane);
    auto* navLayout = new QHBoxLayout(navBar);
    navLayout->setContentsMargins(12, 6, 12, 6);
    navLayout->setSpacing(6);

    m_sheetInfo = new QLabel(navBar);
    m_sheetInfo->setStyleSheet(QStringLiteral("color: palette(placeholder-text);"));
    navLayout->addWidget(m_sheetInfo);
    navLayout->addStretch(1);

    m_prevBtn = new QToolButton(navBar);
    m_prevBtn->setIcon(themeIcon({"go-previous"}));
    m_prevBtn->setText(QStringLiteral("◀"));
    m_prevBtn->setToolTip(tr("Previous page"));
    connect(m_prevBtn, &QToolButton::clicked, this, [this] { setCurrentPreviewIndex(m_previewIndex - 1); });
    navLayout->addWidget(m_prevBtn);

    m_pageSpin = new QSpinBox(navBar);
    m_pageSpin->setMinimum(1);
    m_pageSpin->setAlignment(Qt::AlignRight);
    m_pageSpin->setFixedWidth(64);
    connect(m_pageSpin, &QSpinBox::valueChanged, this, [this](int val) {
        if (!m_syncing) setCurrentPreviewIndex(val - 1);
    });
    navLayout->addWidget(m_pageSpin);

    m_pageTotalLabel = new QLabel(navBar);
    navLayout->addWidget(m_pageTotalLabel);

    m_nextBtn = new QToolButton(navBar);
    m_nextBtn->setIcon(themeIcon({"go-next"}));
    m_nextBtn->setText(QStringLiteral("▶"));
    m_nextBtn->setToolTip(tr("Next page"));
    connect(m_nextBtn, &QToolButton::clicked, this, [this] { setCurrentPreviewIndex(m_previewIndex + 1); });
    navLayout->addWidget(m_nextBtn);

    navLayout->addStretch(1);

    m_zoomOutBtn = new QToolButton(navBar);
    m_zoomOutBtn->setIcon(themeIcon({"zoom-out"}));
    m_zoomOutBtn->setText(QStringLiteral("−"));
    m_zoomOutBtn->setToolTip(tr("Zoom out preview"));
    connect(m_zoomOutBtn, &QToolButton::clicked, m_canvas, &PrintPreviewCanvas::zoomOut);
    navLayout->addWidget(m_zoomOutBtn);

    m_zoomFitBtn = new QToolButton(navBar);
    m_zoomFitBtn->setIcon(themeIcon({"zoom-fit-best", "zoom-fit-page"}));
    m_zoomFitBtn->setText(tr("Fit"));
    m_zoomFitBtn->setToolTip(tr("Fit page in preview"));
    connect(m_zoomFitBtn, &QToolButton::clicked, m_canvas, &PrintPreviewCanvas::resetZoom);
    navLayout->addWidget(m_zoomFitBtn);

    m_zoomInBtn = new QToolButton(navBar);
    m_zoomInBtn->setIcon(themeIcon({"zoom-in"}));
    m_zoomInBtn->setText(QStringLiteral("+"));
    m_zoomInBtn->setToolTip(tr("Zoom in preview"));
    connect(m_zoomInBtn, &QToolButton::clicked, m_canvas, &PrintPreviewCanvas::zoomIn);
    navLayout->addWidget(m_zoomInBtn);

    previewLayout->addWidget(navBar);
    root->addWidget(previewPane, 1);

    connect(m_canvas, &PrintPreviewCanvas::wheelPageStep, this,
            [this](int delta) { setCurrentPreviewIndex(m_previewIndex + delta); });

    // Divider between preview and controls
    auto* divider = new QFrame(this);
    divider->setFrameShape(QFrame::VLine);
    divider->setFrameShadow(QFrame::Sunken);
    root->addWidget(divider);

    // ---- Right column: print settings sidebar ----
    auto* sidebar = new QWidget(this);
    sidebar->setFixedWidth(330);
    auto* sideLayout = new QVBoxLayout(sidebar);
    sideLayout->setContentsMargins(16, 16, 16, 16);
    sideLayout->setSpacing(10);

    auto* form = new QFormLayout();
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setHorizontalSpacing(12);
    form->setVerticalSpacing(10);

    m_destination = new QComboBox(sidebar);
    m_destination->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_destination->setMinimumContentsLength(18);
    connect(m_destination, &QComboBox::currentIndexChanged, this, [this] {
        if (m_syncing) return;
        m_userPickedDestination = true;
        populatePaperSizes();
        updateDuplexAvailability();
        m_printBtn->setText(isSaveAsPdf() ? tr("Save PDF…") : tr("Print"));
        updatePreview();
    });
    form->addRow(tr("Destination:"), m_destination);

    m_printerStatus = new QLabel(sidebar);
    m_printerStatus->setWordWrap(true);
    m_printerStatus->setStyleSheet(QStringLiteral("font-size: 11px; color: palette(placeholder-text);"));
    form->addRow(QString(), m_printerStatus);

    const int pageCount = m_doc ? m_doc->pageCount() : 0;
    const int curPage1 = std::clamp(m_initialPage + 1, 1, std::max(1, pageCount));
    m_pagesMode = new QComboBox(sidebar);
    m_pagesMode->addItem(tr("All (%1)").arg(pageCount), 0);
    m_pagesMode->addItem(tr("Current page (%1)").arg(curPage1), 1);
    m_pagesMode->addItem(tr("Custom"), 2);
    connect(m_pagesMode, &QComboBox::currentIndexChanged, this, [this] {
        const bool custom = m_pagesMode->currentData().toInt() == 2;
        m_customRange->setVisible(custom);
        if (!custom) m_rangeError->hide();
        updateSelectedPages(true);
        if (custom) m_customRange->setFocus();
    });
    form->addRow(tr("Pages:"), m_pagesMode);

    m_customRange = new QLineEdit(sidebar);
    m_customRange->setPlaceholderText(tr("e.g. 1-3, 5"));
    m_customRange->hide();
    connect(m_customRange, &QLineEdit::textChanged, this, [this] { updateSelectedPages(false); });
    form->addRow(QString(), m_customRange);

    m_rangeError = new QLabel(sidebar);
    m_rangeError->setWordWrap(true);
    m_rangeError->setStyleSheet(QStringLiteral("font-size: 11px; color: #e53935;"));
    m_rangeError->hide();
    form->addRow(QString(), m_rangeError);

    auto* copiesRow = new QWidget(sidebar);
    auto* copiesLayout = new QHBoxLayout(copiesRow);
    copiesLayout->setContentsMargins(0, 0, 0, 0);
    copiesLayout->setSpacing(10);
    m_copies = new QSpinBox(copiesRow);
    m_copies->setRange(1, 999);
    m_copies->setValue(1);
    m_collate = new QCheckBox(tr("Collate"), copiesRow);
    m_collate->setChecked(true);
    m_collate->setEnabled(false);
    connect(m_copies, &QSpinBox::valueChanged, this, [this](int c) { m_collate->setEnabled(c > 1); });
    copiesLayout->addWidget(m_copies);
    copiesLayout->addWidget(m_collate);
    copiesLayout->addStretch(1);
    form->addRow(tr("Copies:"), copiesRow);

    m_orientation = new QComboBox(sidebar);
    m_orientation->addItem(tr("Auto"), int(DocumentPrinter::OrientationMode::Auto));
    m_orientation->addItem(tr("Portrait"), int(DocumentPrinter::OrientationMode::Portrait));
    m_orientation->addItem(tr("Landscape"), int(DocumentPrinter::OrientationMode::Landscape));
    connect(m_orientation, &QComboBox::currentIndexChanged, this, [this] { updatePreview(); });
    form->addRow(tr("Orientation:"), m_orientation);

    m_paperSize = new QComboBox(sidebar);
    connect(m_paperSize, &QComboBox::currentIndexChanged, this, [this] {
        if (!m_syncing) updatePreview();
    });
    form->addRow(tr("Paper size:"), m_paperSize);

    m_margins = new QComboBox(sidebar);
    m_margins->addItem(tr("Default"), 18.0);   // 0.25 in
    m_margins->addItem(tr("None"), 0.0);
    m_margins->addItem(tr("Normal (0.5 in)"), 36.0);
    m_margins->addItem(tr("Wide (1 in)"), 72.0);
    connect(m_margins, &QComboBox::currentIndexChanged, this, [this] { updatePreview(); });
    form->addRow(tr("Margins:"), m_margins);

    m_scale = new QComboBox(sidebar);
    m_scale->addItem(tr("Fit to page"), int(DocumentPrinter::ScaleMode::Fit));
    m_scale->addItem(tr("Actual size (100%)"), int(DocumentPrinter::ScaleMode::ActualSize));
    connect(m_scale, &QComboBox::currentIndexChanged, this, [this] { updatePreview(); });
    form->addRow(tr("Scale:"), m_scale);

    m_color = new QComboBox(sidebar);
    m_color->addItem(tr("Color"), false);
    m_color->addItem(tr("Grayscale"), true);
    connect(m_color, &QComboBox::currentIndexChanged, this, [this] { updatePreview(); });
    form->addRow(tr("Color:"), m_color);

    m_duplex = new QComboBox(sidebar);
    m_duplexLabel = new QLabel(tr("Two-sided:"), sidebar);
    form->addRow(m_duplexLabel, m_duplex);

    m_reverse = new QCheckBox(tr("Reverse page order"), sidebar);
    connect(m_reverse, &QCheckBox::toggled, this, [this] { updateSelectedPages(true); });
    form->addRow(QString(), m_reverse);

    sideLayout->addLayout(form);
    sideLayout->addStretch(1);

    m_systemDlgBtn = new QPushButton(tr("System Print Dialog…"), sidebar);
    m_systemDlgBtn->setToolTip(tr("Open the system CUPS dialog for printer-specific driver options"));
    connect(m_systemDlgBtn, &QPushButton::clicked, this, &PrintDialog::onSystemDialogClicked);
    sideLayout->addWidget(m_systemDlgBtn);

    auto* btnRow = new QHBoxLayout();
    btnRow->setSpacing(8);
    auto* cancelBtn = new QPushButton(tr("Cancel"), sidebar);
    connect(cancelBtn, &QPushButton::clicked, this, &QDialog::reject);
    m_printBtn = new QPushButton(tr("Print"), sidebar);
    m_printBtn->setDefault(true);
    connect(m_printBtn, &QPushButton::clicked, this, &PrintDialog::onPrintClicked);
    btnRow->addWidget(cancelBtn);
    btnRow->addWidget(m_printBtn);
    sideLayout->addLayout(btnRow);

    root->addWidget(sidebar);

    // Populate immediately from cache (0ms, zero CUPS blocking), then refresh in the background.
    const QVector<DocumentPrinter::PrinterEntry> cached = DocumentPrinter::cachedPrinters();
    populateDestinations(cached, false);
    if (cached.isEmpty()) {
        m_printerStatus->setText(tr("Searching for printers…"));
        m_printerStatus->show();
    } else {
        m_printerStatus->hide();
    }

    QPointer<PrintDialog> self(this);
    DocumentPrinter::discoverPrintersAsync([self](const QVector<DocumentPrinter::PrinterEntry>& printers) {
        if (!self) return;
        self->populateDestinations(printers, true);
    });

    // Initialize pages & jump preview to the page the user was reading.
    updateSelectedPages(false);
    const int initialIdx = int(m_selectedPages.indexOf(m_initialPage));
    if (initialIdx >= 0) m_previewIndex = initialIdx;
    updateNavigationUi();
    updatePreview();
}

QWidget* PrintDialog::previewWidget() const
{
    return m_canvas;
}

bool PrintDialog::hasRenderedPreview() const
{
    return m_canvas && m_canvas->hasRenderedImage();
}

void PrintDialog::populateDestinations(const QVector<DocumentPrinter::PrinterEntry>& printers, bool fromDiscovery)
{
    m_syncing = true;

    const QString prevName = selectedPrinter() ? selectedPrinter()->name : QString();
    m_printers = printers;
    m_destination->clear();

    int defaultIdx = -1;
    int prevIdx = -1;
    for (int i = 0; i < m_printers.size(); ++i) {
        const auto& p = m_printers[i];
        const QString label = (!p.description.isEmpty() && p.description != p.name)
                                  ? QStringLiteral("%1 — %2").arg(p.name, p.description)
                                  : p.name;
        m_destination->addItem(themeIcon({"printer"}), label, i);
        if (p.isDefault && defaultIdx < 0) defaultIdx = i;
        if (!prevName.isEmpty() && p.name == prevName) prevIdx = i;
    }

    const int pdfIdx = m_destination->count();
    m_destination->addItem(themeIcon({"application-pdf", "document-save"}), tr("Save as PDF"),
                           kSaveAsPdfIndexSentinel);

    if (m_userPickedDestination) {
        m_destination->setCurrentIndex(prevIdx >= 0 ? prevIdx : pdfIdx);
    } else if (defaultIdx >= 0) {
        m_destination->setCurrentIndex(defaultIdx);
    } else if (!m_printers.isEmpty()) {
        m_destination->setCurrentIndex(0);
    } else {
        m_destination->setCurrentIndex(pdfIdx);
    }

    if (fromDiscovery) {
        if (m_printers.isEmpty()) {
            m_printerStatus->setText(tr("No printers found — Save as PDF is available."));
            m_printerStatus->show();
        } else {
            m_printerStatus->hide();
        }
    }

    m_syncing = false;

    populatePaperSizes();
    updateDuplexAvailability();
    m_printBtn->setText(isSaveAsPdf() ? tr("Save PDF…") : tr("Print"));
    updatePreview();
}

void PrintDialog::populatePaperSizes()
{
    m_syncing = true;
    const QPageSize prev = currentPageSize();
    m_paperSize->clear();

    QList<QPageSize> sizes;
    QPageSize preferred = systemDefaultPaperSize();
    if (const auto* p = selectedPrinter()) {
        sizes = p->pageSizes;
        if (p->defaultPageSize.isValid()) preferred = p->defaultPageSize;
    }
    if (sizes.isEmpty()) sizes = defaultPaperSizes();

    int selectIdx = -1;
    int prefIdx = -1;
    for (int i = 0; i < sizes.size(); ++i) {
        const QPageSize& ps = sizes[i];
        if (!ps.isValid()) continue;
        m_paperSize->addItem(paperSizeLabel(ps), QVariant::fromValue(ps));
        const int idx = m_paperSize->count() - 1;
        if (prev.isValid() && ps.id() == prev.id() && ps.sizePoints() == prev.sizePoints()) selectIdx = idx;
        if (preferred.isValid() && ps.id() == preferred.id()) prefIdx = idx;
    }
    if (m_paperSize->count() == 0) {
        const QPageSize a4(QPageSize::A4);
        m_paperSize->addItem(paperSizeLabel(a4), QVariant::fromValue(a4));
    }

    if (selectIdx >= 0)
        m_paperSize->setCurrentIndex(selectIdx);
    else if (prefIdx >= 0)
        m_paperSize->setCurrentIndex(prefIdx);
    else
        m_paperSize->setCurrentIndex(0);

    m_syncing = false;
}

void PrintDialog::updateDuplexAvailability()
{
    m_duplex->clear();
    const auto* p = selectedPrinter();
    const bool hasDuplex = p && p->duplexModes.size() > 1;
    m_duplexLabel->setVisible(hasDuplex);
    m_duplex->setVisible(hasDuplex);
    if (!hasDuplex) return;

    int defaultIdx = 0;
    for (QPrinter::DuplexMode mode : p->duplexModes) {
        QString label;
        switch (mode) {
        case QPrinter::DuplexNone:
            label = tr("Off (One-sided)");
            break;
        case QPrinter::DuplexLongSide:
            label = tr("Long edge (Book)");
            break;
        case QPrinter::DuplexShortSide:
            label = tr("Short edge (Flip)");
            break;
        case QPrinter::DuplexAuto:
            label = tr("Printer default");
            break;
        }
        m_duplex->addItem(label, int(mode));
        if (mode == p->defaultDuplex) defaultIdx = m_duplex->count() - 1;
    }
    m_duplex->setCurrentIndex(defaultIdx);
}

void PrintDialog::updateSelectedPages(bool keepCurrentDocPage)
{
    const int prevDocPage =
        (keepCurrentDocPage && m_previewIndex >= 0 && m_previewIndex < m_selectedPages.size()) ? m_selectedPages[m_previewIndex]
                                                                                               : -1;

    const int pageCount = m_doc ? m_doc->pageCount() : 0;
    QVector<int> pages;
    bool valid = pageCount > 0;
    QString err;

    const int mode = m_pagesMode->currentData().toInt();
    if (mode == 0) {
        pages.reserve(pageCount);
        for (int p = 0; p < pageCount; ++p) pages.append(p);
    } else if (mode == 1) {
        if (pageCount > 0) pages.append(std::clamp(m_initialPage, 0, pageCount - 1));
    } else {
        valid = DocumentPrinter::parsePageRange(m_customRange->text(), pageCount, pages, &err);
    }

    if (valid && m_reverse->isChecked()) std::reverse(pages.begin(), pages.end());

    m_selectedPages = std::move(pages);
    if (!valid && mode == 2) {
        m_rangeError->setText(err);
        m_rangeError->show();
    } else {
        m_rangeError->hide();
    }
    m_printBtn->setEnabled(valid && !m_selectedPages.isEmpty());

    if (prevDocPage >= 0) {
        const int idx = int(m_selectedPages.indexOf(prevDocPage));
        m_previewIndex = idx >= 0 ? idx : 0;
    } else {
        m_previewIndex = std::clamp(m_previewIndex, 0, std::max(0, int(m_selectedPages.size()) - 1));
    }

    updateNavigationUi();
    updatePreview();
}

void PrintDialog::setCurrentPreviewIndex(int index)
{
    if (m_selectedPages.isEmpty()) return;
    const int clamped = std::clamp(index, 0, int(m_selectedPages.size()) - 1);
    if (clamped == m_previewIndex) return;
    m_previewIndex = clamped;
    updateNavigationUi();
    updatePreview();
}

void PrintDialog::updateNavigationUi()
{
    m_syncing = true;
    const int count = int(m_selectedPages.size());
    m_pageSpin->setEnabled(count > 0);
    m_pageSpin->setMaximum(std::max(1, count));
    m_pageSpin->setValue(count > 0 ? m_previewIndex + 1 : 1);
    m_pageTotalLabel->setText(tr("of %1").arg(count));
    m_prevBtn->setEnabled(count > 1 && m_previewIndex > 0);
    m_nextBtn->setEnabled(count > 1 && m_previewIndex + 1 < count);
    m_syncing = false;
}

void PrintDialog::updatePreview()
{
    const QPageSize ps = currentPageSize();
    const QSizeF basePaperPt = ps.isValid() ? QSizeF(ps.sizePoints()) : QSizeF(595.0, 842.0);
    const int docPage =
        (m_previewIndex >= 0 && m_previewIndex < m_selectedPages.size()) ? m_selectedPages[m_previewIndex] : -1;

    m_canvas->setPreview(m_doc, docPage, basePaperPt, currentMarginsPt(), currentOrientation(), currentScaleMode(),
                         m_autoBaseOrient, m_color->currentData().toBool());

    const QString orientText = effectivePaperOrientation() == QPageLayout::Landscape ? tr("Landscape") : tr("Portrait");
    const int sheets = int(m_selectedPages.size());
    const QString sheetsText = sheets == 1 ? tr("1 sheet") : tr("%1 sheets").arg(sheets);
    m_sheetInfo->setText(QStringLiteral("%1 · %2 · %3").arg(paperSizeLabel(ps), orientText, sheetsText));
}

bool PrintDialog::isSaveAsPdf() const
{
    return m_destination->currentData().toInt() == kSaveAsPdfIndexSentinel;
}

const DocumentPrinter::PrinterEntry* PrintDialog::selectedPrinter() const
{
    const int idx = m_destination->currentData().toInt();
    if (idx < 0 || idx >= m_printers.size()) return nullptr;
    return &m_printers[idx];
}

QPageSize PrintDialog::currentPageSize() const
{
    const QVariant v = m_paperSize->currentData();
    if (v.canConvert<QPageSize>()) {
        const QPageSize ps = v.value<QPageSize>();
        if (ps.isValid()) return ps;
    }
    return systemDefaultPaperSize();
}

QMarginsF PrintDialog::currentMarginsPt() const
{
    const double m = m_margins->currentData().toDouble();
    return QMarginsF(m, m, m, m);
}

DocumentPrinter::OrientationMode PrintDialog::currentOrientation() const
{
    return DocumentPrinter::OrientationMode(m_orientation->currentData().toInt());
}

DocumentPrinter::ScaleMode PrintDialog::currentScaleMode() const
{
    return DocumentPrinter::ScaleMode(m_scale->currentData().toInt());
}

QPageLayout::Orientation PrintDialog::effectivePaperOrientation() const
{
    switch (currentOrientation()) {
    case DocumentPrinter::OrientationMode::Portrait:
        return QPageLayout::Portrait;
    case DocumentPrinter::OrientationMode::Landscape:
        return QPageLayout::Landscape;
    case DocumentPrinter::OrientationMode::Auto:
    default:
        return m_autoBaseOrient;
    }
}

DocumentPrinter::PrintOptions PrintDialog::currentOptions() const
{
    DocumentPrinter::PrintOptions opt;
    opt.orientation = currentOrientation();
    opt.scale = currentScaleMode();
    opt.grayscale = m_color->currentData().toBool();
    return opt;
}

QVector<int> PrintDialog::buildPrintPageSequence(bool supportsNativeCopies) const
{
    const int copies = (!supportsNativeCopies && m_copies->value() > 1) ? m_copies->value() : 1;
    if (copies == 1) return m_selectedPages;

    QVector<int> expanded;
    expanded.reserve(m_selectedPages.size() * copies);
    if (m_collate->isChecked()) {
        for (int c = 0; c < copies; ++c) expanded += m_selectedPages;
    } else {
        for (int p : m_selectedPages)
            for (int c = 0; c < copies; ++c) expanded.append(p);
    }
    return expanded;
}

void PrintDialog::applyPrinterLayout(QPrinter& printer) const
{
    const QMarginsF margins = currentMarginsPt();
    const bool fullPage = margins.left() <= 0 && margins.top() <= 0 && margins.right() <= 0 && margins.bottom() <= 0;
    QPageLayout layout(currentPageSize(), effectivePaperOrientation(), margins, QPageLayout::Point);
    layout.setMode(fullPage ? QPageLayout::FullPageMode : QPageLayout::StandardMode);
    printer.setPageLayout(layout);
    printer.setFullPage(fullPage);
    printer.setDocName(m_title);
    printer.setColorMode(m_color->currentData().toBool() ? QPrinter::GrayScale : QPrinter::Color);
    printer.setCopyCount(m_copies->value());
    printer.setCollateCopies(m_collate->isChecked());
}

bool PrintDialog::printToPdfFile(const QString& path, QString* error)
{
    if (!m_doc || m_selectedPages.isEmpty()) {
        if (error) *error = tr("There are no pages to print.");
        return false;
    }

    // Passing a null QPrinterInfo avoids synchronous CUPS discovery when writing PDF.
    QPrinter printer(QPrinterInfo(), QPrinter::HighResolution);
    printer.setOutputFormat(QPrinter::PdfFormat);
    printer.setOutputFileName(path);
    applyPrinterLayout(printer);

    const QVector<int> pages = buildPrintPageSequence(false);

    QProgressDialog progress(tr("Saving %1…").arg(m_title), tr("Cancel"), 0, int(pages.size()), this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(400);

    QString err;
    const bool ok = DocumentPrinter::printPages(
        m_doc.get(), printer, pages, currentOptions(),
        [&](int done, int total) {
            progress.setMaximum(total);
            progress.setValue(done);
            QCoreApplication::processEvents();
            return !progress.wasCanceled();
        },
        &err);

    if (error) *error = err;
    return ok;
}

void PrintDialog::onPrintClicked()
{
    if (!m_doc || m_selectedPages.isEmpty()) return;

    if (isSaveAsPdf()) {
        const QString base = QFileInfo(m_title).completeBaseName();
        const QString docsDir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
        const QString suggested = QDir(docsDir.isEmpty() ? QDir::homePath() : docsDir)
                                      .filePath((base.isEmpty() ? QStringLiteral("document") : base) +
                                                QStringLiteral("-print.pdf"));
        const QString path = QFileDialog::getSaveFileName(this, tr("Save as PDF"), suggested, tr("PDF Files (*.pdf)"));
        if (path.isEmpty()) return;

        QString err;
        if (printToPdfFile(path, &err)) {
            m_result = DocumentPrinter::Result::Printed;
            m_error.clear();
            accept();
        } else if (!err.isEmpty()) {
            QMessageBox::critical(this, tr("Printing Failed"), err);
        }
        return;
    }

    const auto* entry = selectedPrinter();
    if (!entry) return;

    QPrinter printer(entry->info, QPrinter::HighResolution);
    applyPrinterLayout(printer);
    if (m_duplex->isVisible()) printer.setDuplex(QPrinter::DuplexMode(m_duplex->currentData().toInt()));

    const QVector<int> pages = buildPrintPageSequence(printer.supportsMultipleCopies());

    QProgressDialog progress(tr("Printing %1…").arg(m_title), tr("Cancel"), 0, int(pages.size()), this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(400);

    QString err;
    const bool ok = DocumentPrinter::printPages(
        m_doc.get(), printer, pages, currentOptions(),
        [&](int done, int total) {
            progress.setMaximum(total);
            progress.setValue(done);
            QCoreApplication::processEvents();
            return !progress.wasCanceled();
        },
        &err);

    if (ok) {
        m_result = DocumentPrinter::Result::Printed;
        m_error.clear();
        accept();
    } else if (!progress.wasCanceled() || !err.isEmpty()) {
        QMessageBox::critical(this, tr("Printing Failed"), err.isEmpty() ? tr("Could not print the document.") : err);
    }
}

void PrintDialog::onSystemDialogClicked()
{
    QString err;
    const auto res = DocumentPrinter::printWithSystemDialog(m_doc, m_initialPage, m_title, this, &err);
    if (res == DocumentPrinter::Result::Printed) {
        m_result = DocumentPrinter::Result::Printed;
        m_error.clear();
        accept();
    } else if (res == DocumentPrinter::Result::Failed) {
        QMessageBox::critical(this, tr("Printing Failed"), err.isEmpty() ? tr("Could not print the document.") : err);
    }
}

#include "PrintDialog.moc"
