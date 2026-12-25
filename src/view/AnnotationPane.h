#pragma once

#include <QSet>
#include <QVector>
#include <QWidget>

#include <atomic>
#include <memory>

class Document;
class QListWidget;
class QListWidgetItem;
class QTimer;
struct AnnotInfo;

// The sidebar's list of every annotation in a document. Listing means loading
// every page, so it happens on a worker thread, and only while the list is visible.
// After an edit only the edited pages are read again.
class AnnotationPane : public QWidget {
    Q_OBJECT
public:
    explicit AnnotationPane(std::shared_ptr<Document> doc, QWidget* parent = nullptr);
    ~AnnotationPane() override;

signals:
    void activated(int page, int index);
    void deleteRequested(int page, int index);
    void exportRequested();

protected:
    void showEvent(QShowEvent* e) override;

private:
    void scheduleRefresh(int page);   // -1: any page may have changed
    void refresh();
    void cancel();
    void setPage(int page, quint64 version, const QVector<AnnotInfo>& annots);
    bool isCurrent(const QListWidgetItem* item) const;
    void finished();
    void showContextMenu(const QPoint& pos);

    std::shared_ptr<Document> m_doc;
    QListWidget* m_list;
    QTimer* m_timer;
    std::shared_ptr<std::atomic<bool>> m_cancel;
    bool m_scanning = false;
    bool m_allStale = true;
    QSet<int> m_stalePages;   // edited since the last scan, when not all are stale
};
