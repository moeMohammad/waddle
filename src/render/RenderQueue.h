#pragma once

#include <QImage>
#include <QObject>
#include <QPointer>
#include <QRect>
#include <QRectF>
#include <QSet>
#include <QThreadPool>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>

class Document;

// Renders pages on a pool of worker threads. Display lists are created under
// the document mutex; rasterizing happens outside it, in parallel.
class RenderQueue : public QObject {
    Q_OBJECT
public:
    enum Priority { Thumbnail = 1, Nearby = 5, Visible = 10 };

    struct Request {
        std::shared_ptr<Document> doc;
        int page = 0;
        QRectF boundsPt;            // page bounds in PDF points
        double scale = 1.0;         // PDF points -> physical pixels
        int rotation = 0;           // 0/90/180/270
        bool dark = false;
        quint64 version = 0;        // Document::pageVersion
        QRect tile;                 // physical px, relative to the page image; null = whole page
        int priority = Visible;
        std::shared_ptr<std::atomic<int>> generation;   // owner's current generation
        int requestGeneration = 0;                      // generation at request time
    };

    static RenderQueue& instance();
    static QString key(const Request& r);
    static QString key(const Document* doc, int page, double scale, int rotation, bool dark,
                       quint64 version, const QRect& tile = {});
    // The newest cached image: of r.version, or of one of the last versions before it, to show
    // until that is rendered. *version is 0 if there is none.
    static QImage newest(Request r, quint64* version);
    static QString pageKey(const Document* doc, int page, int rotation, bool dark);
    static QSize pagePixelSize(const QRectF& boundsPt, double scale, int rotation);

    // Renders unless already cached or in flight for the same owner. A failed
    // render is cached as a null image. onDone runs on the UI thread, only if
    // receiver still exists.
    void request(const Request& r, QObject* receiver, std::function<void()> onDone);

    // Synchronous rendering helper (used by workers, and by printing on the UI thread).
    static QImage render(Document* doc, int page, const QRectF& boundsPt, double scale,
                         int rotation, bool dark, const QRect& tile);

private:
    RenderQueue();
    static void store(const Request& r, const QImage& img);
    void finished(const QString& inflightKey, QPointer<QObject> receiver, std::function<void()> onDone);

    QThreadPool m_pool;
    std::mutex m_mutex;
    QSet<QString> m_inflight;
};
