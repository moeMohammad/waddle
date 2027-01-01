#include "SelectionController.h"

#include <QStringList>

#include <optional>
#include <utility>

SelectionController::SelectionController(std::shared_ptr<Document> doc, QObject* parent)
    : QObject(parent), m_doc(std::move(doc))
{
}

void SelectionController::begin(int page, QPointF pt)
{
    clear();
    m_from = m_to = {page, pt};
}

void SelectionController::update(int page, QPointF pt)
{
    if (m_from.page < 0) return;
    m_to = {page, pt};
    recompute();
}

void SelectionController::selectAt(int page, QPointF pt, int mode)
{
    m_from = m_to = {page, pt};
    m_doc->snapSelection(page, m_from.pt, m_to.pt, mode);
    recompute();
}

void SelectionController::selectPage(int page)
{
    m_from = m_to = {page, {}};
    PageQuads all{page, {}};
    m_pageText = m_doc->pageText(page, &all.quads);
    m_parts.clear();
    if (!all.quads.isEmpty()) m_parts.append(all);
    emit changed();
}

void SelectionController::clear()
{
    m_from = m_to = {};
    m_wholePages.clear();
    if (m_parts.isEmpty()) return;
    m_parts.clear();
    emit changed();
}

QVector<QuadF> SelectionController::quadsOn(int page) const
{
    for (const PageQuads& part : m_parts)
        if (part.page == page) return part.quads;
    return {};
}

template <typename F>
void SelectionController::eachPage(F f) const
{
    if (m_from.page == m_to.page) return f(m_from.page, std::optional(m_from.pt), std::optional(m_to.pt));
    Place first = m_from, last = m_to;
    if (first.page > last.page) std::swap(first, last);
    for (int page = first.page; page <= last.page; ++page)
        f(page, page == first.page ? std::optional(first.pt) : std::nullopt, page == last.page ? std::optional(last.pt) : std::nullopt);
}

QString SelectionController::text() const
{
    if (m_parts.isEmpty()) return {};
    if (!m_pageText.isEmpty()) return m_pageText;
    QStringList pages;
    eachPage([&](int page, std::optional<QPointF> from, std::optional<QPointF> to) {
        const QString text = m_doc->copySelection(page, from, to);
        if (!text.isEmpty()) pages.append(text);
    });
    return pages.join(QLatin1Char('\n'));
}

void SelectionController::recompute()
{
    m_pageText.clear();
    m_parts.clear();
    eachPage([&](int page, std::optional<QPointF> from, std::optional<QPointF> to) {
        QVector<QuadF> quads;
        if (from || to) {
            quads = m_doc->highlightSelection(page, from, to);
        } else {
            auto known = m_wholePages.find(page);
            if (known == m_wholePages.end()) known = m_wholePages.insert(page, m_doc->highlightSelection(page, from, to));
            quads = *known;
        }
        if (!quads.isEmpty()) m_parts.append({page, quads});
    });
    emit changed();
}
