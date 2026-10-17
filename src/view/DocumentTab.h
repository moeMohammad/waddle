#pragma once

#include "app/Settings.h"

#include <QElapsedTimer>
#include <QWidget>

#include <memory>

class Document;
class DocumentView;
class QFileSystemWatcher;
class QSplitter;
class QTimer;
class SearchBar;
class Sidebar;

// One tab = one Document + its view, sidebar and find bar.
class DocumentTab : public QWidget {
    Q_OBJECT
public:
    // Opens the file, asking for a password if needed. Returns nullptr (after
    // telling the user why) if it cannot be opened.
    static DocumentTab* open(const QString& path, QWidget* parent);
    ~DocumentTab() override;

    Document* document() const { return m_doc.get(); }
    const std::shared_ptr<Document>& sharedDocument() const { return m_doc; }
    DocumentView* view() const { return m_view; }
    QString path() const;
    QString displayName() const;

    bool isModified() const;
    bool save();          // false on failure
    bool saveAs();        // false on cancel/failure
    bool maybeSave();     // Save / Discard / Cancel prompt; false = cancel

    bool sidebarVisible() const;
    void setSidebarVisible(bool on);
    void showSearch();
    void findNext();
    void findPrevious();

    Settings::FileState state() const;
    void applyState(const Settings::FileState& s);
    void saveState() const;

signals:
    void titleChanged();
    void statusMessage(const QString& message);

private:
    DocumentTab(std::shared_ptr<Document> doc, QWidget* parent);
    void watchFile();
    void onFileChanged();

    std::shared_ptr<Document> m_doc;
    QSplitter* m_splitter;
    Sidebar* m_sidebar;
    SearchBar* m_searchBar;
    DocumentView* m_view;
    QFileSystemWatcher* m_watcher;
    QTimer* m_reloadTimer;
    QElapsedTimer m_lastSave;
};
