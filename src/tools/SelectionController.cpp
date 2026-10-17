#include "SelectionController.h"

SelectionController::SelectionController(std::shared_ptr<Document> doc, QObject* parent)
    : QObject(parent), m_doc(std::move(doc))
{
}

void SelectionController::begin(int page, QPointF pt)
{
    m_page = page;
    m_a = m_b = pt;
    if (!m_quads.isEmpty()) {
        m_quads.clear();
        emit changed();
    }
}

void SelectionController::update(QPointF pt)
{
    if (m_page < 0) return;
    m_b = pt;
    recompute();
}

void SelectionController::selectWord(int page, QPointF pt)
{
    m_page = page;
    m_a = m_b = pt;
    m_doc->snapSelection(page, m_a, m_b, FZ_SELECT_WORDS);
    recompute();
}

void SelectionController::selectLine(int page, QPointF pt)
{
    m_page = page;
    m_a = m_b = pt;
    m_doc->snapSelection(page, m_a, m_b, FZ_SELECT_LINES);
    recompute();
}

void SelectionController::clear()
{
    m_page = -1;
    if (!m_quads.isEmpty()) {
        m_quads.clear();
        emit changed();
    }
}

QString SelectionController::text() const
{
    if (m_page < 0 || m_quads.isEmpty()) return {};
    return m_doc->copySelection(m_page, m_a, m_b);
}

void SelectionController::recompute()
{
    m_quads = m_doc->highlightSelection(m_page, m_a, m_b);
    emit changed();
}
