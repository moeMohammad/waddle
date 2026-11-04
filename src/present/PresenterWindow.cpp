#include "PresenterWindow.h"

#include "PresentationWindow.h"
#include "mupdf/Document.h"
#include "render/PageCache.h"
#include "render/RenderQueue.h"

#include <QCoreApplication>
#include <QKeyEvent>
#include <QPainter>
#include <QScreen>

#include <algorithm>

PresenterWindow::PresenterWindow(std::shared_ptr<Document> doc, int startPage, PresentationWindow* audience,
                                 QScreen* screen)
    : QWidget(nullptr), m_doc(std::move(doc)), m_audience(audience),
      m_generation(std::make_shared<std::atomic<int>>(0))
{
    setAttribute(Qt::WA_DeleteOnClose);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setWindowTitle(audience ? tr("Presenter View") : tr("Presenter View (Rehearsal)"));
    setFocusPolicy(Qt::StrongFocus);
    resize(1100, 700);
    if (screen) {
        setScreen(screen);
        setGeometry(screen->geometry());
    }
    m_page = std::clamp(startPage, 0, m_doc->pageCount() - 1);
    m_notes = m_doc->speakerNotes(m_page);
    m_elapsed.start();
    m_tick.setInterval(1000);
    connect(&m_tick, &QTimer::timeout, this, qOverload<>(&QWidget::update));
    m_tick.start();
    connect(m_doc.get(), &Document::pageChanged, this, qOverload<>(&QWidget::update));
}

PresenterWindow::~PresenterWindow()
{
    ++*m_generation;
}

void PresenterWindow::showPage(int page)
{
    page = std::clamp(page, 0, m_doc->pageCount() - 1);
    if (page == m_page) return;
    m_page = page;
    m_notes = m_doc->speakerNotes(page);
    update();
}

void PresenterWindow::drawSlide(QPainter& p, int page, const QRectF& area)
{
    const QRectF b = m_doc->pageBounds(page);
    const double s = std::min(area.width() / b.width(), area.height() / b.height());
    const QSizeF size = b.size() * s;
    const QRectF target(area.topLeft() + QPointF((area.width() - size.width()) / 2, 0), size);
    const qreal dpr = devicePixelRatioF();
    const double scale = s * dpr;
    const quint64 version = m_doc->pageVersion(page);

    p.fillRect(target, Qt::white);
    QImage img = PageCache::instance().get(RenderQueue::key(m_doc.get(), page, scale, 0, false, version));
    if (!img.isNull()) {
        img.setDevicePixelRatio(dpr);
        p.drawImage(target.topLeft(), img);
        return;
    }
    const QImage fb = PageCache::instance().fallback(RenderQueue::pageKey(m_doc.get(), page, 0, false));
    if (!fb.isNull()) {
        p.save();
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(target, fb);
        p.restore();
    }
    RenderQueue::Request r;
    r.doc = m_doc;
    r.page = page;
    r.boundsPt = b;
    r.scale = scale;
    r.version = version;
    r.priority = RenderQueue::Visible;
    r.generation = m_generation;
    r.requestGeneration = m_generation->load();
    QPointer<PresenterWindow> self(this);
    RenderQueue::instance().request(r, this, [self] { if (self) self->update(); });
}

void PresenterWindow::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.fillRect(rect(), Qt::black);
    const double margin = 18;
    const int total = m_doc->pageCount();

    QFont big = font();
    big.setPointSizeF(big.pointSizeF() * 1.5);
    p.setFont(big);
    p.setPen(Qt::white);
    const double bar = p.fontMetrics().height() + margin;
    const QRectF top(margin, margin / 2, width() - 2 * margin, bar);
    p.drawText(top, Qt::AlignLeft | Qt::AlignVCenter, tr("Slide %1 of %2").arg(m_page + 1).arg(total));
    const qint64 seconds = m_elapsed.elapsed() / 1000;
    p.drawText(top, Qt::AlignRight | Qt::AlignVCenter,
               QStringLiteral("%1:%2").arg(seconds / 60, 2, 10, QLatin1Char('0')).arg(seconds % 60, 2, 10, QLatin1Char('0')));

    const double bodyTop = top.bottom() + margin / 2;
    const double bodyHeight = height() - bodyTop - margin;
    const double leftWidth = width() * 0.62;
    drawSlide(p, m_page, QRectF(margin, bodyTop, leftWidth - margin, bodyHeight));

    const double right = leftWidth + margin;
    const double rightWidth = width() - right - margin;
    p.setFont(font());
    const double caption = p.fontMetrics().height() + 4;
    p.setPen(QColor(170, 170, 170));
    p.drawText(QRectF(right, bodyTop, rightWidth, caption), Qt::AlignLeft,
               m_page + 1 < total ? tr("Next") : tr("End of presentation"));
    const double nextHeight = bodyHeight * 0.45;
    if (m_page + 1 < total) drawSlide(p, m_page + 1, QRectF(right, bodyTop + caption, rightWidth, nextHeight));

    p.setFont(big);
    p.setPen(Qt::white);
    const double notesTop = bodyTop + caption + nextHeight + margin;
    p.drawText(QRectF(right, notesTop, rightWidth, height() - notesTop - margin),
               Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, m_notes);
}

void PresenterWindow::keyPressEvent(QKeyEvent* e)
{
    if (e->key() == Qt::Key_R) {   // restart the timer
        m_elapsed.restart();
        update();
        return;
    }
    if (m_audience) {
        QCoreApplication::sendEvent(m_audience, e);   // the audience window reports the new page
        return;
    }
    switch (e->key()) {
    case Qt::Key_Right:
    case Qt::Key_Down:
    case Qt::Key_Space:
    case Qt::Key_PageDown:
    case Qt::Key_Return:
    case Qt::Key_Enter:
        showPage(m_page + 1);
        break;
    case Qt::Key_Left:
    case Qt::Key_Up:
    case Qt::Key_Backspace:
    case Qt::Key_PageUp:
        showPage(m_page - 1);
        break;
    case Qt::Key_Home: showPage(0); break;
    case Qt::Key_End: showPage(m_doc->pageCount() - 1); break;
    case Qt::Key_Escape: close(); break;
    default:
        QWidget::keyPressEvent(e);
        return;
    }
    e->accept();
}

void PresenterWindow::closeEvent(QCloseEvent* e)
{
    emit finished(m_page);
    if (m_audience) m_audience->close();
    QWidget::closeEvent(e);
}
