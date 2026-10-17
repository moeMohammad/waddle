#pragma once

#include "mupdf/Document.h"

#include <QObject>

#include <memory>

// Text selection on one page (v1 limits a selection to a single page).
class SelectionController : public QObject {
    Q_OBJECT
public:
    explicit SelectionController(std::shared_ptr<Document> doc, QObject* parent = nullptr);

    void begin(int page, QPointF pt);
    void update(QPointF pt);
    void selectWord(int page, QPointF pt);
    void selectLine(int page, QPointF pt);
    void clear();

    bool hasSelection() const { return !m_quads.isEmpty(); }
    int page() const { return m_page; }
    const QVector<QuadF>& quads() const { return m_quads; }
    QString text() const;

signals:
    void changed();

private:
    void recompute();

    std::shared_ptr<Document> m_doc;
    int m_page = -1;
    QPointF m_a, m_b;
    QVector<QuadF> m_quads;
};
