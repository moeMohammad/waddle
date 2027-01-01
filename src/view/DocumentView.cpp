#include "DocumentView.h"

#include "app/Settings.h"
#include "mupdf/Document.h"
#include "mupdf/MuContext.h"
#include "render/PageCache.h"
#include "render/RenderQueue.h"
#include "tools/AnnotationController.h"
#include "tools/SearchController.h"
#include "tools/SelectionController.h"

#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDesktopServices>
#include <QLine>
#include <QMenu>
#include <QMessageBox>
#include <QNativeGestureEvent>
#include <QPainter>
#include <QScreen>
#include <QScrollBar>
#include <QTabletEvent>
#include <QUrl>
#include <QWheelEvent>
#include <QWindow>

#include <algorithm>
#include <cmath>

namespace {
constexpr double kMargin = 12;
constexpr double kGap = 12;
constexpr int kTileThreshold = 4096;   // physical px; bigger pages render in tiles
constexpr int kTileSize = 1024;
constexpr double kMinZoom = 0.1;
constexpr double kMaxZoom = 8.0;
constexpr int kMaxHistory = 100;
constexpr double kLineStep = 50;       // logical px per arrow key
constexpr double kWheelNotchStep = 160; // logical px at the default 3 lines per notch
constexpr int kPrefetchAhead = 3;      // pages rendered beyond the visible ones, in the scroll direction
constexpr int kPrefetchBehind = 1;
constexpr int kZoomSettleMs = 120;     // the zoom has to rest this long before pages are prefetched
const double kZoomSteps[] = {0.1, 0.25, 0.33, 0.5, 0.67, 0.75, 0.9, 1.0, 1.1, 1.25, 1.5,
                             1.75, 2.0, 2.5, 3.0, 4.0, 5.0, 6.0, 8.0};
}

DocumentView::DocumentView(std::shared_ptr<Document> doc, QWidget* parent)
    : QAbstractScrollArea(parent), m_doc(std::move(doc)),
      m_generation(std::make_shared<std::atomic<int>>(0))
{
    m_selection = new SelectionController(m_doc, this);
    m_search = new SearchController(m_doc, this);
    m_annots = new AnnotationController(m_doc, this);

    setFrameShape(QFrame::NoFrame);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);   // avoids fit-width relayout loops
    setFocusPolicy(Qt::StrongFocus);
    viewport()->setMouseTracking(true);
    viewport()->setAttribute(Qt::WA_OpaquePaintEvent);
    viewport()->setAttribute(Qt::WA_TabletTracking);
    verticalScrollBar()->setSingleStep(20);
    horizontalScrollBar()->setSingleStep(20);
    m_glideTimer.setSingleShot(true);
    m_glideTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_glideTimer, &QTimer::timeout, this, &DocumentView::glideFrame);
    m_zoomSettle.setSingleShot(true);
    m_zoomSettle.setInterval(kZoomSettleMs);
    connect(&m_zoomSettle, &QTimer::timeout, this, [this] { viewport()->update(); });   // prefetches now

    auto repaint = [this] { viewport()->update(); };
    connect(m_selection, &SelectionController::changed, this, repaint);
    connect(m_search, &SearchController::resultsChanged, this, repaint);
    connect(m_search, &SearchController::currentChanged, this, [this] {
        if (const auto* m = m_search->current()) {
            QRectF r;
            for (const QuadF& q : m->quads) r |= q.bounds();
            scrollToRect(m->page, r);
        }
    });
    connect(m_annots, &AnnotationController::changed, this, repaint);
    connect(m_doc.get(), &Document::pageChanged, this, [this](int page) {
        if (page < 0) {
            m_annots->clearSelection();
            m_selection->clear();
        }
        viewport()->update();
    });
    connect(m_doc.get(), &Document::pageSizesChanged, this, [this] { relayout(true); });
    connect(m_doc.get(), &Document::reloaded, this, [this] {
        invalidateRenders();
        m_search->repeat(m_currentPage);
    });

    relayout(false);
}

DocumentView::~DocumentView()
{
    ++*m_generation;   // queued renders for this view are pointless now
    // The controllers are children and die after this destructor: stop them
    // from calling back into a half-destroyed view.
    m_selection->disconnect(this);
    m_search->disconnect(this);
    m_annots->disconnect(this);
}

// ---------------------------------------------------------------- layout

QSizeF DocumentView::rotatedSizePt(int page) const
{
    const QSizeF s = m_doc->pageBounds(page).size();
    return (m_rotation % 180) ? s.transposed() : s;
}

double DocumentView::fitZoom(ZoomMode mode) const
{
    const int n = m_doc->pageCount();
    const int perRow = m_twoPage ? 2 : 1;
    // The size of the row starting at `page`, in points.
    const auto rowSize = [&](int page) {
        QSizeF size;
        for (int i = page; i < std::min(page + perRow, n); ++i) {
            const QSizeF s = rotatedSizePt(i);
            size = QSizeF(size.width() + s.width(), std::max(size.height(), s.height()));
        }
        return size;
    };
    const double availW = std::max(50.0, viewport()->width() - 2 * kMargin - (perRow - 1) * kGap);
    const double pxPerPt = 96.0 / 72.0;
    if (mode == ZoomMode::FitPage) {
        const int current = std::clamp(m_currentPage, 0, n - 1);
        const QSizeF cur = rowSize(current - current % perRow);
        const double availH = std::max(50.0, viewport()->height() - 2 * kMargin);
        return std::clamp(std::min(availW / (cur.width() * pxPerPt), availH / (cur.height() * pxPerPt)), kMinZoom,
                          kMaxZoom);
    }
    double maxW = 0;
    for (int i = 0; i < n; i += perRow) maxW = std::max(maxW, rowSize(i).width());
    return std::clamp(availW / (maxW * pxPerPt), kMinZoom, kMaxZoom);
}

void DocumentView::relayout(bool keepPosition)
{
    stopGlide();
    // Remember which point of which page is at the top of the viewport.
    int anchorPage = -1;
    QPointF anchorPt;
    if (keepPosition) anchorPt = viewToPage(QPointF(viewport()->width() / 2.0, 0), &anchorPage);

    if (m_zoomMode != ZoomMode::Custom) applyZoom(fitZoom(m_zoomMode));
    const int n = m_doc->pageCount();
    const double s = logicalScale();
    const int perRow = m_twoPage ? 2 : 1;
    m_pageRects.resize(n);
    m_rowBottoms.resize(n);
    double y = kMargin, maxW = 0;
    for (int row = 0; row < n; row += perRow) {
        const int end = std::min(row + perRow, n);
        double x = 0, rowHeight = 0;
        for (int i = row; i < end; ++i) {
            const QSizeF sz = rotatedSizePt(i) * s;
            m_pageRects[i] = QRectF(x, std::round(y), std::round(sz.width()), std::round(sz.height()));
            x += std::round(sz.width()) + kGap;
            rowHeight = std::max(rowHeight, std::round(sz.height()));
        }
        for (int i = row; i < end; ++i) m_rowBottoms[i] = std::round(y) + rowHeight;
        y += rowHeight + kGap;
        maxW = std::max(maxW, x - kGap);
    }
    m_contentSize = QSizeF(maxW + 2 * kMargin, y - kGap + kMargin);
    for (int row = 0; row < n; row += perRow) {
        const int end = std::min(row + perRow, n);
        const double left = std::round((m_contentSize.width() - m_pageRects[end - 1].right()) / 2);
        for (int i = row; i < end; ++i) m_pageRects[i].translate(left, 0);
    }
    updateScrollBars();

    if (anchorPage >= n) {   // the reloaded file is shorter
        goToPage(n - 1);
    } else if (anchorPage >= 0 && !std::isnan(anchorPt.y())) {
        const QPointF v = pageToView(anchorPage, anchorPt);
        verticalScrollBar()->setValue(verticalScrollBar()->value() + int(std::round(v.y())));
    }
    if (m_pendingPage >= 0 && viewport()->height() > 50) {
        const int p = m_pendingPage;
        m_pendingPage = -1;
        goToPage(p);
    }
    updateCurrentPage();
    viewport()->update();
    emit zoomChanged();
}

void DocumentView::updateScrollBars()
{
    const QSize vp = viewport()->size();
    verticalScrollBar()->setPageStep(vp.height());
    verticalScrollBar()->setRange(0, std::max(0, int(std::ceil(m_contentSize.height())) - vp.height()));
    horizontalScrollBar()->setPageStep(vp.width());
    horizontalScrollBar()->setRange(0, std::max(0, int(std::ceil(m_contentSize.width())) - vp.width()));
}

QPointF DocumentView::contentOffset() const
{
    const double vw = viewport()->width();
    // Keep the fractional glide position until pageViewRect snaps it to
    // physical pixels. Rounding to a logical pixel first skips screen pixels
    // on scaled displays, especially during the slow end of a glide.
    const QPoint bars(horizontalScrollBar()->value(), verticalScrollBar()->value());
    const QPointF pos = m_glide.active() && bars == m_glideSet ? m_glidePos : QPointF(bars);
    const double x = m_contentSize.width() < vw ? std::round((vw - m_contentSize.width()) / 2) : -pos.x();
    return QPointF(x, -pos.y());
}

QRectF DocumentView::pageViewRect(int page) const
{
    if (page < 0 || page >= m_pageRects.size()) return {};
    QRectF r = m_pageRects[page].translated(contentOffset());
    // Snap to physical pixels so 1 image pixel == 1 screen pixel (sharp text).
    const qreal dpr = viewport()->devicePixelRatioF();
    r.moveTopLeft(QPointF(std::round(r.x() * dpr) / dpr, std::round(r.y() * dpr) / dpr));
    return r;
}

void DocumentView::visibleRange(int* first, int* last) const
{
    const double top = -contentOffset().y();
    const double bottom = top + viewport()->height();
    int i = int(std::lower_bound(m_rowBottoms.cbegin(), m_rowBottoms.cend(), top) - m_rowBottoms.cbegin());
    if (i >= m_pageRects.size()) i = int(m_pageRects.size()) - 1;
    *first = i;
    while (i < m_pageRects.size() && m_pageRects[i].top() <= bottom) ++i;
    *last = std::max(*first, i - 1);
}

// The tiles of a page bigger than kTileThreshold that are on screen, in physical pixels from the page's corner.
QVector<QRect> DocumentView::visibleTiles(int page) const
{
    const QRectF r = pageViewRect(page);
    const QRectF vis = r.intersected(QRectF(viewport()->rect()));
    if (vis.isEmpty()) return {};
    const qreal dpr = viewport()->devicePixelRatioF();
    const QRect phys = QRectF((vis.topLeft() - r.topLeft()) * dpr, vis.size() * dpr).toAlignedRect();
    QVector<QRect> tiles;
    for (int ty = phys.top() / kTileSize; ty <= phys.bottom() / kTileSize; ++ty)
        for (int tx = phys.left() / kTileSize; tx <= phys.right() / kTileSize; ++tx)
            tiles.append(QRect(tx * kTileSize, ty * kTileSize, kTileSize, kTileSize));
    return tiles;
}

void DocumentView::updateCurrentPage()
{
    const double y = verticalScrollBar()->value() + viewport()->height() * 0.3;
    auto it = std::lower_bound(m_rowBottoms.cbegin(), m_rowBottoms.cend(), y - kGap);
    const int page = std::clamp(int(it - m_rowBottoms.cbegin()), 0, int(m_rowBottoms.size()) - 1);
    if (page != m_currentPage) {
        m_currentPage = page;
        emit currentPageChanged(page);
    }
}

// ---------------------------------------------------------------- coordinates

QTransform DocumentView::pageTransform(int page) const
{
    const QRectF b = m_doc->pageBounds(page);
    const double s = logicalScale();
    QTransform t = QTransform::fromTranslate(-b.x(), -b.y()) * QTransform::fromScale(s, s);
    t *= QTransform().rotate(m_rotation);
    const QRectF rotated = t.mapRect(b);
    t *= QTransform::fromTranslate(-rotated.x(), -rotated.y());
    const QRectF vr = pageViewRect(page);
    t *= QTransform::fromTranslate(vr.x(), vr.y());
    return t;
}

QPointF DocumentView::pageToView(int page, QPointF pt) const
{
    return pageTransform(page).map(pt);
}

QRectF DocumentView::pageRectToView(int page, const QRectF& r) const
{
    return pageTransform(page).mapRect(r);
}

QPointF DocumentView::viewToPageOn(int page, QPointF viewPos) const
{
    return pageTransform(page).inverted().map(viewPos);
}

int DocumentView::pageAt(QPointF viewPos) const
{
    int first, last;
    visibleRange(&first, &last);
    for (int i = first; i <= last; ++i)
        if (pageViewRect(i).contains(viewPos)) return i;
    return -1;
}

QPointF DocumentView::viewToPage(QPointF viewPos, int* pageOut) const
{
    // Nearest page by vertical distance.
    const double y = viewPos.y() - contentOffset().y();
    auto it = std::lower_bound(m_rowBottoms.cbegin(), m_rowBottoms.cend(), y - kGap / 2);
    int page = std::clamp(int(it - m_rowBottoms.cbegin()), 0, int(m_rowBottoms.size()) - 1);
    // Two pages: the search finds the left one of the row.
    if (m_twoPage && page + 1 < m_pageRects.size()) {
        const double x = viewPos.x() - contentOffset().x();
        if (x > (m_pageRects[page].right() + m_pageRects[page + 1].left()) / 2) ++page;
    }
    *pageOut = page;
    return viewToPageOn(page, viewPos);
}

// ---------------------------------------------------------------- zoom / rotation / navigation

void DocumentView::setZoomMode(ZoomMode mode)
{
    m_zoomMode = mode;
    relayout(true);
}

void DocumentView::setZoom(double zoom, QPointF anchor)
{
    m_zoomMode = ZoomMode::Custom;
    zoom = std::clamp(zoom, kMinZoom, kMaxZoom);
    if (anchor.x() < 0) anchor = QPointF(viewport()->width() / 2.0, viewport()->height() / 2.0);
    // Keep the point under the cursor fixed.
    int page;
    const QPointF pt = viewToPage(anchor, &page);
    applyZoom(zoom);
    relayout(false);
    const QPointF v = pageToView(page, pt);
    horizontalScrollBar()->setValue(horizontalScrollBar()->value() + int(std::round(v.x() - anchor.x())));
    verticalScrollBar()->setValue(verticalScrollBar()->value() + int(std::round(v.y() - anchor.y())));
}

void DocumentView::zoomIn()
{
    for (double z : kZoomSteps)
        if (z > m_zoom + 0.01) return setZoom(z);
}

void DocumentView::zoomOut()
{
    for (int i = int(std::size(kZoomSteps)) - 1; i >= 0; --i)
        if (kZoomSteps[i] < m_zoom - 0.01) return setZoom(kZoomSteps[i]);
}

void DocumentView::setRotation(int degrees)
{
    degrees = ((degrees % 360) + 360) % 360;
    if (degrees == m_rotation) return;
    const int page = m_currentPage;
    m_rotation = degrees;
    invalidateRenders();
    relayout(false);
    goToPage(page);
}

void DocumentView::setDarkMode(bool on)
{
    if (on == m_dark) return;
    m_dark = on;
    invalidateRenders();
    m_annots->positionEditor();   // the text color
    viewport()->update();
}

void DocumentView::setTool(ToolMode tool)
{
    if (toolNeedsPdf(tool) && !m_doc->isPdf()) tool = ToolMode::Select;
    m_annots->commitTextBox();
    if (tool != ToolMode::Select) m_annots->clearSelection();
    m_tool = tool;
    updateCursor(viewport()->mapFromGlobal(QCursor::pos()));
}

void DocumentView::goToPage(int page)
{
    stopGlide();
    page = std::clamp(page, 0, int(m_pageRects.size()) - 1);
    if (viewport()->height() <= 50) {
        m_pendingPage = page;   // applied once we have a real size
        return;
    }
    verticalScrollBar()->setValue(int(m_pageRects[page].top() - kGap / 2));
    updateCurrentPage();
    if (m_currentPage != page) {   // last pages can't scroll to the top
        m_currentPage = page;
        emit currentPageChanged(page);
    }
}

void DocumentView::goToLocation(int page, QPointF pt)
{
    if (page < 0 || page >= m_pageRects.size()) return;
    goToPage(page);
    if (std::isnan(pt.y())) return;
    // The edge that a rotated page has at the top.
    const QRectF b = m_doc->pageBounds(page);
    if (std::isnan(pt.x())) pt.setX(m_rotation == 270 ? b.right() : b.left());
    // On a rotated page the text after the point isn't below it, so only bring the point into view.
    if (m_rotation == 0) scrollToTop(pageToView(page, pt).y());
    else scrollToRect(page, QRectF(pt, QSizeF()));
}

void DocumentView::scrollToTop(double viewY)
{
    verticalScrollBar()->setValue(verticalScrollBar()->value() + int(viewY) - int(kGap));
    updateCurrentPage();
}

void DocumentView::nextPage() { goToPage(m_currentPage + (m_twoPage ? 2 : 1)); }
void DocumentView::previousPage() { goToPage(m_currentPage - (m_twoPage ? 2 : 1)); }

void DocumentView::setTwoPage(bool on)
{
    if (on == m_twoPage) return;
    const int page = m_currentPage;
    m_twoPage = on;
    relayout(false);
    goToPage(page);
}

void DocumentView::revealAnnotation(int page, int index)
{
    for (const AnnotInfo& a : m_doc->annotations(page)) {
        if (a.index != index) continue;
        rememberPosition(currentPosition());
        goToPage(page);
        scrollToTop(pageRectToView(page, a.rect).top());
        m_annots->selectAnnotation(page, index);
        setFocus();
        return;
    }
}

// ---------------------------------------------------------------- history

DocumentView::Position DocumentView::currentPosition() const
{
    Position pos;
    pos.pt = viewToPage(QPointF(viewport()->width() / 2.0, 0), &pos.page);
    return pos;
}

void DocumentView::restorePosition(const Position& pos)
{
    goToPage(pos.page);
    const QPointF v = pageToView(pos.page, pos.pt);
    verticalScrollBar()->setValue(verticalScrollBar()->value() + int(std::round(v.y())));
    updateCurrentPage();
}

void DocumentView::rememberPosition(const Position& from)
{
    m_back.append(from);
    if (m_back.size() > kMaxHistory) m_back.removeFirst();
    m_forward.clear();
    emit historyChanged();
}

void DocumentView::jumpToPage(int page)
{
    const Position from = currentPosition();
    const int before = verticalScrollBar()->value();
    goToPage(page);
    if (verticalScrollBar()->value() != before) rememberPosition(from);
}

void DocumentView::jumpToLocation(int page, QPointF pt)
{
    rememberPosition(currentPosition());
    goToLocation(page, pt);
}

void DocumentView::goBack()
{
    if (m_back.isEmpty()) return;
    m_forward.append(currentPosition());
    restorePosition(m_back.takeLast());
    emit historyChanged();
}

void DocumentView::goForward()
{
    if (m_forward.isEmpty()) return;
    m_back.append(currentPosition());
    restorePosition(m_forward.takeLast());
    emit historyChanged();
}

void DocumentView::scrollToRect(int page, const QRectF& rectPt)
{
    if (page < 0 || page >= m_pageRects.size()) return;
    const QRectF v = pageRectToView(page, rectPt);
    const QRectF vp = viewport()->rect();
    if (v.top() < 0 || v.bottom() > vp.height())
        verticalScrollBar()->setValue(verticalScrollBar()->value() + int(v.center().y() - vp.height() / 2));
    if (v.left() < 0 || v.right() > vp.width())
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() + int(v.center().x() - vp.width() / 2));
}

// ---------------------------------------------------------------- rendering

void DocumentView::applyZoom(double zoom)
{
    if (qFuzzyCompare(zoom, m_zoom)) return;
    m_zoom = zoom;
    invalidateRenders();
    m_zoomSettle.start();
}

void DocumentView::invalidateRenders()
{
    ++*m_generation;   // renders queued for the old scale exit early
}

void DocumentView::onDprChanged()
{
    invalidateRenders();
    viewport()->update();   // old images are drawn scaled meanwhile
}

void DocumentView::requestPages(int first, int last)
{
    // Scrolled far away: what's queued is useless.
    if (m_lastLast >= 0 && (first > m_lastLast + kPrefetchAhead || last < m_lastFirst - kPrefetchAhead))
        invalidateRenders();
    m_lastFirst = first;
    m_lastLast = last;

    const qreal dpr = viewport()->devicePixelRatioF();
    const double phys = logicalScale() * dpr;
    const int gen = m_generation->load();
    const int n = m_doc->pageCount();

    auto request = [&](int page, double scale, int priority, const QRect& tile = {}) {
        RenderQueue::Request r;
        r.doc = m_doc;
        r.page = page;
        r.boundsPt = m_doc->pageBounds(page);
        r.scale = scale;
        r.rotation = m_rotation;
        r.dark = m_dark;
        r.version = m_doc->pageVersion(page);
        r.tile = tile;
        r.priority = priority;
        r.generation = m_generation;
        r.requestGeneration = gen;
        // A prefetched page finishing off screen must not submit an extra
        // frame midway between two scrolling frames.
        RenderQueue::instance().request(r, this, [this, page] {
            if (page >= m_lastFirst && page <= m_lastLast) viewport()->update();
        });
    };

    // While the zoom is still changing (a pinch, or resizing in a fit mode), pages off
    // screen would be rendered at sizes that are never shown.
    const bool settling = m_zoomSettle.isActive();
    const int before = settling ? 0 : m_scrollDir < 0 ? kPrefetchAhead : kPrefetchBehind;
    const int after = settling ? 0 : m_scrollDir < 0 ? kPrefetchBehind : kPrefetchAhead;
    for (int page = std::max(0, first - before); page <= std::min(n - 1, last + after); ++page) {
        const bool visible = page >= first && page <= last;
        const QSize px = RenderQueue::pagePixelSize(m_doc->pageBounds(page), phys, m_rotation);
        const bool tiled = px.width() > kTileThreshold || px.height() > kTileThreshold;
        if (!tiled) {
            request(page, phys, visible ? RenderQueue::Visible : RenderQueue::Nearby);
            continue;
        }
        // Low-resolution base image (also becomes the placeholder), then visible tiles.
        const double baseScale = phys * double(2048) / std::max(px.width(), px.height());
        request(page, baseScale, visible ? RenderQueue::Visible + 1 : RenderQueue::Nearby);
        if (!visible) continue;
        for (const QRect& tile : visibleTiles(page)) request(page, phys, RenderQueue::Visible, tile);
    }
}

void DocumentView::paintEvent(QPaintEvent* e)
{
    const qreal dpr = viewport()->devicePixelRatioF();
    if (!qFuzzyCompare(dpr, m_lastDpr)) {   // fallback for platforms without DevicePixelRatioChange
        if (m_lastDpr != 0) onDprChanged();
        m_lastDpr = dpr;
    }
    QPainter p(viewport());
    const QColor bg = palette().color(QPalette::Window).darker(m_dark ? 150 : 115);
    p.fillRect(e->rect(), bg);

    int first, last;
    visibleRange(&first, &last);
    for (int page = first; page <= last; ++page) paintPage(p, page, e->rect());
    m_annots->paintLive(p, e->rect());
    requestPages(first, last);
}

void DocumentView::paintPage(QPainter& p, int page, const QRect& clip)
{
    const QRectF r = pageViewRect(page);
    if (!r.intersects(QRectF(clip))) return;
    const qreal dpr = viewport()->devicePixelRatioF();
    const double phys = logicalScale() * dpr;
    const QRectF b = m_doc->pageBounds(page);

    // Shadow: only the strips the page doesn't cover, so scrolling doesn't
    // blend a whole page's worth of pixels every frame.
    const QColor shadow(0, 0, 0, 60);
    p.fillRect(QRectF(r.right(), r.top() + 2, 1, r.height()), shadow);
    p.fillRect(QRectF(r.left() + 1, r.bottom(), r.width() - 1, 2), shadow);

    const QSize px = RenderQueue::pagePixelSize(b, phys, m_rotation);
    const bool tiled = px.width() > kTileThreshold || px.height() > kTileThreshold;
    // After an edit, the image from before it stays until the new one is there, without the last
    // strokes of the pen: m_annots draws those itself.
    RenderQueue::Request wanted;
    wanted.doc = m_doc;
    wanted.page = page;
    wanted.scale = phys;
    wanted.rotation = m_rotation;
    wanted.dark = m_dark;
    wanted.version = m_doc->pageVersion(page);
    quint64 shown = 0;
    QImage img;
    if (!tiled) img = RenderQueue::newest(wanted, &shown);
    if (img.size() != px) shown = 0;   // reloaded with another size
    // The sharp image is opaque and covers the page: no need to paint under it.
    if (img.size() != px) p.fillRect(r, m_dark ? QColor(24, 24, 24) : Qt::white);

    auto drawFallback = [&] {
        const QImage fb = PageCache::instance().fallback(RenderQueue::pageKey(m_doc.get(), page, m_rotation, m_dark));
        if (fb.isNull()) return;
        p.save();
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(r, fb);
        p.restore();
    };

    // Setting DPR on a shared QImage detaches and copies the entire page
    // every frame. Size the destination instead, keeping 1:1 physical pixels.
    auto drawSharp = [&](QPointF origin, const QImage& image) {
        p.drawImage(QRectF(origin, QSizeF(image.size()) / dpr), image, QRectF(image.rect()));
    };
    const auto drawRecent = [&](const QRectF& area, quint64 version) {
        p.save();
        p.setClipRect(area);
        m_annots->paintRecent(p, page, version);
        p.restore();
    };
    if (!tiled) {
        if (shown) drawSharp(r.topLeft(), img);
        else drawFallback();
        drawRecent(r, shown);
    } else {
        drawFallback();
        shown = wanted.version;   // the oldest of them
        for (const QRect& tile : visibleTiles(page)) {
            wanted.tile = tile;
            quint64 version = 0;
            const QImage img = RenderQueue::newest(wanted, &version);
            const QRectF area(r.topLeft() + QPointF(tile.topLeft()) / dpr, QSizeF(tile.size()) / dpr);
            if (version) drawSharp(area.topLeft(), img);
            drawRecent(area & r, version);
            shown = std::min(shown, version);
        }
    }
    m_annots->forgetRecent(page, shown);

    // Overlays
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setClipRect(r);
    const QTransform t = pageTransform(page);
    p.setPen(Qt::NoPen);
    const QVector<int> hits = m_search->matchesOnPage(page);
    for (int idx : hits) {
        const bool current = idx == m_search->currentIndex();
        p.setBrush(current ? QColor(255, 140, 0, 140) : QColor(255, 230, 0, 110));
        for (const QuadF& q : m_search->matches()[idx].quads) p.drawPolygon(t.map(q.polygon()));
    }
    if (const QVector<QuadF> selected = m_selection->quadsOn(page); !selected.isEmpty()) {
        if (toolMarksText(m_tool)) {   // as it will be when the button is released
            m_annots->paintMarkup(p, m_tool, page, selected);
        } else {
            QColor c = palette().color(QPalette::Highlight);
            c.setAlpha(90);
            p.setBrush(c);
            for (const QuadF& q : selected) p.drawPolygon(t.map(q.polygon()));
        }
    }
    p.restore();
    m_annots->paintOverlay(p, page);
}

// ---------------------------------------------------------------- events

bool DocumentView::event(QEvent* e)
{
    if (e->type() == QEvent::DevicePixelRatioChange) {   // moved to a monitor with another scale
        m_lastDpr = viewport()->devicePixelRatioF();
        onDprChanged();
    }
    return QAbstractScrollArea::event(e);
}

bool DocumentView::viewportEvent(QEvent* e)
{
    switch (e->type()) {
    case QEvent::TabletPress:
    case QEvent::TabletMove:
    case QEvent::TabletRelease: {
        auto* te = static_cast<QTabletEvent*>(e);
        const bool eraserTip = te->pointerType() == QPointingDevice::PointerType::Eraser;
        if (m_tool == ToolMode::Pen || (eraserTip && m_doc->isPdf()) || m_tabletDown) {   // the tool may change mid-stroke
            handleTablet(te);
            te->accept();   // so Qt doesn't synthesize duplicate mouse events
            return true;
        }
        return false;
    }
    case QEvent::NativeGesture: {
        auto* ge = static_cast<QNativeGestureEvent*>(e);
        if (ge->gestureType() == Qt::ZoomNativeGesture) {
            setZoom(m_zoom * (1.0 + ge->value()), ge->position());
            return true;
        }
        break;
    }
    default:
        break;
    }
    return QAbstractScrollArea::viewportEvent(e);
}

void DocumentView::handleTablet(QTabletEvent* e)
{
    const QPointF pos = e->position();
    const bool eraserTip = e->pointerType() == QPointingDevice::PointerType::Eraser;
    const int page = pageAt(pos);
    switch (e->type()) {
    case QEvent::TabletPress: {
        if (page < 0) return;
        m_annots->commitTextBox();
        const QPointF pt = viewToPageOn(page, pos);
        m_tabletDown = true;
        if (eraserTip) {
            m_annots->eraseAt(page, pt, 6 / logicalScale());
            m_press = Press::Erase;
        } else {
            m_annots->beginStroke(page, pt, e->pressure());
            m_press = Press::Pen;
        }
        break;
    }
    case QEvent::TabletMove:
        if (!m_tabletDown) return;
        if (m_press == Press::Erase) {
            if (page >= 0) m_annots->eraseAt(page, viewToPageOn(page, pos), 6 / logicalScale());
        } else if (m_press == Press::Pen) {
            m_annots->extendStroke(viewToPageOn(m_annots->strokePage(), pos), e->pressure());
        }
        break;
    case QEvent::TabletRelease:
        if (m_press == Press::Pen) m_annots->endStroke();
        m_tabletDown = false;
        m_press = Press::None;
        break;
    default:
        break;
    }
}

void DocumentView::resizeEvent(QResizeEvent* e)
{
    QAbstractScrollArea::resizeEvent(e);
    relayout(true);
}

void DocumentView::scrollContentsBy(int, int dy)
{
    if (dy != 0) m_scrollDir = dy < 0 ? 1 : -1;   // content moves up = scrolling down
    viewport()->update();
    updateCurrentPage();
}

void DocumentView::wheelEvent(QWheelEvent* e)
{
    if (e->modifiers() & (Qt::ControlModifier | Qt::MetaModifier)) {
        double steps = e->angleDelta().y() / 120.0;
        if (steps == 0 && !e->pixelDelta().isNull()) steps = e->pixelDelta().y() / 50.0;
        if (steps != 0) setZoom(m_zoom * std::pow(1.1, steps), e->position());
        e->accept();
        return;
    }
    // Empty phase markers carry no movement. In particular, ScrollEnd can
    // arrive before the first animation frame of the last notch.
    const QPoint angle = e->angleDelta();
    if (angle.isNull() && e->pixelDelta().isNull()) {
        e->accept();
        return;
    }
    // Qt Wayland's default pointing device can be a virtual touchpad.
    // Treat unphased whole notches as wheel input even with pixel deltas.
    // Keep fine touchpad motion direct, including on backends without phases.
    const bool touchpad = e->pointingDevice() && e->pointingDevice()->type() == QInputDevice::DeviceType::TouchPad;
    const bool wholeNotch = angle.x() % 120 == 0 && angle.y() % 120 == 0;
    const bool phased = e->phase() != Qt::NoScrollPhase;
    const bool precise = wholeNotch ? (touchpad && phased) : (touchpad || phased);
    if (!e->pixelDelta().isNull() && (angle.isNull() || precise)) {
        stopGlide();
        QPoint d = e->pixelDelta();
        if (e->modifiers() & Qt::ShiftModifier && d.x() == 0) d = QPoint(d.y(), 0);
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() - d.x());
        verticalScrollBar()->setValue(verticalScrollBar()->value() - d.y());
        e->accept();
        return;
    }
    QPointF notches = QPointF(angle) / 120.0;
    if (e->modifiers() & Qt::ShiftModifier && notches.x() == 0) notches = QPointF(notches.y(), 0);

    // Every notch adds the same distance, even when input arrives in bursts.
    const double step = kWheelNotchStep * std::max(1, QApplication::wheelScrollLines()) / 3.0;
    glideBy(-notches * step * (Settings::wheelSpeedPercent() / 100.0), SmoothScroller::Input::Wheel);
    e->accept();
}

// ---------------------------------------------------------------- smooth scrolling

bool DocumentView::glideInterrupted() const
{
    // Something else moved the view (a jump, the scroll bar, a relayout).
    return horizontalScrollBar()->value() != m_glideSet.x() || verticalScrollBar()->value() != m_glideSet.y();
}

void DocumentView::glideBy(QPointF delta, SmoothScroller::Input input)
{
    QScrollBar* h = horizontalScrollBar();
    QScrollBar* v = verticalScrollBar();
    if (m_glide.active() && glideInterrupted()) stopGlide();
    if (!m_glide.active()) {
        m_glidePos = QPointF(h->value(), v->value());
        m_glideSet = QPoint(h->value(), v->value());
    }
    // Accumulate in the same direction. On reversal start from what is
    // actually on screen, discarding pending travel on that axis only.
    const QPointF target = m_glide.active() ? m_glide.target() : m_glidePos;
    auto destination = [](double pos, double pending, double delta, QScrollBar* bar) {
        const double from = (pending - pos) * delta < 0 ? pos : pending;
        return std::clamp(from + delta, double(bar->minimum()), double(bar->maximum()));
    };
    const QPointF to(destination(m_glidePos.x(), target.x(), delta.x(), h),
                     destination(m_glidePos.y(), target.y(), delta.y(), v));
    if (!m_glide.active() && to == m_glidePos) return;   // already at the edge
    m_glide.start(m_glidePos, to, input);
    if (m_glideTimer.isActive()) return;
    // Wayland delivers QWindow update requests with the compositor's
    // frame callbacks. Use a timer for the first frame and other platforms.
    const QScreen* screen = viewport()->screen();
    const double hz = screen && screen->refreshRate() > 1 ? screen->refreshRate() : 60.0;
    m_frameMs = std::max(1, qRound(1000.0 / hz));
    if (QGuiApplication::platformName().startsWith("wayland")) {
        m_glideWindow = window()->windowHandle();
        if (m_glideWindow) m_glideWindow->installEventFilter(this);
    }
    m_glideTimer.start(m_frameMs);
    m_glideClock.start();
}

bool DocumentView::eventFilter(QObject* watched, QEvent* e)
{
    if (watched == m_glideWindow && e->type() == QEvent::UpdateRequest) glideFrame();
    return QAbstractScrollArea::eventFilter(watched, e);
}

void DocumentView::glideFrame()
{
    if (!m_glide.active() || glideInterrupted()) {
        stopGlide();
        return;
    }
    const double seconds = m_glideClock.nsecsElapsed() / 1e9;
    m_glideClock.restart();
    m_glidePos = m_glide.step(seconds);
    const QPoint previous = m_glideSet;
    m_glideSet = QPoint(int(std::lround(m_glidePos.x())), int(std::lround(m_glidePos.y())));
    horizontalScrollBar()->setValue(m_glideSet.x());
    verticalScrollBar()->setValue(m_glideSet.y());
    // Two distinct physical positions may share a scroll bar value.
    if (m_glideSet == previous && viewport()->devicePixelRatioF() > 1) viewport()->update();
    if (!m_glide.active()) {
        stopGlide();
    } else if (m_glideWindow && m_glideSet != previous) {
        // Keep a watchdog for occluded windows where callbacks can stop.
        m_glideTimer.start(3 * m_frameMs);
        m_glideWindow->requestUpdate();
    } else {
        // Rounding can leave both bars unchanged near the end of a glide.
        // Without a repaint there may be no frame callback.
        m_glideTimer.start(m_frameMs);
    }
}

void DocumentView::stopGlide()
{
    if (m_glideWindow) {
        m_glideWindow->removeEventFilter(this);
        m_glideWindow = nullptr;
    }
    if (m_glide.active()) viewport()->update();   // interrupted at a fractional position
    m_glide.stop();
    m_glideTimer.stop();
}

void DocumentView::mousePressEvent(QMouseEvent* e)
{
    if (m_press != Press::None && e->buttons() != e->button()) return;   // a second button during a drag
    stopGlide();
    const QPointF pos = e->position();
    if (e->button() == Qt::LeftButton && m_annots->beginBoxDrag(pos)) {
        m_press = Press::BoxDrag;
        m_pressButton = Qt::LeftButton;
        return;
    }
    // With the text box tool, a click beside the box only finishes it.
    m_finishedTextBox = m_annots->isEditingTextBox() && !m_annots->isTextBoxBlank();
    m_annots->commitTextBox();
    setFocus();
    m_pressPos = pos;
    m_dragging = false;
    m_pressAnnot = -1;
    m_press = Press::None;
    m_pressButton = e->button();

    if (e->button() == Qt::MiddleButton || (e->button() == Qt::LeftButton && m_tool == ToolMode::Browse)) {
        m_press = Press::Pan;
        m_panLast = e->globalPosition().toPoint();
        viewport()->setCursor(Qt::ClosedHandCursor);
        return;
    }
    if (e->button() != Qt::LeftButton) return;

    int page;
    const QPointF pt = viewToPage(pos, &page);
    const bool onPage = pageAt(pos) >= 0;
    m_pressPage = page;

    switch (m_tool) {
    case ToolMode::Select:
    case ToolMode::Highlight:
    case ToolMode::Underline:
    case ToolMode::StrikeOut: {
        // Triple click: select the line.
        if (m_lastDoubleClick.isValid() && m_lastDoubleClick.elapsed() < QApplication::doubleClickInterval() &&
            QLineF(pos, m_lastDoubleClickPos).length() < 6) {
            m_lastDoubleClick.invalidate();
            m_selection->selectAt(page, pt, FZ_SELECT_LINES);
            // The double click has marked the word: the line takes its place.
            m_replaceMarkedWord = page == m_markedPage && m_doc->pageVersion(page) == m_markedVersion;
            m_press = Press::WordSelected;
            return;
        }
        if (onPage && m_doc->isPdf()) {
            const int hit = m_doc->annotationAt(page, pt, 3 / logicalScale());
            if (m_tool == ToolMode::Select && hit >= 0 && m_annots->selectedPage() == page && m_annots->selectedIndex() == hit &&
                m_annots->selectedMovable()) {
                m_annots->beginMove(pt);
                m_press = Press::MoveAnnot;
                return;
            }
            m_pressAnnot = hit;
            m_annots->clearSelection();
        }
        m_selection->begin(page, pt);
        m_press = Press::SelectText;
        break;
    }
    case ToolMode::Note:
        if (onPage) m_press = Press::Note;
        break;
    case ToolMode::FreeText:
        if (onPage) {
            const int hit = m_doc->annotationAt(page, pt, 3 / logicalScale());
            if (hit >= 0 && m_annots->isTextBox(page, hit)) {
                m_pressAnnot = hit;
                m_press = Press::OpenTextBox;
                break;
            }
            m_annots->beginTextBox(page, pt);
            m_press = Press::TextBox;
        }
        break;
    case ToolMode::Pen:
        if (onPage) {
            m_annots->beginStroke(page, pt, 0.5);
            m_press = Press::Pen;
        }
        break;
    case ToolMode::Eraser:
        if (onPage) m_annots->eraseAt(page, pt, 4 / logicalScale());
        m_press = Press::Erase;
        break;
    case ToolMode::Browse:
        break;
    }
}

void DocumentView::mouseMoveEvent(QMouseEvent* e)
{
    const QPointF pos = e->position();
    if (m_press == Press::None) {
        updateCursor(pos);
        return;
    }
    if (!m_dragging && QLineF(pos, m_pressPos).length() >= QApplication::startDragDistance()) m_dragging = true;

    switch (m_press) {
    case Press::Pan: {
        const QPoint g = e->globalPosition().toPoint();
        const QPoint d = g - m_panLast;
        m_panLast = g;
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() - d.x());
        verticalScrollBar()->setValue(verticalScrollBar()->value() - d.y());
        break;
    }
    case Press::SelectText:
        if (m_dragging) {
            int page;
            const QPointF pt = viewToPage(pos, &page);
            m_selection->update(page, pt);
        }
        break;
    case Press::MoveAnnot:
        m_annots->updateMove(viewToPageOn(m_annots->selectedPage(), pos));
        break;
    case Press::TextBox:
        m_annots->updateTextBox(viewToPageOn(m_pressPage, pos));
        break;
    case Press::OpenTextBox:
        if (!m_dragging) break;
        m_annots->editTextBox(m_pressPage, m_pressAnnot);
        m_annots->moveOpenBox(m_pressPos);
        m_press = Press::BoxDrag;
        [[fallthrough]];
    case Press::BoxDrag:
        m_annots->updateBoxDrag(pos);
        break;
    case Press::Pen:
        m_annots->extendStroke(viewToPageOn(m_annots->strokePage(), pos), 0.5);
        break;
    case Press::Erase: {
        const int page = pageAt(pos);
        if (page >= 0) m_annots->eraseAt(page, viewToPageOn(page, pos), 4 / logicalScale());
        break;
    }
    default:
        break;
    }
}

void DocumentView::mouseReleaseEvent(QMouseEvent* e)
{
    if (e->button() != m_pressButton) return;
    const QPointF pos = e->position();
    const Press press = m_press;
    m_press = Press::None;

    switch (press) {
    case Press::Pan:
        if (e->button() == Qt::LeftButton && !m_dragging) followLinkAt(pos);
        updateCursor(pos);
        break;
    case Press::SelectText:
        if (!m_dragging) {
            m_selection->clear();
            if (m_tool == ToolMode::Select) {
                if (followLinkAt(pos)) break;
                if (m_pressAnnot >= 0) {
                    m_annots->openMarkup(m_pressPage, m_pressAnnot, viewToPageOn(m_pressPage, pos));
                    if (m_annots->selectedType() == PDF_ANNOT_TEXT) m_annots->editSelectedNote();
                }
            } else if (m_pressAnnot >= 0 && m_annots->isMarkup(m_pressPage, m_pressAnnot)) {
                m_annots->openMarkup(m_pressPage, m_pressAnnot, viewToPageOn(m_pressPage, pos));
            }
        } else if (toolMarksText(m_tool)) {
            m_annots->addMarkup(m_tool, m_selection->parts());
            m_selection->clear();
        }
        break;
    case Press::WordSelected:
        if (toolMarksText(m_tool)) {
            const int page = m_selection->page();
            const bool marked = m_annots->addMarkup(m_tool, m_selection->parts(), m_replaceMarkedWord);
            m_markedPage = marked ? page : -1;
            m_markedVersion = m_doc->pageVersion(page);
            m_selection->clear();
        }
        break;
    case Press::MoveAnnot:
        m_annots->endMove();
        break;
    case Press::TextBox:
        if (m_finishedTextBox && !m_dragging) m_annots->abandonTextBox();
        else m_annots->endTextBox();
        break;
    case Press::OpenTextBox:
        m_annots->editTextBox(m_pressPage, m_pressAnnot, pos);
        break;
    case Press::BoxDrag:
        m_annots->endBoxDrag();
        updateCursor(pos);
        break;
    case Press::Pen:
        m_annots->endStroke();
        break;
    case Press::Note:
        if (!m_dragging) {
            const QPointF pt = viewToPageOn(m_pressPage, pos);
            const int hit = m_doc->annotationAt(m_pressPage, pt, 2 / logicalScale());
            m_annots->selectAnnotation(m_pressPage, hit);
            if (m_annots->selectedType() == PDF_ANNOT_TEXT)
                m_annots->editSelectedNote();
            else
                m_annots->createNote(m_pressPage, pt);
        }
        break;
    default:
        break;
    }
}

void DocumentView::mouseDoubleClickEvent(QMouseEvent* e)
{
    if (e->buttons() != Qt::LeftButton) return;
    if (m_tool != ToolMode::Select && !toolMarksText(m_tool)) {
        mousePressEvent(e);
        if (m_press == Press::Pan) m_dragging = true;   // the first click has already followed the link
        return;
    }
    const int page = pageAt(e->position());
    if (page < 0) return;
    if (m_tool == ToolMode::Select && m_annots->selectedPage() == page &&
        m_annots->selectedType() == PDF_ANNOT_FREE_TEXT &&
        m_doc->annotationAt(page, viewToPageOn(page, e->position()), 3 / logicalScale()) == m_annots->selectedIndex()) {
        m_annots->editTextBox(page, m_annots->selectedIndex(), e->position());   // the first click selected it
        return;
    }
    // The first click has opened the markup there. Marking it again would only make it darker.
    if (toolMarksText(m_tool) && m_annots->selectedPage() == page) return;
    m_selection->selectAt(page, viewToPageOn(page, e->position()), FZ_SELECT_WORDS);
    m_lastDoubleClick.start();
    m_lastDoubleClickPos = e->position();
    m_press = Press::WordSelected;
    m_pressButton = Qt::LeftButton;
    m_replaceMarkedWord = false;
}

void DocumentView::keyPressEvent(QKeyEvent* e)
{
    const bool wide = horizontalScrollBar()->maximum() > 0;
    const double screenful = viewport()->height() - 40;
    switch (e->key()) {
    case Qt::Key_Down: glideBy(QPointF(0, kLineStep)); break;
    case Qt::Key_Up: glideBy(QPointF(0, -kLineStep)); break;
    case Qt::Key_Right: wide ? glideBy(QPointF(kLineStep, 0)) : nextPage(); break;
    case Qt::Key_Left: wide ? glideBy(QPointF(-kLineStep, 0)) : previousPage(); break;
    case Qt::Key_PageDown: glideBy(QPointF(0, screenful)); break;
    case Qt::Key_PageUp: glideBy(QPointF(0, -screenful)); break;
    case Qt::Key_Space: glideBy(QPointF(0, (e->modifiers() & Qt::ShiftModifier) ? -screenful : screenful)); break;
    case Qt::Key_Home: jumpToPage(0); break;
    case Qt::Key_End: jumpToPage(m_doc->pageCount() - 1); break;
    case Qt::Key_Delete:
    case Qt::Key_Backspace:
        if (m_annots->hasSelection()) m_annots->deleteSelected();
        break;
    case Qt::Key_Escape:
        m_selection->clear();
        m_annots->clearSelection();
        m_annots->cancelStroke();
        break;
    default:
        QAbstractScrollArea::keyPressEvent(e);
        return;
    }
    e->accept();
}

void DocumentView::contextMenuEvent(QContextMenuEvent* e)
{
    if (m_press != Press::None) return;   // it would swallow the end of the drag
    QMenu menu(this);
    const QPointF pos = e->pos();
    const int page = pageAt(pos);
    if (m_selection->hasSelection()) {
        menu.addAction(tr("Copy"), this, &DocumentView::copySelection);
        if (m_doc->isPdf()) {
            menu.addSeparator();
            menu.addAction(tr("Highlight"), this, [this] { markSelection(ToolMode::Highlight); });
            menu.addAction(tr("Underline"), this, [this] { markSelection(ToolMode::Underline); });
            menu.addAction(tr("Strike Out"), this, [this] { markSelection(ToolMode::StrikeOut); });
        }
    }
    if (page >= 0 && m_doc->isPdf()) {
        const QPointF pt = viewToPageOn(page, pos);
        const int hit = m_doc->annotationAt(page, pt, 3 / logicalScale());
        if (hit >= 0) {
            if (!menu.isEmpty()) menu.addSeparator();
            m_annots->selectAnnotation(page, hit);
            if (m_annots->selectedType() == PDF_ANNOT_TEXT || m_annots->selectedType() == PDF_ANNOT_FREE_TEXT)
                menu.addAction(tr("Edit Text…"), m_annots, &AnnotationController::editSelectedNote);
            menu.addAction(tr("Change Color…"), m_annots, &AnnotationController::changeSelectedColor);
            if (m_annots->selectedType() == PDF_ANNOT_INK)
                menu.addAction(tr("Line Width…"), m_annots, &AnnotationController::changeSelectedLineWidth);
            if (m_annots->selectedType() == PDF_ANNOT_FREE_TEXT)
                menu.addAction(tr("Font Size…"), m_annots, &AnnotationController::changeSelectedFontSize);
            menu.addAction(AnnotationController::removeText(m_annots->selectedType()), m_annots, &AnnotationController::deleteSelected);
        }
    }
    if (!menu.isEmpty()) menu.addSeparator();
    menu.addAction(tr("Select All Text on Page"), this, &DocumentView::selectAll);
    menu.exec(e->globalPos());
}

void DocumentView::updateCursor(QPointF pos)
{
    if (const auto shape = m_annots->boxCursor(pos)) {
        viewport()->setCursor(*shape);
        return;
    }
    const int page = pageAt(pos);
    if (page >= 0 && (m_tool == ToolMode::Select || m_tool == ToolMode::Browse)) {
        const QPointF pt = viewToPageOn(page, pos);
        QVector<LinkInfo> links;
        if (!m_doc->tryLinks(page, &links)) return;   // busy: the next mouse move tries again
        for (const LinkInfo& l : links) {
            if (l.rect.contains(pt)) {
                viewport()->setCursor(Qt::PointingHandCursor);
                m_linkHintShown = true;
                emit statusMessage(l.uri.startsWith('#') ? tr("Go to %1").arg(l.uri) : l.uri);
                return;
            }
        }
    }
    // Only clear our own hint: other status messages must survive mouse moves.
    if (m_linkHintShown) {
        m_linkHintShown = false;
        emit statusMessage(QString());
    }
    switch (m_tool) {
    case ToolMode::Browse: viewport()->setCursor(Qt::OpenHandCursor); break;
    case ToolMode::Select:
    case ToolMode::Highlight:
    case ToolMode::Underline:
    case ToolMode::StrikeOut: viewport()->setCursor(page >= 0 ? Qt::IBeamCursor : Qt::ArrowCursor); break;
    case ToolMode::Note: viewport()->setCursor(Qt::PointingHandCursor); break;
    case ToolMode::FreeText:
    case ToolMode::Pen:
    case ToolMode::Eraser: viewport()->setCursor(Qt::CrossCursor); break;
    }
}

bool DocumentView::followLinkAt(QPointF pos)
{
    const int page = pageAt(pos);
    if (page < 0) return false;
    const QPointF pt = viewToPageOn(page, pos);
    for (const LinkInfo& l : m_doc->links(page)) {
        if (!l.rect.contains(pt)) continue;
        if (fz_is_external_link(MuContext::get(), l.uri.toUtf8().constData())) {
            openExternalLink(l.uri);
            return true;
        }
        int target = -1;
        QPointF where;
        if (m_doc->resolveLink(l.uri, &target, &where)) jumpToLocation(target, where);
        return true;
    }
    return false;
}

void DocumentView::openExternalLink(const QString& uri)
{
    if (!Document::isSafeExternalLink(uri)) {
        QMessageBox box(QMessageBox::Warning, tr("Open Link?"),
                        tr("This document wants to open:\n\n%1\n\nOnly continue if you trust it.").arg(uri),
                        QMessageBox::Open | QMessageBox::Cancel, this);
        box.setTextFormat(Qt::PlainText);
        box.setDefaultButton(QMessageBox::Cancel);
        if (box.exec() != QMessageBox::Open) return;
    }
    QDesktopServices::openUrl(QUrl(uri));
}

bool DocumentView::isBusy() const
{
    // m_press alone isn't enough: a dialog that opens during a drag gets the release.
    const bool down = m_tabletDown || QGuiApplication::mouseButtons() != Qt::NoButton;
    return (down && m_press != Press::None) || m_annots->isEditingTextBox();
}

void DocumentView::markSelection(ToolMode tool)
{
    if (!m_selection->hasSelection()) return;
    m_annots->clearSelection();
    if (m_annots->addMarkup(tool, m_selection->parts())) m_selection->clear();
}

void DocumentView::copySelection()
{
    const QString text = m_selection->text();
    if (!text.isEmpty()) QGuiApplication::clipboard()->setText(text);
}

void DocumentView::selectAll()
{
    m_selection->selectPage(m_currentPage);
}
