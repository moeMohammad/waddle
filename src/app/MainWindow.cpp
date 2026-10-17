#include "MainWindow.h"

#include "app/AboutDialog.h"
#include "app/PreferencesDialog.h"
#include "mupdf/Document.h"
#include "present/PresentationWindow.h"
#include "tools/AnnotationController.h"
#include "view/DocumentTab.h"
#include "view/DocumentView.h"

#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QColorDialog>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QIntValidator>
#include <QLabel>
#include <QLineEdit>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QScreen>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QWindow>

namespace {
QList<MainWindow*> g_windows;

QIcon themeIcon(std::initializer_list<const char*> names)
{
    for (const char* n : names) {
        const QIcon i = QIcon::fromTheme(QString::fromLatin1(n));
        if (!i.isNull()) return i;
    }
    return {};
}

const char* kOpenFilter = QT_TRANSLATE_NOOP("MainWindow",
    "Documents (*.pdf *.epub *.xps *.oxps *.cbz *.fb2 *.mobi *.svg);;PDF documents (*.pdf);;All files (*)");
}

QList<MainWindow*> MainWindow::windows() { return g_windows; }

MainWindow::MainWindow()
{
    g_windows.append(this);
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(QStringLiteral("Waddle"));
    setAcceptDrops(true);

    m_tabs = new QTabWidget(this);
    m_tabs->setTabsClosable(true);
    m_tabs->setMovable(true);
    m_tabs->setDocumentMode(true);
    m_tabs->setElideMode(Qt::ElideMiddle);
    m_tabs->tabBar()->setExpanding(false);
    setCentralWidget(m_tabs);

    createActions();
    createMenus();
    createToolBar();

    m_permanentStatus = new QLabel(this);
    statusBar()->addPermanentWidget(m_permanentStatus);

    connect(m_tabs, &QTabWidget::tabCloseRequested, this, [this](int i) { closeTab(i); });
    connect(m_tabs, &QTabWidget::currentChanged, this, &MainWindow::onCurrentTabChanged);

    if (!restoreGeometry(Settings::windowGeometry())) resize(1200, 900);
    restoreState(Settings::windowState());
    updateActions();
}

MainWindow::~MainWindow()
{
    g_windows.removeAll(this);
    if (m_presentation) m_presentation->close();
}

// ---------------------------------------------------------------- actions & menus

void MainWindow::createActions()
{
    auto make = [this](const QString& text, std::initializer_list<const char*> icons, const QKeySequence& key,
                       auto slot) {
        auto* a = new QAction(themeIcon(icons), text, this);
        if (!key.isEmpty()) a->setShortcut(key);
        connect(a, &QAction::triggered, this, slot);
        addAction(a);   // shortcuts work even when the menu bar is hidden (full screen)
        return a;
    };
    auto withView = [this](auto fn) {
        return [this, fn] {
            if (auto* t = currentTab()) fn(t->view());
        };
    };

    m_open = make(tr("&Open…"), {"document-open"}, QKeySequence::Open, &MainWindow::openDialog);
    m_save = make(tr("&Save"), {"document-save"}, QKeySequence::Save, [this] {
        if (auto* t = currentTab()) t->save();
    });
    m_saveAs = make(tr("Save &As…"), {"document-save-as"}, QKeySequence::SaveAs, [this] {
        if (auto* t = currentTab()) {
            t->saveAs();
            updateTabTitle(t);
        }
    });
    m_closeTabAct = make(tr("&Close Tab"), {"tab-close", "window-close"}, QKeySequence(Qt::CTRL | Qt::Key_W),
                         [this] { closeTab(m_tabs->currentIndex()); });
    m_reopenAct = make(tr("&Reopen Closed Tab"), {"tab-new", "edit-undo"},
                       QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_T), &MainWindow::reopenClosedTab);
    m_quit = make(tr("&Quit"), {"application-exit"}, QKeySequence::Quit, [] {
        for (MainWindow* w : g_windows) w->close();
    });

    m_undo = make(tr("&Undo"), {"edit-undo"}, QKeySequence::Undo, [this] {
        if (auto* t = currentTab()) t->document()->undo();
    });
    m_redo = make(tr("&Redo"), {"edit-redo"}, QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Z), [this] {
        if (auto* t = currentTab()) t->document()->redo();
    });
    m_redo->setShortcuts({QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Z), QKeySequence(Qt::CTRL | Qt::Key_Y)});
    m_copy = make(tr("&Copy"), {"edit-copy"}, QKeySequence::Copy, withView([](DocumentView* v) { v->copySelection(); }));
    m_selectAll = make(tr("Select &All Text on Page"), {"edit-select-all"}, QKeySequence::SelectAll,
                       withView([](DocumentView* v) { v->selectAll(); }));
    m_find = make(tr("&Find…"), {"edit-find"}, QKeySequence::Find, [this] {
        if (auto* t = currentTab()) t->showSearch();
    });
    m_findNext = make(tr("Find &Next"), {"go-down-search", "go-down"}, QKeySequence(Qt::Key_F3), [this] {
        if (auto* t = currentTab()) t->findNext();
    });
    m_findPrev = make(tr("Find &Previous"), {"go-up-search", "go-up"}, QKeySequence(Qt::SHIFT | Qt::Key_F3), [this] {
        if (auto* t = currentTab()) t->findPrevious();
    });
    m_deleteAnnot = make(tr("&Delete Annotation"), {"edit-delete"}, QKeySequence(),
                         withView([](DocumentView* v) { v->annotations()->deleteSelected(); }));

    m_zoomIn = make(tr("Zoom &In"), {"zoom-in"}, QKeySequence(Qt::CTRL | Qt::Key_Equal),
                    withView([](DocumentView* v) { v->zoomIn(); }));
    m_zoomIn->setShortcuts({QKeySequence(Qt::CTRL | Qt::Key_Equal), QKeySequence(Qt::CTRL | Qt::Key_Plus),
                            QKeySequence::ZoomIn});
    m_zoomOut = make(tr("Zoom &Out"), {"zoom-out"}, QKeySequence(Qt::CTRL | Qt::Key_Minus),
                     withView([](DocumentView* v) { v->zoomOut(); }));
    m_zoomReset = make(tr("&Actual Size"), {"zoom-original"}, QKeySequence(Qt::CTRL | Qt::Key_0),
                       withView([](DocumentView* v) { v->setZoom(1.0); }));
    m_fitWidth = make(tr("Fit &Width"), {"zoom-fit-width"}, QKeySequence(Qt::CTRL | Qt::Key_1),
                      withView([](DocumentView* v) { v->setZoomMode(DocumentView::ZoomMode::FitWidth); }));
    m_fitPage = make(tr("Fit &Page"), {"zoom-fit-best", "zoom-fit-page"}, QKeySequence(Qt::CTRL | Qt::Key_2),
                     withView([](DocumentView* v) { v->setZoomMode(DocumentView::ZoomMode::FitPage); }));
    m_rotateCw = make(tr("Rotate &Right"), {"object-rotate-right", "rotate-right"}, QKeySequence(Qt::CTRL | Qt::Key_R),
                      withView([](DocumentView* v) { v->rotateBy(90); }));
    m_rotateCcw = make(tr("Rotate &Left"), {"object-rotate-left", "rotate-left"},
                       QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_R), withView([](DocumentView* v) { v->rotateBy(-90); }));
    m_dark = make(tr("&Dark Pages"), {"weather-clear-night", "color-mode-invert-text"}, QKeySequence(Qt::CTRL | Qt::Key_D),
                  [this](bool on) {
                      Settings::setDarkMode(on);
                      for (MainWindow* w : g_windows)
                          for (int i = 0; i < w->m_tabs->count(); ++i) w->tabAt(i)->view()->setDarkMode(on);
                  });
    m_dark->setCheckable(true);
    m_dark->setChecked(Settings::darkMode());
    m_sidebar = make(tr("Show &Sidebar"), {"view-sidebar", "sidebar-show", "view-split-left-right"},
                     QKeySequence(Qt::Key_F4), [this](bool on) {
                         if (auto* t = currentTab()) t->setSidebarVisible(on);
                     });
    m_sidebar->setCheckable(true);
    m_sidebar->setChecked(true);
    m_fullScreen = make(tr("&Full Screen"), {"view-fullscreen"}, QKeySequence(Qt::Key_F11), &MainWindow::toggleFullScreen);
    m_fullScreen->setCheckable(true);
    m_presentStart = make(tr("&Present from Start"), {"view-presentation", "media-playback-start"},
                          QKeySequence(Qt::Key_F5), [this] { startPresentation(false); });
    m_presentCurrent = make(tr("Present from &Current Page"), {"media-playback-start"},
                            QKeySequence(Qt::SHIFT | Qt::Key_F5), [this] { startPresentation(true); });

    m_goTo = make(tr("&Go to Page…"), {"go-jump"}, QKeySequence(Qt::CTRL | Qt::Key_G), [this] {
        auto* t = currentTab();
        if (!t) return;
        bool ok = false;
        const int n = t->document()->pageCount();
        const int p = QInputDialog::getInt(this, tr("Go to Page"), tr("Page (1–%1):").arg(n),
                                           t->view()->currentPage() + 1, 1, n, 1, &ok);
        if (ok) t->view()->goToPage(p - 1);
    });
    m_nextPage = make(tr("&Next Page"), {"go-next"}, QKeySequence(), withView([](DocumentView* v) { v->nextPage(); }));
    m_prevPage = make(tr("&Previous Page"), {"go-previous"}, QKeySequence(),
                      withView([](DocumentView* v) { v->previousPage(); }));
    m_firstPage = make(tr("&First Page"), {"go-first"}, QKeySequence(Qt::CTRL | Qt::Key_Home),
                       withView([](DocumentView* v) { v->goToPage(0); }));
    m_lastPage = make(tr("&Last Page"), {"go-last"}, QKeySequence(Qt::CTRL | Qt::Key_End),
                      withView([](DocumentView* v) { v->goToPage(v->document()->pageCount() - 1); }));
    m_nextTab = make(tr("Next &Tab"), {}, QKeySequence(Qt::CTRL | Qt::Key_Tab), [this] {
        if (m_tabs->count()) m_tabs->setCurrentIndex((m_tabs->currentIndex() + 1) % m_tabs->count());
    });
    m_nextTab->setShortcuts({QKeySequence(Qt::CTRL | Qt::Key_Tab), QKeySequence(Qt::CTRL | Qt::Key_PageDown)});
    m_prevTab = make(tr("Previous T&ab"), {}, QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Tab), [this] {
        if (m_tabs->count()) m_tabs->setCurrentIndex((m_tabs->currentIndex() - 1 + m_tabs->count()) % m_tabs->count());
    });
    m_prevTab->setShortcuts({QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Tab), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Backtab),
                             QKeySequence(Qt::CTRL | Qt::Key_PageUp)});
    for (int i = 1; i <= 9; ++i) {
        auto* a = new QAction(this);
        a->setShortcut(QKeySequence(Qt::ALT | Qt::Key(Qt::Key_0 + i)));
        connect(a, &QAction::triggered, this, [this, i] {
            if (i - 1 < m_tabs->count()) m_tabs->setCurrentIndex(i - 1);
        });
        addAction(a);
    }

    m_preferences = make(tr("&Preferences…"), {"configure", "preferences-system"}, QKeySequence::Preferences,
                         &MainWindow::showPreferences);
    m_about = make(tr("&About Waddle"), {"help-about"}, QKeySequence(), &MainWindow::showAbout);

    // Tools
    m_toolGroup = new QActionGroup(this);
    struct ToolDef {
        ToolMode mode;
        QString text;
        std::initializer_list<const char*> icons;
        Qt::Key key;
    };
    const ToolDef tools[] = {
        {ToolMode::Browse, tr("&Hand (Pan)"), {"transform-browse", "hand"}, Qt::Key_unknown},
        {ToolMode::Select, tr("&Select"), {"edit-select-text", "edit-select", "input-mouse"}, Qt::Key_S},
        {ToolMode::Highlight, tr("&Highlight"), {"draw-highlight", "format-text-color"}, Qt::Key_H},
        {ToolMode::Underline, tr("&Underline"), {"format-text-underline"}, Qt::Key_U},
        {ToolMode::StrikeOut, tr("S&trike Out"), {"format-text-strikethrough"}, Qt::Key_K},
        {ToolMode::Note, tr("&Note"), {"note", "knotes", "view-pim-notes", "document-edit"}, Qt::Key_N},
        {ToolMode::FreeText, tr("&Text Box"), {"draw-text", "insert-text"}, Qt::Key_T},
        {ToolMode::Pen, tr("&Pen"), {"draw-freehand", "draw-brush"}, Qt::Key_P},
        {ToolMode::Eraser, tr("&Eraser"), {"draw-eraser", "edit-clear"}, Qt::Key_E},
    };
    for (const ToolDef& d : tools) {
        auto* a = new QAction(themeIcon(d.icons), d.text, this);
        a->setCheckable(true);
        if (d.key != Qt::Key_unknown) {
            a->setShortcut(QKeySequence(d.key));
            a->setToolTip(QStringLiteral("%1 (%2)").arg(QString(d.text).remove('&'), QKeySequence(d.key).toString()));
        }
        a->setData(int(d.mode));
        m_toolGroup->addAction(a);
        m_toolActions.insert(int(d.mode), a);
        addAction(a);
        const ToolMode mode = d.mode;
        connect(a, &QAction::triggered, this, [this, mode] { setTool(mode); });
    }
    m_toolActions.value(int(ToolMode::Select))->setChecked(true);
}

void MainWindow::createMenus()
{
    QMenu* file = menuBar()->addMenu(tr("&File"));
    file->addAction(m_open);
    m_recentMenu = file->addMenu(themeIcon({"document-open-recent"}), tr("Open &Recent"));
    connect(m_recentMenu, &QMenu::aboutToShow, this, &MainWindow::updateRecentMenu);
    file->addSeparator();
    file->addAction(m_save);
    file->addAction(m_saveAs);
    file->addSeparator();
    file->addAction(m_closeTabAct);
    file->addAction(m_reopenAct);
    file->addSeparator();
    file->addAction(m_quit);

    QMenu* edit = menuBar()->addMenu(tr("&Edit"));
    edit->addAction(m_undo);
    edit->addAction(m_redo);
    edit->addSeparator();
    edit->addAction(m_copy);
    edit->addAction(m_selectAll);
    edit->addAction(m_deleteAnnot);
    edit->addSeparator();
    edit->addAction(m_find);
    edit->addAction(m_findNext);
    edit->addAction(m_findPrev);
    edit->addSeparator();
    edit->addAction(m_preferences);

    QMenu* view = menuBar()->addMenu(tr("&View"));
    view->addAction(m_zoomIn);
    view->addAction(m_zoomOut);
    view->addAction(m_zoomReset);
    view->addAction(m_fitWidth);
    view->addAction(m_fitPage);
    view->addSeparator();
    view->addAction(m_rotateCw);
    view->addAction(m_rotateCcw);
    view->addSeparator();
    view->addAction(m_dark);
    view->addAction(m_sidebar);
    view->addAction(m_fullScreen);
    view->addSeparator();
    view->addAction(m_presentStart);
    view->addAction(m_presentCurrent);

    QMenu* go = menuBar()->addMenu(tr("&Go"));
    go->addAction(m_goTo);
    go->addAction(m_prevPage);
    go->addAction(m_nextPage);
    go->addAction(m_firstPage);
    go->addAction(m_lastPage);
    go->addSeparator();
    go->addAction(m_prevTab);
    go->addAction(m_nextTab);

    QMenu* tools = menuBar()->addMenu(tr("&Tools"));
    for (QAction* a : m_toolGroup->actions()) tools->addAction(a);
    tools->addSeparator();
    tools->addAction(tr("Annotation &Color…"), this, &MainWindow::chooseToolColor);

    QMenu* help = menuBar()->addMenu(tr("&Help"));
    help->addAction(m_about);
}

void MainWindow::createToolBar()
{
    QToolBar* tb = addToolBar(tr("Main"));
    tb->setObjectName("mainToolbar");
    tb->setMovable(false);
    tb->setIconSize(QSize(20, 20));
    tb->addAction(m_open);
    tb->addAction(m_save);
    tb->addSeparator();
    tb->addAction(m_sidebar);
    tb->addSeparator();

    m_pageEdit = new QLineEdit(tb);
    m_pageEdit->setFixedWidth(52);
    m_pageEdit->setAlignment(Qt::AlignRight);
    m_pageEdit->setValidator(new QIntValidator(1, 999999, m_pageEdit));
    m_pageEdit->setToolTip(tr("Current page (Ctrl+G)"));
    connect(m_pageEdit, &QLineEdit::returnPressed, this, [this] {
        if (auto* t = currentTab()) {
            t->view()->goToPage(m_pageEdit->text().toInt() - 1);
            t->view()->setFocus();
        }
    });
    tb->addWidget(m_pageEdit);
    m_pageCount = new QLabel(tb);
    m_pageCount->setContentsMargins(4, 0, 8, 0);
    tb->addWidget(m_pageCount);
    tb->addAction(m_zoomOut);

    m_zoomBox = new QComboBox(tb);
    m_zoomBox->setEditable(true);
    m_zoomBox->setInsertPolicy(QComboBox::NoInsert);
    m_zoomBox->setMinimumContentsLength(9);
    m_zoomBox->addItem(tr("Fit Width"), -1);
    m_zoomBox->addItem(tr("Fit Page"), -2);
    for (int z : {50, 75, 100, 125, 150, 200, 300, 400}) m_zoomBox->addItem(QStringLiteral("%1%").arg(z), z);
    m_zoomBox->setToolTip(tr("Zoom"));
    auto applyZoom = [this] {
        auto* t = currentTab();
        if (!t) return;
        const QString text = m_zoomBox->currentText();
        const int idx = m_zoomBox->findText(text);
        const int data = idx >= 0 ? m_zoomBox->itemData(idx).toInt() : 0;
        if (data == -1) t->view()->setZoomMode(DocumentView::ZoomMode::FitWidth);
        else if (data == -2) t->view()->setZoomMode(DocumentView::ZoomMode::FitPage);
        else {
            QString num = text;
            num.remove('%');
            bool ok = false;
            const double z = num.trimmed().toDouble(&ok);
            if (ok && z > 0) t->view()->setZoom(z / 100.0);
        }
        t->view()->setFocus();
    };
    connect(m_zoomBox, &QComboBox::activated, this, applyZoom);
    connect(m_zoomBox->lineEdit(), &QLineEdit::returnPressed, this, applyZoom);
    tb->addWidget(m_zoomBox);
    tb->addAction(m_zoomIn);
    tb->addSeparator();
    tb->addAction(m_rotateCcw);
    tb->addAction(m_rotateCw);
    tb->addSeparator();

    for (ToolMode m : {ToolMode::Browse, ToolMode::Select, ToolMode::Highlight, ToolMode::Underline,
                       ToolMode::StrikeOut, ToolMode::Note, ToolMode::FreeText, ToolMode::Pen, ToolMode::Eraser})
        tb->addAction(m_toolActions.value(int(m)));

    m_colorButton = new QToolButton(tb);
    m_colorButton->setToolTip(tr("Annotation color"));
    connect(m_colorButton, &QToolButton::clicked, this, &MainWindow::chooseToolColor);
    tb->addWidget(m_colorButton);

    m_widthBox = new QDoubleSpinBox(tb);
    m_widthBox->setRange(0.5, 24);
    m_widthBox->setSingleStep(0.5);
    m_widthBox->setDecimals(1);
    m_widthBox->setSuffix(tr(" pt"));
    connect(m_widthBox, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        auto* checked = m_toolGroup->checkedAction();
        const ToolMode tool = checked ? ToolMode(checked->data().toInt()) : ToolMode::Select;
        if (tool == ToolMode::FreeText) ToolOptions::instance().fontSize = v;
        else ToolOptions::instance().penWidth = v;
        Settings::saveToolOptions();
    });
    tb->addWidget(m_widthBox);
    tb->addSeparator();
    tb->addAction(m_undo);
    tb->addAction(m_redo);
    tb->addSeparator();
    tb->addAction(m_find);
    tb->addAction(m_presentStart);
    updateColorButton();
}

// ---------------------------------------------------------------- tabs

DocumentTab* MainWindow::currentTab() const
{
    return qobject_cast<DocumentTab*>(m_tabs->currentWidget());
}

DocumentTab* MainWindow::tabAt(int index) const
{
    return qobject_cast<DocumentTab*>(m_tabs->widget(index));
}

int MainWindow::findTab(const QString& path) const
{
    const QString canonical = QFileInfo(path).canonicalFilePath();
    for (int i = 0; i < m_tabs->count(); ++i)
        if (QFileInfo(tabAt(i)->path()).canonicalFilePath() == canonical) return i;
    return -1;
}

void MainWindow::openFiles(const QStringList& paths)
{
    for (const QString& p : paths) openFile(p);
}

bool MainWindow::openFile(const QString& path, const Settings::FileState& state)
{
    if (!QFileInfo::exists(path)) {
        statusBar()->showMessage(tr("File not found: %1").arg(path), 5000);
        return false;
    }
    // Already open (in any window)? Switch to it.
    for (MainWindow* w : g_windows) {
        const int existing = w->findTab(path);
        if (existing >= 0) {
            w->m_tabs->setCurrentIndex(existing);
            if (w != this) w->activateWindow();
            return true;
        }
    }
    DocumentTab* tab = DocumentTab::open(path, this);
    if (!tab) return false;
    DocumentView* v = tab->view();
    v->setDarkMode(m_dark->isChecked());
    auto* checked = m_toolGroup->checkedAction();
    v->setTool(checked ? ToolMode(checked->data().toInt()) : ToolMode::Select);

    const int idx = m_tabs->addTab(tab, tab->displayName());
    updateTabTitle(tab);
    connect(tab, &DocumentTab::titleChanged, this, [this, tab] {
        updateTabTitle(tab);
        updateActions();
    });
    connect(tab, &DocumentTab::statusMessage, this, [this](const QString& m) {
        if (m.isEmpty()) statusBar()->clearMessage();
        else statusBar()->showMessage(m, 6000);
    });
    connect(tab->document(), &Document::undoStateChanged, this, [this, tab] {
        if (tab == currentTab()) updateActions();
    });
    connect(v, &DocumentView::currentPageChanged, this, [this, tab] {
        if (tab == currentTab()) updatePageWidgets();
    });
    connect(v, &DocumentView::zoomChanged, this, [this, tab] {
        if (tab == currentTab()) updateZoomWidgets();
    });
    connect(tab->document(), &Document::pageSizesChanged, this, [this, tab] {
        if (tab == currentTab()) updatePageWidgets();
    });
    m_tabs->setCurrentIndex(idx);

    const Settings::FileState st = state.valid ? state : Settings::fileState(path);
    // Apply after the tab got its real size, so fit modes and page positions are right.
    QTimer::singleShot(0, tab, [tab, st] {
        tab->applyState(st);
        tab->view()->setFocus();
    });
    Settings::addRecentFile(tab->path());
    return true;
}

bool MainWindow::closeTab(int index)
{
    DocumentTab* tab = tabAt(index);
    if (!tab) return true;
    if (!tab->maybeSave()) return false;
    tab->saveState();
    m_closed.append({tab->path(), tab->state()});
    if (m_closed.size() > 20) m_closed.removeFirst();
    m_tabs->removeTab(index);
    tab->deleteLater();
    updateActions();
    return true;
}

void MainWindow::reopenClosedTab()
{
    while (!m_closed.isEmpty()) {
        const auto [path, st] = m_closed.takeLast();
        if (openFile(path, st)) return;
    }
}

void MainWindow::updateTabTitle(DocumentTab* tab)
{
    const int i = m_tabs->indexOf(tab);
    if (i < 0) return;
    const QString name = tab->displayName();
    m_tabs->setTabText(i, (tab->isModified() ? QStringLiteral("• ") : QString()) + name);
    m_tabs->setTabToolTip(i, tab->path());
    if (tab == currentTab()) {
        const QString title = tab->document()->title();
        setWindowTitle((tab->isModified() ? QStringLiteral("• ") : QString()) +
                       (title.isEmpty() ? name : QStringLiteral("%1 — %2").arg(title, name)) + QStringLiteral(" — Waddle"));
    }
}

void MainWindow::onCurrentTabChanged()
{
    if (auto* t = currentTab()) {
        updateTabTitle(t);
        m_sidebar->setChecked(t->sidebarVisible());
        auto* checked = m_toolGroup->checkedAction();
        t->view()->setTool(checked ? ToolMode(checked->data().toInt()) : ToolMode::Select);
        t->view()->setFocus();
    } else {
        setWindowTitle(QStringLiteral("Waddle"));
    }
    updateActions();
}

void MainWindow::updateActions()
{
    DocumentTab* t = currentTab();
    const bool has = t != nullptr;
    const bool pdf = has && t->document()->isPdf();
    for (QAction* a : {m_saveAs, m_closeTabAct, m_copy, m_selectAll, m_find, m_findNext, m_findPrev, m_zoomIn,
                       m_zoomOut, m_zoomReset, m_fitWidth, m_fitPage, m_rotateCw, m_rotateCcw, m_presentStart,
                       m_presentCurrent, m_goTo, m_nextPage, m_prevPage, m_firstPage, m_lastPage, m_sidebar})
        a->setEnabled(has);
    m_save->setEnabled(pdf && t->isModified());
    m_saveAs->setEnabled(pdf);
    m_undo->setEnabled(pdf && t->document()->canUndo());
    m_redo->setEnabled(pdf && t->document()->canRedo());
    m_deleteAnnot->setEnabled(pdf);
    m_reopenAct->setEnabled(!m_closed.isEmpty());
    for (QAction* a : m_toolGroup->actions()) {
        const ToolMode m = ToolMode(a->data().toInt());
        a->setEnabled(has && (pdf || !toolNeedsPdf(m)));
    }
    m_pageEdit->setEnabled(has);
    m_zoomBox->setEnabled(has);
    updatePageWidgets();
    updateZoomWidgets();
    if (t) {
        m_permanentStatus->setText(pdf ? QString() : tr("Read-only format"));
        if (!pdf && toolNeedsPdf(t->view()->tool())) setTool(ToolMode::Select);
    } else {
        m_permanentStatus->clear();
    }
}

void MainWindow::updatePageWidgets()
{
    auto* t = currentTab();
    if (!t) {
        m_pageEdit->clear();
        m_pageCount->clear();
        return;
    }
    if (!m_pageEdit->hasFocus()) m_pageEdit->setText(QString::number(t->view()->currentPage() + 1));
    m_pageCount->setText(tr("of %1").arg(t->document()->pageCount()));
}

void MainWindow::updateZoomWidgets()
{
    auto* t = currentTab();
    if (!t || m_zoomBox->lineEdit()->hasFocus()) return;
    const auto mode = t->view()->zoomMode();
    if (mode == DocumentView::ZoomMode::FitWidth) m_zoomBox->setEditText(tr("Fit Width"));
    else if (mode == DocumentView::ZoomMode::FitPage) m_zoomBox->setEditText(tr("Fit Page"));
    else m_zoomBox->setEditText(QStringLiteral("%1%").arg(qRound(t->view()->zoom() * 100)));
}

void MainWindow::updateRecentMenu()
{
    m_recentMenu->clear();
    const QStringList files = Settings::recentFiles();
    for (const QString& f : files) {
        QAction* a = m_recentMenu->addAction(QFileInfo(f).fileName(), this, [this, f] { openFile(f); });
        a->setToolTip(f);
        a->setEnabled(QFileInfo::exists(f));
    }
    if (files.isEmpty()) m_recentMenu->addAction(tr("No recent files"))->setEnabled(false);
    m_recentMenu->addSeparator();
    m_recentMenu->addAction(tr("Clear List"), this, [] { Settings::clearRecentFiles(); });
}

// ---------------------------------------------------------------- tools

void MainWindow::setTool(ToolMode tool)
{
    if (QAction* a = m_toolActions.value(int(tool))) a->setChecked(true);
    if (auto* t = currentTab()) t->view()->setTool(tool);
    updateColorButton();
}

void MainWindow::updateColorButton()
{
    auto* checked = m_toolGroup->checkedAction();
    const ToolMode tool = checked ? ToolMode(checked->data().toInt()) : ToolMode::Select;
    const bool hasColor = toolHasColor(tool);
    m_colorButton->setEnabled(hasColor);
    QPixmap pm(QSize(20, 20) * devicePixelRatioF());
    pm.setDevicePixelRatio(devicePixelRatioF());
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(palette().color(QPalette::WindowText), 1));
    p.setBrush(hasColor ? ToolOptions::instance().color(tool) : QColor(Qt::transparent));
    p.drawEllipse(QRectF(2.5, 2.5, 15, 15));
    p.end();
    m_colorButton->setIcon(QIcon(pm));

    const bool sized = tool == ToolMode::Pen || tool == ToolMode::FreeText;
    m_widthBox->setEnabled(sized);
    m_widthBox->blockSignals(true);
    if (tool == ToolMode::FreeText) {
        m_widthBox->setToolTip(tr("Font size"));
        m_widthBox->setValue(ToolOptions::instance().fontSize);
    } else {
        m_widthBox->setToolTip(tr("Pen width"));
        m_widthBox->setValue(ToolOptions::instance().penWidth);
    }
    m_widthBox->blockSignals(false);
}

void MainWindow::chooseToolColor()
{
    auto* checked = m_toolGroup->checkedAction();
    ToolMode tool = checked ? ToolMode(checked->data().toInt()) : ToolMode::Select;
    if (!toolHasColor(tool)) tool = ToolMode::Highlight;
    const QColor c = QColorDialog::getColor(ToolOptions::instance().color(tool), this, tr("Annotation Color"));
    if (!c.isValid()) return;
    ToolOptions::instance().colors[int(tool)] = c;
    Settings::saveToolOptions();
    updateColorButton();
}

// ---------------------------------------------------------------- presentation & window

void MainWindow::startPresentation(bool fromCurrent)
{
    auto* t = currentTab();
    if (!t) return;
    if (m_presentation) m_presentation->close();
    QScreen* screen = nullptr;
    const QString wanted = Settings::presentationScreen();
    for (QScreen* s : QGuiApplication::screens())
        if (!wanted.isEmpty() && s->name() == wanted) screen = s;
    if (!screen) screen = this->screen();
    const int start = fromCurrent ? t->view()->currentPage() : 0;
    auto* w = new PresentationWindow(t->sharedDocument(), start, screen);
    m_presentation = w;
    QPointer<DocumentTab> tab(t);
    connect(w, &PresentationWindow::finished, this, [tab](int page) {
        if (tab) tab->view()->goToPage(page);   // back to the tab at the presented page
    });
    w->showFullScreen();
    w->raise();
    w->activateWindow();
}

void MainWindow::toggleFullScreen()
{
    if (isFullScreen()) {
        showNormal();
        menuBar()->show();
    } else {
        showFullScreen();
    }
    m_fullScreen->setChecked(isFullScreen());
}

void MainWindow::openDialog()
{
    QString dir;
    if (auto* t = currentTab()) dir = QFileInfo(t->path()).absolutePath();
    const QStringList files = QFileDialog::getOpenFileNames(this, tr("Open Document"), dir, tr(kOpenFilter));
    openFiles(files);
}

void MainWindow::showAbout()
{
    AboutDialog dlg(this);
    dlg.exec();
}

void MainWindow::showPreferences()
{
    PreferencesDialog dlg(this);
    dlg.exec();
}

void MainWindow::activateWithToken(const QByteArray& token)
{
    if (isMinimized()) showNormal();
    show();
    raise();
    // Wayland: focus stealing is blocked unless we present the launcher's activation token.
    if (!token.isEmpty()) qputenv("XDG_ACTIVATION_TOKEN", token);
    activateWindow();
    if (windowHandle()) windowHandle()->requestActivate();
    QTimer::singleShot(300, this, [this] {
        if (!isActiveWindow()) QApplication::alert(this);
    });
}

void MainWindow::restoreSession()
{
    int current = 0;
    const auto entries = Settings::session(&current);
    for (const auto& e : entries) openFile(e.path, e.state);
    if (current >= 0 && current < m_tabs->count()) m_tabs->setCurrentIndex(current);
}

void MainWindow::saveSession()
{
    QVector<Settings::SessionEntry> entries;
    for (int i = 0; i < m_tabs->count(); ++i) entries.append({tabAt(i)->path(), tabAt(i)->state()});
    Settings::setSession(entries, m_tabs->currentIndex());
}

void MainWindow::closeEvent(QCloseEvent* e)
{
    for (int i = 0; i < m_tabs->count(); ++i) {
        m_tabs->setCurrentIndex(i);
        if (!tabAt(i)->maybeSave()) {
            e->ignore();
            return;
        }
    }
    for (int i = 0; i < m_tabs->count(); ++i) tabAt(i)->saveState();
    saveSession();
    if (isFullScreen()) showNormal();
    Settings::setWindowGeometry(saveGeometry(), saveState());
    if (m_presentation) m_presentation->close();
    e->accept();
}

void MainWindow::dragEnterEvent(QDragEnterEvent* e)
{
    if (e->mimeData()->hasUrls()) e->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent* e)
{
    QStringList files;
    for (const QUrl& u : e->mimeData()->urls())
        if (u.isLocalFile()) files << u.toLocalFile();
    openFiles(files);
    e->acceptProposedAction();
}
