#pragma once

#include <QCache>
#include <QImage>
#include <QString>

#include <mutex>

// Global LRU of rendered page images, bounded by memory. Keys are built by
// RenderQueue::key(). Additionally remembers, per (document, page), the
// most recent whole-page image at any scale so views can draw a scaled
// placeholder while the sharp version renders.
class PageCache {
public:
    static constexpr qint64 kBudget = 300ll << 20;
    static constexpr qint64 kFallbackBudget = 128ll << 20;

    static PageCache& instance();

    QImage get(const QString& key);
    void insert(const QString& key, const QImage& img);
    bool contains(const QString& key);
    void remove(const QString& key);

    // Placeholder images keyed by RenderQueue::pageKey()
    QImage fallback(const QString& pageKey);
    void setFallback(const QString& pageKey, const QImage& img);
    qint64 fallbackBytes();

    void removeDocument(quint64 docUid);

private:
    PageCache() = default;

    std::mutex m_mutex;
    QCache<QString, QImage> m_images{kBudget};
    QCache<QString, QImage> m_fallbacks{kFallbackBudget};
};
