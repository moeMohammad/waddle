#include "AnnotationPane.h"

#include "mupdf/Document.h"
#include "tools/AnnotationExport.h"

#include <QCoreApplication>
#include <QListWidget>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QThreadPool>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <numeric>

namespace {
enum { PageRole = Qt::UserRole + 1, IndexRole };
}

AnnotationPane::AnnotationPane(std::shared_ptr<Document> doc, QWidget* parent)
    : QWidget(parent), m_doc(std::move(doc))
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 4);
    m_list = new QListWidget(this);
    m_list->setFrameShape(QFrame::NoFrame);
    m_list->setWordWrap(true);
    m_list->setTextElideMode(Qt::ElideRight);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    layout->addWidget(m_list);
    auto* exportButton = new QPushButton(tr("Export to Markdown…"), this);
    layout->addWidget(exportButton);

    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(300);
    connect(m_timer, &QTimer::timeout, this, &AnnotationPane::refresh);
    connect(m_doc.get(), &Document::pageChanged, this, &AnnotationPane::scheduleRefresh);
    connect(m_doc.get(), &Document::reloaded, this, [this] { scheduleRefresh(-1); });
    connect(exportButton, &QPushButton::clicked, this, &AnnotationPane::exportRequested);
    connect(m_list, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        const int page = item->data(PageRole).toInt();
        if (page >= 0) emit activated(page, item->data(IndexRole).toInt());
    });
    connect(m_list, &QWidget::customContextMenuRequested, this, &AnnotationPane::showContextMenu);
}

AnnotationPane::~AnnotationPane()
{
    cancel();
}

void AnnotationPane::cancel()
{
    if (m_cancel) m_cancel->store(true);
    m_cancel.reset();
    m_scanning = false;
}

void AnnotationPane::showEvent(QShowEvent* e)
{
    QWidget::showEvent(e);
    if (m_allStale || !m_stalePages.isEmpty()) refresh();
}

void AnnotationPane::scheduleRefresh(int page)
{
    if (page < 0) m_allStale = true;
    else m_stalePages.insert(page);
    if (isVisible()) m_timer->start();
}

void AnnotationPane::refresh()
{
    if (!isVisible() || (!m_allStale && m_stalePages.isEmpty())) return;
    const int pages = m_doc->pageCount();
    // An unfinished scan has only filled part of the list, so start again.
    const bool all = m_allStale || m_scanning;
    QVector<int> scan;
    if (all) {
        scan.resize(pages);
        std::iota(scan.begin(), scan.end(), 0);
    } else {
        scan = QVector<int>(m_stalePages.cbegin(), m_stalePages.cend());
        std::sort(scan.begin(), scan.end());
    }
    m_allStale = false;
    m_stalePages.clear();
    cancel();
    if (all) m_list->clear();
    m_scanning = true;
    const quint64 run = ++m_run;
    auto cancelFlag = std::make_shared<std::atomic<bool>>(false);
    m_cancel = cancelFlag;
    std::weak_ptr<Document> weak = m_doc;
    QPointer<AnnotationPane> self(this);
    // Results hop to the UI thread via qApp (always alive); `self` is checked there.
    QThreadPool::globalInstance()->start([weak, self, cancelFlag, scan, all, run] {
        for (int p : scan) {
            if (cancelFlag->load()) return;
            auto doc = weak.lock();
            if (!doc) return;
            // Takes the document mutex for this page only, so rendering continues in between.
            auto annots = doc->annotations(p, true);
            if (all && annots.isEmpty()) continue;   // an edited page may have lost its last one
            QMetaObject::invokeMethod(
                qApp, [self, run, p, annots] { if (self) self->setPage(run, p, annots); },
                Qt::QueuedConnection);
        }
        QMetaObject::invokeMethod(
            qApp, [self, run] { if (self) self->finished(run); }, Qt::QueuedConnection);
    });
}

// Replaces the page's rows. The list is ordered by page.
void AnnotationPane::setPage(quint64 run, int page, const QVector<AnnotInfo>& annots)
{
    if (run != m_run) return;
    const auto pageAt = [this](int row) { return m_list->item(row)->data(PageRole).toInt(); };
    if (m_list->count() == 1 && pageAt(0) < 0) delete m_list->takeItem(0);   // "No annotations"
    int row = m_list->count();
    while (row > 0 && pageAt(row - 1) > page) --row;
    while (row > 0 && pageAt(row - 1) == page) delete m_list->takeItem(--row);
    const QString pageName = m_doc->pageLabel(page);
    for (const AnnotInfo& a : annots) {
        const QString detail = (a.quoted.isEmpty() ? a.contents : a.quoted).simplified();
        QString text = tr("%1, page %2").arg(annotKindName(a.type), pageName);
        if (!detail.isEmpty()) text += QLatin1Char('\n') + detail.left(160);
        auto* item = new QListWidgetItem(text);
        item->setData(PageRole, page);
        item->setData(IndexRole, a.index);
        m_list->insertItem(row++, item);
    }
}

void AnnotationPane::finished(quint64 run)
{
    if (run != m_run) return;
    m_scanning = false;
    if (m_list->count() > 0) return;
    auto* item = new QListWidgetItem(tr("No annotations"), m_list);
    item->setFlags(Qt::NoItemFlags);
    item->setData(PageRole, -1);
}

void AnnotationPane::showContextMenu(const QPoint& pos)
{
    QListWidgetItem* item = m_list->itemAt(pos);
    if (!item || item->data(PageRole).toInt() < 0) return;
    const int page = item->data(PageRole).toInt();
    const int index = item->data(IndexRole).toInt();
    QMenu menu(this);
    menu.addAction(tr("Delete Annotation"), this, [this, page, index] { emit deleteRequested(page, index); });
    menu.exec(m_list->viewport()->mapToGlobal(pos));
}
