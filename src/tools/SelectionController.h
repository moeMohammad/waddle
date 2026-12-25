#pragma once

#include "mupdf/Document.h"

#include <QObject>

#include <memory>

// Text selection, limited to one page.
class SelectionController : public QObject {
    Q_OBJECT
public:
    explicit SelectionController(std::shared_ptr<Document> doc, QObject* parent = nullptr);

    void begin(int page, QPointF pt);
    void update(QPointF pt);
    void selectAt(int page, QPointF pt, int mode);   // the word or line there: FZ_SELECT_WORDS, FZ_SELECT_LINES
    void selectPage(int page);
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
    QString m_pageText;   // the selected text, only when it's the whole page
};
