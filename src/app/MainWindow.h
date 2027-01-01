#pragma once

#include "app/Settings.h"
#include "tools/ToolMode.h"

#include <QHash>
#include <QMainWindow>
#include <QPointer>
#include <QVector>

#include <functional>
#include <optional>

class DocumentTab;
class PresentationWindow;
class QAction;
class QActionGroup;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QMenu;
class QTabWidget;
class QToolBar;
class QToolButton;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow();
    ~MainWindow() override;

    void openFiles(const QStringList& paths);
    bool openFile(const QString& path, const Settings::FileState& state = {});
    void restoreSession();

    // Opens files a later launch forwarded, in a new window if the user wants that, and
    // brings the window that shows them to the front.
    static void openFromLauncher(const QStringList& paths, const QByteArray& token);
    static QList<MainWindow*> windows();
    // Writes the tabs of all open windows as one session.
    static void saveSession();
    // Off for independent --new-window instances, which must not replace the main session.
    static void setSessionSavingEnabled(bool on);
    // Quit: Save/Discard/Cancel for every window, save the session, close them all.
    // False if the user cancelled.
    static bool quitAll();
    // After quitAll: the command line that starts Waddle with the same tabs.
    static QStringList restartArguments();

protected:
    void closeEvent(QCloseEvent* e) override;
    void dragEnterEvent(QDragEnterEvent* e) override;
    void dropEvent(QDropEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

private:
    void createActions();
    void createMenus();
    void createToolBar();
    DocumentTab* currentTab() const;
    DocumentTab* tabAt(int index) const;
    int findTab(const QString& path) const;
    static MainWindow* windowWithFile(const QString& path);
    void activateWithToken(const QByteArray& token);
    void closeTab(int index);
    void reopenClosedTab();
    void onCurrentTabChanged();
    void updateTabTitle(DocumentTab* tab);
    void updateActions();
    void updatePageWidgets();
    void updateZoomWidgets();
    void updateRecentMenu();
    ToolMode currentTool() const;
    void setTool(ToolMode tool);
    void chooseToolColor();
    void updateColorButton();
    QPixmap colorDot(const QColor& color) const;
    std::optional<TextStyle> textBoxStyle() const;   // of the open or selected text box
    bool hasTextOptions() const;
    void changeTextStyle(const std::function<void(TextStyle&)>& change);
    void setTextColor(const QColor& color);
    void focusTextBox();
    void updateTextFormatButtons();
    void makeRoomInToolBar();
    void startPresentation(bool fromCurrent);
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

    // toolbar widgets
    QLineEdit* m_pageEdit;
    QLabel* m_pageCount;
    QComboBox* m_zoomBox;
    QComboBox* m_fontBox;
    QAction *m_pageAction, *m_pageCountAction, *m_zoomAction, *m_fontAction;   // in the toolbar
    QHash<TextFormat, QAction*> m_formatActions;   // bold, lists and so on
    QToolButton* m_colorButton;
    QMenu* m_textColorMenu;
    QDoubleSpinBox* m_widthBox;
    QToolBar* m_toolBar;
    QList<QAction*> m_toolBarActions;              // all of them, in order
    QHash<QAction*, int> m_toolBarWidths;          // of those that makeRoomInToolBar() has measured
    QLabel* m_permanentStatus;

    // actions
    QAction *m_open, *m_save, *m_saveAs, *m_closeTabAct, *m_reopenAct, *m_quit;
    QAction *m_undo, *m_redo, *m_copy, *m_selectAll, *m_find, *m_findNext, *m_findPrev, *m_deleteAnnot;
    QAction *m_zoomIn, *m_zoomOut, *m_zoomReset, *m_fitWidth, *m_fitPage, *m_rotateCw, *m_rotateCcw;
    QAction *m_dark, *m_sidebar, *m_fullScreen, *m_presentStart, *m_presentCurrent;
    QAction *m_goTo, *m_nextPage, *m_prevPage, *m_firstPage, *m_lastPage, *m_nextTab, *m_prevTab;
    QAction *m_preferences, *m_about;
    QAction *m_goBack, *m_goForward, *m_twoPage, *m_bookmark, *m_exportAnnots, *m_print;
    QMenu* m_recentMenu;
};
