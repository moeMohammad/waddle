#pragma once

#include "app/Settings.h"
#include "tools/ToolMode.h"

#include <QHash>
#include <QMainWindow>
#include <QPointer>
#include <QVector>

class DocumentTab;
class PresentationWindow;
class PresenterWindow;
class QAction;
class QActionGroup;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QMenu;
class QScreen;
class QTabWidget;
class QToolButton;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow();
    ~MainWindow() override;

    void openFiles(const QStringList& paths);
    bool openFile(const QString& path, const Settings::FileState& state = {});
    void restoreSession();
    void activateWithToken(const QByteArray& token);

    static QList<MainWindow*> windows();
    // Writes the tabs of all open windows as one session.
    static void saveSession();
    // Off for independent --new-window instances, which must not replace the main session.
    static void setSessionSavingEnabled(bool on);

protected:
    void closeEvent(QCloseEvent* e) override;
    void dragEnterEvent(QDragEnterEvent* e) override;
    void dropEvent(QDropEvent* e) override;

private:
    void createActions();
    void createMenus();
    void createToolBar();
    DocumentTab* currentTab() const;
    DocumentTab* tabAt(int index) const;
    int findTab(const QString& path) const;
    bool closeTab(int index);
    void reopenClosedTab();
    void onCurrentTabChanged();
    void updateTabTitle(DocumentTab* tab);
    void updateActions();
    void updatePageWidgets();
    void updateZoomWidgets();
    void updateRecentMenu();
    void setTool(ToolMode tool);
    void chooseToolColor();
    void updateColorButton();
    void startPresentation(bool fromCurrent);
    void openPresenter(DocumentTab* tab, int page, PresentationWindow* audience, QScreen* screen);
    void toggleFullScreen();
    void openDialog();
    void showAbout();
    void showPreferences();
    bool maybeSaveTabs();   // Save / Discard / Cancel for each unsaved tab; false = cancel

    QTabWidget* m_tabs;
    QHash<int, QAction*> m_toolActions;
    QActionGroup* m_toolGroup;
    QVector<QPair<QString, Settings::FileState>> m_closed;   // for "reopen closed tab"
    QPointer<PresentationWindow> m_presentation;
    QPointer<PresenterWindow> m_presenter;

    // toolbar widgets
    QLineEdit* m_pageEdit;
    QLabel* m_pageCount;
    QComboBox* m_zoomBox;
    QToolButton* m_colorButton;
    QDoubleSpinBox* m_widthBox;
    QLabel* m_permanentStatus;

    // actions
    QAction *m_open, *m_save, *m_saveAs, *m_closeTabAct, *m_reopenAct, *m_quit;
    QAction *m_undo, *m_redo, *m_copy, *m_selectAll, *m_find, *m_findNext, *m_findPrev, *m_deleteAnnot;
    QAction *m_zoomIn, *m_zoomOut, *m_zoomReset, *m_fitWidth, *m_fitPage, *m_rotateCw, *m_rotateCcw;
    QAction *m_dark, *m_sidebar, *m_fullScreen, *m_presentStart, *m_presentCurrent;
    QAction *m_goTo, *m_nextPage, *m_prevPage, *m_firstPage, *m_lastPage, *m_nextTab, *m_prevTab;
    QAction *m_preferences, *m_about;
    QAction *m_goBack, *m_goForward, *m_twoPage, *m_bookmark, *m_exportAnnots, *m_rehearse;
    QMenu* m_recentMenu;
};
