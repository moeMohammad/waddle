#include "SearchController.h"

#include <QCoreApplication>
#include <QPointer>
#include <QThreadPool>

#include <algorithm>

SearchController::SearchController(std::shared_ptr<Document> doc, QObject* parent)
    : QObject(parent), m_doc(std::move(doc))
{
}

SearchController::~SearchController()
{
    if (m_cancel) m_cancel->store(true);   // stops the worker; no signals while dying
}

void SearchController::cancel()
{
    if (m_cancel) m_cancel->store(true);
    m_cancel.reset();
    if (m_running) {
        m_running = false;
        emit resultsChanged();
    }
}

void SearchController::clear()
{
    cancel();
    m_needle.clear();
    m_matches.clear();
    m_byPage.clear();
    m_current = -1;
    emit resultsChanged();
    emit currentChanged();
}

void SearchController::start(const QString& needle, int fromPage, SearchOptions options)
{
    clear();
    m_needle = needle;
    m_options = options;
    if (needle.trimmed().isEmpty()) return;

    m_fromPage = fromPage;
    m_running = true;
    const quint64 run = ++m_run;
    auto cancelFlag = std::make_shared<std::atomic<bool>>(false);
    m_cancel = cancelFlag;
    emit resultsChanged();

    std::weak_ptr<Document> weak = m_doc;
    QPointer<SearchController> self(this);
    const int pages = m_doc->pageCount();
    // Results hop to the UI thread via qApp (always alive); `self` is checked there.
    QThreadPool::globalInstance()->start([weak, self, cancelFlag, needle, options, pages, run] {
        for (int p = 0; p < pages; ++p) {
            if (cancelFlag->load()) return;
            auto doc = weak.lock();
            if (!doc) return;
            // Takes the document mutex for this page only, so rendering continues in between.
            auto hits = doc->search(p, needle, options);
            if (hits.isEmpty()) continue;
            QMetaObject::invokeMethod(
                qApp, [self, p, hits, run] { if (self) self->addPage(p, hits, run); },
                Qt::QueuedConnection);
        }
        QMetaObject::invokeMethod(
            qApp, [self, run] { if (self) self->finished(run); }, Qt::QueuedConnection);
    });
}

void SearchController::addPage(int page, const QVector<QVector<QuadF>>& hits, quint64 run)
{
    if (run != m_run || !m_running) return;
    for (const auto& h : hits) {
        m_byPage[page].append(m_matches.size());
        m_matches.append({page, h});
    }
    emit resultsChanged();
    // Jump to the first match at or after the page the user was on.
    if (m_current < 0 && page >= m_fromPage) setCurrent(m_byPage[page].first());
}

void SearchController::finished(quint64 run)
{
    if (run != m_run) return;
    m_running = false;
    m_cancel.reset();
    if (m_current < 0 && !m_matches.isEmpty()) setCurrent(0);   // wrap around
    emit resultsChanged();
}

const SearchController::Match* SearchController::current() const
{
    return (m_current >= 0 && m_current < m_matches.size()) ? &m_matches[m_current] : nullptr;
}

void SearchController::setCurrent(int index)
{
    m_current = index;
    emit resultsChanged();
    emit currentChanged();
}

void SearchController::next()
{
    if (m_matches.isEmpty()) return;
    setCurrent((m_current + 1) % m_matches.size());
}

void SearchController::previous()
{
    if (m_matches.isEmpty()) return;
    setCurrent((m_current - 1 + m_matches.size()) % m_matches.size());
}
