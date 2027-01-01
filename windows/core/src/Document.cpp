#include "Document.h"

#include "FileOps.h"
#include "MuContext.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <limits>
#include <thread>

namespace waddle {
namespace {

constexpr size_t kMaxCachedLists = 48;
constexpr size_t kMaxCachedTexts = 16;
constexpr float kFallbackWidth = 612;    // US Letter, for broken pages
constexpr float kFallbackHeight = 792;
constexpr float kNoteSize = 20;
constexpr double kNearText = 8;          // points; farther away, a drag may mean a scan's writing
constexpr double kMaxPictureSide = 3000; // pixels
constexpr std::chrono::seconds kMaxPictureTime(1);
constexpr float kSameRect = 0.01f;       // points
constexpr int kMaxOutlineDepth = 100;    // PdfDocument.Parse allows for it, and it bounds the recursion
constexpr int kMaxLabelTreeDepth = 50;
constexpr int kMaxLabelTreeNodes = 10000;
const char* const kTempSuffix = ".waddle-tmp";

// ---- JSON ----------------------------------------------------------------------------------

void appendString(std::string& out, const char* text)
{
    out += '"';
    for (const unsigned char* c = reinterpret_cast<const unsigned char*>(text); c && *c; ++c) {
        if (*c == '"' || *c == '\\') {
            out += '\\';
            out += char(*c);
        } else if (*c < 0x20) {
            char escape[8];
            std::snprintf(escape, sizeof escape, "\\u%04x", *c);
            out += escape;
        } else {
            out += char(*c);
        }
    }
    out += '"';
}

void appendNumber(std::string& out, double value)
{
    if (std::isnan(value) || std::isinf(value)) {
        out += "null";
        return;
    }
    char text[64];   // the biggest float has 39 digits before the point
    std::snprintf(text, sizeof text, "%.4f", value);
    out += text;
}

void appendRect(std::string& out, fz_rect r)
{
    out += '[';
    appendNumber(out, r.x0);
    out += ',';
    appendNumber(out, r.y0);
    out += ',';
    appendNumber(out, r.x1);
    out += ',';
    appendNumber(out, r.y1);
    out += ']';
}

// ---- Annotations ---------------------------------------------------------------------------

std::string colorHex(int components, const float c[4])
{
    float r = 0, g = 0, b = 0;
    if (components == 1) {
        r = g = b = c[0];
    } else if (components == 3) {
        r = c[0];
        g = c[1];
        b = c[2];
    } else if (components == 4) {
        r = (1 - c[0]) * (1 - c[3]);
        g = (1 - c[1]) * (1 - c[3]);
        b = (1 - c[2]) * (1 - c[3]);
    }
    char text[8];
    std::snprintf(text, sizeof text, "#%02X%02X%02X", int(std::lround(r * 255)), int(std::lround(g * 255)), int(std::lround(b * 255)));
    return text;
}

// A text box's font, size and colour, from its /DA string.
struct TextStyle {
    const char* font = nullptr;
    float size = 0;
    int components = 0;
    float color[4] = {0, 0, 0, 0};
};

TextStyle textStyle(fz_context* ctx, pdf_annot* a)
{
    TextStyle style;
    pdf_annot_default_appearance(ctx, a, &style.font, &style.size, &style.components, style.color);
    if (!std::isfinite(style.size)) style.size = 0;   // MuPDF takes "1e50" and "nan" as they are
    return style;
}

std::string annotationColor(fz_context* ctx, pdf_annot* a)
{
    if (pdf_annot_type(ctx, a) == PDF_ANNOT_FREE_TEXT) {   // /C is the box; the text colour is in /DA
        const TextStyle style = textStyle(ctx, a);
        return colorHex(style.components, style.color);
    }
    int components = 0;
    float c[4] = {0, 0, 0, 0};
    pdf_annot_color(ctx, a, &components, c);
    return colorHex(components, c);
}

// What is particular to text boxes, or empty values for the rest. Runs inside fz_try.
void appendTextBox(fz_context* ctx, std::string& out, pdf_annot* a)
{
    TextStyle style;
    if (a) style = textStyle(ctx, a);
    appendNumber(out, style.size);
    out += ",\"font\":";
    appendString(out, style.font);
    out += ",\"box\":";
    appendRect(out, a ? pdf_annot_rect(ctx, a) : fz_make_rect(0, 0, 0, 0));
    out += ",\"xhtml\":";
    appendString(out, a ? pdf_dict_get_text_string(ctx, pdf_annot_obj(ctx, a), PDF_NAME(RC)) : nullptr);
    out += ",\"xhtmlStyle\":";
    appendString(out, a ? pdf_dict_get_text_string(ctx, pdf_annot_obj(ctx, a), PDF_NAME(DS)) : nullptr);
}

bool isTextMarkup(int type)
{
    return type == PDF_ANNOT_HIGHLIGHT || type == PDF_ANNOT_UNDERLINE || type == PDF_ANNOT_SQUIGGLY ||
           type == PDF_ANNOT_STRIKE_OUT;
}

bool isUserAnnotation(int type)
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

pdf_annot* nthAnnotation(fz_context* ctx, pdf_page* page, int index)
{
    int i = 0;
    for (pdf_annot* a = pdf_first_annot(ctx, page); a; a = pdf_next_annot(ctx, a), ++i)
        if (i == index) return a;
    return nullptr;
}

// Whether the page has anything whose quoted text could be asked for. Runs inside fz_try.
bool hasTextMarkup(fz_context* ctx, pdf_page* page)
{
    for (pdf_annot* a = pdf_first_annot(ctx, page); a; a = pdf_next_annot(ctx, a))
        if (isTextMarkup(pdf_annot_type(ctx, a))) return true;
    return false;
}

double segmentDistance(fz_point p, fz_point a, fz_point b)
{
    const double dx = b.x - a.x, dy = b.y - a.y;
    const double lengthSquared = dx * dx + dy * dy;
    double t = lengthSquared > 0 ? ((p.x - a.x) * dx + (p.y - a.y) * dy) / lengthSquared : 0;
    t = std::clamp(t, 0.0, 1.0);
    const double cx = a.x + t * dx - p.x, cy = a.y + t * dy - p.y;
    return std::sqrt(cx * cx + cy * cy);
}

// Plain C (no objects with destructors) so it can run inside fz_try.
bool annotationHit(fz_context* ctx, pdf_annot* a, fz_point point, float tolerance)
{
    if (pdf_annot_has_ink_list(ctx, a)) {
        const double limit = tolerance + pdf_annot_border_width(ctx, a) / 2;
        const int strokes = pdf_annot_ink_list_count(ctx, a);
        for (int i = 0; i < strokes; ++i) {
            const int vertices = pdf_annot_ink_list_stroke_count(ctx, a, i);
            if (vertices == 1) {
                const fz_point only = pdf_annot_ink_list_stroke_vertex(ctx, a, i, 0);
                if (segmentDistance(point, only, only) <= limit) return true;
            }
            for (int k = 1; k < vertices; ++k)
                if (segmentDistance(point, pdf_annot_ink_list_stroke_vertex(ctx, a, i, k - 1),
                                    pdf_annot_ink_list_stroke_vertex(ctx, a, i, k)) <= limit)
                    return true;
        }
        return false;
    }
    if (pdf_annot_has_quad_points(ctx, a)) {
        const int count = pdf_annot_quad_point_count(ctx, a);
        for (int i = 0; i < count; ++i)
            if (fz_is_point_inside_rect(point, fz_expand_rect(fz_rect_from_quad(pdf_annot_quad_point(ctx, a, i)), tolerance)))
                return true;
        return false;
    }
    return fz_is_point_inside_rect(point, fz_expand_rect(pdf_bound_annot(ctx, a), tolerance));
}

// ---- Conversions ---------------------------------------------------------------------------

fz_point toFz(wdl_point p) { return fz_make_point(p.x, p.y); }
wdl_point fromFz(fz_point p) { return {p.x, p.y}; }
fz_quad toFz(const wdl_quad& q) { return fz_make_quad(q.ul.x, q.ul.y, q.ur.x, q.ur.y, q.ll.x, q.ll.y, q.lr.x, q.lr.y); }
wdl_quad fromFz(const fz_quad& q) { return {fromFz(q.ul), fromFz(q.ur), fromFz(q.ll), fromFz(q.lr)}; }

Point toPoint(fz_point p) { return {p.x, p.y}; }
Point toPoint(wdl_point p) { return {p.x, p.y}; }
PageText::Endpoint toPoint(const wdl_point* p) { return p ? PageText::Endpoint(toPoint(*p)) : std::nullopt; }
wdl_point fromPoint(Point p) { return {float(p.x), float(p.y)}; }
wdl_quad fromQuad(const Quad& q) { return {fromPoint(q.ul), fromPoint(q.ur), fromPoint(q.ll), fromPoint(q.lr)}; }

// Where a highlight or the like is.
std::vector<Quad> markupQuads(fz_context* ctx, pdf_annot* a)
{
    std::vector<Quad> quads;
    fz_try(ctx)
    {
        const int count = pdf_annot_quad_point_count(ctx, a);
        for (int i = 0; i < count; ++i) {
            const fz_quad q = pdf_annot_quad_point(ctx, a, i);
            quads.push_back({toPoint(q.ul), toPoint(q.ur), toPoint(q.ll), toPoint(q.lr)});
        }
    }
    fz_catch(ctx) { quads.clear(); }
    return quads;
}

std::vector<float> rgb(wdl_color c) { return {c.r, c.g, c.b}; }

int pageNumberOf(fz_context* ctx, fz_document* doc, fz_location location)
{
    volatile int page = -1;
    fz_try(ctx) { page = location.page < 0 ? -1 : fz_page_number_from_location(ctx, doc, location); }
    fz_catch(ctx) { page = -1; }
    return page;
}

void appendOutline(fz_context* ctx, fz_document* doc, fz_outline* item, std::string& out, int depth = 1)
{
    out += '[';
    for (bool first = true; item; item = item->next, first = false) {
        if (!first) out += ',';
        out += "{\"title\":";
        appendString(out, item->title);
        out += ",\"page\":" + std::to_string(pageNumberOf(ctx, doc, item->page));
        out += ",\"x\":";
        appendNumber(out, item->x);
        out += ",\"y\":";
        appendNumber(out, item->y);
        out += ",\"children\":";
        appendOutline(ctx, doc, depth < kMaxOutlineDepth ? item->down : nullptr, out, depth + 1);
        out += '}';
    }
    out += ']';
}

bool labelTreeEnds(fz_context* ctx, pdf_obj* node, int depth, int* nodesLeft)
{
    if (depth > kMaxLabelTreeDepth || --*nodesLeft < 0) return false;
    pdf_obj* kids = pdf_dict_get(ctx, node, PDF_NAME(Kids));
    for (int i = 0; i < pdf_array_len(ctx, kids); ++i)
        if (!labelTreeEnds(ctx, pdf_array_get(ctx, kids, i), depth + 1, nodesLeft)) return false;
    return true;
}

// MuPDF follows the /Kids of the page label tree without a limit. A tree that
// refers to itself overflows the stack, which fz_try can't catch.
bool canReadLabels(fz_context* ctx, pdf_document* pdf)
{
    if (!pdf) return true;
    int nodesLeft = kMaxLabelTreeNodes;
    volatile bool ok = false;
    fz_try(ctx) { ok = labelTreeEnds(ctx, pdf_dict_getp(ctx, pdf_trailer(ctx, pdf), "Root/PageLabels"), 0, &nodesLeft); }
    fz_catch(ctx) { ok = false; }
    return ok;
}

// MuPDF remembers the fonts it embedded for formatted text boxes, even after an undo removed
// them. The next box would use whatever has their object numbers by then.
void forgetEmbeddedFonts(fz_context* ctx, pdf_document* pdf)
{
    pdf_drop_resource_tables(ctx, pdf);
    pdf->resources.fonts = pdf->resources.colorspaces = nullptr;
}

// What `run` draws of the page. Plain C, so it can run inside fz_try.
template <typename Run>
fz_display_list* recordList(fz_context* ctx, fz_page* page, Run run)
{
    fz_display_list* const list = fz_new_display_list(ctx, fz_bound_page(ctx, page));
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
// stext-device.c). So replacements only reach the device once it has had some text. What comes before that is
// read as it is drawn. The device calls back on the thread that runs the page.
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

} // namespace

void dropCachedText(fz_context* ctx, CachedText* cached)
{
    fz_drop_stext_page(ctx, cached->text);
    delete cached;
}

fz_matrix pageMatrix(const wdl_rect& b, double scale, int rotation, fz_irect* full)
{
    fz_matrix ctm = fz_translate(-b.x0, -b.y0);
    ctm = fz_concat(ctm, fz_scale(float(scale), float(scale)));
    ctm = fz_concat(ctm, fz_rotate(float(rotation)));
    const fz_irect box = fz_round_rect(fz_transform_rect(fz_make_rect(b.x0, b.y0, b.x1, b.y1), ctm));
    // Move the (possibly rotated) page so its pixel box starts at 0,0.
    ctm = fz_concat(ctm, fz_translate(float(-box.x0), float(-box.y0)));
    *full = fz_make_irect(0, 0, box.x1 - box.x0, box.y1 - box.y0);
    return ctm;
}

// ---- Opening -------------------------------------------------------------------------------

Document::Document(const std::string& path)
    : m_path(path), m_stamp(files::stamp(path)), m_lists(kMaxCachedLists), m_annotationLists(kMaxCachedLists), m_texts(kMaxCachedTexts)
{
    fz_context* ctx = muContext();
    m_doc = openFile(ctx, path);
    m_pdf = pdf_specifics(ctx, m_doc);   // nullptr for EPUB, XPS, CBZ, images…
}

Document::~Document()
{
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    m_lists.clear(ctx);
    m_annotationLists.clear(ctx);
    m_texts.clear(ctx);
    fz_drop_document(ctx, m_doc);
}

fz_document* Document::openFile(fz_context* ctx, const std::string& path)
{
    fz_buffer* volatile buffer = nullptr;
    fz_document* volatile doc = nullptr;
    fz_try(ctx)
    {
        buffer = fz_read_file(ctx, path.c_str());
        doc = fz_open_document_with_buffer(ctx, path.c_str(), buffer);
    }
    fz_always(ctx) { fz_drop_buffer(ctx, buffer); }
    fz_catch(ctx) { throw MuError(fz_caught_message(ctx)); }
    return doc;
}

// Swaps in a freshly opened document. The caller has already written its edits to disk.
void Document::adopt(fz_context* ctx, fz_document* fresh)
{
    volatile int ok = 1;
    volatile int pages = 0;
    fz_try(ctx)
    {
        // Unlock with the password the user gave the first time.
        if (m_ready && fz_needs_password(ctx, fresh)) ok = fz_authenticate_password(ctx, fresh, m_password.c_str());
        if (ok) pages = fz_count_pages(ctx, fresh);
    }
    fz_catch(ctx)
    {
        fz_drop_document(ctx, fresh);
        throw MuError(fz_caught_message(ctx));
    }
    if (!ok || pages <= 0) {   // a PDF that another program is still writing can open with no pages
        fz_drop_document(ctx, fresh);
        throw MuError(ok ? "The document has no pages" : "The password for this document is no longer valid");
    }
    m_lists.clear(ctx);
    m_annotationLists.clear(ctx);
    m_texts.clear(ctx);
    m_hiddenPage = m_hiddenIndex = -1;
    fz_drop_document(ctx, m_doc);
    m_doc = fresh;
    m_pdf = pdf_specifics(ctx, m_doc);
    m_labelsReadable.reset();
    m_needsFullSave = false;
    if (m_pdf && m_ready) MU_TRY(ctx, pdf_enable_journal(ctx, m_pdf));
}

bool Document::needsPassword()
{
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    volatile int needs = 0;
    MU_TRY(ctx, needs = fz_needs_password(ctx, m_doc));
    return needs != 0;
}

bool Document::authenticate(const char* password)
{
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    volatile int ok = 0;
    MU_TRY(ctx, ok = fz_authenticate_password(ctx, m_doc, password));
    if (ok) m_password = password;
    return ok != 0;
}

void Document::finishOpen()
{
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    if (m_ready) return;
    if (m_pdf) MU_TRY(ctx, pdf_enable_journal(ctx, m_pdf));   // enables undo/redo
    m_ready = true;
}

int Document::pageCount()
{
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    volatile int count = 0;
    MU_TRY(ctx, count = fz_count_pages(ctx, m_doc));
    return count;
}

wdl_rect Document::pageBounds(int page)
{
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    fz_page* volatile p = nullptr;
    fz_rect r = fz_empty_rect;
    fz_try(ctx)
    {
        p = fz_load_page(ctx, m_doc, page);
        r = fz_bound_page(ctx, p);
    }
    fz_always(ctx) { fz_drop_page(ctx, p); }
    fz_catch(ctx) { r = fz_empty_rect; }
    if (r.x1 - r.x0 < 1 || r.y1 - r.y0 < 1)
        r = fz_make_rect(0, 0, kFallbackWidth, kFallbackHeight);
    return {r.x0, r.y0, r.x1, r.y1};
}

std::string Document::pageLabel(int page)
{
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    if (!m_labelsReadable) m_labelsReadable = canReadLabels(ctx, m_pdf);
    if (!*m_labelsReadable) return std::to_string(page + 1);
    fz_page* volatile p = nullptr;
    char label[64] = "";
    fz_try(ctx)
    {
        p = fz_load_page(ctx, m_doc, page);
        fz_page_label(ctx, p, label, sizeof label);
    }
    fz_always(ctx) { fz_drop_page(ctx, p); }
    fz_catch(ctx) { label[0] = 0; }
    return label[0] ? label : std::to_string(page + 1);
}

bool Document::isPdf()
{
    std::lock_guard lock(m_mutex);
    return m_pdf != nullptr;
}

// ---- Rendering -----------------------------------------------------------------------------

fz_display_list* Document::displayList(int page)
{
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    if (fz_display_list* cached = m_lists.find(page)) return fz_keep_display_list(ctx, cached);

    fz_page* volatile p = nullptr;
    fz_display_list* volatile list = nullptr;
    fz_try(ctx)
    {
        p = fz_load_page(ctx, m_doc, page);
        list = recordList(ctx, p, [&](fz_device* dev) { fz_run_page_contents(ctx, p, dev, fz_identity, nullptr); });
    }
    fz_always(ctx) { fz_drop_page(ctx, p); }
    fz_catch(ctx) { throw MuError(fz_caught_message(ctx)); }

    m_lists.insert(ctx, page, list);
    return fz_keep_display_list(ctx, list);
}

fz_display_list* Document::annotationList(int page)
{
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    if (fz_display_list* cached = m_annotationLists.find(page)) return fz_keep_display_list(ctx, cached);

    fz_page* volatile p = nullptr;
    fz_display_list* volatile list = nullptr;
    fz_try(ctx)
    {
        p = fz_load_page(ctx, m_doc, page);
        list = recordList(ctx, p, [&](fz_device* dev) {
            if (m_pdf && page == m_hiddenPage) {
                int index = 0;
                for (pdf_annot* a = pdf_first_annot(ctx, pdf_page_from_fz_page(ctx, p)); a; a = pdf_next_annot(ctx, a), ++index)
                    if (index != m_hiddenIndex) pdf_run_annot(ctx, a, dev, fz_identity, nullptr);
            } else {
                fz_run_page_annots(ctx, p, dev, fz_identity, nullptr);
            }
            fz_run_page_widgets(ctx, p, dev, fz_identity, nullptr);
        });
    }
    fz_always(ctx) { fz_drop_page(ctx, p); }
    fz_catch(ctx) { throw MuError(fz_caught_message(ctx)); }

    m_annotationLists.insert(ctx, page, list);
    return fz_keep_display_list(ctx, list);
}

void Document::render(int page, const wdl_render_request& request, uint8_t* pixels, int width, int height, int stride)
{
    fz_context* ctx = muContext();

    fz_irect full;
    const fz_matrix ctm = pageMatrix(request.bounds, request.scale, request.rotation, &full);
    fz_irect area = full;
    if (request.tile_width > 0) {
        area = fz_intersect_irect(full, fz_make_irect(request.tile_x, request.tile_y,
                                                      request.tile_x + request.tile_width,
                                                      request.tile_y + request.tile_height));
    }
    if (fz_is_empty_irect(area) || area.x1 - area.x0 != width || area.y1 - area.y0 != height)
        throw MuError("The render buffer doesn't match the page");

    // Each takes and releases the document lock.
    fz_display_list* list = displayList(page);
    fz_display_list* annotations = nullptr;
    try {
        annotations = annotationList(page);
    } catch (const MuError&) {
        // A page with broken annotations still shows its contents.
    }
    fz_pixmap* volatile pix = nullptr;
    fz_device* volatile dev = nullptr;
    fz_try(ctx)
    {
        // Wraps the caller's buffer, so the pixels aren't copied. BGRA is what Direct2D draws directly.
        pix = fz_new_pixmap_with_data(ctx, fz_device_bgr(ctx), width, height, nullptr, 1, stride, pixels);
        pix->x = area.x0;
        pix->y = area.y0;
        fz_clear_pixmap_with_value(ctx, pix, 0xff);
        dev = fz_new_draw_device(ctx, fz_identity, pix);
        fz_run_display_list(ctx, list, dev, ctm, fz_rect_from_irect(area), nullptr);
        if (annotations) fz_run_display_list(ctx, annotations, dev, ctm, fz_rect_from_irect(area), nullptr);
        fz_close_device(ctx, dev);
        if (request.dark) fz_invert_pixmap_luminance(ctx, pix);
    }
    fz_always(ctx)
    {
        fz_drop_device(ctx, dev);
        fz_drop_pixmap(ctx, pix);
        fz_drop_display_list(ctx, list);
        fz_drop_display_list(ctx, annotations);
    }
    fz_catch(ctx) { throw MuError(fz_caught_message(ctx)); }
}

// ---- Text ----------------------------------------------------------------------------------

CachedText* Document::textLocked(fz_context* ctx, int page)
{
    if (CachedText* cached = m_texts.find(page)) return cached;
    fz_page* volatile p = nullptr;
    fz_stext_page* volatile text = nullptr;
    fz_device* volatile dev = nullptr;
    fz_stext_options options{};
    options.flags = FZ_STEXT_PRESERVE_WHITESPACE;
    fz_try(ctx)
    {
        // As fz_new_stext_page_from_page does.
        p = fz_load_page(ctx, m_doc, page);
        text = fz_new_stext_page(ctx, fz_bound_page(ctx, p));
        dev = fz_new_stext_device(ctx, text, &options);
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
        fz_drop_stext_page(ctx, text);
        throw MuError(fz_caught_message(ctx));
    }
    auto* cached = new CachedText;
    cached->text = text;
    m_texts.insert(ctx, page, cached);
    return cached;
}

const PageText& Document::layoutLocked(fz_context* ctx, int page)
{
    CachedText* cached = textLocked(ctx, page);
    if (!cached->layout) cached->layout = std::make_unique<PageText>(ctx, cached->text);
    return *cached->layout;
}

const PageText& Document::pictureLocked(fz_context* ctx, int page)
{
    const PageText& layout = layoutLocked(ctx, page);
    CachedText* cached = textLocked(ctx, page);
    if (cached->picture) return *cached->picture;
    GrayImage gray;
    double scale = 1;
    Point origin;
    fz_cookie cookie{};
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
    const double width = bounds.x1 - bounds.x0, height = bounds.y1 - bounds.y0;
    scale = std::min(2.0, kMaxPictureSide / std::max({1.0, width, height}));
    origin = {bounds.x0, bounds.y0};
    gray.width = std::max(1, int(std::ceil(width * scale)));
    gray.height = std::max(1, int(std::ceil(height * scale)));
    gray.pixels.assign(size_t(gray.width) * size_t(gray.height), 255);
    const fz_matrix ctm = fz_pre_translate(fz_scale(float(scale), float(scale)), -bounds.x0, -bounds.y0);
    {
        // The user is waiting, with the button down. Pages that take longer than this are drawings, not scans.
        std::mutex waiting;
        std::condition_variable_any done;
        const std::jthread watch([&](std::stop_token stop) {
            std::unique_lock lock(waiting);
            done.wait_for(lock, stop, kMaxPictureTime, [] { return false; });
            cookie.abort = 1;
        });
        fz_pixmap* volatile pix = nullptr;
        fz_device* volatile dev = nullptr;
        fz_try(ctx)
        {
            pix = fz_new_pixmap_with_data(ctx, fz_device_gray(ctx), gray.width, gray.height, nullptr, 0, gray.width, gray.pixels.data());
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
        fz_catch(ctx) { std::fill(gray.pixels.begin(), gray.pixels.end(), uint8_t(255)); }
    }
    cached->picture = std::make_unique<PageText>(gray, scale, origin, layout);
    return *cached->picture;
}

// A scanned page has no text, or only a stamp somewhere. There the lines in its picture count.
const PageText& Document::textAtLocked(fz_context* ctx, int page, const wdl_point* at)
{
    const PageText& layout = layoutLocked(ctx, page);
    if (!at) {   // a whole page in the middle, possibly a scan with just a stamp as text
        if (layout.lineCount() > 3) return layout;
        const PageText& picture = pictureLocked(ctx, page);
        return layout.isEmpty() || picture.lineCount() > 10 ? picture : layout;
    }
    const double away = layout.distanceTo(toPoint(*at));
    if (away <= kNearText) return layout;
    const PageText& picture = pictureLocked(ctx, page);
    return layout.isEmpty() || picture.distanceTo(toPoint(*at)) < std::min(away, 2 * kNearText) ? picture : layout;
}

int Document::highlightSelection(int page, const wdl_point* a, const wdl_point* b, wdl_quad* quads, int capacity)
{
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    const std::vector<Quad> found = textAtLocked(ctx, page, a ? a : b).quads(toPoint(a), toPoint(b));
    const int count = std::min(capacity, int(found.size()));
    for (int i = 0; i < count; ++i) quads[i] = fromQuad(found[size_t(i)]);
    return int(found.size());
}

std::string Document::copySelection(int page, const wdl_point* a, const wdl_point* b)
{
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    return textAtLocked(ctx, page, a ? a : b).text(toPoint(a), toPoint(b));
}

std::string Document::pageText(int page, std::vector<wdl_quad>* quads)
{
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    const PageText& text = layoutLocked(ctx, page);
    for (const Quad& q : text.allQuads()) quads->push_back(fromQuad(q));
    return text.allText();
}

void Document::snapSelection(int page, wdl_point* a, wdl_point* b, int mode)
{
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    Point start = toPoint(*a), end = toPoint(*b);
    textAtLocked(ctx, page, a).snap(start, end, mode == WDL_SNAP_LINES);
    *a = fromPoint(start);
    *b = fromPoint(end);
}

int Document::search(int page, const char* needle, wdl_quad* quads, int* starts, int capacity)
{
    fz_context* ctx = muContext();
    std::vector<fz_quad> hits(size_t(capacity), fz_quad{});
    volatile int count = 0;
    {
        std::lock_guard lock(m_mutex);
        fz_stext_page* text = textLocked(ctx, page)->text;
        MU_TRY(ctx, count = fz_search_stext_page(ctx, text, needle, starts, hits.data(), capacity));
    }
    for (int i = 0; i < count; ++i) quads[i] = fromFz(hits[size_t(i)]);
    return count;
}

int Document::pageChars(int page, wdl_char* chars, int capacity)
{
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    fz_stext_page* text = textLocked(ctx, page)->text;
    int count = 0;
    int lineNumber = 0;
    for (fz_stext_block* block = text->first_block; block; block = block->next) {
        if (block->type != FZ_STEXT_BLOCK_TEXT) continue;
        for (fz_stext_line* line = block->u.t.first_line; line; line = line->next, ++lineNumber) {
            for (fz_stext_char* c = line->first_char; c; c = c->next, ++count) {
                if (chars && count < capacity) chars[count] = {c->c, lineNumber, fromFz(c->quad)};
            }
        }
    }
    return chars ? std::min(count, capacity) : count;
}

// ---- Navigation ----------------------------------------------------------------------------

std::string Document::linksJson(int page)
{
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    fz_page* volatile p = nullptr;
    fz_link* volatile links = nullptr;
    fz_try(ctx)
    {
        p = fz_load_page(ctx, m_doc, page);
        links = fz_load_links(ctx, p);
    }
    fz_catch(ctx)
    {
        fz_drop_page(ctx, p);
        throw MuError(fz_caught_message(ctx));
    }
    std::string out = "[";
    for (fz_link* link = links; link; link = link->next) {
        if (!link->uri) continue;
        if (out.size() > 1) out += ',';
        out += "{\"rect\":";
        appendRect(out, link->rect);
        out += ",\"uri\":";
        appendString(out, link->uri);
        out += '}';
    }
    out += ']';
    fz_drop_link(ctx, links);
    fz_drop_page(ctx, p);
    return out;
}

void Document::resolveLink(const char* uri, int* page, float* x, float* y)
{
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    float linkX = std::numeric_limits<float>::quiet_NaN();
    float linkY = linkX;
    volatile int number = -1;
    fz_try(ctx)
    {
        const fz_location location = fz_resolve_link(ctx, m_doc, uri, &linkX, &linkY);
        number = location.page < 0 ? -1 : fz_page_number_from_location(ctx, m_doc, location);
    }
    fz_catch(ctx) { number = -1; }
    *page = number;
    *x = linkX;
    *y = linkY;
}

std::string Document::outlineJson()
{
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    fz_outline* volatile outline = nullptr;
    fz_try(ctx) { outline = fz_load_outline(ctx, m_doc); }
    fz_catch(ctx) { outline = nullptr; }   // a broken outline shouldn't stop the document
    std::string out;
    appendOutline(ctx, m_doc, outline, out);
    fz_drop_outline(ctx, outline);
    return out;
}

// ---- Annotations ---------------------------------------------------------------------------

std::string Document::annotationsJson(int page, bool withText)
{
    if (!isPdf()) return "[]";
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    fz_page* volatile p = nullptr;
    // Most pages have no markup, and extracting a page's text costs far more than looking.
    // layoutLocked throws, so it can't be called inside fz_try.
    volatile bool needsText = false;
    if (withText) {
        fz_try(ctx)
        {
            p = fz_load_page(ctx, m_doc, page);
            needsText = hasTextMarkup(ctx, pdf_page_from_fz_page(ctx, p));
        }
        fz_always(ctx)
        {
            fz_drop_page(ctx, p);
            p = nullptr;
        }
        fz_catch(ctx) { throw MuError(fz_caught_message(ctx)); }
    }
    const PageText* text = needsText ? &layoutLocked(ctx, page) : nullptr;
    std::string out = "[";
    fz_try(ctx)
    {
        p = fz_load_page(ctx, m_doc, page);
        pdf_page* pdfPage = pdf_page_from_fz_page(ctx, p);
        int index = 0;
        for (pdf_annot* a = pdf_first_annot(ctx, pdfPage); a; a = pdf_next_annot(ctx, a), ++index) {
            const int type = pdf_annot_type(ctx, a);
            if (!isUserAnnotation(type)) continue;
            if (out.size() > 1) out += ',';
            out += "{\"index\":" + std::to_string(index) + ",\"type\":" + std::to_string(type) + ",\"rect\":";
            appendRect(out, pdf_bound_annot(ctx, a));
            out += ",\"contents\":";
            appendString(out, pdf_annot_contents(ctx, a));
            out += isMovable(type) ? ",\"movable\":true" : ",\"movable\":false";
            out += ",\"color\":";
            appendString(out, annotationColor(ctx, a).c_str());
            out += ",\"lineWidth\":";
            appendNumber(out, pdf_annot_has_ink_list(ctx, a) ? pdf_annot_border_width(ctx, a) : 0);
            out += ",\"fontSize\":";
            appendTextBox(ctx, out, type == PDF_ANNOT_FREE_TEXT ? a : nullptr);
            out += ",\"quoted\":";
            appendString(out, text && isTextMarkup(type) ? text->textUnder(markupQuads(ctx, a)).c_str() : "");
            out += '}';
        }
    }
    fz_always(ctx) { fz_drop_page(ctx, p); }
    fz_catch(ctx) { throw MuError(fz_caught_message(ctx)); }
    out += ']';
    return out;
}

int Document::annotationAt(int page, wdl_point point, float tolerance)
{
    if (!isPdf()) return -1;
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    fz_page* volatile p = nullptr;
    volatile int hit = -1;
    fz_try(ctx)
    {
        p = fz_load_page(ctx, m_doc, page);
        pdf_page* pdfPage = pdf_page_from_fz_page(ctx, p);
        int index = 0;
        for (pdf_annot* a = pdf_first_annot(ctx, pdfPage); a; a = pdf_next_annot(ctx, a), ++index)
            if (isUserAnnotation(pdf_annot_type(ctx, a)) && annotationHit(ctx, a, toFz(point), tolerance))
                hit = index;   // keep going: the last one is drawn on top
    }
    fz_always(ctx) { fz_drop_page(ctx, p); }
    fz_catch(ctx) { hit = -1; }
    return hit;
}

void Document::edit(int page, const char* name, const std::function<void(fz_context*, pdf_page*)>& change)
{
    edit({&page, 1}, name, [&](fz_context* ctx, pdf_page* p, size_t) { change(ctx, p); });
}

void Document::edit(std::span<const int> pages, const char* name, const std::function<void(fz_context*, pdf_page*, size_t)>& change)
{
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    if (!m_pdf) throw MuError("Only PDF documents can be edited");
    char failure[512] = "";
    fz_page* volatile p = nullptr;
    volatile int began = 0;
    fz_try(ctx)
    {
        pdf_begin_operation(ctx, m_pdf, name);   // one undo step
        began = 1;
        for (size_t i = 0; i < pages.size(); ++i) {
            p = fz_load_page(ctx, m_doc, pages[i]);
            change(ctx, pdf_page_from_fz_page(ctx, p), i);
            fz_drop_page(ctx, p);
            p = nullptr;
        }
        pdf_end_operation(ctx, m_pdf);
        began = 0;
    }
    fz_always(ctx) { fz_drop_page(ctx, p); }
    fz_catch(ctx)
    {
        std::snprintf(failure, sizeof failure, "%s", fz_caught_message(ctx));
        if (began) {
            pdf_abandon_operation(ctx, m_pdf);
            forgetEmbeddedFonts(ctx, m_pdf);
        }
    }
    // Every edit is one of annotations. The page under them stays as it is, and reading it
    // again would hold up the next stroke of the pen.
    for (int page : pages) {
        m_annotationLists.erase(ctx, page);
        if (!failure[0] && m_hiddenPage == page) m_hiddenPage = m_hiddenIndex = -1;
    }
    if (failure[0]) throw MuError(failure);
}

void Document::addMarkup(std::span<const int> pages, const int* counts, int kind, const wdl_quad* quads, int count,
                         wdl_color color, bool replaceLast)
{
    std::vector<fz_quad> converted;
    converted.reserve(size_t(count));
    for (int i = 0; i < count; ++i) converted.push_back(toFz(quads[i]));
    std::vector<float> components = rgb(color);
    const enum pdf_annot_type type = kind == WDL_MARKUP_HIGHLIGHT ? PDF_ANNOT_HIGHLIGHT
                                   : kind == WDL_MARKUP_UNDERLINE ? PDF_ANNOT_UNDERLINE
                                                                  : PDF_ANNOT_STRIKE_OUT;
    int offset = 0;
    edit(pages, "Markup", [&](fz_context* ctx, pdf_page* p, size_t i) {
        if (replaceLast) {
            pdf_annot* last = pdf_first_annot(ctx, p);
            while (last && pdf_next_annot(ctx, last)) last = pdf_next_annot(ctx, last);
            if (last) pdf_delete_annot(ctx, p, last);
        }
        pdf_annot* a = pdf_create_annot(ctx, p, type);
        fz_try(ctx)
        {
            pdf_set_annot_quad_points(ctx, a, counts[i], converted.data() + offset);
            pdf_set_annot_color(ctx, a, 3, components.data());
            pdf_update_annot(ctx, a);   // regenerates the appearance stream
        }
        fz_always(ctx) { pdf_drop_annot(ctx, a); }
        fz_catch(ctx) { fz_rethrow(ctx); }
        offset += counts[i];
    });
}

void Document::addNote(int page, wdl_point position, const char* text, wdl_color color)
{
    std::vector<float> components = rgb(color);
    const fz_rect rect = fz_make_rect(position.x, position.y, position.x + kNoteSize, position.y + kNoteSize);
    edit(page, "Note", [&](fz_context* ctx, pdf_page* p) {
        pdf_annot* a = pdf_create_annot(ctx, p, PDF_ANNOT_TEXT);
        pdf_set_annot_rect(ctx, a, rect);
        pdf_set_annot_contents(ctx, a, text);
        pdf_set_annot_color(ctx, a, 3, components.data());
        pdf_update_annot(ctx, a);
        pdf_drop_annot(ctx, a);
    });
}

void Document::addFreeText(int page, wdl_rect rect, const wdl_box_text& text)
{
    edit(page, "Text box", [&](fz_context* ctx, pdf_page* p) {
        pdf_annot* a = pdf_create_annot(ctx, p, PDF_ANNOT_FREE_TEXT);
        pdf_set_annot_rect(ctx, a, fz_make_rect(rect.x0, rect.y0, rect.x1, rect.y1));
        setFreeText(ctx, a, text);
        pdf_update_annot(ctx, a);
        pdf_drop_annot(ctx, a);
    });
}

void Document::editFreeText(int page, int index, wdl_rect rect, const wdl_box_text* text)
{
    edit(page, "Edit text box", [&](fz_context* ctx, pdf_page* p) {
        pdf_annot* a = nthAnnotation(ctx, p, index);
        if (!a || pdf_annot_type(ctx, a) != PDF_ANNOT_FREE_TEXT) return;
        const fz_rect old = pdf_annot_rect(ctx, a);
        if (std::abs(old.x0 - rect.x0) + std::abs(old.y0 - rect.y0) + std::abs(old.x1 - rect.x1) + std::abs(old.y1 - rect.y1) > kSameRect)
            pdf_set_annot_rect(ctx, a, fz_make_rect(rect.x0, rect.y0, rect.x1, rect.y1));
        if (text) setFreeText(ctx, a, *text);
        pdf_update_annot(ctx, a);
    });
}

std::unique_ptr<TextBox> Document::openTextBox(int page, int index)
{
    auto box = std::make_unique<TextBox>(pageBounds(page));
    if (index < 0) return box;
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    if (!m_pdf) throw MuError("Only PDF documents can be edited");
    fz_page* volatile p = nullptr;
    fz_try(ctx)
    {
        p = fz_load_page(ctx, m_doc, page);
        pdf_page* pdfPage = pdf_page_from_fz_page(ctx, p);
        if (pdf_annot* a = nthAnnotation(ctx, pdfPage, index))
            box->copyLook(ctx, a, pdf_dict_get_inheritable_int(ctx, pdfPage->obj, PDF_NAME(Rotate)));
    }
    fz_always(ctx) { fz_drop_page(ctx, p); }
    fz_catch(ctx) { throw MuError(fz_caught_message(ctx)); }
    return box;
}

void Document::addInk(int page, const wdl_point* points, int count, float width, wdl_color color)
{
    std::vector<fz_point> converted;
    converted.reserve(size_t(count));
    for (int i = 0; i < count; ++i) converted.push_back(toFz(points[i]));
    std::vector<float> components = rgb(color);
    edit(page, "Ink", [&](fz_context* ctx, pdf_page* p) {
        pdf_annot* a = pdf_create_annot(ctx, p, PDF_ANNOT_INK);
        pdf_set_annot_border_width(ctx, a, width);
        pdf_set_annot_ink_list(ctx, a, 1, &count, converted.data());
        pdf_set_annot_color(ctx, a, 3, components.data());
        pdf_update_annot(ctx, a);
        pdf_drop_annot(ctx, a);
    });
}

void Document::deleteAnnotation(int page, int index)
{
    edit(page, "Delete annotation", [&](fz_context* ctx, pdf_page* p) {
        if (pdf_annot* a = nthAnnotation(ctx, p, index)) pdf_delete_annot(ctx, p, a);
    });
}

void Document::setAnnotationContents(int page, int index, const char* text)
{
    edit(page, "Edit note", [&](fz_context* ctx, pdf_page* p) {
        if (pdf_annot* a = nthAnnotation(ctx, p, index)) {
            pdf_set_annot_contents(ctx, a, text);
            pdf_update_annot(ctx, a);
        }
    });
}

void Document::moveAnnotation(int page, int index, float dx, float dy)
{
    std::vector<int> sizes;
    std::vector<fz_point> points;
    std::vector<fz_quad> quads;
    edit(page, "Move annotation", [&](fz_context* ctx, pdf_page* p) {
        pdf_annot* a = nthAnnotation(ctx, p, index);
        if (!a) return;
        if (pdf_annot_has_ink_list(ctx, a)) {
            const int strokes = pdf_annot_ink_list_count(ctx, a);
            sizes.resize(size_t(strokes));
            for (int i = 0; i < strokes; ++i) {
                sizes[size_t(i)] = pdf_annot_ink_list_stroke_count(ctx, a, i);
                for (int k = 0; k < sizes[size_t(i)]; ++k) {
                    const fz_point v = pdf_annot_ink_list_stroke_vertex(ctx, a, i, k);
                    points.push_back(fz_make_point(v.x + dx, v.y + dy));
                }
            }
            pdf_set_annot_ink_list(ctx, a, strokes, sizes.data(), points.data());
        } else if (pdf_annot_has_quad_points(ctx, a)) {
            const int count = pdf_annot_quad_point_count(ctx, a);
            for (int i = 0; i < count; ++i)
                quads.push_back(fz_transform_quad(pdf_annot_quad_point(ctx, a, i), fz_translate(dx, dy)));
            pdf_set_annot_quad_points(ctx, a, count, quads.data());
        } else {
            const fz_rect r = pdf_annot_rect(ctx, a);
            pdf_set_annot_rect(ctx, a, fz_make_rect(r.x0 + dx, r.y0 + dy, r.x1 + dx, r.y1 + dy));
        }
        pdf_update_annot(ctx, a);
    });
}

void Document::setAnnotationColor(int page, int index, wdl_color color)
{
    std::vector<float> components = rgb(color);
    edit(page, "Change colour", [&](fz_context* ctx, pdf_page* p) {
        pdf_annot* a = nthAnnotation(ctx, p, index);
        if (!a) return;
        pdf_set_annot_color(ctx, a, 3, components.data());
        pdf_update_annot(ctx, a);
    });
}

void Document::setAnnotationLineWidth(int page, int index, float width)
{
    edit(page, "Change line width", [&](fz_context* ctx, pdf_page* p) {
        pdf_annot* a = nthAnnotation(ctx, p, index);
        if (!a) return;
        pdf_set_annot_border_width(ctx, a, width);
        pdf_update_annot(ctx, a);
    });
}

bool Document::canUndo()
{
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    if (!m_pdf) return false;
    volatile int can = 0;
    fz_try(ctx) { can = pdf_can_undo(ctx, m_pdf); }
    fz_catch(ctx) { can = 0; }
    return can != 0;
}

bool Document::canRedo()
{
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    if (!m_pdf) return false;
    volatile int can = 0;
    fz_try(ctx) { can = pdf_can_redo(ctx, m_pdf); }
    fz_catch(ctx) { can = 0; }
    return can != 0;
}

void Document::undo()
{
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    if (!m_pdf) return;
    m_needsFullSave = true;
    MU_TRY(ctx, pdf_undo(ctx, m_pdf));
    forgetEdits(ctx);
}

void Document::redo()
{
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    if (!m_pdf) return;
    m_needsFullSave = true;
    MU_TRY(ctx, pdf_redo(ctx, m_pdf));
    forgetEdits(ctx);
}

void Document::forgetEdits(fz_context* ctx)
{
    forgetEmbeddedFonts(ctx, m_pdf);
    m_annotationLists.clear(ctx);   // we don't know which page changed, but only annotations ever do
    m_hiddenPage = m_hiddenIndex = -1;
}

void Document::hideAnnotation(int page, int index)
{
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    m_annotationLists.erase(ctx, m_hiddenPage);
    m_annotationLists.erase(ctx, page);
    m_hiddenPage = index < 0 ? -1 : page;
    m_hiddenIndex = index;
}

// ---- Saving --------------------------------------------------------------------------------

bool Document::hasSignaturesLocked(fz_context* ctx)
{
    if (!m_pdf) return false;
    volatile int flags = 0;
    // SigFlags bit 1 is the PDF spec's "SignaturesExist".
    fz_try(ctx) { flags = pdf_to_int(ctx, pdf_dict_getp(ctx, pdf_trailer(ctx, m_pdf), "Root/AcroForm/SigFlags")); }
    fz_catch(ctx) { flags = 0; }
    return (flags & 1) != 0;
}

bool Document::hasSignatures()
{
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    return hasSignaturesLocked(ctx);
}

bool Document::saveBreaksSignatures()
{
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    if (!hasSignaturesLocked(ctx)) return false;
    if (m_needsFullSave) return true;
    volatile int incremental = 0;
    fz_try(ctx) { incremental = pdf_can_be_saved_incrementally(ctx, m_pdf); }
    fz_catch(ctx) { incremental = 0; }
    return incremental == 0;
}

bool Document::changedOnDisk()
{
    std::lock_guard lock(m_mutex);
    const files::Stamp now = files::stamp(m_path);
    return now != files::Stamp{} && now != m_stamp;   // a missing file has nothing to lose
}

// Never writes over the target directly: a failed save must leave it untouched.
void Document::writeAndReplace(fz_context* ctx, const std::string& target, bool incremental)
{
    const std::string temp = target + kTempSuffix;
    files::remove(temp);
    pdf_write_options options = pdf_default_write_options;
    if (incremental) {
        // Append the changes to a copy. Fast, and keeps signatures valid. If the file is gone,
        // MuPDF writes the bytes it was opened from first.
        if (files::exists(target)) files::copy(target, temp);
        options.do_incremental = 1;
    } else {
        options.do_garbage = 1;
        options.do_compress = 1;
    }
    // From here on MuPDF counts this save as done, even if it fails. Until the document is
    // reopened, another incremental save would point at changes the file doesn't have.
    m_needsFullSave = true;
    fz_try(ctx) { pdf_save_document(ctx, m_pdf, temp.c_str(), &options); }
    fz_catch(ctx)
    {
        files::remove(temp);
        throw MuError(fz_caught_message(ctx));
    }
    try {
        files::replace(temp, target);
    } catch (const MuError&) {
        // A swap that ended half-way can leave the temp file as the only copy.
        if (files::exists(target)) files::remove(temp);
        throw;
    }
}

void Document::save()
{
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    if (!m_pdf) throw MuError("Only PDF documents can be saved");
    const std::string target = files::finalPath(m_path);
    files::requireWritable(target);
    volatile int incremental = 0;
    MU_TRY(ctx, incremental = pdf_can_be_saved_incrementally(ctx, m_pdf));
    // MuPDF 1.26 can drop redone changes from an incremental save, so
    // after any undo/redo the whole file is rewritten instead.
    writeAndReplace(ctx, target, incremental != 0 && !m_needsFullSave);
    m_stamp = files::stamp(target);   // even if reopening fails, what's there now is ours
    // MuPDF's state doesn't follow its own appends, so a second incremental
    // save into the same open document would corrupt the file. Reopen instead.
    adopt(ctx, openFile(ctx, m_path));
}

void Document::saveAs(const std::string& path)
{
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    if (!m_pdf) throw MuError("Only PDF documents can be saved");
    const std::string target = files::finalPath(path);
    files::requireWritable(target);
    // A full save, because an incremental one needs the original bytes at the new path.
    writeAndReplace(ctx, target, false);
    const files::Stamp stamp = files::stamp(target);
    adopt(ctx, openFile(ctx, path));
    m_path = path;
    m_stamp = stamp;
}

void Document::reload()
{
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    // Before reading, so a change made meanwhile counts as one.
    const files::Stamp stamp = files::stamp(m_path);
    adopt(ctx, openFile(ctx, m_path));
    m_stamp = stamp;
}

} // namespace waddle
