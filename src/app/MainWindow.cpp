#include "MainWindow.h"

#include "app/AboutDialog.h"
#include "app/PreferencesDialog.h"
#include "app/UpdateManager.h"
#include "mupdf/Document.h"
#include "present/PresentationWindow.h"
#include "tools/AnnotationController.h"
#include "tools/TextBoxEditor.h"
#include "view/DocumentTab.h"
#include "view/DocumentView.h"

#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QColorDialog>
#include <QComboBox>
#include <QCompleter>
#include <QDoubleSpinBox>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenuBar>
#include <QMimeData>
#include <QPainter>
#include <QScreen>
#include <QStatusBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QWidgetAction>
#include <QWindow>

#include <algorithm>

namespace {
QList<MainWindow*> g_windows;
bool g_saveSessions = true;
bool g_quitting = false;   // Quit already asked about unsaved work and saved the session

QIcon themeIcon(std::initializer_list<const char*> names)
{
    for (const char* n : names) {
        const QIcon i = QIcon::fromTheme(QString::fromLatin1(n));
        if (!i.isNull()) return i;
    }
    return {};
}

// Tab and menu texts use & to mark a shortcut letter.
QString escapeAmpersands(QString text) { return text.replace(QLatin1String("&"), QLatin1String("&&")); }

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
}

// ---------------------------------------------------------------- actions & menus

void MainWindow::createActions()
{
    auto make = [this](const QString& text, std::initializer_list<const char*> icons, const QKeySequence& key,
                       auto slot) {
        auto* a = new QAction(themeIcon(icons), text, this);
        a->setShortcut(key);
        connect(a, &QAction::triggered, this, slot);
        addAction(a);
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
    m_exportAnnots = make(tr("&Export Annotations…"), {"document-export"}, QKeySequence(), [this] {
        if (auto* t = currentTab()) t->exportAnnotations();
    });
    m_print = make(tr("&Print…"), {"document-print"}, QKeySequence::Print, [this] {
        if (auto* t = currentTab()) t->print();
    });
    m_quit = make(tr("&Quit"), {"application-exit"}, QKeySequence::Quit, [] { quitAll(); });

    m_undo = make(tr("&Undo"), {"edit-undo"}, QKeySequence::Undo, [this] {
        if (auto* t = currentTab()) {
            t->view()->annotations()->commitTextBox();   // undoing would change the box under the editor
            t->document()->undo();
        }
    });
    m_redo = make(tr("&Redo"), {"edit-redo"}, QKeySequence(), [this] {
        if (auto* t = currentTab()) {
            t->view()->annotations()->commitTextBox();
            t->document()->redo();
        }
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

    m_zoomIn = make(tr("Zoom &In"), {"zoom-in"}, QKeySequence(),
                    withView([](DocumentView* v) { v->zoomIn(); }));
    // Not QKeySequence::ZoomIn as well: that is Ctrl++ again, and a doubled shortcut never triggers.
    m_zoomIn->setShortcuts({QKeySequence(Qt::CTRL | Qt::Key_Equal), QKeySequence(Qt::CTRL | Qt::Key_Plus)});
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
                      for (MainWindow* w : g_windows) {
                          w->m_dark->setChecked(on);
                          for (int i = 0; i < w->m_tabs->count(); ++i) w->tabAt(i)->view()->setDarkMode(on);
                      }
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

    m_twoPage = make(tr("&Two Pages"), {"view-pages-facing"}, QKeySequence(Qt::CTRL | Qt::Key_3), [this](bool on) {
        if (auto* t = currentTab()) t->view()->setTwoPage(on);
    });
    m_twoPage->setCheckable(true);

    m_goTo = make(tr("&Go to Page…"), {"go-jump"}, QKeySequence(Qt::CTRL | Qt::Key_G), [this] {
        auto* t = currentTab();
        if (!t) return;
        bool ok = false;
        Document* doc = t->document();
        const QString text = QInputDialog::getText(this, tr("Go to Page"),
                                                   tr("Printed page number, or a position from 1 to %1:").arg(doc->pageCount()),
                                                   QLineEdit::Normal, doc->pageLabel(t->view()->currentPage()), &ok);
        if (!ok) return;
        const int page = doc->pageForLabel(text);
        if (page >= 0) t->view()->jumpToPage(page);
    });
    m_goBack = make(tr("&Back"), {"go-previous-view", "go-previous"}, QKeySequence(Qt::ALT | Qt::Key_Left),
                    withView([](DocumentView* v) { v->goBack(); }));
    m_goForward = make(tr("&Forward"), {"go-next-view", "go-next"}, QKeySequence(Qt::ALT | Qt::Key_Right),
                       withView([](DocumentView* v) { v->goForward(); }));
    m_bookmark = make(tr("Toggle &Bookmark"), {"bookmark-new"}, QKeySequence(Qt::CTRL | Qt::Key_B), [this] {
        if (auto* t = currentTab()) t->toggleBookmark();
    });
    m_nextPage = make(tr("&Next Page"), {"go-next"}, QKeySequence(), withView([](DocumentView* v) { v->nextPage(); }));
    m_prevPage = make(tr("&Previous Page"), {"go-previous"}, QKeySequence(),
                      withView([](DocumentView* v) { v->previousPage(); }));
    m_firstPage = make(tr("&First Page"), {"go-first"}, QKeySequence(Qt::CTRL | Qt::Key_Home),
                       withView([](DocumentView* v) { v->jumpToPage(0); }));
    m_lastPage = make(tr("&Last Page"), {"go-last"}, QKeySequence(Qt::CTRL | Qt::Key_End),
                      withView([](DocumentView* v) { v->jumpToPage(v->document()->pageCount() - 1); }));
    m_nextTab = make(tr("Next &Tab"), {}, QKeySequence(), [this] {
        if (m_tabs->count()) m_tabs->setCurrentIndex((m_tabs->currentIndex() + 1) % m_tabs->count());
    });
    m_nextTab->setShortcuts({QKeySequence(Qt::CTRL | Qt::Key_Tab), QKeySequence(Qt::CTRL | Qt::Key_PageDown)});
    m_prevTab = make(tr("Previous T&ab"), {}, QKeySequence(), [this] {
        if (m_tabs->count()) m_tabs->setCurrentIndex((m_tabs->currentIndex() - 1 + m_tabs->count()) % m_tabs->count());
    });
    m_prevTab->setShortcuts({QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Tab), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Backtab),
                             QKeySequence(Qt::CTRL | Qt::Key_PageUp)});
    for (int i = 1; i <= 9; ++i) {
        auto* a = new QAction(this);
        a->setShortcut(QKeySequence(Qt::ALT | Qt::Key(Qt::Key_0 + i)));
        connect(a, &QAction::triggered, this, [this, i] { m_tabs->setCurrentIndex(i - 1); });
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
    m_recentMenu->setToolTipsVisible(true);   // the full path
    connect(m_recentMenu, &QMenu::aboutToShow, this, &MainWindow::updateRecentMenu);
    file->addSeparator();
    file->addAction(m_save);
    file->addAction(m_saveAs);
    file->addSeparator();
    file->addAction(m_closeTabAct);
    file->addAction(m_reopenAct);
    file->addSeparator();
    file->addAction(m_exportAnnots);
    file->addAction(m_print);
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
    view->addAction(m_twoPage);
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
    go->addAction(m_goBack);
    go->addAction(m_goForward);
    go->addSeparator();
    go->addAction(m_goTo);
    go->addAction(m_bookmark);
    go->addSeparator();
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
    help->addAction(tr("Check for &Updates…"), this, [this] { UpdateManager::instance()->checkNow(this); });
    help->addSeparator();
    help->addAction(m_about);
}

void MainWindow::createToolBar()
{
    QToolBar* tb = m_toolBar = addToolBar(tr("Main"));
    tb->setObjectName("mainToolbar");
    tb->setMovable(false);
    tb->setIconSize(QSize(20, 20));
    tb->addAction(m_open);
    tb->addAction(m_save);
    tb->addAction(m_print);
    tb->addSeparator();
    tb->addAction(m_sidebar);
    tb->addSeparator();
    tb->addAction(m_goBack);
    tb->addAction(m_goForward);
    tb->addSeparator();

    m_pageEdit = new QLineEdit(tb);
    m_pageEdit->setFixedWidth(52);
    m_pageEdit->setAlignment(Qt::AlignRight);
    m_pageEdit->setToolTip(tr("Current page (Ctrl+G)"));
    connect(m_pageEdit, &QLineEdit::returnPressed, this, [this] {
        if (auto* t = currentTab()) {
            const int page = t->document()->pageForLabel(m_pageEdit->text());
            if (page >= 0) t->view()->jumpToPage(page);
            t->view()->setFocus();
            updatePageWidgets();
        }
    });
    m_pageAction = tb->addWidget(m_pageEdit);
    m_pageCount = new QLabel(tb);
    m_pageCount->setContentsMargins(4, 0, 8, 0);
    m_pageCountAction = tb->addWidget(m_pageCount);
    tb->addAction(m_zoomOut);

    m_zoomBox = new QComboBox(tb);
    m_zoomBox->setEditable(true);
    m_zoomBox->setInsertPolicy(QComboBox::NoInsert);
    m_zoomBox->setMinimumContentsLength(9);
    m_zoomBox->addItem(tr("Fit Width"), -1);
    m_zoomBox->addItem(tr("Fit Page"), -2);
    for (int z : {50, 75, 100, 125, 150, 200, 300, 400}) m_zoomBox->addItem(QStringLiteral("%1%").arg(z));
    // Complete only the names. Qt's own completer also turns a typed 20 into 200%.
    auto* completer = new QCompleter({tr("Fit Width"), tr("Fit Page")}, m_zoomBox);
    completer->setCompletionMode(QCompleter::InlineCompletion);
    completer->setCaseSensitivity(Qt::CaseInsensitive);
    m_zoomBox->setCompleter(completer);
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
        updateZoomWidgets();
    };
    connect(m_zoomBox, &QComboBox::activated, this, applyZoom);
    connect(m_zoomBox->lineEdit(), &QLineEdit::returnPressed, this, applyZoom);
    m_zoomAction = tb->addWidget(m_zoomBox);
    tb->addAction(m_zoomIn);
    tb->addSeparator();
    tb->addAction(m_rotateCcw);
    tb->addAction(m_rotateCw);
    tb->addSeparator();

    tb->addActions(m_toolGroup->actions());

    // Only there for text boxes, see updateColorButton().
    m_fontBox = new QComboBox(tb);
    m_fontBox->setToolTip(tr("Font"));
    for (const auto& [name, family] : {std::pair("Helv", "Helvetica"), std::pair("TiRo", "Times"), std::pair("Cour", "Courier")}) {
        m_fontBox->addItem(QString::fromLatin1(family), QString::fromLatin1(name));
        QFont f = m_fontBox->font();
        f.setFamily(TextBoxEditor::pageFont(QString::fromLatin1(name)).family());
        m_fontBox->setItemData(m_fontBox->count() - 1, f, Qt::FontRole);
    }
    connect(m_fontBox, &QComboBox::activated, this, [this] {
        changeTextStyle([this](TextStyle& s) { s.font = m_fontBox->currentData().toString(); });
        focusTextBox();
    });
    m_fontAction = tb->addWidget(m_fontBox);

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
        if (hasTextOptions()) return changeTextStyle([v](TextStyle& s) { s.size = v; });
        ToolOptions::instance().penWidth = v;
        Settings::saveToolOptions();
        for (MainWindow* w : g_windows)
            if (w != this) w->updateColorButton();   // here it would rewrite the number being typed
    });
    connect(m_widthBox, &QDoubleSpinBox::editingFinished, this, [this] {
        if (m_widthBox->hasFocus()) focusTextBox();   // Enter: back to typing
    });
    tb->addWidget(m_widthBox);
    m_textColorMenu = new QMenu(m_colorButton);
    const std::pair<QString, QColor> textColors[] = {
        {tr("Black"), QColor(0, 0, 0)},       {tr("Gray"), QColor(117, 117, 117)}, {tr("Red"), QColor(229, 57, 53)},
        {tr("Orange"), QColor(245, 124, 0)},  {tr("Green"), QColor(56, 142, 60)},  {tr("Blue"), QColor(25, 118, 210)},
        {tr("Purple"), QColor(142, 36, 170)}, {tr("White"), QColor(255, 255, 255)}};
    for (const auto& [name, color] : textColors)
        m_textColorMenu->addAction(QIcon(colorDot(color)), name, this, [this, color = color] { setTextColor(color); });
    m_textColorMenu->addSeparator();
    m_textColorMenu->addAction(tr("More Colors…"), this, &MainWindow::chooseToolColor);

    // Only there while a text box is open or selected.
    const auto addFormat = [this, tb](TextFormat format, const char* icon, const QString& text, QKeySequence::StandardKey key) {
        QAction* a = tb->addAction(themeIcon({icon}), text, this, [this, format] {
            if (auto* t = currentTab()) t->view()->annotations()->toggleTextFormat(format);
            updateTextFormatButtons();
            focusTextBox();
        });
        a->setCheckable(true);
        // The editor handles the keys: outside of it they mean something else, such as Ctrl+B.
        if (key != QKeySequence::UnknownKey)
            a->setToolTip(QStringLiteral("%1 (%2)").arg(text, QKeySequence(key).toString(QKeySequence::NativeText)));
        m_formatActions.insert(format, a);
    };
    addFormat(TextFormat::Bold, "format-text-bold", tr("Bold"), QKeySequence::Bold);
    addFormat(TextFormat::Italic, "format-text-italic", tr("Italic"), QKeySequence::Italic);
    addFormat(TextFormat::Underline, "format-text-underline", tr("Underline"), QKeySequence::Underline);
    addFormat(TextFormat::BulletedList, "format-list-unordered", tr("Bulleted List"), QKeySequence::UnknownKey);
    addFormat(TextFormat::NumberedList, "format-list-ordered", tr("Numbered List"), QKeySequence::UnknownKey);

    // Choosing a font, size or color leaves the text box open.
    for (QWidget* w : std::initializer_list<QWidget*>{m_fontBox, m_colorButton, m_widthBox})
        w->setProperty(AnnotationController::kKeepsTextBoxOpen, true);
    tb->addSeparator();
    tb->addAction(m_undo);
    tb->addAction(m_redo);
    tb->addSeparator();
    tb->addAction(m_find);
    tb->addAction(m_presentStart);
    m_toolBarActions = tb->actions();
    updateColorButton();
}

// Keeps the text box controls out of the toolbar's overflow menu, where choosing something
// would close the box. What makes room for them is in the menus too.
void MainWindow::makeRoomInToolBar()
{
    const QList<QAction*> shown = m_toolBar->actions();
    QList<QAction*> wanted = m_toolBarActions;
    if (textBoxStyle()) {
        // Buttons that were taken out have no widget to measure, so their width is remembered.
        const auto widthOf = [this](QAction* a) {
            if (!a->isVisible()) return 0;
            const auto* custom = qobject_cast<QWidgetAction*>(a);
            const QWidget* w = custom ? custom->defaultWidget() : m_toolBar->widgetForAction(a);
            return w ? m_toolBarWidths[a] = std::min(w->sizeHint().width(), w->maximumWidth()) : m_toolBarWidths.value(a);
        };
        const QAction* last = m_formatActions.value(TextFormat::NumberedList);
        int needed = m_toolBar->style()->pixelMetric(QStyle::PM_ToolBarExtensionExtent) + 2 * widthOf(m_undo) / 3;
        for (QAction* a : std::as_const(m_toolBarActions)) {
            needed += widthOf(a);
            if (a == last) break;
        }
        const auto tool = [this](ToolMode mode) { return m_toolActions.value(int(mode)); };
        for (QAction* a : {m_rotateCcw, m_rotateCw, m_print, m_goBack, m_goForward, m_zoomOut, m_zoomIn, m_sidebar, m_open,
                           m_save, m_zoomAction, m_pageCountAction, m_pageAction, tool(ToolMode::Browse), tool(ToolMode::Eraser),
                           tool(ToolMode::Note), tool(ToolMode::StrikeOut), tool(ToolMode::Underline), tool(ToolMode::Pen),
                           tool(ToolMode::Highlight), tool(ToolMode::Select), tool(ToolMode::FreeText)}) {
            if (needed <= width()) break;
            needed -= widthOf(a);
            wanted.removeOne(a);
        }
        for (qsizetype i = wanted.size() - 1; i >= 0; --i)   // no separators without buttons between them
            if (wanted[i]->isSeparator() && (i == 0 || wanted[i - 1]->isSeparator())) wanted.removeAt(i);
    }
    if (wanted == shown) return;
    QAction* next = nullptr;
    for (qsizetype i = m_toolBarActions.size() - 1; i >= 0; --i) {
        QAction* a = m_toolBarActions[i];
        if (!wanted.contains(a)) {
            m_toolBar->removeAction(a);
            continue;
        }
        if (!shown.contains(a)) m_toolBar->insertAction(next, a);
        next = a;
    }
}

void MainWindow::resizeEvent(QResizeEvent* e)
{
    QMainWindow::resizeEvent(e);
    makeRoomInToolBar();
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

MainWindow* MainWindow::windowWithFile(const QString& path)
{
    for (MainWindow* w : g_windows)
        if (w->findTab(path) >= 0) return w;
    return nullptr;
}

void MainWindow::openFromLauncher(const QStringList& paths, const QByteArray& token)
{
    auto* target = qobject_cast<MainWindow*>(QApplication::activeWindow());
    if (!target && !g_windows.isEmpty()) target = g_windows.last();
    const bool anyNew = std::any_of(paths.cbegin(), paths.cend(), [](const QString& p) { return !windowWithFile(p); });
    if (!target || (Settings::openInNewWindow() && anyNew)) {
        target = new MainWindow;
        target->show();
    }
    target->openFiles(paths);
    // A file that was already open may be in another window.
    if (MainWindow* w = paths.isEmpty() ? nullptr : windowWithFile(paths.last())) target = w;
    target->activateWithToken(token);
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

    const int idx = m_tabs->addTab(tab, escapeAmpersands(tab->displayName()));
    connect(tab, &DocumentTab::titleChanged, this, [this, tab] {
        updateTabTitle(tab);
        updateActions();
    });
    connect(tab, &DocumentTab::statusMessage, this, [this](const QString& m) {
        if (m.isEmpty()) statusBar()->clearMessage();
        else statusBar()->showMessage(m, 6000);
    });
    connect(v->annotations(), &AnnotationController::textStyleChanged, this, [this, tab] {
        if (tab == currentTab()) updateColorButton();
    });
    connect(v->annotations(), &AnnotationController::textFormatChanged, this, [this, tab] {
        if (tab == currentTab()) updateTextFormatButtons();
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
    connect(v, &DocumentView::historyChanged, this, [this, tab] {
        if (tab == currentTab()) updateActions();
    });
    connect(tab->document(), &Document::pageSizesChanged, this, [this, tab] {
        if (tab == currentTab()) updatePageWidgets();
    });
    m_tabs->setCurrentIndex(idx);

    const Settings::FileState st = state.valid ? state : Settings::fileState(path);
    // Apply after the tab got its real size, so fit modes and page positions are right.
    QTimer::singleShot(0, tab, [this, tab, st] {
        tab->applyState(st);
        if (tab == currentTab()) m_sidebar->setChecked(tab->sidebarVisible());
        tab->view()->setFocus();
    });
    Settings::addRecentFile(tab->path());
    return true;
}

void MainWindow::closeTab(int index)
{
    DocumentTab* tab = tabAt(index);
    if (!tab || !tab->maybeSave()) return;
    tab->saveState();
    m_closed.append({tab->path(), tab->state()});
    if (m_closed.size() > 20) m_closed.removeFirst();
    m_tabs->removeTab(index);
    tab->deleteLater();
    updateActions();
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
    m_tabs->setTabText(i, (tab->isModified() ? QStringLiteral("• ") : QString()) + escapeAmpersands(name));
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
        t->view()->setTool(currentTool());
        t->view()->setFocus();
    } else {
        setWindowTitle(QStringLiteral("Waddle"));
    }
    updateActions();
    updateColorButton();
}

void MainWindow::updateActions()
{
    DocumentTab* t = currentTab();
    const bool has = t != nullptr;
    const bool pdf = has && t->document()->isPdf();
    for (QAction* a : {m_closeTabAct, m_print, m_copy, m_selectAll, m_find, m_findNext, m_findPrev, m_zoomIn,
                       m_zoomOut, m_zoomReset, m_fitWidth, m_fitPage, m_rotateCw, m_rotateCcw, m_presentStart,
                       m_presentCurrent, m_goTo, m_nextPage, m_prevPage, m_firstPage, m_lastPage, m_sidebar,
                       m_twoPage, m_bookmark})
        a->setEnabled(has);
    m_save->setEnabled(pdf && t->hasUnsavedWork());
    m_saveAs->setEnabled(pdf);
    m_undo->setEnabled(pdf && t->document()->canUndo());
    m_redo->setEnabled(pdf && t->document()->canRedo());
    m_goBack->setEnabled(has && t->view()->canGoBack());
    m_goForward->setEnabled(has && t->view()->canGoForward());
    m_exportAnnots->setEnabled(pdf);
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
    m_permanentStatus->setText(has && !pdf ? tr("Read-only format") : QString());
    if (has && !pdf && toolNeedsPdf(currentTool())) setTool(ToolMode::Select);
}

void MainWindow::updatePageWidgets()
{
    auto* t = currentTab();
    if (!t) {
        m_pageEdit->clear();
        m_pageCount->clear();
        return;
    }
    Document* doc = t->document();
    const int page = t->view()->currentPage();
    if (!m_pageEdit->hasFocus()) m_pageEdit->setText(doc->pageLabel(page));
    // A printed number says little without the page's position in the file.
    if (doc->pageLabel(page) == QString::number(page + 1))
        m_pageCount->setText(tr("of %1").arg(doc->pageCount()));
    else
        m_pageCount->setText(tr("(%1 of %2)").arg(page + 1).arg(doc->pageCount()));
}

void MainWindow::updateZoomWidgets()
{
    auto* t = currentTab();
    if (t) m_twoPage->setChecked(t->view()->twoPage());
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
        QAction* a = m_recentMenu->addAction(escapeAmpersands(QFileInfo(f).fileName()), this,
                                             [this, f] { openFile(f); });
        a->setToolTip(f);
        a->setEnabled(QFileInfo::exists(f));
    }
    if (files.isEmpty()) m_recentMenu->addAction(tr("No recent files"))->setEnabled(false);
    m_recentMenu->addSeparator();
    m_recentMenu->addAction(tr("Clear List"), this, [] { Settings::clearRecentFiles(); });
}

// ---------------------------------------------------------------- tools

ToolMode MainWindow::currentTool() const
{
    return ToolMode(m_toolGroup->checkedAction()->data().toInt());
}

void MainWindow::setTool(ToolMode tool)
{
    m_toolActions.value(int(tool))->setChecked(true);
    if (auto* t = currentTab()) t->view()->setTool(tool);
    updateColorButton();
}

QPixmap MainWindow::colorDot(const QColor& color) const
{
    QPixmap pm(QSize(20, 20) * devicePixelRatioF());
    pm.setDevicePixelRatio(devicePixelRatioF());
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(palette().color(QPalette::WindowText), 1));
    p.setBrush(color);
    p.drawEllipse(QRectF(2.5, 2.5, 15, 15));
    return pm;
}

std::optional<TextStyle> MainWindow::textBoxStyle() const
{
    const auto* t = currentTab();
    return t ? t->view()->annotations()->textStyle() : std::nullopt;
}

bool MainWindow::hasTextOptions() const
{
    return currentTool() == ToolMode::FreeText || textBoxStyle();
}

// The color, font and size controls: those of the open or selected text box,
// otherwise of the current tool.
void MainWindow::updateColorButton()
{
    const ToolMode tool = currentTool();
    const bool text = hasTextOptions();
    const TextStyle style = textBoxStyle().value_or(ToolOptions::instance().textStyle());
    const bool hasColor = text || toolHasColor(tool);
    m_colorButton->setEnabled(hasColor);
    m_colorButton->setIcon(QIcon(colorDot(text       ? style.color
                                          : hasColor ? ToolOptions::instance().color(tool)
                                                     : QColor(Qt::transparent))));
    m_colorButton->setToolTip(text ? tr("Text color") : tr("Annotation color"));
    m_colorButton->setMenu(text ? m_textColorMenu : nullptr);
    m_colorButton->setPopupMode(text ? QToolButton::InstantPopup : QToolButton::DelayedPopup);

    m_fontAction->setVisible(text);
    m_fontBox->setCurrentIndex(m_fontBox->findData(style.font));

    m_widthBox->setEnabled(text || tool == ToolMode::Pen);
    const QSignalBlocker blocker(m_widthBox);
    m_widthBox->setToolTip(text ? tr("Font size") : tr("Pen width"));
    m_widthBox->setRange(text ? 4 : 0.5, text ? 96 : 24);
    m_widthBox->setSingleStep(text ? 1 : 0.5);
    const double value = text ? style.size : ToolOptions::instance().penWidth;
    if (m_widthBox->value() != value) m_widthBox->setValue(value);   // it would rewrite a number being typed

    for (QAction* a : std::as_const(m_formatActions)) a->setVisible(textBoxStyle().has_value());
    updateTextFormatButtons();
    makeRoomInToolBar();
}

void MainWindow::updateTextFormatButtons()
{
    const auto* t = currentTab();
    for (auto it = m_formatActions.cbegin(); it != m_formatActions.cend(); ++it)
        it.value()->setChecked(t && t->view()->annotations()->hasTextFormat(it.key()));
}

// For the open or selected text box, and for new ones.
void MainWindow::changeTextStyle(const std::function<void(TextStyle&)>& change)
{
    TextStyle next = ToolOptions::instance().textStyle();
    change(next);
    ToolOptions::instance().setTextStyle(next);
    Settings::saveToolOptions();
    if (auto style = textBoxStyle()) {
        change(*style);
        currentTab()->view()->annotations()->setTextStyle(*style);
    }
    for (MainWindow* w : g_windows) w->updateColorButton();
}

void MainWindow::setTextColor(const QColor& color)
{
    changeTextStyle([&color](TextStyle& s) { s.color = color; });
    focusTextBox();
}

void MainWindow::focusTextBox()
{
    if (auto* t = currentTab()) t->view()->annotations()->focusEditor();
}

void MainWindow::chooseToolColor()
{
    if (hasTextOptions()) {
        const TextStyle style = textBoxStyle().value_or(ToolOptions::instance().textStyle());
        const QColor c = QColorDialog::getColor(style.color, this, tr("Text Color"));
        if (c.isValid()) setTextColor(c);
        return;
    }
    ToolMode tool = currentTool();
    if (!toolHasColor(tool)) tool = ToolMode::Highlight;
    const QColor c = QColorDialog::getColor(ToolOptions::instance().color(tool), this, tr("Annotation Color"));
    if (!c.isValid()) return;
    ToolOptions::instance().colors[int(tool)] = c;
    Settings::saveToolOptions();
    for (MainWindow* w : g_windows) w->updateColorButton();
}

// ---------------------------------------------------------------- presentation & window

void MainWindow::startPresentation(bool fromCurrent)
{
    auto* t = currentTab();
    if (!t) return;
    t->view()->annotations()->commitTextBox();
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
    // showFullScreen() and showNormal() would forget that the window was maximized.
    setWindowState(windowState() ^ Qt::WindowFullScreen);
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
    // Files that can't be opened get no tab, so `current` isn't a tab index.
    QWidget* selected = nullptr;
    for (int i = 0; i < entries.size(); ++i)
        if (openFile(entries[i].path, entries[i].state) && (!selected || i <= current))
            selected = m_tabs->currentWidget();
    m_tabs->setCurrentWidget(selected);
}

void MainWindow::saveSession()
{
    if (!g_saveSessions) return;
    const auto* active = qobject_cast<MainWindow*>(QApplication::activeWindow());
    QVector<Settings::SessionEntry> entries;
    int current = 0;
    for (MainWindow* w : std::as_const(g_windows)) {
        if (!w->isVisible()) continue;   // closed, waiting for deletion
        for (int i = 0; i < w->m_tabs->count(); ++i) {
            if (i == w->m_tabs->currentIndex() && (!active || w == active)) current = int(entries.size());
            entries.append({w->tabAt(i)->path(), w->tabAt(i)->state()});
        }
    }
    Settings::setSession(entries, current);
}

void MainWindow::setSessionSavingEnabled(bool on) { g_saveSessions = on; }

bool MainWindow::quitAll()
{
    // Ask first, so Cancel leaves every window open, and save the session
    // while all the windows still exist.
    const QList<MainWindow*> all = g_windows;
    for (MainWindow* w : all)
        if (!w->maybeSaveTabs()) return false;
    saveSession();
    g_quitting = true;
    for (MainWindow* w : all) w->close();
    return true;
}

QStringList MainWindow::restartArguments()
{
    // Reopens the saved session, even if the preference for that is off.
    if (g_saveSessions) return {QStringLiteral("--restore-session")};
    QStringList args{QStringLiteral("--new-window")};
    for (const MainWindow* w : std::as_const(g_windows))
        for (int i = 0; i < w->m_tabs->count(); ++i) args << w->tabAt(i)->path();
    return args;
}

bool MainWindow::maybeSaveTabs()
{
    const int current = m_tabs->currentIndex();
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (!tabAt(i)->hasUnsavedWork()) continue;
        m_tabs->setCurrentIndex(i);   // show the document the prompt is about
        if (!tabAt(i)->maybeSave()) return false;
    }
    m_tabs->setCurrentIndex(current);
    return true;
}

void MainWindow::closeEvent(QCloseEvent* e)
{
    if (!g_quitting && !maybeSaveTabs()) {
        e->ignore();
        return;
    }
    for (int i = 0; i < m_tabs->count(); ++i) tabAt(i)->saveState();
    // Without Quit, the last window writes the session. A window closed
    // earlier is gone for good, so its tabs don't belong in it.
    const bool lastWindow = std::none_of(g_windows.cbegin(), g_windows.cend(), [this](MainWindow* w) {
        return w != this && w->isVisible();
    });
    if (!g_quitting && lastWindow) saveSession();
    setWindowState(windowState() & ~Qt::WindowFullScreen);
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
