#include "DocumentTab.h"

#include "DocumentView.h"
#include "SearchBar.h"
#include "Sidebar.h"
#include "mupdf/Document.h"
#include "print/DocumentPrinter.h"
#include "render/PageCache.h"
#include "tools/AnnotationController.h"
#include "tools/AnnotationExport.h"

#include <QApplication>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QInputDialog>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QSplitter>
#include <QTimer>
#include <QVBoxLayout>

DocumentTab* DocumentTab::open(const QString& path, QWidget* parent)
{
    std::shared_ptr<Document> doc;
    try {
        doc = Document::open(path);
        if (doc->needsPassword()) {
            QString prompt = tr("“%1” is protected. Enter the password:").arg(QFileInfo(path).fileName());
            for (;;) {
                bool ok = false;
                const QString pw = QInputDialog::getText(parent, tr("Password Required"), prompt,
                                                         QLineEdit::Password, QString(), &ok);
                if (!ok) return nullptr;
                if (doc->authenticate(pw)) break;
                prompt = tr("Wrong password. Try again:");
            }
        }
        doc->finishOpen();
    } catch (const std::exception& e) {
        QMessageBox::warning(parent, tr("Cannot Open File"),
                             tr("“%1” could not be opened.\n\n%2").arg(QFileInfo(path).fileName(),
                                                                       QString::fromUtf8(e.what())));
        return nullptr;
    }
    return new DocumentTab(std::move(doc), parent);
}

DocumentTab::DocumentTab(std::shared_ptr<Document> doc, QWidget* parent)
    : QWidget(parent), m_doc(std::move(doc))
{
    auto* splitter = new QSplitter(Qt::Horizontal, this);
    m_sidebar = new Sidebar(m_doc, splitter);

    auto* right = new QWidget(splitter);
    auto* rlayout = new QVBoxLayout(right);
    rlayout->setContentsMargins(0, 0, 0, 0);
    rlayout->setSpacing(0);
    m_searchBar = new SearchBar(right);
    m_searchBar->hide();
    m_view = new DocumentView(m_doc, right);
    rlayout->addWidget(m_searchBar);
    rlayout->addWidget(m_view);

    splitter->addWidget(m_sidebar);
    splitter->addWidget(right);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({230, 900});
    splitter->setCollapsible(1, false);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(splitter);

    m_searchBar->setController(m_view->search(), [this] { return m_view->currentPage(); });
    connect(m_searchBar, &SearchBar::closed, m_view, qOverload<>(&QWidget::setFocus));
    connect(m_sidebar, &Sidebar::pageActivated, m_view, &DocumentView::jumpToPage);
    connect(m_sidebar, &Sidebar::locationActivated, m_view, &DocumentView::jumpToLocation);
    connect(m_sidebar, &Sidebar::annotationActivated, m_view, &DocumentView::revealAnnotation);
    connect(m_sidebar, &Sidebar::annotationDeleteRequested, this, [this](int page, int index) {
        m_view->annotations()->clearSelection();
        if (!m_doc->deleteAnnot(page, index))
            emit statusMessage(tr("The annotation could not be deleted: %1").arg(m_doc->lastError()));
    });
    connect(m_sidebar, &Sidebar::exportAnnotationsRequested, this, &DocumentTab::exportAnnotations);
    connect(m_view, &DocumentView::currentPageChanged, m_sidebar, &Sidebar::setCurrentPage);
    connect(m_view, &DocumentView::statusMessage, this, &DocumentTab::statusMessage);
    connect(m_doc.get(), &Document::modifiedChanged, this, &DocumentTab::titleChanged);
    connect(m_view->annotations(), &AnnotationController::textBoxEditingChanged, this, &DocumentTab::titleChanged);

    m_watcher = new QFileSystemWatcher(this);
    m_reloadTimer = new QTimer(this);
    m_reloadTimer->setSingleShot(true);
    m_reloadTimer->setInterval(400);   // the writer may still be busy
    connect(m_watcher, &QFileSystemWatcher::fileChanged, m_reloadTimer, qOverload<>(&QTimer::start));
    connect(m_reloadTimer, &QTimer::timeout, this, &DocumentTab::onFileChanged);
    // The watcher forgets deleted files, and a rebuild can keep one away for
    // a long time (make clean && make), so poll until it is back.
    m_missingTimer = new QTimer(this);
    m_missingTimer->setInterval(1000);
    connect(m_missingTimer, &QTimer::timeout, this, [this] {
        if (!QFileInfo::exists(m_doc->path())) return;
        m_missingTimer->stop();
        onFileChanged();
    });
    watchFile();

    setFocusProxy(m_view);
}

DocumentTab::~DocumentTab()
{
    // The view dies after this destructor and may still commit a text box.
    m_view->annotations()->disconnect(this);
    PageCache::instance().removeDocument(m_doc->uid());
}

QString DocumentTab::path() const { return m_doc->path(); }

QString DocumentTab::displayName() const
{
    return QFileInfo(m_doc->path()).fileName();
}

bool DocumentTab::isModified() const { return m_doc->isModified(); }

bool DocumentTab::hasUnsavedWork() const
{
    return m_doc->isModified() || m_view->annotations()->isEditingTextBox();
}

void DocumentTab::watchFile()
{
    if (!m_watcher->files().isEmpty()) m_watcher->removePaths(m_watcher->files());
    m_watcher->addPath(m_doc->path());
}

void DocumentTab::onFileChanged()
{
    // A reload replaces the pages and annotations, so wait until the user is
    // done with a text box, a drag, a menu or a dialog that may be about them.
    if (m_view->isBusy() || QApplication::activeModalWidget() || QApplication::activePopupWidget()) {
        m_reloadTimer->start();
        return;
    }
    if (!QFileInfo::exists(m_doc->path())) {
        m_missingTimer->start();   // deleted, or being replaced
        return;
    }
    watchFile();
    if (!m_doc->changedOnDisk()) return;   // our own save, for one
    if (m_doc->isModified()) {
        emit statusMessage(tr("The file changed on disk; it was not reloaded because you have unsaved annotations."));
        return;
    }
    // The view, the search and the sidebar follow the document's signals.
    try {
        m_doc->reload();
        emit statusMessage(tr("Reloaded %1").arg(displayName()));
    } catch (const std::exception& e) {
        emit statusMessage(tr("Could not reload: %1").arg(QString::fromUtf8(e.what())));
    }
}

bool DocumentTab::save()
{
    if (!m_doc->isPdf()) {
        QMessageBox::information(this, tr("Save"), tr("Only PDF documents can be saved."));
        return false;
    }
    m_view->annotations()->commitTextBox();
    if (!m_doc->isModified()) return true;   // the text box was empty
    if (m_doc->changedOnDisk()) {
        QMessageBox box(QMessageBox::Warning, tr("File Changed on Disk"),
                        tr("“%1” was changed by another program after you opened it. "
                           "Overwriting it discards those changes.").arg(displayName()),
                        QMessageBox::Cancel, this);
        const auto* overwrite = box.addButton(tr("Overwrite"), QMessageBox::DestructiveRole);
        auto* newFile = box.addButton(tr("Save As…"), QMessageBox::AcceptRole);
        box.setDefaultButton(newFile);
        box.exec();
        if (box.clickedButton() == newFile) return saveAs();
        if (box.clickedButton() != overwrite) return false;
    }
    if (m_doc->saveBreaksSignatures() && !confirmSignatureLoss()) return false;
    try {
        m_doc->save();
    } catch (const std::exception& e) {
        QMessageBox::critical(this, tr("Save Failed"),
                              tr("“%1” could not be saved.\n\n%2").arg(displayName(), QString::fromUtf8(e.what())));
        return false;
    }
    watchFile();
    emit titleChanged();
    emit statusMessage(tr("Saved %1").arg(displayName()));
    return true;
}

bool DocumentTab::saveAs()
{
    if (!m_doc->isPdf()) {
        QMessageBox::information(this, tr("Save As"), tr("Only PDF documents can be saved."));
        return false;
    }
    m_view->annotations()->commitTextBox();
    if (m_doc->hasSignatures() && !confirmSignatureLoss()) return false;
    const QString target = QFileDialog::getSaveFileName(this, tr("Save As"), m_doc->path(), tr("PDF documents (*.pdf)"));
    if (target.isEmpty()) return false;
    const QVector<int> bookmarks = Settings::bookmarks(m_doc->path());
    try {
        m_doc->saveAs(target);
    } catch (const std::exception& e) {
        QMessageBox::critical(this, tr("Save Failed"),
                              tr("The document could not be saved.\n\n%1").arg(QString::fromUtf8(e.what())));
        return false;
    }
    watchFile();
    emit titleChanged();
    Settings::setBookmarks(m_doc->path(), bookmarks);   // the sidebar still shows them
    Settings::addRecentFile(m_doc->path());
    return true;
}

bool DocumentTab::confirmSignatureLoss()
{
    if (m_signatureWarningShown) return true;
    const auto answer = QMessageBox::warning(
        this, tr("This PDF Contains Signature Fields"),
        tr("Saving rewrites the whole file, so any digital signatures will no longer be valid."),
        QMessageBox::Save | QMessageBox::Cancel, QMessageBox::Cancel);
    m_signatureWarningShown = answer == QMessageBox::Save;
    return m_signatureWarningShown;
}

void DocumentTab::toggleBookmark()
{
    const QString file = m_doc->path();
    Settings::setBookmarks(file, Settings::toggledBookmark(Settings::bookmarks(file), m_view->currentPage()));
    m_sidebar->reloadBookmarks();
}

void DocumentTab::exportAnnotations()
{
    m_view->annotations()->commitTextBox();
    const QString base = QFileInfo(m_doc->path()).completeBaseName();
    const QString target = QFileDialog::getSaveFileName(this, tr("Export Annotations"),
                                                        QFileInfo(m_doc->path()).dir().filePath(base + tr(" annotations.md")),
                                                        tr("Markdown (*.md)"));
    if (target.isEmpty()) return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QVector<ListedAnnot> items;
    for (int p = 0; p < m_doc->pageCount(); ++p)
        for (const AnnotInfo& a : m_doc->annotations(p, true)) items.append(ListedAnnot{p, m_doc->pageLabel(p), a});
    QApplication::restoreOverrideCursor();
    QSaveFile f(target);   // keeps the old file if this fails
    f.setDirectWriteFallback(true);   // for a file in a folder that isn't writable
    if (!f.open(QIODevice::WriteOnly) || f.write(annotationsMarkdown(displayName(), items).toUtf8()) < 0 || !f.commit()) {
        QMessageBox::critical(this, tr("Export Failed"), f.errorString());
        return;
    }
    emit statusMessage(tr("Exported %n annotation(s)", nullptr, int(items.size())));
}

void DocumentTab::print()
{
    m_view->annotations()->commitTextBox();
    const QString message = DocumentPrinter::printWithDialog(m_doc, m_view->currentPage(), displayName(), this);
    if (!message.isEmpty()) emit statusMessage(message);
}

bool DocumentTab::maybeSave()
{
    m_view->annotations()->commitTextBox();   // otherwise closing would lose it without a prompt
    if (!m_doc->isModified()) return true;
    const auto answer = QMessageBox::warning(
        this, tr("Unsaved Annotations"),
        tr("“%1” has unsaved annotations. Save them before closing?").arg(displayName()),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    if (answer == QMessageBox::Cancel) return false;
    if (answer == QMessageBox::Save) return save();
    return true;
}

bool DocumentTab::sidebarVisible() const { return !m_sidebar->isHidden(); }

void DocumentTab::setSidebarVisible(bool on) { m_sidebar->setVisible(on); }

void DocumentTab::showSearch() { m_searchBar->activate(); }

void DocumentTab::findNext()
{
    if (!m_searchBar->isVisible()) return showSearch();
    m_searchBar->next();
}

void DocumentTab::findPrevious()
{
    if (!m_searchBar->isVisible()) return showSearch();
    m_searchBar->previous();
}

Settings::FileState DocumentTab::state() const
{
    Settings::FileState s;
    s.valid = true;
    s.page = m_view->currentPage();
    s.zoomMode = int(m_view->zoomMode());
    s.zoom = m_view->zoom();
    s.rotation = m_view->rotation();
    s.sidebarVisible = !m_sidebar->isHidden();
    s.twoPage = m_view->twoPage();
    return s;
}

void DocumentTab::applyState(const Settings::FileState& s)
{
    if (!s.valid) return;
    m_view->setTwoPage(s.twoPage);
    m_view->setRotation(s.rotation);
    if (s.zoomMode == int(DocumentView::ZoomMode::Custom))
        m_view->setZoom(s.zoom);
    else
        m_view->setZoomMode(DocumentView::ZoomMode(s.zoomMode));
    m_view->goToPage(s.page);
    setSidebarVisible(s.sidebarVisible);
}

void DocumentTab::saveState() const
{
    Settings::setFileState(m_doc->path(), state());
}
