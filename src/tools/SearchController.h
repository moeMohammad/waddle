#pragma once

#include "mupdf/Document.h"

#include <QHash>
#include <QObject>

#include <atomic>
#include <memory>

// Searches the document page by page on a worker thread, streaming matches
// back to the UI thread. Results stay sorted by page.
class SearchController : public QObject {
    Q_OBJECT
public:
    struct Match {
        int page = 0;
        QVector<QuadF> quads;
    };

    explicit SearchController(std::shared_ptr<Document> doc, QObject* parent = nullptr);
    ~SearchController() override;

    // Without showFirst, the first match is picked but currentChanged isn't emitted, so the view stays put.
    void start(const QString& needle, int fromPage, SearchOptions options = {}, bool showFirst = true);
    void repeat(int fromPage);     // the document was reloaded: its matches may have moved or gone
    void clear();

    void next();
    void previous();

    QString needle() const { return m_needle; }
    int count() const { return m_matches.size(); }
    int currentIndex() const { return m_current; }
    bool isRunning() const { return m_running; }
    const Match* current() const;
    const QVector<Match>& matches() const { return m_matches; }
    QVector<int> matchesOnPage(int page) const { return m_byPage.value(page); }

signals:
    void resultsChanged();         // count / running state changed
    void currentChanged();         // the current match moved: scroll to it

private:
    void addPage(int page, const QVector<QVector<QuadF>>& hits);
    void finished();
    void setCurrent(int index, bool show = true);

    std::shared_ptr<Document> m_doc;
    std::shared_ptr<std::atomic<bool>> m_cancel;
    QString m_needle;
    SearchOptions m_options;
    int m_fromPage = 0;
    bool m_showFirst = true;
    bool m_running = false;
    QVector<Match> m_matches;
    QHash<int, QVector<int>> m_byPage;
    int m_current = -1;
};
