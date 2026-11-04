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
    connect(m_doc.get(), &Document::reloaded, this, &AnnotationPane::scheduleRefresh);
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
}

void AnnotationPane::showEvent(QShowEvent* e)
{
    QWidget::showEvent(e);
    if (m_stale) refresh();
}

void AnnotationPane::scheduleRefresh()
{
    m_stale = true;
    if (isVisible()) m_timer->start();
}

void AnnotationPane::refresh()
{
    if (!isVisible()) return;
    m_stale = false;
    cancel();
    m_list->clear();
    const quint64 run = ++m_run;
    auto cancelFlag = std::make_shared<std::atomic<bool>>(false);
    m_cancel = cancelFlag;
    std::weak_ptr<Document> weak = m_doc;
    QPointer<AnnotationPane> self(this);
    const int pages = m_doc->pageCount();
    // Results hop to the UI thread via qApp (always alive); `self` is checked there.
    QThreadPool::globalInstance()->start([weak, self, cancelFlag, pages, run] {
        for (int p = 0; p < pages; ++p) {
            if (cancelFlag->load()) return;
            auto doc = weak.lock();
            if (!doc) return;
            // Takes the document mutex for this page only, so rendering continues in between.
            auto annots = doc->annotations(p, true);
            if (annots.isEmpty()) continue;
            QMetaObject::invokeMethod(
                qApp, [self, run, p, annots] { if (self) self->addPage(run, p, annots); },
                Qt::QueuedConnection);
        }
        QMetaObject::invokeMethod(
            qApp, [self, run] { if (self) self->finished(run); }, Qt::QueuedConnection);
    });
}

void AnnotationPane::addPage(quint64 run, int page, const QVector<AnnotInfo>& annots)
{
    if (run != m_run) return;
    const QString pageName = m_doc->pageLabel(page);
    for (const AnnotInfo& a : annots) {
        const QString detail = (a.quoted.isEmpty() ? a.contents : a.quoted).simplified();
        QString text = tr("%1, page %2").arg(annotKindName(a.type), pageName);
        if (!detail.isEmpty()) text += QLatin1Char('\n') + detail.left(160);
        auto* item = new QListWidgetItem(text, m_list);
        item->setData(PageRole, page);
        item->setData(IndexRole, a.index);
    }
}

void AnnotationPane::finished(quint64 run)
{
    if (run != m_run || m_list->count() > 0) return;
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
