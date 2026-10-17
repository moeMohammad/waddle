#pragma once

#include <QAbstractListModel>
#include <QTabWidget>

#include <atomic>
#include <memory>

class Document;
class QListView;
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
    void setDarkMode(bool on);
    void reset();

    static constexpr int kWidth = 120;   // logical px

private:
    double scaleFor(int page) const;

    std::shared_ptr<Document> m_doc;
    QWidget* m_view;
    bool m_dark = false;
    std::shared_ptr<std::atomic<int>> m_generation;
};

class Sidebar : public QTabWidget {
    Q_OBJECT
public:
    Sidebar(std::shared_ptr<Document> doc, QWidget* parent = nullptr);

    void setCurrentPage(int page);
    void setDarkMode(bool on);
    void reloadOutline();

signals:
    void pageActivated(int page);
    void locationActivated(int page, QPointF pos);

private:
    std::shared_ptr<Document> m_doc;
    QListView* m_thumbs;
    ThumbnailModel* m_thumbModel;
    QTreeView* m_outline;
    QStandardItemModel* m_outlineModel;
    bool m_updatingSelection = false;
};
