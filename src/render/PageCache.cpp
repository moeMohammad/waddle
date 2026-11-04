#include "PageCache.h"

#include <cmath>

PageCache& PageCache::instance()
{
    static PageCache cache;
    return cache;
}

QImage PageCache::get(const QString& key)
{
    std::lock_guard lk(m_mutex);
    auto it = m_images.constFind(key);
    if (it == m_images.constEnd()) return {};
    m_order.removeOne(key);
    m_order.append(key);
    return it.value();
}

bool PageCache::contains(const QString& key)
{
    std::lock_guard lk(m_mutex);
    return m_images.contains(key);
}

void PageCache::insert(const QString& key, const QImage& img)
{
    std::lock_guard lk(m_mutex);
    if (auto it = m_images.find(key); it != m_images.end()) {
        m_bytes -= it->sizeInBytes();
        m_order.removeOne(key);
    }
    m_images.insert(key, img);
    m_order.append(key);
    m_bytes += img.sizeInBytes();
    evictLocked();
}

void PageCache::evictLocked()
{
    while (m_bytes > m_budget && m_order.size() > 1) {
        const QString k = m_order.takeFirst();
        m_bytes -= m_images.take(k).sizeInBytes();
    }
}

QImage PageCache::fallback(const QString& pageKey)
{
    std::lock_guard lk(m_mutex);
    return m_fallbacks.value(pageKey);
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
    if (auto it = m_fallbacks.find(pageKey); it != m_fallbacks.end()) {
        m_fallbackBytes -= it->sizeInBytes();
        m_fallbackOrder.removeOne(pageKey);
    }
    m_fallbacks.insert(pageKey, small);
    m_fallbackOrder.append(pageKey);
    m_fallbackBytes += small.sizeInBytes();
    while (m_fallbackBytes > kFallbackBudget && m_fallbackOrder.size() > 1)
        m_fallbackBytes -= m_fallbacks.take(m_fallbackOrder.takeFirst()).sizeInBytes();
}

qint64 PageCache::fallbackBytes()
{
    std::lock_guard lk(m_mutex);
    return m_fallbackBytes;
}

void PageCache::removeDocument(quint64 docUid)
{
    const QString prefix = QString::number(docUid) + QLatin1Char(':');
    std::lock_guard lk(m_mutex);
    for (auto it = m_images.begin(); it != m_images.end();) {
        if (it.key().startsWith(prefix)) {
            m_bytes -= it->sizeInBytes();
            m_order.removeOne(it.key());
            it = m_images.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = m_fallbacks.begin(); it != m_fallbacks.end();) {
        if (it.key().startsWith(prefix)) {
            m_fallbackBytes -= it->sizeInBytes();
            m_fallbackOrder.removeOne(it.key());
            it = m_fallbacks.erase(it);
        } else {
            ++it;
        }
    }
}
