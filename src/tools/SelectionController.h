#pragma once

#include "mupdf/Document.h"

#include <QHash>
#include <QObject>

#include <memory>

// Text selection. It can go over several pages.
class SelectionController : public QObject {
    Q_OBJECT
public:
    explicit SelectionController(std::shared_ptr<Document> doc, QObject* parent = nullptr);

    void begin(int page, QPointF pt);
    void update(int page, QPointF pt);
    void selectAt(int page, QPointF pt, int mode);   // the word or line there: FZ_SELECT_WORDS, FZ_SELECT_LINES
    void selectPage(int page);
    void clear();

    bool hasSelection() const { return !m_parts.isEmpty(); }
    int page() const { return m_from.page; }   // where it began
    const QVector<PageQuads>& parts() const { return m_parts; }   // in the order of the pages, without empty ones
    QVector<QuadF> quadsOn(int page) const;
    QString text() const;

signals:
    void changed();

private:
    struct Place {
        int page = -1;
        QPointF pt;
    };
    // Calls f(page, from, to) for each page, with the points as Document takes them.
    template <typename F>
    void eachPage(F f) const;
    void recompute();

    std::shared_ptr<Document> m_doc;
    Place m_from, m_to;
    QVector<PageQuads> m_parts;
    QHash<int, QVector<QuadF>> m_wholePages;   // those between the two ends, so that a drag doesn't read them again and again
    QString m_pageText;   // the selected text, only when it's from selectPage()
};
