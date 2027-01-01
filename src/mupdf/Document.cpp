#include "Document.h"

#include "MuContext.h"
#include "MuError.h"
#include "ReplacementFile.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QPointer>
#include <QThreadPool>
#include <QUrl>
#include <QtDebug>
#include <QtMath>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <climits>
#include <cmath>
#include <condition_variable>
#include <thread>
#include <vector>

namespace {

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
// Grows `quad` over one more character of a line that runs along `dir`. In
// right-to-left text the next character is on the left.
void addChar(QuadF& quad, const fz_quad& ch, fz_point dir)
{
    const QuadF c = toQ(ch);
    if (QPointF::dotProduct(c.ul - quad.ul, toQ(dir)) < 0) {
        quad.ul = c.ul;
        quad.ll = c.ll;
    }
    if (QPointF::dotProduct(c.ur - quad.ur, toQ(dir)) > 0) {
        quad.ur = c.ur;
        quad.lr = c.lr;
    }
}

inline void colorToFloats(const QColor& c, float out[3])
{
    out[0] = float(c.redF());
    out[1] = float(c.greenF());
    out[2] = float(c.blueF());
}

// MuPDF follows the /Kids of the page label tree without a limit. A tree that
// refers to itself overflows the stack, which fz_try can't catch.
bool labelTreeEnds(fz_context* ctx, pdf_obj* node, int depth, int* nodesLeft)
{
    if (depth > 50 || --*nodesLeft < 0) return false;
    pdf_obj* kids = pdf_dict_get(ctx, node, PDF_NAME(Kids));
    for (int i = 0; i < pdf_array_len(ctx, kids); ++i)
        if (!labelTreeEnds(ctx, pdf_array_get(ctx, kids, i), depth + 1, nodesLeft)) return false;
    return true;
}

bool canReadLabels(fz_context* ctx, pdf_document* pdf)
{
    if (!pdf) return true;
    int nodesLeft = 10000;
    volatile bool ok = false;
    fz_try(ctx) { ok = labelTreeEnds(ctx, pdf_dict_getp(ctx, pdf_trailer(ctx, pdf), "Root/PageLabels"), 0, &nodesLeft); }
    fz_catch(ctx) { ok = false; }
    return ok;
}

QRectF boundPage(fz_context* ctx, fz_document* doc, int i, bool readLabel, QString* label)
{
    fz_page* volatile page = nullptr;
    fz_rect r = fz_empty_rect;
    char buf[64] = "";
    fz_try(ctx)
    {
        page = fz_load_page(ctx, doc, i);
        r = fz_bound_page(ctx, page);
        if (readLabel) fz_page_label(ctx, page, buf, sizeof buf);
    }
    fz_always(ctx) { fz_drop_page(ctx, page); }
    fz_catch(ctx)
    {
        r = fz_empty_rect;
        buf[0] = 0;
    }
    *label = QString::fromUtf8(buf);   // drops a byte order mark, which may be all there is
    if (label->isEmpty()) *label = QString::number(i + 1);
    if (fz_is_empty_rect(r) || r.x1 - r.x0 < 1 || r.y1 - r.y0 < 1)
        r = fz_make_rect(0, 0, 612, 792);   // US Letter as a fallback for broken pages
    return toQ(r);
}

// Empty when no label says more than the page's position.
QVector<QString> usefulLabels(const QVector<QString>& labels)
{
    for (int i = 0; i < labels.size(); ++i)
        if (labels[i] != QString::number(i + 1)) return labels;
    return {};
}

QColor annotColor(fz_context* ctx, pdf_annot* a)
{
    int n = 0;
    float c[4] = {0, 0, 0, 0};
    if (pdf_annot_type(ctx, a) == PDF_ANNOT_FREE_TEXT) {
        const char* font = nullptr;
        float size = 0;
        pdf_annot_default_appearance(ctx, a, &font, &size, &n, c);
    } else {
        pdf_annot_color(ctx, a, &n, c);
    }
    if (n == 1) return QColor::fromRgbF(c[0], c[0], c[0]);
    if (n == 3) return QColor::fromRgbF(c[0], c[1], c[2]);
    if (n == 4) return QColor::fromCmykF(c[0], c[1], c[2], c[3]);
    return QColor(Qt::black);
}

// What is particular to text boxes, and the color and contents.
AnnotInfo textBoxInfo(fz_context* ctx, pdf_annot* a)
{
    AnnotInfo info;
    const char* font = nullptr;
    float color[4];
    int n = 0;
    pdf_annot_default_appearance(ctx, a, &font, &info.fontSize, &n, color);
    info.font = QString::fromLatin1(font);
    info.color = annotColor(ctx, a);
    info.contents = QString::fromUtf8(pdf_annot_contents(ctx, a));
    info.xhtml = QString::fromUtf8(pdf_dict_get_text_string(ctx, pdf_annot_obj(ctx, a), PDF_NAME(RC)));
    info.xhtmlStyle = QString::fromUtf8(pdf_dict_get_text_string(ctx, pdf_annot_obj(ctx, a), PDF_NAME(DS)));
    info.box = toQ(pdf_annot_rect(ctx, a));
    return info;
}

void setFreeText(fz_context* ctx, pdf_annot* a, const RichText& text, const TextStyle& style)
{
    const QByteArray plain = text.plain().toUtf8(), font = style.font.toLatin1();
    float rgb[3];
    colorToFloats(style.color, rgb);
    pdf_set_annot_default_appearance(ctx, a, font.constData(), float(style.size), 3, rgb);   // also removes /RC and /DS
    if (!text.isFormatted()) {
        if (RichText(QString::fromUtf8(pdf_annot_contents(ctx, a))) != text) pdf_set_annot_contents(ctx, a, plain.constData());
        return;
    }
    const QByteArray xhtml = text.xhtml(style).toUtf8(), css = RichText::defaultStyle(style).toUtf8();
    pdf_set_annot_rich_defaults(ctx, a, css.constData());
    pdf_set_annot_rich_contents(ctx, a, plain.constData(), xhtml.constData());
}

// MuPDF remembers the fonts it embedded for formatted text boxes, even after an undo removed
// them. The next box would use whatever has their object numbers by then.
void forgetEmbeddedFonts(fz_context* ctx, pdf_document* pdf)
{
    pdf_drop_resource_tables(ctx, pdf);
    pdf->resources.fonts = pdf->resources.colorspaces = nullptr;
}

// What `run` draws of the page.
template <typename F>
fz_display_list* recordList(fz_context* ctx, fz_page* page, F run)
{
    fz_display_list* volatile list = fz_new_display_list(ctx, fz_bound_page(ctx, page));
    fz_device* volatile dev = nullptr;
    fz_try(ctx)
    {
        dev = fz_new_list_device(ctx, list);
        run(dev);
        fz_close_device(ctx, dev);
    }
    fz_always(ctx) { fz_drop_device(ctx, dev); }
    fz_catch(ctx)
    {
        fz_drop_display_list(ctx, list);
        fz_rethrow(ctx);
    }
    return list;
}

// MuPDF 1.26 crashes on some /ActualText at the start of a page: its text device puts the replacement where the
// last character was, and with that character's font, without checking that there was one (flush_actualtext in
// stext-device.c, fixed in 1.29). So replacements only reach the device once it has had some text. What comes
// before that is read as it is drawn. The device calls back on the thread that runs the page.
struct ActualTextGuard {
    decltype(fz_device::fill_text) fillText;
    decltype(fz_device::ignore_text) ignoreText;
    decltype(fz_device::begin_metatext) begin;
    decltype(fz_device::end_metatext) end;
    bool hasFont;
    std::vector<bool> passedOn;   // for each replacement and the like that is open
};
thread_local ActualTextGuard t_guard;

bool hasCharacters(const fz_text* text)
{
    for (const fz_text_span* span = text->head; span; span = span->next)
        if (span->len > 0) return true;
    return false;
}

void guardActualText(fz_device* dev)
{
    t_guard = {dev->fill_text, dev->ignore_text, dev->begin_metatext, dev->end_metatext, false, {}};
    dev->fill_text = [](fz_context* ctx, fz_device* d, const fz_text* text, fz_matrix ctm, fz_colorspace* space,
                        const float* color, float alpha, fz_color_params params) {
        t_guard.hasFont |= hasCharacters(text);
        t_guard.fillText(ctx, d, text, ctm, space, color, alpha, params);
    };
    dev->ignore_text = [](fz_context* ctx, fz_device* d, const fz_text* text, fz_matrix ctm) {
        t_guard.hasFont |= hasCharacters(text);
        t_guard.ignoreText(ctx, d, text, ctm);
    };
    dev->begin_metatext = [](fz_context* ctx, fz_device* d, fz_metatext meta, const char* text) {
        const bool safe = meta != FZ_METATEXT_ACTUALTEXT || t_guard.hasFont;
        t_guard.passedOn.push_back(safe);
        if (safe) t_guard.begin(ctx, d, meta, text);
    };
    dev->end_metatext = [](fz_context* ctx, fz_device* d) {
        if (t_guard.passedOn.empty()) return;
        const bool safe = t_guard.passedOn.back();
        t_guard.passedOn.pop_back();
        if (safe) t_guard.end(ctx, d);
    };
}

// Where a highlight or the like is.
QVector<QuadF> markupQuads(fz_context* ctx, pdf_annot* a)
{
    QVector<QuadF> quads;
    fz_try(ctx)
    {
        const int n = pdf_annot_quad_point_count(ctx, a);
        for (int i = 0; i < n; ++i) quads.append(toQ(pdf_annot_quad_point(ctx, a, i)));
    }
    fz_catch(ctx) { quads.clear(); }
    return quads;
}

pdf_annot* nthAnnot(fz_context* ctx, pdf_page* pp, int idx)
{
    int i = 0;
    for (pdf_annot* a = pdf_first_annot(ctx, pp); a; a = pdf_next_annot(ctx, a), ++i)
        if (i == idx) return a;
    return nullptr;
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

// `path` only tells MuPDF the type and where an HTML page's images are.
fz_document* openFromMemory(fz_context* ctx, const char* path, fz_buffer* file)
{
    fz_stream* volatile stream = nullptr;
    fz_archive* volatile folder = nullptr;
    fz_document* volatile doc = nullptr;
    fz_try(ctx)
    {
        stream = fz_open_buffer(ctx, file);
        const fz_document_handler* handler = fz_recognize_document_stream_content(ctx, stream, path);
        if (handler && handler->wants_dir) {
            char name[PATH_MAX];
            fz_dirname(name, path, sizeof name);
            folder = fz_open_directory(ctx, name);
        }
        doc = fz_open_document_with_stream_and_dir(ctx, path, stream, folder);
    }
    fz_always(ctx)
    {
        fz_drop_archive(ctx, folder);
        fz_drop_stream(ctx, stream);
    }
    fz_catch(ctx) { throw MuError(fz_caught_message(ctx)); }
    return doc;
}

} // namespace

Document::CachedList::~CachedList() { fz_drop_display_list(MuContext::get(), list); }
bool isTextMarkup(int type)
{
    return type == PDF_ANNOT_HIGHLIGHT || type == PDF_ANNOT_UNDERLINE || type == PDF_ANNOT_SQUIGGLY ||
           type == PDF_ANNOT_STRIKE_OUT;
}

Document::CachedText::~CachedText() { fz_drop_stext_page(MuContext::get(), text); }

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
    fz_context* ctx = MuContext::get();
    std::lock_guard lk(d->m_mutex);
    d->openLocked(ctx, QFileInfo(path).absoluteFilePath());
    return d;
}

void Document::openLocked(fz_context* ctx, const QString& path)
{
    // MuPDF reads pages when they're needed, so give it a copy that another
    // program can't change underneath it. The identity is taken before reading:
    // a file that changes meanwhile then counts as changed.
    QFile f(path);
    struct stat id;
    if (!f.open(QIODevice::ReadOnly) || fstat(f.handle(), &id) != 0)
        throw MuError(f.errorString().toStdString());
    fz_buffer* volatile file = nullptr;
    fz_document* volatile doc = nullptr;
    pdf_document* volatile pdf = nullptr;   // stays null for EPUB, XPS, CBZ, images…
    try {
        MU_TRY(ctx, file = fz_new_buffer(ctx, size_t(id.st_size)));
        const qint64 n = f.read(reinterpret_cast<char*>(file->data), id.st_size);
        if (n < 0) throw MuError(f.errorString().toStdString());
        file->len = size_t(n);
        doc = openFromMemory(ctx, QFile::encodeName(path).constData(), file);
        pdf = pdf_specifics(ctx, doc);
        if (m_ready) {
            // Reopening (after a save or a reload): unlock again with the
            // password the user gave the first time.
            volatile int ok = 1, pages = 0;
            MU_TRY(ctx, if (fz_needs_password(ctx, doc)) ok = fz_authenticate_password(ctx, doc, m_password.constData()));
            if (!ok) throw MuError("The password for this document is no longer valid");
            MU_TRY(ctx, pages = fz_count_pages(ctx, doc));
            if (pages <= 0) throw MuError("The document has no pages");
            if (pdf) MU_TRY(ctx, pdf_enable_journal(ctx, pdf));
        }
    } catch (...) {
        fz_drop_document(ctx, doc);
        fz_drop_buffer(ctx, file);
        throw;
    }
    closeLocked(ctx);
    m_path = path;
    m_fileId = id;
    m_file = file;
    m_doc = doc;
    m_pdf = pdf;
    m_needsFullSave = false;
    m_hiddenPage = m_hiddenAnnot = -1;
}

void Document::closeLocked(fz_context* ctx)
{
    dropCachesLocked();
    if (m_doc) fz_drop_document(ctx, m_doc);
    fz_drop_buffer(ctx, m_file);
    m_doc = nullptr;
    m_pdf = nullptr;
    m_file = nullptr;
}

void Document::dropCachesLocked()
{
    m_lists.clear();
    m_annotLists.clear();
    m_texts.clear();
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
    QString firstLabel;
    bool readLabels = false;
    {
        std::lock_guard lk(m_mutex);
        MU_TRY(ctx, n = fz_count_pages(ctx, m_doc));
        if (n <= 0) throw MuError("The document has no pages");
        readLabels = canReadLabels(ctx, m_pdf);
        first = boundPage(ctx, m_doc, 0, readLabels, &firstLabel);
    }
    const int count = n;
    // Cache keys contain the version, so a reload must never reuse one: the
    // images of the old file would be drawn for the new one.
    const quint64 version =
        m_versions.isEmpty() ? 1 : *std::max_element(m_versions.cbegin(), m_versions.cend()) + 1;
    m_versions = QVector<quint64>(count, version);
    const quint64 gen = ++m_measureGeneration;

    if (count <= 300) {
        QVector<QRectF> b(count);
        QVector<QString> labels(count);
        b[0] = first;
        labels[0] = firstLabel;
        std::lock_guard lk(m_mutex);
        for (int i = 1; i < count; ++i) b[i] = boundPage(ctx, m_doc, i, readLabels, &labels[i]);
        m_bounds = b;
        m_labels = usefulLabels(labels);
        return;
    }

    // Big document: assume every page matches page 0 until the background
    // pass has measured them all, then relayout once.
    m_bounds = QVector<QRectF>(count, first);
    m_labels.clear();
    std::weak_ptr<Document> weak = weak_from_this();
    QPointer<Document> self(this);
    QThreadPool::globalInstance()->start([weak, self, count, gen, readLabels] {
        QVector<QRectF> b(count);
        QVector<QString> labels(count);
        for (int i = 0; i < count; ++i) {
            auto d = weak.lock();
            if (!d) return;
            fz_context* c = MuContext::get();
            std::lock_guard lk(d->m_mutex);
            b[i] = boundPage(c, d->m_doc, i, readLabels, &labels[i]);
        }
        QMetaObject::invokeMethod(
            qApp,   // always alive; `self` is checked on the UI thread
            [self, b, labels, gen] {
                if (!self || self->m_measureGeneration != gen) return;
                self->m_bounds = b;
                self->m_labels = usefulLabels(labels);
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

QString Document::pageLabel(int page) const
{
    return page >= 0 && page < m_labels.size() ? m_labels[page] : QString::number(page + 1);
}

int Document::pageForLabel(const QString& text) const
{
    const QString wanted = text.trimmed();
    if (wanted.isEmpty()) return -1;
    // A printed label wins over a position, as in other PDF readers.
    for (int i = 0; i < m_labels.size(); ++i)
        if (m_labels[i].compare(wanted, Qt::CaseInsensitive) == 0) return i;
    bool ok = false;
    const int n = wanted.toInt(&ok);
    return ok && n >= 1 && n <= pageCount() ? n - 1 : -1;
}

quint64 Document::pageVersion(int page) const
{
    return (page >= 0 && page < m_versions.size()) ? m_versions[page] : 0;
}

fz_display_list* Document::displayList(int page)
{
    return cachedList(m_lists, page, [](fz_context* ctx, fz_page* p, fz_device* dev) {
        fz_run_page_contents(ctx, p, dev, fz_identity, nullptr);
    });
}

fz_display_list* Document::annotationList(int page)
{
    return cachedList(m_annotLists, page, [this, page](fz_context* ctx, fz_page* p, fz_device* dev) {
        if (page == m_hiddenPage) {
            int i = 0;
            for (pdf_annot* a = pdf_first_annot(ctx, pdf_page_from_fz_page(ctx, p)); a; a = pdf_next_annot(ctx, a), ++i)
                if (i != m_hiddenAnnot) pdf_run_annot(ctx, a, dev, fz_identity, nullptr);
        } else {
            fz_run_page_annots(ctx, p, dev, fz_identity, nullptr);
        }
        fz_run_page_widgets(ctx, p, dev, fz_identity, nullptr);
    });
}

fz_display_list* Document::cachedList(QCache<int, CachedList>& cache, int page,
                                      const std::function<void(fz_context*, fz_page*, fz_device*)>& run)
{
    fz_context* ctx = MuContext::get();
    std::lock_guard lk(m_mutex);
    if (const CachedList* cached = cache.object(page)) return fz_keep_display_list(ctx, cached->list);
    fz_page* volatile p = nullptr;
    fz_display_list* volatile list = nullptr;
    fz_try(ctx)
    {
        p = fz_load_page(ctx, m_doc, page);
        list = recordList(ctx, p, [&](fz_device* dev) { run(ctx, p, dev); });
    }
    fz_always(ctx) { fz_drop_page(ctx, p); }
    fz_catch(ctx) { qWarning("Cannot load page %d: %s", page + 1, fz_caught_message(ctx)); }
    if (!list) return nullptr;
    cache.insert(page, new CachedList{list});
    return fz_keep_display_list(ctx, list);
}

fz_stext_page* Document::textPageLocked(fz_context* ctx, int page)
{
    if (const CachedText* cached = m_texts.object(page)) return cached->text;
    fz_page* volatile p = nullptr;
    fz_stext_page* volatile st = nullptr;
    fz_device* volatile dev = nullptr;
    fz_stext_options opts{};
    opts.flags = FZ_STEXT_PRESERVE_WHITESPACE;
    fz_try(ctx)
    {
        // As fz_new_stext_page_from_page does.
        p = fz_load_page(ctx, m_doc, page);
        st = fz_new_stext_page(ctx, fz_bound_page(ctx, p));
        dev = fz_new_stext_device(ctx, st, &opts);
        guardActualText(dev);
        fz_run_page_contents(ctx, p, dev, fz_identity, nullptr);
        fz_close_device(ctx, dev);
    }
    fz_always(ctx)
    {
        fz_drop_device(ctx, dev);
        fz_drop_page(ctx, p);
    }
    fz_catch(ctx)
    {
        fz_drop_stext_page(ctx, st);
        return nullptr;
    }
    m_texts.insert(page, new CachedText{st});
    return st;
}

const PageText& Document::layoutLocked(fz_context* ctx, int page)
{
    static const PageText none;
    const fz_stext_page* st = textPageLocked(ctx, page);
    if (!st) return none;
    CachedText* cached = m_texts.object(page);
    if (!cached->layout) cached->layout = std::make_unique<PageText>(ctx, st);
    return *cached->layout;
}

const PageText& Document::pictureLocked(fz_context* ctx, int page)
{
    const PageText& layout = layoutLocked(ctx, page);
    CachedText* cached = m_texts.object(page);
    if (!cached) return layout;
    if (cached->picture) return *cached->picture;
    fz_page* volatile p = nullptr;
    fz_rect bounds = fz_empty_rect;
    fz_try(ctx)
    {
        p = fz_load_page(ctx, m_doc, page);
        bounds = fz_bound_page(ctx, p);
    }
    fz_catch(ctx)
    {
        fz_drop_page(ctx, p);
        return layout;
    }
    const QRectF r = toQ(bounds);
    const double scale = std::min(2.0, 3000 / std::max({1.0, r.width(), r.height()}));
    QImage gray(qCeil(r.width() * scale), qCeil(r.height() * scale), QImage::Format_Grayscale8);
    if (gray.isNull()) {
        fz_drop_page(ctx, p);
        return layout;
    }
    gray.fill(255);
    uchar* const bits = gray.bits();
    const int stride = int(gray.bytesPerLine());
    const fz_matrix ctm = fz_pre_translate(fz_scale(float(scale), float(scale)), float(-r.left()), float(-r.top()));
    // The user is waiting, with the button down. Pages that take longer than this are drawings, not scans.
    fz_cookie cookie{};
    std::condition_variable_any done;
    std::mutex waiting;
    const std::jthread watch([&](std::stop_token stop) {
        std::unique_lock lk(waiting);
        done.wait_for(lk, stop, std::chrono::seconds(1), [] { return false; });
        cookie.abort = 1;
    });
    fz_pixmap* volatile pix = nullptr;
    fz_device* volatile dev = nullptr;
    fz_try(ctx)
    {
        pix = fz_new_pixmap_with_data(ctx, fz_device_gray(ctx), gray.width(), gray.height(), nullptr, 0, stride, bits);
        dev = fz_new_draw_device(ctx, fz_identity, pix);
        fz_run_page_contents(ctx, p, dev, ctm, &cookie);
        fz_close_device(ctx, dev);
    }
    fz_always(ctx)
    {
        fz_drop_device(ctx, dev);
        fz_drop_pixmap(ctx, pix);
        fz_drop_page(ctx, p);
    }
    fz_catch(ctx) { gray.fill(255); }
    cached->picture = std::make_unique<PageText>(gray, scale, r.topLeft(), layout);
    return *cached->picture;
}

// A scanned page has no text, or only a stamp somewhere. There the lines in its picture count.
const PageText& Document::textAtLocked(fz_context* ctx, int page, std::optional<QPointF> pt)
{
    constexpr double kNear = 8;
    const PageText& layout = layoutLocked(ctx, page);
    if (!pt) {   // the whole page
        if (layout.lineCount() > 3) return layout;
        const PageText& picture = pictureLocked(ctx, page);
        return layout.isEmpty() || picture.lineCount() > 10 ? picture : layout;
    }
    const double away = layout.distanceTo(*pt);
    if (away <= kNear) return layout;
    const PageText& picture = pictureLocked(ctx, page);
    return layout.isEmpty() || picture.distanceTo(*pt) < std::min(away, 2 * kNear) ? picture : layout;
}

QVector<QuadF> Document::highlightSelection(int page, std::optional<QPointF> a, std::optional<QPointF> b)
{
    fz_context* ctx = MuContext::get();
    std::lock_guard lk(m_mutex);
    return textAtLocked(ctx, page, a ? a : b).quads(a, b);
}

QString Document::copySelection(int page, std::optional<QPointF> a, std::optional<QPointF> b)
{
    fz_context* ctx = MuContext::get();
    std::lock_guard lk(m_mutex);
    return textAtLocked(ctx, page, a ? a : b).text(a, b);
}

QString Document::pageText(int page, QVector<QuadF>* quads)
{
    fz_context* ctx = MuContext::get();
    std::lock_guard lk(m_mutex);
    const PageText& text = layoutLocked(ctx, page);
    *quads = text.allQuads();
    return text.allText();
}

void Document::snapSelection(int page, QPointF& a, QPointF& b, int mode)
{
    fz_context* ctx = MuContext::get();
    std::lock_guard lk(m_mutex);
    textAtLocked(ctx, page, a).snap(a, b, mode == FZ_SELECT_LINES);
}

QVector<QVector<QuadF>> Document::search(int page, const QString& needle, SearchOptions options)
{
    if (options.matchCase || options.wholeWord) return searchExact(page, needle, options);
    fz_context* ctx = MuContext::get();
    const QByteArray n8 = needle.toUtf8();
    std::vector<fz_quad> hits(512);
    std::vector<int> marks(512);
    volatile int n = 0;
    {
        std::lock_guard lk(m_mutex);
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

bool Document::isSafeExternalLink(const QString& uri)
{
    const QString scheme = QUrl(uri).scheme();   // always lower case
    return scheme == QLatin1String("http") || scheme == QLatin1String("https") ||
           scheme == QLatin1String("mailto");
}

// MuPDF's search ignores case and word boundaries, so this walks the page text itself.
QVector<QVector<QuadF>> Document::searchExact(int page, const QString& needle, SearchOptions options)
{
    fz_context* ctx = MuContext::get();
    // As in MuPDF's own search, a line break reads as a space and any run of spaces as one.
    QString text;
    std::vector<const fz_stext_char*> chars;   // per UTF-16 unit of text; nullptr at a line break
    std::vector<const fz_stext_line*> lines;   // per UTF-16 unit of text
    QString wanted;
    for (const QChar c : needle)
        if (!c.isSpace()) wanted += c;
        else if (!wanted.endsWith(QLatin1Char(' '))) wanted += QLatin1Char(' ');
    QVector<QVector<QuadF>> out;
    std::lock_guard lk(m_mutex);
    fz_stext_page* st = textPageLocked(ctx, page);
    if (!st) return out;
    for (fz_stext_block* block = st->first_block; block; block = block->next) {
        if (block->type != FZ_STEXT_BLOCK_TEXT) continue;
        for (fz_stext_line* line = block->u.t.first_line; line; line = line->next) {
            for (fz_stext_char* ch = line->first_char; ch; ch = ch->next) {
                const char32_t c = char32_t(ch->c);
                const QString unit = QChar::isSpace(c) ? QStringLiteral(" ") : QString::fromUcs4(&c, 1);
                if (unit == QLatin1String(" ") && text.endsWith(QLatin1Char(' '))) continue;
                text += unit;
                for (int i = 0; i < unit.size(); ++i) {
                    chars.push_back(ch);
                    lines.push_back(line);
                }
            }
            if (text.endsWith(QLatin1Char(' '))) continue;
            text += QLatin1Char(' ');
            chars.push_back(nullptr);
            lines.push_back(line);
        }
    }
    const Qt::CaseSensitivity cs = options.matchCase ? Qt::CaseSensitive : Qt::CaseInsensitive;
    const auto inWord = [&text](int i) {
        return i >= 0 && i < text.size() && text[i].isLetterOrNumber();
    };
    const auto splitsWord = [&inWord](int i) { return inWord(i - 1) && inWord(i); };
    for (int pos = text.indexOf(wanted, 0, cs); pos >= 0; pos = text.indexOf(wanted, pos + 1, cs)) {
        const int end = pos + int(wanted.size());
        if (options.wholeWord && (splitsWord(pos) || splitsWord(end))) continue;
        QVector<QuadF> quads;
        const fz_stext_line* line = nullptr;   // the one the last quad is on
        for (int i = pos; i < end; ++i) {
            if (!chars[i]) continue;
            if (lines[i] == line) addChar(quads.last(), chars[i]->quad, line->dir);
            else quads.append(toQ(chars[i]->quad));
            line = lines[i];
        }
        if (!quads.isEmpty()) out.append(quads);
    }
    return out;
}

QVector<LinkInfo> Document::links(int page)
{
    fz_context* ctx = MuContext::get();
    std::lock_guard lk(m_mutex);
    return linksLocked(ctx, page);
}

bool Document::tryLinks(int page, QVector<LinkInfo>* out)
{
    fz_context* ctx = MuContext::get();
    std::unique_lock lk(m_mutex, std::try_to_lock);
    if (!lk.owns_lock()) return false;
    *out = linksLocked(ctx, page);
    return true;
}

QVector<LinkInfo> Document::linksLocked(fz_context* ctx, int page)
{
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
        item.title = QString::fromUtf8(o->title).simplified();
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
    fz_outline* volatile o = nullptr;
    fz_try(ctx) { o = fz_load_outline(ctx, m_doc); }
    fz_catch(ctx) { o = nullptr; }
    QVector<OutlineItem> out;
    convertOutline(ctx, m_doc, o, out);
    fz_drop_outline(ctx, o);
    return out;
}

bool Document::canUndo() { return canStep(pdf_can_undo); }
bool Document::canRedo() { return canStep(pdf_can_redo); }
void Document::undo() { step(pdf_undo, "Undo"); }
void Document::redo() { step(pdf_redo, "Redo"); }

bool Document::canStep(int (*can)(fz_context*, pdf_document*))
{
    if (!m_pdf) return false;
    fz_context* ctx = MuContext::get();
    std::lock_guard lk(m_mutex);
    volatile int r = 0;
    fz_try(ctx) { r = can(ctx, m_pdf); }
    fz_catch(ctx) { r = 0; }
    return r;
}

void Document::step(void (*fn)(fz_context*, pdf_document*), const char* name)
{
    if (!m_pdf) return;
    fz_context* ctx = MuContext::get();
    {
        std::lock_guard lk(m_mutex);
        m_needsFullSave = true;
        fz_try(ctx) { fn(ctx, m_pdf); }
        fz_catch(ctx) { qWarning("%s failed: %s", name, fz_caught_message(ctx)); }
        forgetEmbeddedFonts(ctx, m_pdf);
        m_annotLists.clear();   // we don't know which page changed, but only annotations ever do
        m_hiddenPage = m_hiddenAnnot = -1;
    }
    for (auto& v : m_versions) ++v;
    setModified(true);
    emit pageChanged(-1);
    emit undoStateChanged();
}

bool Document::edit(const QVector<int>& pages, const char* opName, const std::function<void(fz_context*, pdf_page*, int)>& fn)
{
    if (!m_pdf) return false;
    fz_context* ctx = MuContext::get();
    volatile bool ok = true;
    {
        std::lock_guard lk(m_mutex);
        fz_page* volatile fp = nullptr;
        volatile int began = 0;
        fz_try(ctx)
        {
            pdf_begin_operation(ctx, m_pdf, opName);   // one undo step
            began = 1;
            for (int i = 0; i < pages.size(); ++i) {
                fp = fz_load_page(ctx, m_doc, pages[i]);
                fn(ctx, pdf_page_from_fz_page(ctx, fp), i);
                fz_drop_page(ctx, fp);
                fp = nullptr;
            }
            pdf_end_operation(ctx, m_pdf);
            began = 0;
        }
        fz_always(ctx) { fz_drop_page(ctx, fp); }
        fz_catch(ctx)
        {
            m_lastError = QString::fromUtf8(fz_caught_message(ctx));
            if (began) {
                pdf_abandon_operation(ctx, m_pdf);
                forgetEmbeddedFonts(ctx, m_pdf);
            }
            ok = false;
        }
        // Every edit is one of annotations. The page under them stays as it is, and reading it
        // again would hold up the next stroke of the pen.
        for (int page : pages) {
            m_annotLists.remove(page);
            if (ok && m_hiddenPage == page) m_hiddenPage = m_hiddenAnnot = -1;
        }
    }
    if (!ok) {
        qWarning("%s failed: %s", opName, qUtf8Printable(m_lastError));
        return false;
    }
    for (int page : pages)
        if (page >= 0 && page < m_versions.size()) ++m_versions[page];
    setModified(true);
    for (int page : pages) emit pageChanged(page);
    emit undoStateChanged();
    return true;
}

void Document::setModified(bool m)
{
    if (m_modified == m) return;
    m_modified = m;
    emit modifiedChanged(m);
}

bool Document::addMarkup(const QVector<PageQuads>& parts, MarkupKind kind, const QColor& color, bool replaceLast)
{
    QVector<int> pages;
    std::vector<std::vector<fz_quad>> quads;
    for (const PageQuads& part : parts) {
        pages.append(part.page);
        quads.emplace_back();
        for (const QuadF& q : part.quads) quads.back().push_back(toFz(q));
    }
    float rgb[3];
    colorToFloats(color, rgb);
    const enum pdf_annot_type type = kind == MarkupKind::Highlight ? PDF_ANNOT_HIGHLIGHT
                                   : kind == MarkupKind::Underline ? PDF_ANNOT_UNDERLINE
                                                                   : PDF_ANNOT_STRIKE_OUT;
    const char* name = kind == MarkupKind::Highlight ? "Highlight"
                     : kind == MarkupKind::Underline ? "Underline" : "Strike-out";
    return edit(pages, name, [&](fz_context* ctx, pdf_page* pp, int i) {
        const std::vector<fz_quad>& q = quads[size_t(i)];
        if (replaceLast) {
            pdf_annot* last = pdf_first_annot(ctx, pp);
            while (last && pdf_next_annot(ctx, last)) last = pdf_next_annot(ctx, last);
            if (last) pdf_delete_annot(ctx, pp, last);
        }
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

bool Document::addFreeText(int page, const QRectF& rect, const RichText& text, const TextStyle& style)
{
    const fz_rect r = toFz(rect);
    return edit(page, "Text box", [&](fz_context* ctx, pdf_page* pp) {
        pdf_annot* an = pdf_create_annot(ctx, pp, PDF_ANNOT_FREE_TEXT);
        pdf_set_annot_rect(ctx, an, r);
        setFreeText(ctx, an, text, style);
        pdf_update_annot(ctx, an);
        pdf_drop_annot(ctx, an);
    });
}

bool Document::editFreeText(int page, int index, const QRectF& rect, const RichText& text, const TextStyle& style)
{
    const fz_rect r = toFz(rect);
    return edit(page, "Edit text box", [&](fz_context* ctx, pdf_page* pp) {
        pdf_annot* a = nthAnnot(ctx, pp, index);
        if (!a) return;
        const fz_rect old = pdf_annot_rect(ctx, a);
        if (std::abs(old.x0 - r.x0) + std::abs(old.y0 - r.y0) + std::abs(old.x1 - r.x1) + std::abs(old.y1 - r.y1) > 0.01f)
            pdf_set_annot_rect(ctx, a, r);
        const AnnotInfo now = textBoxInfo(ctx, a);
        if (text != now.text() || style != now.style()) setFreeText(ctx, a, text, style);
        pdf_update_annot(ctx, a);
    });
}

void Document::hideAnnot(int page, int index)
{
    int changed[2];
    {
        std::lock_guard lk(m_mutex);
        if (page == m_hiddenPage && index == m_hiddenAnnot) return;
        changed[0] = m_hiddenPage;
        changed[1] = page == m_hiddenPage ? -1 : page;
        m_hiddenPage = page;
        m_hiddenAnnot = index;
        for (int p : changed) m_annotLists.remove(p);
    }
    for (int p : changed) {
        if (p < 0 || p >= m_versions.size()) continue;
        ++m_versions[p];
        emit pageChanged(p);
    }
}

bool Document::addInk(int page, const QVector<QVector<QPointF>>& strokes, float width, const QColor& color)
{
    std::vector<int> counts;
    std::vector<fz_point> pts;
    for (const auto& s : strokes) {
        counts.push_back(int(s.size()));
        for (const QPointF& p : s) pts.push_back(toFz(p));
    }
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

QVector<AnnotInfo> Document::annotations(int page, bool withText)
{
    QVector<AnnotInfo> out;
    fz_context* ctx = MuContext::get();
    std::lock_guard lk(m_mutex);
    if (!m_pdf) return out;   // the file was replaced by another format while we waited
    fz_page* volatile fp = nullptr;
    fz_try(ctx)
    {
        fp = fz_load_page(ctx, m_doc, page);
        pdf_page* pp = pdf_page_from_fz_page(ctx, fp);
        int i = 0;
        // MuPDF leaves links, popups and form fields out of this list.
        for (pdf_annot* a = pdf_first_annot(ctx, pp); a; a = pdf_next_annot(ctx, a), ++i) {
            const int type = pdf_annot_type(ctx, a);
            out.append(type == PDF_ANNOT_FREE_TEXT ? textBoxInfo(ctx, a) : AnnotInfo{});
            out.last().index = i;
            out.last().type = type;
            out.last().rect = toQ(pdf_bound_annot(ctx, a));
            out.last().contents = QString::fromUtf8(pdf_annot_contents(ctx, a));
            out.last().movable = isMovable(type);
            out.last().color = annotColor(ctx, a);
            if (pdf_annot_has_ink_list(ctx, a)) out.last().lineWidth = pdf_annot_border_width(ctx, a);
            if (withText && isTextMarkup(type))
                out.last().quoted = layoutLocked(ctx, page).textUnder(markupQuads(ctx, a));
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
            if (annotHit(ctx, a, p, tolerance))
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

bool Document::setAnnotColor(int page, int index, const QColor& color)
{
    float rgb[3];
    colorToFloats(color, rgb);
    return edit(page, "Change color", [&](fz_context* ctx, pdf_page* pp) {
        pdf_annot* a = nthAnnot(ctx, pp, index);
        if (!a) return;
        if (pdf_annot_type(ctx, a) == PDF_ANNOT_FREE_TEXT) {   // /C is the box; the text color is in /DA
            const AnnotInfo now = textBoxInfo(ctx, a);
            TextStyle style = now.style();
            style.color = color;
            setFreeText(ctx, a, now.text(), style);
        } else {
            pdf_set_annot_color(ctx, a, 3, rgb);
        }
        pdf_update_annot(ctx, a);
    });
}

bool Document::setAnnotLineWidth(int page, int index, float width)
{
    return edit(page, "Change line width", [&](fz_context* ctx, pdf_page* pp) {
        pdf_annot* a = nthAnnot(ctx, pp, index);
        if (!a) return;
        pdf_set_annot_border_width(ctx, a, width);
        pdf_update_annot(ctx, a);
    });
}

bool Document::setAnnotFontSize(int page, int index, float size)
{
    return edit(page, "Change font size", [&](fz_context* ctx, pdf_page* pp) {
        pdf_annot* a = nthAnnot(ctx, pp, index);
        if (!a) return;
        const AnnotInfo now = textBoxInfo(ctx, a);
        TextStyle style = now.style();
        style.size = size;
        setFreeText(ctx, a, now.text(), style);
        pdf_update_annot(ctx, a);
    });
}

bool Document::hasSignatures()
{
    fz_context* ctx = MuContext::get();
    std::lock_guard lk(m_mutex);
    if (!m_pdf) return false;
    volatile int flags = 0;
    // SigFlags bit 1 is the PDF spec's "SignaturesExist".
    fz_try(ctx) { flags = pdf_to_int(ctx, pdf_dict_getp(ctx, pdf_trailer(ctx, m_pdf), "Root/AcroForm/SigFlags")); }
    fz_catch(ctx) { flags = 0; }
    return flags & 1;
}

bool Document::saveBreaksSignatures()
{
    if (!hasSignatures()) return false;
    fz_context* ctx = MuContext::get();
    std::lock_guard lk(m_mutex);
    if (m_needsFullSave) return true;
    volatile int incremental = 0;
    fz_try(ctx) { incremental = pdf_can_be_saved_incrementally(ctx, m_pdf); }
    fz_catch(ctx) { incremental = 0; }
    return !incremental;
}

bool Document::changedOnDisk()
{
    std::lock_guard lk(m_mutex);
    struct stat now;
    if (stat(QFile::encodeName(m_path).constData(), &now) != 0) return false;   // gone: nothing to lose
    if (now.st_dev == m_fileId.st_dev && now.st_ino == m_fileId.st_ino && now.st_size == m_fileId.st_size &&
        now.st_mtim.tv_sec == m_fileId.st_mtim.tv_sec && now.st_mtim.tv_nsec == m_fileId.st_mtim.tv_nsec)
        return false;
    if (now.st_size != qint64(m_file->len)) return true;
    // The same bytes with a new time or inode are no change. Sync tools and
    // network mounts do that.
    QFile f(m_path);
    return !f.open(QIODevice::ReadOnly) ||
           f.readAll() != QByteArrayView(reinterpret_cast<const char*>(m_file->data), qsizetype(m_file->len));
}

// Writes the document over `path` and reopens it from there.
void Document::writeLocked(fz_context* ctx, const QString& path, bool incremental)
{
    ReplacementFile out(path);
    const QByteArray temp = QFile::encodeName(out.path());
    pdf_write_options o = pdf_default_write_options;
    if (incremental) {
        // MuPDF writes the bytes it was opened from, then appends the changes.
        // Fast, and keeps signatures valid.
        o.do_incremental = 1;
    } else {
        o.do_garbage = 1;
        o.do_compress = 1;
    }
    // Saving changes MuPDF's own state, so a second incremental save from the
    // same open document writes a broken file. Hence the reopening below, and
    // a full rewrite next time if this save fails.
    m_needsFullSave = true;
    MU_TRY(ctx, pdf_save_document(ctx, m_pdf, temp.constData(), &o));
    // Before reopening: if this fails, the open document still holds the edits.
    out.commit();
    openLocked(ctx, path);
}

void Document::save()
{
    if (!m_pdf) throw MuError("Only PDF documents can be saved");
    fz_context* ctx = MuContext::get();
    {
        std::lock_guard lk(m_mutex);
        volatile int incremental = 0;
        MU_TRY(ctx, incremental = pdf_can_be_saved_incrementally(ctx, m_pdf));
        // MuPDF 1.26 can drop redone changes from an incremental save, so
        // after any undo/redo the whole file is rewritten instead.
        writeLocked(ctx, m_path, incremental && !m_needsFullSave);
    }
    afterSave();
}

void Document::saveAs(const QString& newPath)
{
    const QString abs = QFileInfo(newPath).absoluteFilePath();
    if (ReplacementFile::resolve(abs) == ReplacementFile::resolve(m_path)) return save();
    if (!m_pdf) throw MuError("Only PDF documents can be saved");
    fz_context* ctx = MuContext::get();
    {
        std::lock_guard lk(m_mutex);
        writeLocked(ctx, abs, false);
    }
    afterSave();
}

void Document::afterSave()
{
    // The page versions stay: the pages look the same as before the save, so
    // the images already rendered are still right.
    setModified(false);
    emit pageChanged(-1);
    emit undoStateChanged();
}

void Document::reload()
{
    fz_context* ctx = MuContext::get();
    {
        std::lock_guard lk(m_mutex);
        openLocked(ctx, m_path);   // if this throws, nothing has changed
    }
    measurePages();
    setModified(false);
    emit pageSizesChanged();
    emit pageChanged(-1);
    emit undoStateChanged();
    emit reloaded();
}
