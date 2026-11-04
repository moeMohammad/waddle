#include "Sidebar.h"

#include "AnnotationPane.h"
#include "app/Settings.h"
#include "mupdf/Document.h"
#include "render/PageCache.h"
#include "render/RenderQueue.h"

#include <QHeaderView>
#include <QListView>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QPointer>
#include <QStandardItemModel>
#include <QTreeView>

#include <cmath>

namespace {
enum { PageRole = Qt::UserRole + 1, PosRole };

void addOutline(QStandardItem* parent, const QVector<OutlineItem>& items)
{
    for (const OutlineItem& o : items) {
        auto* it = new QStandardItem(o.title);
        it->setEditable(false);
        it->setData(o.page, PageRole);
        it->setData(o.pos, PosRole);
        it->setToolTip(o.page >= 0 ? QObject::tr("%1 (page %2)").arg(o.title).arg(o.page + 1) : o.title);
        addOutline(it, o.children);
        parent->appendRow(it);
    }
}
}

// ---------------------------------------------------------------- ThumbnailModel

ThumbnailModel::ThumbnailModel(std::shared_ptr<Document> doc, QWidget* view, QObject* parent)
    : QAbstractListModel(parent), m_doc(std::move(doc)), m_view(view),
      m_generation(std::make_shared<std::atomic<int>>(0))
{
}

ThumbnailModel::~ThumbnailModel()
{
    ++*m_generation;   // queued thumbnails are no longer needed
}

int ThumbnailModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : m_doc->pageCount();
}

double ThumbnailModel::scaleFor(int page) const
{
    const QRectF b = m_doc->pageBounds(page);
    return kWidth * m_view->devicePixelRatioF() / b.width();
}

QVariant ThumbnailModel::data(const QModelIndex& index, int role) const
{
    const int page = index.row();
    if (!index.isValid() || page >= m_doc->pageCount()) return {};
    if (role == Qt::DisplayRole) return m_doc->pageLabel(page);
    if (role == Qt::TextAlignmentRole) return Qt::AlignHCenter;
    if (role != Qt::DecorationRole) return {};

    const QRectF b = m_doc->pageBounds(page);
    const qreal dpr = m_view->devicePixelRatioF();
    const double scale = scaleFor(page);
    const QString key = RenderQueue::key(m_doc.get(), page, scale, 0, m_dark, m_doc->pageVersion(page));
    QImage img = PageCache::instance().get(key);
    if (img.isNull()) {
        RenderQueue::Request r;
        r.doc = m_doc;
        r.page = page;
        r.boundsPt = b;
        r.scale = scale;
        r.dark = m_dark;
        r.version = m_doc->pageVersion(page);
        r.priority = RenderQueue::Thumbnail;
        r.generation = m_generation;
        r.requestGeneration = m_generation->load();
        QPointer<ThumbnailModel> self(const_cast<ThumbnailModel*>(this));
        RenderQueue::instance().request(r, self.data(), [self, page] {
            if (!self || page >= self->rowCount()) return;
            const QModelIndex i = self->index(page);
            emit self->dataChanged(i, i, {Qt::DecorationRole});
        });
        // Placeholder of the right size so the list doesn't jump.
        const QSize sz(int(std::round(b.width() * scale)), int(std::round(b.height() * scale)));
        img = QImage(sz.isEmpty() ? QSize(1, 1) : sz, QImage::Format_RGB32);
        img.fill(m_dark ? QColor(30, 30, 30) : Qt::white);
    }
    QPixmap pm = QPixmap::fromImage(img);
    pm.setDevicePixelRatio(dpr);
    return pm;
}

void ThumbnailModel::setDarkMode(bool on)
{
    if (m_dark == on) return;
    m_dark = on;
    ++*m_generation;
    reset();
}

void ThumbnailModel::reset()
{
    beginResetModel();
    endResetModel();
}

// ---------------------------------------------------------------- Sidebar

Sidebar::Sidebar(std::shared_ptr<Document> doc, QWidget* parent)
    : QTabWidget(parent), m_doc(std::move(doc))
{
    setDocumentMode(true);
    setMinimumWidth(150);

    m_thumbs = new QListView(this);
    m_thumbModel = new ThumbnailModel(m_doc, m_thumbs, this);
    m_thumbs->setModel(m_thumbModel);
    m_thumbs->setViewMode(QListView::IconMode);
    m_thumbs->setFlow(QListView::TopToBottom);
    m_thumbs->setWrapping(false);
    m_thumbs->setMovement(QListView::Static);
    m_thumbs->setResizeMode(QListView::Adjust);
    m_thumbs->setIconSize(QSize(ThumbnailModel::kWidth, ThumbnailModel::kWidth * 3 / 2));
    m_thumbs->setSpacing(6);
    // Uniform sizes: the layout asks only the first item for its size, so we
    // don't trigger a thumbnail render for every page of a long document.
    m_thumbs->setUniformItemSizes(true);
    m_thumbs->setSelectionMode(QAbstractItemView::SingleSelection);
    m_thumbs->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_thumbs->setFrameShape(QFrame::NoFrame);
    addTab(m_thumbs, tr("Pages"));

    m_outline = new QTreeView(this);
    m_outlineModel = new QStandardItemModel(this);
    m_outline->setModel(m_outlineModel);
    m_outline->setHeaderHidden(true);
    m_outline->setFrameShape(QFrame::NoFrame);
    m_outline->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_outline->setUniformRowHeights(true);
    m_outline->setExpandsOnDoubleClick(false);
    addTab(m_outline, tr("Outline"));

    m_bookmarks = new QListWidget(this);
    m_bookmarks->setFrameShape(QFrame::NoFrame);
    m_bookmarks->setContextMenuPolicy(Qt::CustomContextMenu);
    addTab(m_bookmarks, tr("Bookmarks"));
    connect(m_bookmarks, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        const int page = item->data(Qt::UserRole).toInt();
        if (page >= 0) emit pageActivated(page);
    });
    connect(m_bookmarks, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        QListWidgetItem* item = m_bookmarks->itemAt(pos);
        if (!item || item->data(Qt::UserRole).toInt() < 0) return;
        const int page = item->data(Qt::UserRole).toInt();
        QMenu menu(this);
        menu.addAction(tr("Remove Bookmark"), this, [this, page] {
            const QString path = m_doc->path();
            Settings::setBookmarks(path, Settings::toggledBookmark(Settings::bookmarks(path), page));
            reloadBookmarks();
        });
        menu.exec(m_bookmarks->viewport()->mapToGlobal(pos));
    });

    if (m_doc->isPdf()) {
        m_annotations = new AnnotationPane(m_doc, this);
        addTab(m_annotations, tr("Annotations"));
        connect(m_annotations, &AnnotationPane::activated, this, &Sidebar::annotationActivated);
        connect(m_annotations, &AnnotationPane::deleteRequested, this, &Sidebar::annotationDeleteRequested);
        connect(m_annotations, &AnnotationPane::exportRequested, this, &Sidebar::exportAnnotationsRequested);
    }
    reloadOutline();
    reloadBookmarks();

    connect(m_thumbs, &QListView::clicked, this, [this](const QModelIndex& i) {
        if (!m_updatingSelection) emit pageActivated(i.row());
    });
    connect(m_outline, &QTreeView::clicked, this, [this](const QModelIndex& i) {
        const int page = i.data(PageRole).toInt();
        if (page >= 0) emit locationActivated(page, i.data(PosRole).toPointF());
    });
    connect(m_doc.get(), &Document::pageChanged, this, [this](int page) {
        if (page < 0) {
            m_thumbModel->reset();
        } else {
            const QModelIndex i = m_thumbModel->index(page);
            emit m_thumbModel->dataChanged(i, i, {Qt::DecorationRole});
        }
    });
    connect(m_doc.get(), &Document::pageSizesChanged, m_thumbModel, &ThumbnailModel::reset);
    connect(m_doc.get(), &Document::reloaded, this, &Sidebar::reloadOutline);
    connect(m_doc.get(), &Document::reloaded, this, &Sidebar::reloadBookmarks);
}

void Sidebar::reloadBookmarks()
{
    m_bookmarks->clear();
    const QVector<int> pages = Settings::bookmarks(m_doc->path());
    for (int page : pages) {
        if (page >= m_doc->pageCount()) continue;
        auto* item = new QListWidgetItem(tr("Page %1").arg(m_doc->pageLabel(page)), m_bookmarks);
        item->setData(Qt::UserRole, page);
    }
    if (m_bookmarks->count() == 0) {
        auto* item = new QListWidgetItem(tr("Press Ctrl+B to bookmark a page"), m_bookmarks);
        item->setFlags(Qt::NoItemFlags);
        item->setData(Qt::UserRole, -1);
    }
}

void Sidebar::reloadOutline()
{
    m_outlineModel->clear();
    const QVector<OutlineItem> items = m_doc->outline();
    addOutline(m_outlineModel->invisibleRootItem(), items);
    if (items.isEmpty()) {
        auto* it = new QStandardItem(tr("This document has no outline"));
        it->setEnabled(false);
        it->setData(-1, PageRole);
        m_outlineModel->appendRow(it);
    } else if (items.size() < 12) {
        m_outline->expandToDepth(0);
    }
    // Show the outline first when the document has one, unless another list is open.
    if (currentIndex() <= 1) setCurrentIndex(items.isEmpty() ? 0 : 1);
}

void Sidebar::setCurrentPage(int page)
{
    if (page < 0 || page >= m_thumbModel->rowCount()) return;
    m_updatingSelection = true;
    const QModelIndex i = m_thumbModel->index(page);
    m_thumbs->selectionModel()->setCurrentIndex(i, QItemSelectionModel::ClearAndSelect);
    m_thumbs->scrollTo(i);
    m_updatingSelection = false;
}

void Sidebar::setDarkMode(bool on)
{
    m_thumbModel->setDarkMode(on);
}
