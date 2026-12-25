#include "SearchController.h"

#include <QCoreApplication>
#include <QPointer>
#include <QThreadPool>

SearchController::SearchController(std::shared_ptr<Document> doc, QObject* parent)
    : QObject(parent), m_doc(std::move(doc))
{
}

SearchController::~SearchController()
{
    if (m_cancel) m_cancel->store(true);   // stops the worker; no signals while dying
}

void SearchController::clear()
{
    if (m_cancel) m_cancel->store(true);
    m_cancel.reset();
    m_running = false;
    m_needle.clear();
    m_matches.clear();
    m_byPage.clear();
    m_current = -1;
    emit resultsChanged();
    emit currentChanged();
}

void SearchController::start(const QString& needle, int fromPage, SearchOptions options, bool showFirst)
{
    clear();
    m_needle = needle;
    if (needle.trimmed().isEmpty()) return;

    m_options = options;
    m_fromPage = fromPage;
    m_showFirst = showFirst;
    m_running = true;
    auto cancelFlag = std::make_shared<std::atomic<bool>>(false);
    m_cancel = cancelFlag;
    emit resultsChanged();

    std::weak_ptr<Document> weak = m_doc;
    QPointer<SearchController> self(this);
    const int pages = m_doc->pageCount();
    // Results hop to the UI thread via qApp (always alive); `self` and the flag are checked there.
    QThreadPool::globalInstance()->start([weak, self, cancelFlag, needle, options, pages] {
        for (int p = 0; p < pages; ++p) {
            if (cancelFlag->load()) return;
            auto doc = weak.lock();
            if (!doc) return;
            // Takes the document mutex for this page only, so rendering continues in between.
            auto hits = doc->search(p, needle, options);
            if (hits.isEmpty()) continue;
            QMetaObject::invokeMethod(
                qApp, [self, cancelFlag, p, hits] { if (self && !cancelFlag->load()) self->addPage(p, hits); },
                Qt::QueuedConnection);
        }
        QMetaObject::invokeMethod(
            qApp, [self, cancelFlag] { if (self && !cancelFlag->load()) self->finished(); }, Qt::QueuedConnection);
    });
}

void SearchController::repeat(int fromPage)
{
    if (const QString needle = m_needle; !needle.isEmpty()) start(needle, fromPage, m_options, false);
}

void SearchController::addPage(int page, const QVector<QVector<QuadF>>& hits)
{
    for (const auto& h : hits) {
        m_byPage[page].append(m_matches.size());
        m_matches.append({page, h});
    }
    emit resultsChanged();
    // Jump to the first match at or after the page the user was on.
    if (m_current < 0 && page >= m_fromPage) setCurrent(m_byPage[page].first(), m_showFirst);
}

void SearchController::finished()
{
    m_running = false;
    m_cancel.reset();
    if (m_current < 0 && !m_matches.isEmpty()) setCurrent(0, m_showFirst);   // wrap around
    emit resultsChanged();
}

const SearchController::Match* SearchController::current() const
{
    return m_current >= 0 ? &m_matches[m_current] : nullptr;
}

void SearchController::setCurrent(int index, bool show)
{
    m_current = index;
    emit resultsChanged();
    if (show) emit currentChanged();
}

void SearchController::next()
{
    if (m_matches.isEmpty()) return;
    setCurrent((m_current + 1) % m_matches.size());
}

void SearchController::previous()
{
    if (m_matches.isEmpty()) return;
    setCurrent(m_current > 0 ? m_current - 1 : m_matches.size() - 1);   // -1: the search hasn't got to a first match
}
