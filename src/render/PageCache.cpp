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
    std::lock_guard lk(m_mutex);
    // Placeholders are small: keep at most ~1.5 MP so they don't eat the budget.
    if (qint64(img.width()) * img.height() > 1500000)
        m_fallbacks.insert(pageKey, img.scaled(img.size() * std::sqrt(1500000.0 / (qint64(img.width()) * img.height())),
                                               Qt::KeepAspectRatio, Qt::SmoothTransformation));
    else
        m_fallbacks.insert(pageKey, img);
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
    for (auto it = m_fallbacks.begin(); it != m_fallbacks.end();)
        it = it.key().startsWith(prefix) ? m_fallbacks.erase(it) : std::next(it);
}
