#include "PageCache.h"

#include <algorithm>
#include <cmath>

namespace {
void store(QCache<QString, QImage>& cache, const QString& key, const QImage& img)
{
    // QCache makes room for the new image before it looks for the one it
    // replaces, and refuses an image over the whole budget. The view would
    // then render that one again and again, so it counts as the budget.
    cache.remove(key);
    cache.insert(key, new QImage(img), std::min(img.sizeInBytes(), cache.maxCost()));
}

QImage lookUp(const QCache<QString, QImage>& cache, const QString& key)
{
    const QImage* img = cache.object(key);
    return img ? *img : QImage();
}
}

PageCache& PageCache::instance()
{
    static PageCache cache;
    return cache;
}

QImage PageCache::get(const QString& key)
{
    std::lock_guard lk(m_mutex);
    return lookUp(m_images, key);
}

bool PageCache::contains(const QString& key)
{
    std::lock_guard lk(m_mutex);
    return m_images.contains(key);
}

void PageCache::insert(const QString& key, const QImage& img)
{
    std::lock_guard lk(m_mutex);
    store(m_images, key, img);
}

void PageCache::remove(const QString& key)
{
    std::lock_guard lk(m_mutex);
    m_images.remove(key);
}

QImage PageCache::fallback(const QString& pageKey)
{
    std::lock_guard lk(m_mutex);
    return lookUp(m_fallbacks, pageKey);
}

void PageCache::setFallback(const QString& pageKey, const QImage& img)
{
    // Placeholders are small: keep at most ~1.5 MP each. Scaled outside the
    // lock, because the UI thread needs it to paint.
    QImage small = img;
    if (qint64(img.width()) * img.height() > 1500000)
        small = img.scaled(img.size() * std::sqrt(1500000.0 / (qint64(img.width()) * img.height())),
                           Qt::KeepAspectRatio, Qt::SmoothTransformation);

    std::lock_guard lk(m_mutex);
    store(m_fallbacks, pageKey, small);
}

qint64 PageCache::fallbackBytes()
{
    std::lock_guard lk(m_mutex);
    return m_fallbacks.totalCost();
}

void PageCache::removeDocument(quint64 docUid)
{
    const QString prefix = QString::number(docUid) + QLatin1Char(':');
    std::lock_guard lk(m_mutex);
    for (auto* cache : {&m_images, &m_fallbacks})
        for (const QString& key : cache->keys())
            if (key.startsWith(prefix)) cache->remove(key);
}
