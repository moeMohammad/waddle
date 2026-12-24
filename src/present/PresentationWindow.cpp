#include "PresentationWindow.h"

#include "mupdf/Document.h"
#include "render/PageCache.h"
#include "render/RenderQueue.h"

#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusReply>
#include <QKeyEvent>
#include <QPainter>
#include <QPointer>
#include <QScreen>
#include <QWheelEvent>

#include <algorithm>

PresentationWindow::PresentationWindow(std::shared_ptr<Document> doc, int startPage, QScreen* screen)
    : QWidget(nullptr), m_doc(std::move(doc)), m_generation(std::make_shared<std::atomic<int>>(0))
{
    setAttribute(Qt::WA_DeleteOnClose);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setWindowTitle(tr("Waddle Presentation"));
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    m_page = std::clamp(startPage, 0, m_doc->pageCount() - 1);

    if (screen) {
        // On Wayland the screen set before showFullScreen() is the full-screen output.
        setScreen(screen);
        setGeometry(screen->geometry());
    }

    m_idleTimer.setSingleShot(true);
    m_idleTimer.setInterval(2000);
    connect(&m_idleTimer, &QTimer::timeout, this, [this] {
        m_showOverlay = false;
        setCursor(Qt::BlankCursor);
        update();
    });
    setCursor(Qt::BlankCursor);
    connect(m_doc.get(), &Document::pageChanged, this, qOverload<>(&QWidget::update));
    inhibitScreensaver(true);
}

PresentationWindow::~PresentationWindow()
{
    ++*m_generation;
    inhibitScreensaver(false);
}

void PresentationWindow::inhibitScreensaver(bool on)
{
    QDBusInterface ss(QStringLiteral("org.freedesktop.ScreenSaver"), QStringLiteral("/ScreenSaver"),
                      QStringLiteral("org.freedesktop.ScreenSaver"), QDBusConnection::sessionBus());
    if (!ss.isValid()) return;
    if (on && !m_inhibitCookie) {
        QDBusReply<uint> r = ss.call(QStringLiteral("Inhibit"), QStringLiteral("Waddle"), tr("Presenting a document"));
        if (r.isValid()) m_inhibitCookie = r.value();
    } else if (!on && m_inhibitCookie) {
        ss.call(QStringLiteral("UnInhibit"), m_inhibitCookie);
        m_inhibitCookie = 0;
    }
}

double PresentationWindow::physicalScale(int page, QRectF* target) const
{
    const QRectF b = m_doc->pageBounds(page);
    const double s = std::min(width() / b.width(), height() / b.height());   // logical px per pt
    const QSizeF sz = b.size() * s;
    const qreal dpr = devicePixelRatioF();
    QPointF tl((width() - sz.width()) / 2, (height() - sz.height()) / 2);
    tl = QPointF(std::round(tl.x() * dpr) / dpr, std::round(tl.y() * dpr) / dpr);
    if (target) *target = QRectF(tl, sz);
    return s * dpr;
}

void PresentationWindow::request(int page, int priority)
{
    if (page < 0 || page >= m_doc->pageCount()) return;
    RenderQueue::Request r;
    r.doc = m_doc;
    r.page = page;
    r.boundsPt = m_doc->pageBounds(page);
    r.scale = physicalScale(page, nullptr);
    r.version = m_doc->pageVersion(page);
    r.priority = priority;
    r.generation = m_generation;
    r.requestGeneration = m_generation->load();
    QPointer<PresentationWindow> self(this);
    RenderQueue::instance().request(r, this, [self] { if (self) self->update(); });
}

void PresentationWindow::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    if (m_blank == Blank::White) {
        p.fillRect(rect(), Qt::white);
        return;
    }
    p.fillRect(rect(), Qt::black);
    if (m_blank == Blank::Black) return;

    QRectF target;
    const double scale = physicalScale(m_page, &target);
    const QImage img = PageCache::instance().get(
        RenderQueue::key(m_doc.get(), m_page, scale, 0, false, m_doc->pageVersion(m_page)));
    if (!img.isNull()) {
        // Sized by the destination: setting the shared image's DPR would copy all of it.
        p.drawImage(QRectF(target.topLeft(), QSizeF(img.size()) / devicePixelRatioF()), img, QRectF(img.rect()));
    } else {
        const QImage fb = PageCache::instance().fallback(RenderQueue::pageKey(m_doc.get(), m_page, 0, false));
        p.fillRect(target, Qt::white);
        if (!fb.isNull()) {
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            p.drawImage(target, fb);
        }
    }
    request(m_page, RenderQueue::Visible);
    // Pre-render neighbours so flipping is instant.
    request(m_page + 1, RenderQueue::Nearby);
    request(m_page - 1, RenderQueue::Nearby);

    if (m_showOverlay || !m_digits.isEmpty()) {
        const QString text = m_digits.isEmpty() ? tr("%1 / %2").arg(m_page + 1).arg(m_doc->pageCount())
                                                : tr("Go to page: %1").arg(m_digits);
        QFont f = font();
        f.setPointSizeF(f.pointSizeF() * 1.4);
        p.setFont(f);
        const QRect textRect = p.fontMetrics().boundingRect(text).adjusted(-14, -8, 14, 8);
        const QRect box(width() - textRect.width() - 24, height() - textRect.height() - 24, textRect.width(),
                        textRect.height());
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, 170));
        p.drawRoundedRect(box, 8, 8);
        p.setPen(Qt::white);
        p.drawText(box, Qt::AlignCenter, text);
    }
}

void PresentationWindow::setPage(int page)
{
    page = std::clamp(page, 0, m_doc->pageCount() - 1);
    m_blank = Blank::None;
    if (page == m_page) {
        update();
        return;
    }
    m_page = page;
    // Show "n / total" on every page change; m_idleTimer hides it again after 2 s.
    m_showOverlay = true;
    m_idleTimer.start();
    update();
}

bool PresentationWindow::event(QEvent* e)
{
    if (e->type() == QEvent::DevicePixelRatioChange) {
        ++*m_generation;
        update();
    }
    return QWidget::event(e);
}

void PresentationWindow::keyPressEvent(QKeyEvent* e)
{
    const int key = e->key();
    if (key >= Qt::Key_0 && key <= Qt::Key_9) {
        m_digits += QChar('0' + (key - Qt::Key_0));
        update();
        return;
    }
    switch (key) {
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (!m_digits.isEmpty()) {
            const int target = m_digits.toInt() - 1;
            m_digits.clear();
            setPage(target);
        } else {
            setPage(m_page + 1);
        }
        break;
    case Qt::Key_Right:
    case Qt::Key_Down:
    case Qt::Key_Space:
    case Qt::Key_PageDown:
    case Qt::Key_N:
        setPage(m_page + 1);
        break;
    case Qt::Key_Left:
    case Qt::Key_Up:
    case Qt::Key_Backspace:
    case Qt::Key_PageUp:
    case Qt::Key_P:
        if (key == Qt::Key_Backspace && !m_digits.isEmpty()) {
            m_digits.chop(1);
            update();
            break;
        }
        setPage(m_page - 1);
        break;
    case Qt::Key_Home: setPage(0); break;
    case Qt::Key_End: setPage(m_doc->pageCount() - 1); break;
    case Qt::Key_B:
    case Qt::Key_Period:
        m_blank = m_blank == Blank::Black ? Blank::None : Blank::Black;
        update();
        break;
    case Qt::Key_W:
    case Qt::Key_Comma:
        m_blank = m_blank == Blank::White ? Blank::None : Blank::White;
        update();
        break;
    case Qt::Key_Escape:
    case Qt::Key_Q:
        if (!m_digits.isEmpty()) {
            m_digits.clear();
            update();
            break;
        }
        close();
        break;
    default:
        QWidget::keyPressEvent(e);
        return;
    }
    e->accept();
}

void PresentationWindow::mousePressEvent(QMouseEvent* e)
{
    if (e->button() == Qt::LeftButton) setPage(m_page + 1);
    else if (e->button() == Qt::RightButton) setPage(m_page - 1);
}

void PresentationWindow::mouseMoveEvent(QMouseEvent*)
{
    if (!m_showOverlay) {
        m_showOverlay = true;
        update();
    }
    unsetCursor();
    m_idleTimer.start();
}

void PresentationWindow::wheelEvent(QWheelEvent* e)
{
    static int accumulated = 0;
    accumulated += e->angleDelta().y();
    if (accumulated <= -120) {
        accumulated = 0;
        setPage(m_page + 1);
    } else if (accumulated >= 120) {
        accumulated = 0;
        setPage(m_page - 1);
    }
    e->accept();
}

void PresentationWindow::closeEvent(QCloseEvent* e)
{
    emit finished(m_page);
    QWidget::closeEvent(e);
}
