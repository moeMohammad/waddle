#include "Document.h"

#include "MuContext.h"
#include "MuError.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QThreadPool>
#include <QtDebug>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <vector>

namespace {

constexpr int kMaxCachedLists = 48;
constexpr int kMaxCachedTexts = 16;

inline fz_point toFz(QPointF p) { return fz_make_point(float(p.x()), float(p.y())); }
inline QPointF toQ(fz_point p) { return {p.x, p.y}; }
inline QRectF toQ(fz_rect r) { return QRectF(QPointF(r.x0, r.y0), QPointF(r.x1, r.y1)); }
inline fz_rect toFz(const QRectF& r)
{
    return fz_make_rect(float(r.left()), float(r.top()), float(r.right()), float(r.bottom()));
}
inline QuadF toQ(const fz_quad& q) { return {toQ(q.ul), toQ(q.ur), toQ(q.ll), toQ(q.lr)}; }
inline fz_quad toFz(const QuadF& q)
{
    fz_quad r;
    r.ul = toFz(q.ul);
    r.ur = toFz(q.ur);
    r.ll = toFz(q.ll);
    r.lr = toFz(q.lr);
    return r;
}
inline void colorToFloats(const QColor& c, float out[3])
{
    out[0] = float(c.redF());
    out[1] = float(c.greenF());
    out[2] = float(c.blueF());
}

QRectF boundPage(fz_context* ctx, fz_document* doc, int i)
{
    fz_page* volatile page = nullptr;
    fz_rect r = fz_empty_rect;
    fz_try(ctx)
    {
        page = fz_load_page(ctx, doc, i);
        r = fz_bound_page(ctx, page);
    }
    fz_always(ctx) { fz_drop_page(ctx, page); }
    fz_catch(ctx) { r = fz_empty_rect; }
    if (fz_is_empty_rect(r) || r.x1 - r.x0 < 1 || r.y1 - r.y0 < 1)
        r = fz_make_rect(0, 0, 612, 792);   // US Letter as a fallback for broken pages
    return toQ(r);
}

pdf_annot* nthAnnot(fz_context* ctx, pdf_page* pp, int idx)
{
    int i = 0;
    for (pdf_annot* a = pdf_first_annot(ctx, pp); a; a = pdf_next_annot(ctx, a), ++i)
        if (i == idx) return a;
    return nullptr;
}

bool isUserAnnot(int type)
{
    return type != PDF_ANNOT_POPUP && type != PDF_ANNOT_LINK && type != PDF_ANNOT_WIDGET;
}

bool isMovable(int type)
{
    switch (type) {
    case PDF_ANNOT_TEXT: case PDF_ANNOT_FREE_TEXT: case PDF_ANNOT_INK:
    case PDF_ANNOT_HIGHLIGHT: case PDF_ANNOT_UNDERLINE: case PDF_ANNOT_SQUIGGLY:
    case PDF_ANNOT_STRIKE_OUT: case PDF_ANNOT_SQUARE: case PDF_ANNOT_CIRCLE:
    case PDF_ANNOT_STAMP: case PDF_ANNOT_CARET: case PDF_ANNOT_FILE_ATTACHMENT:
        return true;
    default:
        return false;
    }
}

double segmentDistance(fz_point p, fz_point a, fz_point b)
{
    const double dx = b.x - a.x, dy = b.y - a.y;
    const double len2 = dx * dx + dy * dy;
    double t = len2 > 0 ? ((p.x - a.x) * dx + (p.y - a.y) * dy) / len2 : 0;
    t = std::clamp(t, 0.0, 1.0);
    const double cx = a.x + t * dx - p.x, cy = a.y + t * dy - p.y;
    return std::sqrt(cx * cx + cy * cy);
}

// Plain-C hit test (no C++ objects) so it can run inside fz_try.
bool annotHit(fz_context* ctx, pdf_annot* a, fz_point pt, float tol)
{
    if (pdf_annot_has_ink_list(ctx, a)) {
        float w = pdf_annot_border_width(ctx, a);
        double limit = tol + w / 2;
        int n = pdf_annot_ink_list_count(ctx, a);
        for (int i = 0; i < n; ++i) {
            int m = pdf_annot_ink_list_stroke_count(ctx, a, i);
            if (m == 1 && segmentDistance(pt, pdf_annot_ink_list_stroke_vertex(ctx, a, i, 0),
                                          pdf_annot_ink_list_stroke_vertex(ctx, a, i, 0)) <= limit)
                return true;
            for (int k = 1; k < m; ++k)
                if (segmentDistance(pt, pdf_annot_ink_list_stroke_vertex(ctx, a, i, k - 1),
                                    pdf_annot_ink_list_stroke_vertex(ctx, a, i, k)) <= limit)
                    return true;
        }
        return false;
    }
    if (pdf_annot_has_quad_points(ctx, a)) {
        int n = pdf_annot_quad_point_count(ctx, a);
        for (int i = 0; i < n; ++i) {
            fz_rect r = fz_rect_from_quad(pdf_annot_quad_point(ctx, a, i));
            r = fz_expand_rect(r, tol);
            if (fz_is_point_inside_rect(pt, r)) return true;
        }
        return false;
    }
    fz_rect r = fz_expand_rect(pdf_bound_annot(ctx, a), tol);
    return fz_is_point_inside_rect(pt, r);
}

} // namespace

Document::~Document()
{
    fz_context* ctx = MuContext::get();
    std::lock_guard lk(m_mutex);
    closeLocked(ctx);
}

std::shared_ptr<Document> Document::open(const QString& path)
{
    // deleteLater: the last reference may be dropped on a worker thread.
    static std::atomic<quint64> nextUid{1};
    std::shared_ptr<Document> d(new Document, [](Document* p) { p->deleteLater(); });
    d->m_uid = nextUid++;
    d->m_path = QFileInfo(path).absoluteFilePath();
    fz_context* ctx = MuContext::get();
    std::lock_guard lk(d->m_mutex);
    d->openLocked(ctx);
    return d;
}

void Document::openLocked(fz_context* ctx)
{
    const QByteArray p = QFile::encodeName(m_path);
    fz_document* volatile doc = nullptr;
    MU_TRY(ctx, doc = fz_open_document(ctx, p.constData()));
    m_doc = doc;
    if (m_ready) {
        // Reopening (after a full save or a reload): unlock again with the
        // password the user gave the first time.
        volatile int ok = 1;
        MU_TRY(ctx, if (fz_needs_password(ctx, m_doc)) ok = fz_authenticate_password(ctx, m_doc, m_password.constData()));
        if (!ok) {
            fz_drop_document(ctx, m_doc);
            m_doc = nullptr;
            throw MuError("The password for this document is no longer valid");
        }
    }
    m_pdf = pdf_specifics(ctx, m_doc);   // nullptr for EPUB, XPS, CBZ, images…
    m_usedUndo = false;
    if (m_pdf && m_ready) MU_TRY(ctx, pdf_enable_journal(ctx, m_pdf));
}

void Document::closeLocked(fz_context* ctx)
{
    dropCachesLocked(ctx);
    if (m_doc) fz_drop_document(ctx, m_doc);
    m_doc = nullptr;
    m_pdf = nullptr;
}

void Document::dropCachesLocked(fz_context* ctx)
{
    for (fz_display_list* l : std::as_const(m_lists)) fz_drop_display_list(ctx, l);
    for (fz_stext_page* t : std::as_const(m_texts)) fz_drop_stext_page(ctx, t);
    m_lists.clear();
    m_listOrder.clear();
    m_texts.clear();
    m_textOrder.clear();
    m_links.clear();
}

bool Document::needsPassword()
{
    fz_context* ctx = MuContext::get();
    std::lock_guard lk(m_mutex);
    volatile int needs = 0;
    MU_TRY(ctx, needs = fz_needs_password(ctx, m_doc));
    return needs;
}

bool Document::authenticate(const QString& password)
{
    fz_context* ctx = MuContext::get();
    std::lock_guard lk(m_mutex);
    const QByteArray pw = password.toUtf8();
    volatile int ok = 0;
    MU_TRY(ctx, ok = fz_authenticate_password(ctx, m_doc, pw.constData()));
    if (ok) m_password = pw;
    return ok;
}

void Document::finishOpen()
{
    fz_context* ctx = MuContext::get();
    {
        std::lock_guard lk(m_mutex);
        if (m_pdf) MU_TRY(ctx, pdf_enable_journal(ctx, m_pdf));   // enables undo/redo
        m_ready = true;
    }
    measurePages();
}

void Document::measurePages()
{
    fz_context* ctx = MuContext::get();
    volatile int n = 0;
    QRectF first;
    {
        std::lock_guard lk(m_mutex);
        MU_TRY(ctx, n = fz_count_pages(ctx, m_doc));
        if (n <= 0) throw MuError("The document has no pages");
        first = boundPage(ctx, m_doc, 0);
    }
    const int count = n;
    m_versions = QVector<quint64>(count, 1);
    const quint64 gen = ++m_measureGeneration;

    if (count <= 300) {
        QVector<QRectF> b(count);
        b[0] = first;
        std::lock_guard lk(m_mutex);
        for (int i = 1; i < count; ++i) b[i] = boundPage(ctx, m_doc, i);
        m_bounds = b;
        return;
    }

    // Big document: assume every page matches page 0 until the background
    // pass has measured them all, then relayout once.
    m_bounds = QVector<QRectF>(count, first);
    std::weak_ptr<Document> weak = weak_from_this();
    QPointer<Document> self(this);
    QThreadPool::globalInstance()->start([weak, self, count, gen] {
        QVector<QRectF> b(count);
        for (int i = 0; i < count; ++i) {
            auto d = weak.lock();
            if (!d) return;
            fz_context* c = MuContext::get();
            std::lock_guard lk(d->m_mutex);
            if (!d->m_doc) return;
            b[i] = boundPage(c, d->m_doc, i);
        }
        QMetaObject::invokeMethod(
            qApp,   // always alive; `self` is checked on the UI thread
            [self, b, gen] {
                if (!self || self->m_measureGeneration != gen || self->m_bounds.size() != b.size()) return;
                self->m_bounds = b;
                emit self->pageSizesChanged();
            },
            Qt::QueuedConnection);
    });
}

QString Document::title()
{
    fz_context* ctx = MuContext::get();
    std::lock_guard lk(m_mutex);
    char buf[512];
    volatile int len = -1;
    fz_try(ctx) { len = fz_lookup_metadata(ctx, m_doc, FZ_META_INFO_TITLE, buf, sizeof buf); }
    fz_catch(ctx) { len = -1; }
    if (len <= 0) return {};
    return QString::fromUtf8(buf).trimmed();
}

QRectF Document::pageBounds(int page) const
{
    if (page < 0 || page >= m_bounds.size()) return QRectF(0, 0, 612, 792);
    return m_bounds[page];
}

quint64 Document::pageVersion(int page) const
{
    return (page >= 0 && page < m_versions.size()) ? m_versions[page] : 0;
}

fz_display_list* Document::displayList(int page)
{
    fz_context* ctx = MuContext::get();
    std::lock_guard lk(m_mutex);
    if (!m_doc) return nullptr;
    if (auto it = m_lists.constFind(page); it != m_lists.constEnd()) {
        m_listOrder.removeOne(page);
        m_listOrder.append(page);
        return fz_keep_display_list(ctx, it.value());
    }
    fz_page* volatile p = nullptr;
    fz_display_list* volatile list = nullptr;
    fz_try(ctx)
    {
        p = fz_load_page(ctx, m_doc, page);
        list = fz_new_display_list_from_page(ctx, p);
    }
    fz_always(ctx) { fz_drop_page(ctx, p); }
    fz_catch(ctx)
    {
        qWarning("Cannot load page %d: %s", page + 1, fz_caught_message(ctx));
        list = nullptr;
    }
    if (!list) return nullptr;
    m_lists.insert(page, static_cast<fz_display_list*>(list));
    m_listOrder.append(page);
    while (m_listOrder.size() > kMaxCachedLists) {
        const int old = m_listOrder.takeFirst();
        fz_drop_display_list(ctx, m_lists.take(old));
    }
    return fz_keep_display_list(ctx, list);
}

fz_stext_page* Document::textPageLocked(fz_context* ctx, int page)
{
    if (!m_doc) return nullptr;
    if (auto it = m_texts.constFind(page); it != m_texts.constEnd()) {
        m_textOrder.removeOne(page);
        m_textOrder.append(page);
        return it.value();
    }
    fz_page* volatile p = nullptr;
    fz_stext_page* volatile st = nullptr;
    fz_stext_options opts{};
    opts.flags = FZ_STEXT_PRESERVE_WHITESPACE;
    fz_try(ctx)
    {
        p = fz_load_page(ctx, m_doc, page);
        st = fz_new_stext_page_from_page(ctx, p, &opts);
    }
    fz_always(ctx) { fz_drop_page(ctx, p); }
    fz_catch(ctx) { st = nullptr; }
    if (!st) return nullptr;
    m_texts.insert(page, static_cast<fz_stext_page*>(st));
    m_textOrder.append(page);
    while (m_textOrder.size() > kMaxCachedTexts) {
        const int old = m_textOrder.takeFirst();
        fz_drop_stext_page(ctx, m_texts.take(old));
    }
    return st;
}

QVector<QuadF> Document::highlightSelection(int page, QPointF a, QPointF b)
{
    fz_context* ctx = MuContext::get();
    std::lock_guard lk(m_mutex);
    fz_stext_page* st = textPageLocked(ctx, page);
    if (!st) return {};
    std::vector<fz_quad> quads(1000);
    volatile int n = 0;
    fz_try(ctx) { n = fz_highlight_selection(ctx, st, toFz(a), toFz(b), quads.data(), int(quads.size())); }
    fz_catch(ctx) { n = 0; }
    QVector<QuadF> out;
    out.reserve(n);
    for (int i = 0; i < n; ++i) out.append(toQ(quads[i]));
    return out;
}

QString Document::copySelection(int page, QPointF a, QPointF b)
{
    fz_context* ctx = MuContext::get();
    std::lock_guard lk(m_mutex);
    fz_stext_page* st = textPageLocked(ctx, page);
    if (!st) return {};
    char* volatile s = nullptr;
    fz_try(ctx) { s = fz_copy_selection(ctx, st, toFz(a), toFz(b), 0); }
    fz_catch(ctx) { s = nullptr; }
    if (!s) return {};
    QString out = QString::fromUtf8(s);
    fz_free(ctx, s);
    return out;
}

void Document::snapSelection(int page, QPointF& a, QPointF& b, int mode)
{
    fz_context* ctx = MuContext::get();
    std::lock_guard lk(m_mutex);
    fz_stext_page* st = textPageLocked(ctx, page);
    if (!st) return;
    fz_point fa = toFz(a), fb = toFz(b);
    fz_try(ctx) { fz_snap_selection(ctx, st, &fa, &fb, mode); }
    fz_catch(ctx) { return; }
    a = toQ(fa);
    b = toQ(fb);
}

QVector<QVector<QuadF>> Document::search(int page, const QString& needle)
{
    fz_context* ctx = MuContext::get();
    const QByteArray n8 = needle.toUtf8();
    std::vector<fz_quad> hits(512);
    std::vector<int> marks(512);
    volatile int n = 0;
    {
        std::lock_guard lk(m_mutex);
        if (!m_doc) return {};
        fz_stext_page* st = textPageLocked(ctx, page);
        if (!st) return {};
        fz_try(ctx) { n = fz_search_stext_page(ctx, st, n8.constData(), marks.data(), hits.data(), int(hits.size())); }
        fz_catch(ctx) { n = 0; }
    }
    QVector<QVector<QuadF>> out;
    for (int i = 0; i < n; ++i) {
        if (marks[i] || out.isEmpty()) out.append(QVector<QuadF>());   // marks[i] != 0 starts a new match
        out.last().append(toQ(hits[i]));
    }
    return out;
}

QVector<LinkInfo> Document::links(int page)
{
    fz_context* ctx = MuContext::get();
    std::lock_guard lk(m_mutex);
    if (!m_doc) return {};
    if (auto it = m_links.constFind(page); it != m_links.constEnd()) return it.value();
    fz_page* volatile p = nullptr;
    fz_link* volatile links = nullptr;
    fz_try(ctx)
    {
        p = fz_load_page(ctx, m_doc, page);
        links = fz_load_links(ctx, p);
    }
    fz_catch(ctx) { links = nullptr; }
    QVector<LinkInfo> out;
    for (fz_link* l = links; l; l = l->next)
        if (l->uri) out.append({toQ(l->rect), QString::fromUtf8(l->uri)});
    fz_drop_link(ctx, links);
    fz_drop_page(ctx, p);
    m_links.insert(page, out);
    return out;
}

bool Document::resolveLink(const QString& uri, int* page, QPointF* pos)
{
    fz_context* ctx = MuContext::get();
    std::lock_guard lk(m_mutex);
    if (!m_doc) return false;
    const QByteArray u = uri.toUtf8();
    float x = NAN, y = NAN;
    volatile int pg = -1;
    fz_try(ctx)
    {
        fz_location loc = fz_resolve_link(ctx, m_doc, u.constData(), &x, &y);
        pg = loc.page < 0 ? -1 : fz_page_number_from_location(ctx, m_doc, loc);
    }
    fz_catch(ctx) { pg = -1; }
    if (pg < 0) return false;
    *page = pg;
    *pos = QPointF(x, y);
    return true;
}

namespace {
int pageNumberOf(fz_context* ctx, fz_document* doc, fz_location loc)
{
    volatile int n = -1;
    fz_try(ctx) { n = loc.page < 0 ? -1 : fz_page_number_from_location(ctx, doc, loc); }
    fz_catch(ctx) { n = -1; }
    return n;
}

void convertOutline(fz_context* ctx, fz_document* doc, fz_outline* o, QVector<OutlineItem>& out)
{
    for (; o; o = o->next) {
        OutlineItem item;
        item.title = QString::fromUtf8(o->title ? o->title : "").simplified();
        item.page = pageNumberOf(ctx, doc, o->page);
        item.pos = QPointF(o->x, o->y);
        convertOutline(ctx, doc, o->down, item.children);
        out.append(std::move(item));
    }
}
}

QVector<OutlineItem> Document::outline()
{
    fz_context* ctx = MuContext::get();
    std::lock_guard lk(m_mutex);
    if (!m_doc) return {};
    fz_outline* volatile o = nullptr;
    fz_try(ctx) { o = fz_load_outline(ctx, m_doc); }
    fz_catch(ctx) { o = nullptr; }
    QVector<OutlineItem> out;
    convertOutline(ctx, m_doc, o, out);
    fz_drop_outline(ctx, o);
    return out;
}

bool Document::canUndo()
{
    if (!m_pdf) return false;
    fz_context* ctx = MuContext::get();
    std::lock_guard lk(m_mutex);
    volatile int r = 0;
    fz_try(ctx) { r = pdf_can_undo(ctx, m_pdf); }
    fz_catch(ctx) { r = 0; }
    return r;
}

bool Document::canRedo()
{
    if (!m_pdf) return false;
    fz_context* ctx = MuContext::get();
    std::lock_guard lk(m_mutex);
    volatile int r = 0;
    fz_try(ctx) { r = pdf_can_redo(ctx, m_pdf); }
    fz_catch(ctx) { r = 0; }
    return r;
}

void Document::undo()
{
    if (!m_pdf) return;
    fz_context* ctx = MuContext::get();
    {
        std::lock_guard lk(m_mutex);
        m_usedUndo = true;
        fz_try(ctx) { pdf_undo(ctx, m_pdf); }
        fz_catch(ctx) { qWarning("Undo failed: %s", fz_caught_message(ctx)); }
        dropCachesLocked(ctx);   // we don't know which page changed
    }
    for (auto& v : m_versions) ++v;
    setModified(true);
    emit pageChanged(-1);
    emit undoStateChanged();
}

void Document::redo()
{
    if (!m_pdf) return;
    fz_context* ctx = MuContext::get();
    {
        std::lock_guard lk(m_mutex);
        m_usedUndo = true;
        fz_try(ctx) { pdf_redo(ctx, m_pdf); }
        fz_catch(ctx) { qWarning("Redo failed: %s", fz_caught_message(ctx)); }
        dropCachesLocked(ctx);
    }
    for (auto& v : m_versions) ++v;
    setModified(true);
    emit pageChanged(-1);
    emit undoStateChanged();
}

bool Document::edit(int pageNo, const char* opName, const std::function<void(fz_context*, pdf_page*)>& fn)
{
    if (!m_pdf) return false;
    fz_context* ctx = MuContext::get();
    char err[512] = {0};
    volatile bool ok = true;
    {
        std::lock_guard lk(m_mutex);
        fz_page* volatile fp = nullptr;
        volatile int began = 0;
        fz_try(ctx)
        {
            pdf_begin_operation(ctx, m_pdf, opName);   // one undo step
            began = 1;
            fp = fz_load_page(ctx, m_doc, pageNo);
            fn(ctx, pdf_page_from_fz_page(ctx, fp));
            pdf_end_operation(ctx, m_pdf);
            began = 0;
        }
        fz_always(ctx) { fz_drop_page(ctx, fp); }
        fz_catch(ctx)
        {
            if (began) pdf_abandon_operation(ctx, m_pdf);
            std::snprintf(err, sizeof err, "%s", fz_caught_message(ctx));
            ok = false;
        }
        // The page's display list, text and links are stale now.
        if (auto it = m_lists.find(pageNo); it != m_lists.end()) {
            fz_drop_display_list(ctx, it.value());
            m_lists.erase(it);
            m_listOrder.removeOne(pageNo);
        }
        if (auto it = m_texts.find(pageNo); it != m_texts.end()) {
            fz_drop_stext_page(ctx, it.value());
            m_texts.erase(it);
            m_textOrder.removeOne(pageNo);
        }
        m_links.remove(pageNo);
    }
    if (!ok) {
        m_lastError = QString::fromUtf8(err);
        qWarning("%s failed: %s", opName, err);
        return false;
    }
    afterEdit(pageNo);
    return true;
}

void Document::afterEdit(int page)
{
    if (page >= 0 && page < m_versions.size()) ++m_versions[page];
    setModified(true);
    emit pageChanged(page);
    emit undoStateChanged();
}

void Document::setModified(bool m)
{
    if (m_modified == m) return;
    m_modified = m;
    emit modifiedChanged(m);
}

bool Document::addMarkup(int page, MarkupKind kind, const QVector<QuadF>& quads, const QColor& color)
{
    if (quads.isEmpty()) return false;
    std::vector<fz_quad> q;
    for (const QuadF& x : quads) q.push_back(toFz(x));
    float rgb[3];
    colorToFloats(color, rgb);
    const enum pdf_annot_type type = kind == MarkupKind::Highlight ? PDF_ANNOT_HIGHLIGHT
                                   : kind == MarkupKind::Underline ? PDF_ANNOT_UNDERLINE
                                                                   : PDF_ANNOT_STRIKE_OUT;
    const char* name = kind == MarkupKind::Highlight ? "Highlight"
                     : kind == MarkupKind::Underline ? "Underline" : "Strike-out";
    return edit(page, name, [&](fz_context* ctx, pdf_page* pp) {
        pdf_annot* an = pdf_create_annot(ctx, pp, type);
        pdf_set_annot_quad_points(ctx, an, int(q.size()), q.data());
        pdf_set_annot_color(ctx, an, 3, rgb);
        pdf_update_annot(ctx, an);   // regenerates the appearance stream
        pdf_drop_annot(ctx, an);
    });
}

bool Document::addNote(int page, QPointF pos, const QString& text, const QColor& color)
{
    const QByteArray t = text.toUtf8();
    float rgb[3];
    colorToFloats(color, rgb);
    const fz_rect r = fz_make_rect(float(pos.x()), float(pos.y()), float(pos.x()) + 20, float(pos.y()) + 20);
    return edit(page, "Note", [&](fz_context* ctx, pdf_page* pp) {
        pdf_annot* an = pdf_create_annot(ctx, pp, PDF_ANNOT_TEXT);
        pdf_set_annot_rect(ctx, an, r);
        pdf_set_annot_contents(ctx, an, t.constData());
        pdf_set_annot_color(ctx, an, 3, rgb);
        pdf_update_annot(ctx, an);
        pdf_drop_annot(ctx, an);
    });
}

bool Document::addFreeText(int page, const QRectF& rect, const QString& text, float fontSize, const QColor& color)
{
    const QByteArray t = text.toUtf8();
    float rgb[3];
    colorToFloats(color, rgb);
    const fz_rect r = toFz(rect);
    return edit(page, "Text box", [&](fz_context* ctx, pdf_page* pp) {
        pdf_annot* an = pdf_create_annot(ctx, pp, PDF_ANNOT_FREE_TEXT);
        pdf_set_annot_rect(ctx, an, r);
        pdf_set_annot_contents(ctx, an, t.constData());
        pdf_set_annot_default_appearance(ctx, an, "Helv", fontSize, 3, rgb);
        pdf_update_annot(ctx, an);
        pdf_drop_annot(ctx, an);
    });
}

bool Document::addInk(int page, const QVector<QVector<QPointF>>& strokes, float width, const QColor& color)
{
    std::vector<int> counts;
    std::vector<fz_point> pts;
    for (const auto& s : strokes) {
        if (s.isEmpty()) continue;
        counts.push_back(int(s.size()));
        for (const QPointF& p : s) pts.push_back(toFz(p));
    }
    if (counts.empty()) return false;
    float rgb[3];
    colorToFloats(color, rgb);
    return edit(page, "Ink", [&](fz_context* ctx, pdf_page* pp) {
        pdf_annot* an = pdf_create_annot(ctx, pp, PDF_ANNOT_INK);
        pdf_set_annot_border_width(ctx, an, width);
        pdf_set_annot_ink_list(ctx, an, int(counts.size()), counts.data(), pts.data());
        pdf_set_annot_color(ctx, an, 3, rgb);
        pdf_update_annot(ctx, an);
        pdf_drop_annot(ctx, an);
    });
}

QVector<AnnotInfo> Document::annotations(int page)
{
    QVector<AnnotInfo> out;
    if (!m_pdf) return out;
    fz_context* ctx = MuContext::get();
    std::lock_guard lk(m_mutex);
    fz_page* volatile fp = nullptr;
    fz_try(ctx)
    {
        fp = fz_load_page(ctx, m_doc, page);
        pdf_page* pp = pdf_page_from_fz_page(ctx, fp);
        int i = 0;
        for (pdf_annot* a = pdf_first_annot(ctx, pp); a; a = pdf_next_annot(ctx, a), ++i) {
            const int type = pdf_annot_type(ctx, a);
            if (!isUserAnnot(type)) continue;
            out.append(AnnotInfo{});
            out.last().index = i;
            out.last().type = type;
            out.last().rect = toQ(pdf_bound_annot(ctx, a));
            out.last().contents = QString::fromUtf8(pdf_annot_contents(ctx, a));
            out.last().movable = isMovable(type);
        }
    }
    fz_always(ctx) { fz_drop_page(ctx, fp); }
    fz_catch(ctx) { qWarning("Cannot list annotations: %s", fz_caught_message(ctx)); }
    return out;
}

int Document::annotationAt(int page, QPointF pt, float tolerance)
{
    if (!m_pdf) return -1;
    fz_context* ctx = MuContext::get();
    std::lock_guard lk(m_mutex);
    fz_page* volatile fp = nullptr;
    volatile int hit = -1;
    const fz_point p = toFz(pt);
    fz_try(ctx)
    {
        fp = fz_load_page(ctx, m_doc, page);
        pdf_page* pp = pdf_page_from_fz_page(ctx, fp);
        int i = 0;
        for (pdf_annot* a = pdf_first_annot(ctx, pp); a; a = pdf_next_annot(ctx, a), ++i)
            if (isUserAnnot(pdf_annot_type(ctx, a)) && annotHit(ctx, a, p, tolerance))
                hit = i;   // keep going: the last one is drawn on top
    }
    fz_always(ctx) { fz_drop_page(ctx, fp); }
    fz_catch(ctx) { hit = -1; }
    return hit;
}

bool Document::deleteAnnot(int page, int index)
{
    return edit(page, "Delete annotation", [&](fz_context* ctx, pdf_page* pp) {
        if (pdf_annot* a = nthAnnot(ctx, pp, index)) pdf_delete_annot(ctx, pp, a);
    });
}

bool Document::setAnnotContents(int page, int index, const QString& text)
{
    const QByteArray t = text.toUtf8();
    return edit(page, "Edit note", [&](fz_context* ctx, pdf_page* pp) {
        if (pdf_annot* a = nthAnnot(ctx, pp, index)) {
            pdf_set_annot_contents(ctx, a, t.constData());
            pdf_update_annot(ctx, a);
        }
    });
}

bool Document::moveAnnot(int page, int index, QPointF delta)
{
    const float dx = float(delta.x()), dy = float(delta.y());
    std::vector<int> counts;
    std::vector<fz_point> pts;
    std::vector<fz_quad> quads;
    return edit(page, "Move annotation", [&](fz_context* ctx, pdf_page* pp) {
        pdf_annot* a = nthAnnot(ctx, pp, index);
        if (!a) return;
        if (pdf_annot_has_ink_list(ctx, a)) {
            const int n = pdf_annot_ink_list_count(ctx, a);
            counts.resize(n);
            for (int i = 0; i < n; ++i) {
                counts[i] = pdf_annot_ink_list_stroke_count(ctx, a, i);
                for (int k = 0; k < counts[i]; ++k) {
                    fz_point v = pdf_annot_ink_list_stroke_vertex(ctx, a, i, k);
                    pts.push_back(fz_make_point(v.x + dx, v.y + dy));
                }
            }
            pdf_set_annot_ink_list(ctx, a, n, counts.data(), pts.data());
        } else if (pdf_annot_has_quad_points(ctx, a)) {
            const int n = pdf_annot_quad_point_count(ctx, a);
            for (int i = 0; i < n; ++i) {
                fz_quad q = pdf_annot_quad_point(ctx, a, i);
                quads.push_back(fz_transform_quad(q, fz_translate(dx, dy)));
            }
            pdf_set_annot_quad_points(ctx, a, n, quads.data());
        } else {
            fz_rect r = pdf_annot_rect(ctx, a);
            pdf_set_annot_rect(ctx, a, fz_make_rect(r.x0 + dx, r.y0 + dy, r.x1 + dx, r.y1 + dy));
        }
        pdf_update_annot(ctx, a);
    });
}

void Document::save()
{
    if (!m_pdf) throw MuError("Only PDF documents can be saved");
    fz_context* ctx = MuContext::get();
    {
        std::lock_guard lk(m_mutex);
        const QByteArray path = QFile::encodeName(m_path);
        const QString tmp = m_path + QStringLiteral(".waddle-tmp");
        const QByteArray tmp8 = QFile::encodeName(tmp);
        volatile int incremental = 0;
        MU_TRY(ctx, incremental = pdf_can_be_saved_incrementally(ctx, m_pdf));
        // MuPDF 1.26 can drop redone changes from an incremental save, so
        // after any undo/redo we rewrite the whole file instead.
        if (m_usedUndo) incremental = 0;
        pdf_write_options o = pdf_default_write_options;
        // Never write over the file MuPDF is reading from. Write a temp file
        // next to it, atomically rename it over the original, then reopen.
        // (MuPDF's in-memory state doesn't follow its own appends, so a second
        // incremental save into the same open file would corrupt it.)
        QFile::remove(tmp);
        if (incremental) {
            // Incremental: append the changes to a copy. Fast, keeps signatures valid.
            if (!QFile::copy(m_path, tmp)) throw MuError("Cannot write next to the original file");
            o.do_incremental = 1;
        } else {
            o.do_garbage = 1;
            o.do_compress = 1;
        }
        fz_try(ctx) { pdf_save_document(ctx, m_pdf, tmp8.constData(), &o); }
        fz_catch(ctx)
        {
            QFile::remove(tmp);
            throw MuError(fz_caught_message(ctx));
        }
        QFile::setPermissions(tmp, QFile::permissions(m_path));
        closeLocked(ctx);
        if (std::rename(tmp8.constData(), path.constData()) != 0) {
            QFile::remove(tmp);
            openLocked(ctx);
            throw MuError("Cannot replace the original file");
        }
        openLocked(ctx);
    }
    for (auto& v : m_versions) ++v;
    setModified(false);
    emit pageChanged(-1);
    emit undoStateChanged();
}

void Document::saveAs(const QString& newPath)
{
    const QString abs = QFileInfo(newPath).absoluteFilePath();
    if (abs == m_path) return save();
    if (!m_pdf) throw MuError("Only PDF documents can be saved");
    fz_context* ctx = MuContext::get();
    {
        std::lock_guard lk(m_mutex);
        const QByteArray path = QFile::encodeName(abs);
        pdf_write_options o = pdf_default_write_options;
        o.do_garbage = 1;
        o.do_compress = 1;
        MU_TRY(ctx, pdf_save_document(ctx, m_pdf, path.constData(), &o));
        closeLocked(ctx);
        m_path = abs;
        openLocked(ctx);
    }
    for (auto& v : m_versions) ++v;
    setModified(false);
    emit pageChanged(-1);
    emit undoStateChanged();
}

void Document::reload()
{
    fz_context* ctx = MuContext::get();
    {
        std::lock_guard lk(m_mutex);
        closeLocked(ctx);
        openLocked(ctx);
    }
    measurePages();
    setModified(false);
    emit pageSizesChanged();
    emit pageChanged(-1);
    emit undoStateChanged();
    emit reloaded();
}
