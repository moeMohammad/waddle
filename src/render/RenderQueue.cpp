#include "RenderQueue.h"

#include "PageCache.h"
#include "mupdf/Document.h"
#include "mupdf/MuContext.h"

#include <QCoreApplication>
#include <QRunnable>

#include <algorithm>
#include <cmath>

namespace {
fz_matrix pageMatrix(const QRectF& b, double scale, int rotation, fz_irect* fullOut)
{
    fz_matrix ctm = fz_translate(float(-b.x()), float(-b.y()));
    ctm = fz_concat(ctm, fz_scale(float(scale), float(scale)));
    ctm = fz_concat(ctm, fz_rotate(float(rotation)));
    const fz_rect pageRect = fz_make_rect(float(b.left()), float(b.top()), float(b.right()), float(b.bottom()));
    const fz_irect full = fz_round_rect(fz_transform_rect(pageRect, ctm));
    // Move the (possibly rotated) page so its pixel box starts at 0,0.
    ctm = fz_concat(ctm, fz_translate(float(-full.x0), float(-full.y0)));
    if (fullOut) *fullOut = fz_make_irect(0, 0, full.x1 - full.x0, full.y1 - full.y0);
    return ctm;
}
}

class RenderJob : public QRunnable {
public:
    RenderJob(RenderQueue::Request r, QString inflightKey, QPointer<QObject> receiver, std::function<void()> onDone)
        : m_req(std::move(r)), m_inflightKey(std::move(inflightKey)), m_receiver(std::move(receiver)),
          m_onDone(std::move(onDone)) {}

    void run() override
    {
        RenderQueue& q = RenderQueue::instance();
        if (m_req.generation && m_req.generation->load() != m_req.requestGeneration) {
            q.finished(m_inflightKey, {}, {});   // stale: the view moved on
            return;
        }
        QImage img = RenderQueue::render(m_req.doc.get(), m_req.page, m_req.boundsPt, m_req.scale,
                                         m_req.rotation, m_req.dark, m_req.tile);
        if (!img.isNull()) {
            PageCache::instance().insert(RenderQueue::key(m_req), img);
            if (m_req.tile.isNull())
                PageCache::instance().setFallback(
                    RenderQueue::pageKey(m_req.doc.get(), m_req.page, m_req.rotation, m_req.dark), img);
        }
        m_req.doc.reset();   // may drop the last reference; Document deletes itself via deleteLater
        q.finished(m_inflightKey, m_receiver, std::move(m_onDone));
    }

private:
    RenderQueue::Request m_req;
    QString m_inflightKey;
    QPointer<QObject> m_receiver;
    std::function<void()> m_onDone;
};

RenderQueue& RenderQueue::instance()
{
    static RenderQueue* q = new RenderQueue;   // intentionally leaked: outlives all views
    return *q;
}

RenderQueue::RenderQueue()
{
    m_pool.setMaxThreadCount(std::max(2, QThread::idealThreadCount() - 1));
    // The queue outlives the application, but PageCache is a static object.
    // Finish active renders before static destruction starts, even in tests
    // that never entered QApplication::exec().
    qAddPostRoutine([] {
        auto& pool = RenderQueue::instance().m_pool;
        pool.clear();
        pool.waitForDone();
    });
}

QString RenderQueue::key(const Document* doc, int page, double scale, int rotation, bool dark,
                         quint64 version, const QRect& tile)
{
    return QString::asprintf("%llu:%d:%lld:%d:%d:%llu:%d,%d,%d,%d", static_cast<unsigned long long>(doc->uid()), page,
                             qlonglong(std::llround(scale * 1000)), rotation, int(dark),
                             static_cast<unsigned long long>(version), tile.x(), tile.y(), tile.width(),
                             tile.height());
}

QString RenderQueue::key(const Request& r)
{
    return key(r.doc.get(), r.page, r.scale, r.rotation, r.dark, r.version, r.tile);
}

QString RenderQueue::pageKey(const Document* doc, int page, int rotation, bool dark)
{
    return QString::asprintf("%llu:%d:%d:%d:fallback", static_cast<unsigned long long>(doc->uid()), page, rotation,
                             int(dark));
}

QSize RenderQueue::pagePixelSize(const QRectF& boundsPt, double scale, int rotation)
{
    fz_irect full;
    pageMatrix(boundsPt, scale, rotation, &full);
    return QSize(full.x1, full.y1);
}

void RenderQueue::request(const Request& r, QObject* receiver, std::function<void()> onDone)
{
    const QString k = key(r);
    if (PageCache::instance().contains(k)) return;
    const QString inflight = k + QStringLiteral("#%1").arg(r.requestGeneration);
    {
        std::lock_guard lk(m_mutex);
        if (m_inflight.contains(inflight)) return;
        m_inflight.insert(inflight);
    }
    m_pool.start(new RenderJob(r, inflight, QPointer<QObject>(receiver), std::move(onDone)), r.priority);
}

void RenderQueue::finished(const QString& inflightKey, QPointer<QObject> receiver, std::function<void()> onDone)
{
    {
        std::lock_guard lk(m_mutex);
        m_inflight.remove(inflightKey);
    }
    if (!onDone) return;
    // Hop to the UI thread via this long-lived object, then check the receiver there.
    QMetaObject::invokeMethod(
        this,
        [receiver, onDone = std::move(onDone)] {
            if (receiver) onDone();
        },
        Qt::QueuedConnection);
}

QImage RenderQueue::render(Document* doc, int page, const QRectF& boundsPt, double scale, int rotation,
                           bool dark, const QRect& tile)
{
    fz_display_list* list = doc->displayList(page);
    if (!list) return {};
    fz_context* ctx = MuContext::get();

    fz_irect full;
    const fz_matrix ctm = pageMatrix(boundsPt, scale, rotation, &full);
    fz_irect area = full;
    if (!tile.isNull())
        area = fz_intersect_irect(full, fz_make_irect(tile.left(), tile.top(), tile.left() + tile.width(),
                                                      tile.top() + tile.height()));
    if (fz_is_empty_irect(area)) {
        fz_drop_display_list(ctx, list);
        return {};
    }

    // MuPDF draws straight into the image's own memory, so the page is never held twice.
    // Both use 4 bytes per pixel with no padding between rows.
    QImage img(area.x1 - area.x0, area.y1 - area.y0, QImage::Format_RGB32);
    if (img.isNull()) {
        fz_drop_display_list(ctx, list);
        qWarning("Render of page %d failed: out of memory", page + 1);
        return {};
    }
    uchar* const bits = img.bits();

    fz_pixmap* volatile pix = nullptr;
    fz_device* volatile dev = nullptr;
    volatile bool ok = true;
    fz_try(ctx)
    {
        // BGRA bytes == QImage::Format_RGB32 on little-endian; Qt draws it without conversion.
        pix = fz_new_pixmap_with_bbox_and_data(ctx, fz_device_bgr(ctx), area, nullptr, 1, bits);
        fz_clear_pixmap_with_value(ctx, pix, 0xff);
        dev = fz_new_draw_device(ctx, fz_identity, pix);
        fz_run_display_list(ctx, list, dev, ctm, fz_rect_from_irect(area), nullptr);
        fz_close_device(ctx, dev);
        if (dark) fz_invert_pixmap_luminance(ctx, pix);
    }
    fz_always(ctx)
    {
        fz_drop_device(ctx, dev);
        fz_drop_display_list(ctx, list);
        fz_drop_pixmap(ctx, pix);   // only the pixmap itself: the pixels belong to `img`
    }
    fz_catch(ctx)
    {
        qWarning("Render of page %d failed: %s", page + 1, fz_caught_message(ctx));
        ok = false;
    }
    if (!ok) return {};
    return img;
}
