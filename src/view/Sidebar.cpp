#include "Sidebar.h"

#include "AnnotationPane.h"
#include "app/Settings.h"
#include "mupdf/Document.h"
#include "render/PageCache.h"
#include "render/RenderQueue.h"

#include <QListView>
#include <QListWidget>
#include <QHash>
#include <QMenu>
#include <QScrollBar>
#include <QStandardItemModel>
#include <QStyledItemDelegate>
#include <QTreeView>

#include <algorithm>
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
        addOutline(it, o.children);
        parent->appendRow(it);
    }
}

// Calls `f` with every entry, and a key that stays the same when the outline is read again.
template <typename F>
void eachOutlineEntry(const QAbstractItemModel* model, const F& f, const QModelIndex& parent = {}, const QString& path = {})
{
    QHash<QString, int> seen;   // sections can have the same title
    for (int row = 0; row < model->rowCount(parent); ++row) {
        const QModelIndex i = model->index(row, 0, parent);
        const QString title = i.data().toString();
        const QString key = QStringLiteral("%1%2\n%3\n").arg(path, title, QString::number(seen[title]++));
        f(i, key);
        eachOutlineEntry(model, f, i, key);
    }
}

// Makes the tooltips when they're shown: a long document's page labels arrive late.
class OutlineModel : public QStandardItemModel {
public:
    OutlineModel(std::shared_ptr<Document> doc, QObject* parent) : QStandardItemModel(parent), m_doc(std::move(doc)) {}
    QVariant data(const QModelIndex& index, int role) const override
    {
        if (role != Qt::ToolTipRole) return QStandardItemModel::data(index, role);
        const int page = index.data(PageRole).toInt();
        const QString title = index.data().toString();
        return page >= 0 ? Sidebar::tr("%1 (page %2)").arg(title, m_doc->pageLabel(page)) : title;
    }

private:
    std::shared_ptr<Document> m_doc;
};

// The list asks for one size and uses it for every page, so it has to fit the biggest.
class ThumbnailDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        const QSize image = index.data(Qt::DecorationRole).value<QPixmap>().deviceIndependentSize().toSize();
        const int tallest = static_cast<const ThumbnailModel*>(index.model())->tallest();
        return QStyledItemDelegate::sizeHint(option, index) - image + QSize(ThumbnailModel::kWidth, tallest);
    }
};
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

QVariant ThumbnailModel::data(const QModelIndex& index, int role) const
{
    const int page = index.row();
    if (!index.isValid() || page >= m_doc->pageCount()) return {};
    if (role == Qt::DisplayRole) return m_doc->pageLabel(page);
    if (role == Qt::TextAlignmentRole) return Qt::AlignHCenter;
    if (role != Qt::DecorationRole) return {};

    const QRectF b = m_doc->pageBounds(page);
    const qreal dpr = m_view->devicePixelRatioF();
    const double scale = this->scale(page) * dpr;
    const QString key = RenderQueue::key(m_doc.get(), page, scale, 0, false, m_doc->pageVersion(page));
    QImage img = PageCache::instance().get(key);
    if (img.isNull()) {
        RenderQueue::Request r;
        r.doc = m_doc;
        r.page = page;
        r.boundsPt = b;
        r.scale = scale;
        r.version = m_doc->pageVersion(page);
        r.priority = RenderQueue::Thumbnail;
        r.generation = m_generation;
        r.requestGeneration = m_generation->load();
        auto* self = const_cast<ThumbnailModel*>(this);
        RenderQueue::instance().request(r, self, [self, page] {
            if (page >= self->rowCount()) return;
            const QModelIndex i = self->index(page);
            emit self->dataChanged(i, i, {Qt::DecorationRole});
        });
        // After an edit, the picture from before it, or the thumbnail would blink.
        const QSize sz = RenderQueue::pagePixelSize(b, scale, 0);
        quint64 version = 0;
        img = RenderQueue::newest(r, &version);
        if (img.size() != sz) {   // a blank one of the right size, so the list doesn't jump
            img = QImage(sz.isEmpty() ? QSize(1, 1) : sz, QImage::Format_RGB32);
            img.fill(Qt::white);
        }
    }
    QPixmap pm = QPixmap::fromImage(img);
    pm.setDevicePixelRatio(dpr);
    return pm;
}

double ThumbnailModel::scale(int page) const
{
    const QRectF b = m_doc->pageBounds(page);
    return std::min(kWidth / b.width(), kMaxHeight / b.height());
}

int ThumbnailModel::tallest() const
{
    double height = 0;
    for (int page = 0; page < m_doc->pageCount(); ++page)
        height = std::max(height, m_doc->pageBounds(page).height() * scale(page));
    return int(std::ceil(height)) + 1;   // images are rounded to whole pixels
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
    m_thumbs->setSpacing(6);
    m_thumbs->setItemDelegate(new ThumbnailDelegate(m_thumbs));
    // Uniform sizes: the layout asks only the last item for its size, so we
    // don't trigger a thumbnail render for every page of a long document.
    m_thumbs->setUniformItemSizes(true);
    m_thumbs->setSelectionMode(QAbstractItemView::SingleSelection);
    m_thumbs->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_thumbs->setFrameShape(QFrame::NoFrame);
    addTab(m_thumbs, tr("Pages"));

    m_outline = new QTreeView(this);
    m_outlineModel = new OutlineModel(m_doc, this);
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
        auto* annotations = new AnnotationPane(m_doc, this);
        addTab(annotations, tr("Annotations"));
        connect(annotations, &AnnotationPane::activated, this, &Sidebar::annotationActivated);
        connect(annotations, &AnnotationPane::deleteRequested, this, &Sidebar::annotationDeleteRequested);
        connect(annotations, &AnnotationPane::exportRequested, this, &Sidebar::exportAnnotationsRequested);
    }
    if (reloadOutline()) setCurrentIndex(1);
    reloadBookmarks();

    connect(m_thumbs, &QListView::clicked, this, [this](const QModelIndex& i) { emit pageActivated(i.row()); });
    connect(m_outline, &QTreeView::clicked, this, [this](const QModelIndex& i) {
        const int page = i.data(PageRole).toInt();
        if (page >= 0) emit locationActivated(page, i.data(PosRole).toPointF());
    });
    connect(m_doc.get(), &Document::pageChanged, this, [this](int page) {
        const int first = std::max(page, 0), last = page < 0 ? m_doc->pageCount() - 1 : page;
        emit m_thumbModel->dataChanged(m_thumbModel->index(first), m_thumbModel->index(last), {Qt::DecorationRole});
    });
    connect(m_doc.get(), &Document::pageSizesChanged, this, [this] {
        m_thumbModel->reset();
        setCurrentPage(m_currentPage);   // a reset drops the selection
    });
    connect(m_doc.get(), &Document::reloaded, this, &Sidebar::reloadOutline);
    // Also when a long document's labels arrive, which are in the bookmarks' names.
    connect(m_doc.get(), &Document::pageSizesChanged, this, &Sidebar::reloadBookmarks);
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

bool Sidebar::reloadOutline()
{
    // After a reload the user finds it as it was.
    QHash<QString, bool> expanded;
    QString current;
    const int scrolled = m_outline->verticalScrollBar()->value();
    eachOutlineEntry(m_outlineModel, [&](const QModelIndex& i, const QString& key) {
        if (m_outlineModel->hasChildren(i)) expanded.insert(key, m_outline->isExpanded(i));
        if (i == m_outline->currentIndex()) current = key;
    });

    m_outlineModel->clear();
    const QVector<OutlineItem> items = m_doc->outline();
    addOutline(m_outlineModel->invisibleRootItem(), items);
    if (items.isEmpty()) {
        auto* it = new QStandardItem(tr("This document has no outline"));
        it->setEnabled(false);
        it->setData(-1, PageRole);
        m_outlineModel->appendRow(it);
    }
    const bool isShort = items.size() < 12;
    eachOutlineEntry(m_outlineModel, [&](const QModelIndex& i, const QString& key) {
        if (expanded.value(key, isShort && !i.parent().isValid())) m_outline->expand(i);
        if (key == current) m_outline->setCurrentIndex(i);
    });
    m_outline->doItemsLayout();   // or there is nothing to scroll yet
    m_outline->verticalScrollBar()->setValue(scrolled);
    return !items.isEmpty();
}

void Sidebar::setCurrentPage(int page)
{
    m_currentPage = page;
    const QModelIndex i = m_thumbModel->index(page);
    m_thumbs->selectionModel()->setCurrentIndex(i, QItemSelectionModel::ClearAndSelect);
    m_thumbs->scrollTo(i);
}
