#pragma once

#include <QAbstractListModel>
#include <QTabWidget>

#include <atomic>
#include <memory>

class Document;
class QListView;
class QListWidget;
class QTreeView;
class QStandardItemModel;

// Page thumbnails, rendered at low priority through the shared RenderQueue.
class ThumbnailModel : public QAbstractListModel {
    Q_OBJECT
public:
    ThumbnailModel(std::shared_ptr<Document> doc, QWidget* view, QObject* parent = nullptr);
    ~ThumbnailModel() override;
    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    void reset();
    int tallest() const;   // logical px

    static constexpr int kWidth = 120;   // logical px
    static constexpr int kMaxHeight = 2 * kWidth;

private:
    double scale(int page) const;   // logical px per point
    std::shared_ptr<Document> m_doc;
    QWidget* m_view;
    std::shared_ptr<std::atomic<int>> m_generation;
};

class Sidebar : public QTabWidget {
    Q_OBJECT
public:
    Sidebar(std::shared_ptr<Document> doc, QWidget* parent = nullptr);

    void setCurrentPage(int page);
    bool reloadOutline();   // false if there is none
    void reloadBookmarks();

signals:
    void pageActivated(int page);
    void locationActivated(int page, QPointF pos);
    void annotationActivated(int page, int index);
    void annotationDeleteRequested(int page, int index);
    void exportAnnotationsRequested();

private:
    std::shared_ptr<Document> m_doc;
    QListView* m_thumbs;
    ThumbnailModel* m_thumbModel;
    QTreeView* m_outline;
    QStandardItemModel* m_outlineModel;
    QListWidget* m_bookmarks;
    int m_currentPage = 0;
};
