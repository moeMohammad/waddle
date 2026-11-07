#include "Document.h"

#include "MuContext.h"

namespace waddle {
namespace {

constexpr size_t kMaxCachedLists = 64;
constexpr float kFallbackWidth = 612;    // US Letter, for broken pages
constexpr float kFallbackHeight = 792;

} // namespace

fz_matrix pageMatrix(const wdl_rect& b, double scale, int rotation, fz_irect* full)
{
    fz_matrix ctm = fz_translate(-b.x0, -b.y0);
    ctm = fz_concat(ctm, fz_scale(float(scale), float(scale)));
    ctm = fz_concat(ctm, fz_rotate(float(rotation)));
    const fz_irect box = fz_round_rect(fz_transform_rect(fz_make_rect(b.x0, b.y0, b.x1, b.y1), ctm));
    // Move the (possibly rotated) page so its pixel box starts at 0,0.
    ctm = fz_concat(ctm, fz_translate(float(-box.x0), float(-box.y0)));
    if (full) *full = fz_make_irect(0, 0, box.x1 - box.x0, box.y1 - box.y0);
    return ctm;
}

Document::Document(const std::string& path)
{
    fz_context* ctx = muContext();
    fz_document* volatile doc = nullptr;
    MU_TRY(ctx, doc = fz_open_document(ctx, path.c_str()));
    m_doc = doc;
    m_pdf = pdf_specifics(ctx, m_doc);   // nullptr for EPUB, XPS, CBZ, images…
}

Document::~Document()
{
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    for (const auto& entry : m_lists) fz_drop_display_list(ctx, entry.second);
    fz_drop_document(ctx, m_doc);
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
    return ok != 0;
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
    if (fz_is_empty_rect(r) || r.x1 - r.x0 < 1 || r.y1 - r.y0 < 1)
        r = fz_make_rect(0, 0, kFallbackWidth, kFallbackHeight);
    return {r.x0, r.y0, r.x1, r.y1};
}

std::string Document::title()
{
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    char buffer[512];
    volatile int length = -1;
    fz_try(ctx) { length = fz_lookup_metadata(ctx, m_doc, FZ_META_INFO_TITLE, buffer, sizeof buffer); }
    fz_catch(ctx) { length = -1; }
    return length > 0 ? std::string(buffer) : std::string();
}

bool Document::isPdf()
{
    return m_pdf != nullptr;
}

fz_display_list* Document::displayList(int page)
{
    fz_context* ctx = muContext();
    std::lock_guard lock(m_mutex);
    if (auto found = m_lists.find(page); found != m_lists.end()) {
        m_listOrder.remove(page);
        m_listOrder.push_back(page);
        return fz_keep_display_list(ctx, found->second);
    }

    fz_page* volatile p = nullptr;
    fz_display_list* volatile list = nullptr;
    fz_try(ctx)
    {
        p = fz_load_page(ctx, m_doc, page);
        list = fz_new_display_list_from_page(ctx, p);
    }
    fz_always(ctx) { fz_drop_page(ctx, p); }
    fz_catch(ctx) { throw MuError(fz_caught_message(ctx)); }

    m_lists[page] = list;
    m_listOrder.push_back(page);
    while (m_listOrder.size() > kMaxCachedLists) {
        const int oldest = m_listOrder.front();
        m_listOrder.pop_front();
        fz_drop_display_list(ctx, m_lists[oldest]);
        m_lists.erase(oldest);
    }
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

    fz_display_list* list = displayList(page);   // takes and releases the document lock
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
        fz_close_device(ctx, dev);
        if (request.dark) fz_invert_pixmap_luminance(ctx, pix);
    }
    fz_always(ctx)
    {
        fz_drop_device(ctx, dev);
        fz_drop_pixmap(ctx, pix);
        fz_drop_display_list(ctx, list);
    }
    fz_catch(ctx) { throw MuError(fz_caught_message(ctx)); }
}

} // namespace waddle
