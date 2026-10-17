#pragma once

#include <QHash>
#include <QImage>
#include <QList>
#include <QString>

#include <mutex>

// Global LRU of rendered page images, bounded by memory. Keys are built by
// RenderKey::toString(). Additionally remembers, per (document, page), the
// most recent whole-page image at any scale so views can draw a scaled
// placeholder while the sharp version renders.
class PageCache {
public:
    static PageCache& instance();

    QImage get(const QString& key);
    void insert(const QString& key, const QImage& img);
    bool contains(const QString& key);

    // Placeholder images keyed by RenderQueue::pageKey()
    QImage fallback(const QString& pageKey);
    void setFallback(const QString& pageKey, const QImage& img);

    void removeDocument(quint64 docUid);
    void setBudget(qint64 bytes) { m_budget = bytes; }

private:
    PageCache() = default;
    void evictLocked();

    std::mutex m_mutex;
    QHash<QString, QImage> m_images;
    QList<QString> m_order;        // LRU: front = oldest
    QHash<QString, QImage> m_fallbacks;
    qint64 m_bytes = 0;
    qint64 m_budget = 300ll << 20;
};
