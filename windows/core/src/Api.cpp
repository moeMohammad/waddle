// The C API: argument checks and error conversion around Document. Nothing here may let an
// exception escape, because the caller is managed code.
#include "Document.h"
#include "Print.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <memory>
#include <new>
#include <string>
#include <vector>

using waddle::Document;

struct wdl_text_box {
    std::unique_ptr<waddle::TextBox> impl;
};

struct wdl_document {
    Document impl;
    explicit wdl_document(const std::string& path) : impl(path) {}
};

namespace {

thread_local std::string t_lastError;

constexpr int kMaxPixelSide = 32768;

wdl_status fail(const char* message)
{
    t_lastError = message;
    return WDL_ERROR;
}

template <typename Fn>
wdl_status guarded(Fn&& fn)
{
    try {
        t_lastError.clear();
        fn();
        return WDL_OK;
    } catch (const std::bad_alloc&) {
        return fail("Out of memory");
    } catch (const std::exception& e) {
        return fail(e.what());
    } catch (...) {
        return fail("Unknown error");
    }
}

// Runs fn on the document if the arguments check out.
template <typename Fn>
wdl_status call(wdl_document* doc, bool valid, Fn&& fn)
{
    if (!doc || !valid) return WDL_BAD_ARGUMENT;
    return guarded([&] { fn(doc->impl); });
}

bool isComplete(const wdl_box_text* text)
{
    return text && text->plain && text->font && text->size > 0;
}

// A copy the caller frees with wdl_free.
char* duplicate(const std::string& text)
{
    char* copy = static_cast<char*>(std::malloc(text.size() + 1));
    if (!copy) throw std::bad_alloc();
    std::memcpy(copy, text.c_str(), text.size() + 1);
    return copy;
}

} // namespace

extern "C" {

const char* wdl_last_error(void)
{
    return t_lastError.c_str();
}

void wdl_free(void* memory)
{
    std::free(memory);
}

wdl_status wdl_open(const char* path, wdl_document** out)
{
    if (!path || !out) return WDL_BAD_ARGUMENT;
    *out = nullptr;
    return guarded([&] { *out = new wdl_document(path); });
}

void wdl_close(wdl_document* doc)
{
    delete doc;
}

wdl_status wdl_needs_password(wdl_document* doc, int32_t* needs)
{
    return call(doc, needs != nullptr, [&](Document& d) { *needs = d.needsPassword() ? 1 : 0; });
}

wdl_status wdl_authenticate(wdl_document* doc, const char* password, int32_t* ok)
{
    return call(doc, password && ok, [&](Document& d) { *ok = d.authenticate(password) ? 1 : 0; });
}

wdl_status wdl_finish_open(wdl_document* doc)
{
    return call(doc, true, [&](Document& d) { d.finishOpen(); });
}

wdl_status wdl_page_count(wdl_document* doc, int32_t* count)
{
    return call(doc, count != nullptr, [&](Document& d) { *count = d.pageCount(); });
}

wdl_status wdl_page_bounds(wdl_document* doc, int32_t page, wdl_rect* bounds)
{
    return call(doc, bounds && page >= 0, [&](Document& d) { *bounds = d.pageBounds(page); });
}

wdl_status wdl_page_label(wdl_document* doc, int32_t page, char** label)
{
    return call(doc, label && page >= 0, [&](Document& d) { *label = duplicate(d.pageLabel(page)); });
}

wdl_status wdl_is_pdf(wdl_document* doc, int32_t* isPdf)
{
    return call(doc, isPdf != nullptr, [&](Document& d) { *isPdf = d.isPdf() ? 1 : 0; });
}

wdl_status wdl_page_pixel_size(const wdl_rect* bounds, double scale, int32_t rotation, int32_t* width, int32_t* height)
{
    if (!bounds || !width || !height || scale <= 0) return WDL_BAD_ARGUMENT;
    fz_irect full;
    waddle::pageMatrix(*bounds, scale, rotation, &full);
    *width = full.x1;
    *height = full.y1;
    return WDL_OK;
}

wdl_status wdl_render(wdl_document* doc, int32_t page, const wdl_render_request* request, uint8_t* pixels,
                      int32_t width, int32_t height, int32_t stride)
{
    if (width > kMaxPixelSide || height > kMaxPixelSide) return fail("The page is too big to render at this size");
    const bool valid = request && pixels && page >= 0 && width > 0 && height > 0 && stride >= width * 4;
    return call(doc, valid, [&](Document& d) { d.render(page, *request, pixels, width, height, stride); });
}

wdl_status wdl_highlight_selection(wdl_document* doc, int32_t page, const wdl_point* a, const wdl_point* b, wdl_quad* quads,
                                   int32_t capacity, int32_t* count)
{
    return call(doc, quads && count && page >= 0 && capacity > 0,
                [&](Document& d) { *count = d.highlightSelection(page, a, b, quads, capacity); });
}

wdl_status wdl_copy_selection(wdl_document* doc, int32_t page, const wdl_point* a, const wdl_point* b, char** text)
{
    return call(doc, text && page >= 0, [&](Document& d) { *text = duplicate(d.copySelection(page, a, b)); });
}

wdl_status wdl_page_text(wdl_document* doc, int32_t page, wdl_quad* quads, int32_t capacity, int32_t* count, char** text)
{
    return call(doc, quads && count && text && page >= 0 && capacity > 0, [&](Document& d) {
        std::vector<wdl_quad> found;
        *text = duplicate(d.pageText(page, &found));
        *count = std::min(capacity, int32_t(found.size()));
        std::copy_n(found.begin(), *count, quads);
    });
}

wdl_status wdl_snap_selection(wdl_document* doc, int32_t page, wdl_point* a, wdl_point* b, int32_t mode)
{
    return call(doc, a && b && page >= 0, [&](Document& d) { d.snapSelection(page, a, b, mode); });
}

wdl_status wdl_search(wdl_document* doc, int32_t page, const char* needle, wdl_quad* quads, int32_t* starts,
                      int32_t capacity, int32_t* count)
{
    return call(doc, needle && quads && starts && count && page >= 0 && capacity > 0,
                [&](Document& d) { *count = d.search(page, needle, quads, starts, capacity); });
}

wdl_status wdl_page_chars(wdl_document* doc, int32_t page, wdl_char* chars, int32_t capacity, int32_t* count)
{
    return call(doc, count && page >= 0, [&](Document& d) { *count = d.pageChars(page, chars, capacity); });
}

wdl_status wdl_links(wdl_document* doc, int32_t page, char** json)
{
    return call(doc, json && page >= 0, [&](Document& d) { *json = duplicate(d.linksJson(page)); });
}

wdl_status wdl_resolve_link(wdl_document* doc, const char* uri, int32_t* page, float* x, float* y)
{
    return call(doc, uri && page && x && y, [&](Document& d) { d.resolveLink(uri, page, x, y); });
}

wdl_status wdl_outline(wdl_document* doc, char** json)
{
    return call(doc, json != nullptr, [&](Document& d) { *json = duplicate(d.outlineJson()); });
}

wdl_status wdl_annotations(wdl_document* doc, int32_t page, int32_t withText, char** json)
{
    return call(doc, json && page >= 0, [&](Document& d) { *json = duplicate(d.annotationsJson(page, withText != 0)); });
}

wdl_status wdl_annotation_at(wdl_document* doc, int32_t page, wdl_point point, float tolerance, int32_t* index)
{
    return call(doc, index && page >= 0, [&](Document& d) { *index = d.annotationAt(page, point, tolerance); });
}

wdl_status wdl_add_markup(wdl_document* doc, const int32_t* pages, const int32_t* counts, int32_t pageCount,
                          int32_t kind, const wdl_quad* quads, int32_t count, wdl_color color, int32_t replaceLast)
{
    if (!pages || !counts || !quads || pageCount <= 0 || (replaceLast && pageCount != 1)) return WDL_BAD_ARGUMENT;
    int remaining = count;
    for (int i = 0; i < pageCount; ++i) {
        if (pages[i] < 0 || counts[i] <= 0 || counts[i] > remaining) return WDL_BAD_ARGUMENT;
        remaining -= counts[i];
    }
    return call(doc, remaining == 0, [&](Document& d) {
        d.addMarkup({pages, size_t(pageCount)}, counts, kind, quads, count, color, replaceLast != 0);
    });
}

wdl_status wdl_add_note(wdl_document* doc, int32_t page, wdl_point position, const char* text, wdl_color color)
{
    return call(doc, text && page >= 0, [&](Document& d) { d.addNote(page, position, text, color); });
}

wdl_status wdl_add_free_text(wdl_document* doc, int32_t page, wdl_rect rect, const wdl_box_text* text)
{
    return call(doc, isComplete(text) && page >= 0, [&](Document& d) { d.addFreeText(page, rect, *text); });
}

wdl_status wdl_edit_free_text(wdl_document* doc, int32_t page, int32_t index, wdl_rect rect, const wdl_box_text* text)
{
    return call(doc, (!text || isComplete(text)) && page >= 0 && index >= 0,
                [&](Document& d) { d.editFreeText(page, index, rect, text); });
}

wdl_status wdl_add_ink(wdl_document* doc, int32_t page, const wdl_point* points, int32_t count, float width, wdl_color color)
{
    return call(doc, points && count > 0 && page >= 0, [&](Document& d) { d.addInk(page, points, count, width, color); });
}

wdl_status wdl_delete_annotation(wdl_document* doc, int32_t page, int32_t index)
{
    return call(doc, page >= 0 && index >= 0, [&](Document& d) { d.deleteAnnotation(page, index); });
}

wdl_status wdl_set_annotation_contents(wdl_document* doc, int32_t page, int32_t index, const char* text)
{
    return call(doc, text && page >= 0 && index >= 0, [&](Document& d) { d.setAnnotationContents(page, index, text); });
}

wdl_status wdl_move_annotation(wdl_document* doc, int32_t page, int32_t index, float dx, float dy)
{
    return call(doc, page >= 0 && index >= 0, [&](Document& d) { d.moveAnnotation(page, index, dx, dy); });
}

wdl_status wdl_set_annotation_color(wdl_document* doc, int32_t page, int32_t index, wdl_color color)
{
    return call(doc, page >= 0 && index >= 0, [&](Document& d) { d.setAnnotationColor(page, index, color); });
}

wdl_status wdl_set_annotation_line_width(wdl_document* doc, int32_t page, int32_t index, float width)
{
    return call(doc, page >= 0 && index >= 0, [&](Document& d) { d.setAnnotationLineWidth(page, index, width); });
}

wdl_status wdl_hide_annotation(wdl_document* doc, int32_t page, int32_t index)
{
    return call(doc, true, [&](Document& d) { d.hideAnnotation(page, index); });
}

wdl_status wdl_can_undo(wdl_document* doc, int32_t* can)
{
    return call(doc, can != nullptr, [&](Document& d) { *can = d.canUndo() ? 1 : 0; });
}

wdl_status wdl_can_redo(wdl_document* doc, int32_t* can)
{
    return call(doc, can != nullptr, [&](Document& d) { *can = d.canRedo() ? 1 : 0; });
}

wdl_status wdl_undo(wdl_document* doc)
{
    return call(doc, true, [&](Document& d) { d.undo(); });
}

wdl_status wdl_redo(wdl_document* doc)
{
    return call(doc, true, [&](Document& d) { d.redo(); });
}

wdl_status wdl_char_widths(const char* font, int32_t bold, int32_t italic, const int32_t* codepoints, int32_t count, float* widths)
{
    if (!font || !codepoints || !widths || count < 0) return WDL_BAD_ARGUMENT;
    return guarded([&] { waddle::charWidths(font, bold != 0, italic != 0, codepoints, count, widths); });
}

wdl_status wdl_formatted_height(const char* xhtml, const char* style, float fontSize, float width, float* height)
{
    if (!xhtml || !style || !height || fontSize <= 0) return WDL_BAD_ARGUMENT;
    return guarded([&] { *height = waddle::formattedHeight(xhtml, style, fontSize, width); });
}

wdl_status wdl_text_box_open(wdl_document* doc, int32_t page, int32_t index, wdl_text_box** out, int32_t* rotation, float* padding)
{
    return call(doc, out && rotation && padding && page >= 0, [&](Document& d) {
        *out = nullptr;
        auto box = d.openTextBox(page, index);
        *rotation = box->rotation();
        *padding = box->padding();
        *out = new wdl_text_box{std::move(box)};
    });
}

void wdl_text_box_close(wdl_text_box* box)
{
    delete box;
}

wdl_status wdl_text_box_set(wdl_text_box* box, wdl_rect rect, const wdl_box_text* text)
{
    if (!box || !isComplete(text)) return WDL_BAD_ARGUMENT;
    return guarded([&] { box->impl->set(rect, *text); });
}

wdl_status wdl_text_box_glyphs(wdl_text_box* box, wdl_glyph* glyphs, int32_t capacity, int32_t* count)
{
    if (!box || !count) return WDL_BAD_ARGUMENT;
    const auto& found = box->impl->glyphs();
    *count = glyphs ? std::min(capacity, int32_t(found.size())) : int32_t(found.size());
    if (glyphs) std::copy_n(found.begin(), *count, glyphs);
    return WDL_OK;
}

wdl_status wdl_text_box_render(wdl_text_box* box, const wdl_render_request* request, uint8_t* pixels, int32_t width,
                               int32_t height, int32_t stride)
{
    if (!box || !request || !pixels || width <= 0 || height <= 0 || width > kMaxPixelSide || height > kMaxPixelSide || stride < width * 4)
        return WDL_BAD_ARGUMENT;
    return guarded([&] { box->impl->render(*request, pixels, width, height, stride); });
}

wdl_status wdl_has_signatures(wdl_document* doc, int32_t* has)
{
    return call(doc, has != nullptr, [&](Document& d) { *has = d.hasSignatures() ? 1 : 0; });
}

wdl_status wdl_save_breaks_signatures(wdl_document* doc, int32_t* breaks)
{
    return call(doc, breaks != nullptr, [&](Document& d) { *breaks = d.saveBreaksSignatures() ? 1 : 0; });
}

wdl_status wdl_changed_on_disk(wdl_document* doc, int32_t* changed)
{
    return call(doc, changed != nullptr, [&](Document& d) { *changed = d.changedOnDisk() ? 1 : 0; });
}

wdl_status wdl_save(wdl_document* doc)
{
    return call(doc, true, [&](Document& d) { d.save(); });
}

wdl_status wdl_save_as(wdl_document* doc, const char* path)
{
    return call(doc, path != nullptr, [&](Document& d) { d.saveAs(path); });
}

wdl_status wdl_reload(wdl_document* doc)
{
    return call(doc, true, [&](Document& d) { d.reload(); });
}

wdl_status wdl_print_dialog(void* owner, int32_t pageCount, int32_t currentPage, wdl_print_job** job)
{
    if (!job || pageCount <= 0) return WDL_BAD_ARGUMENT;
    *job = nullptr;
    return guarded([&] { *job = waddle::print::showDialog(owner, pageCount, currentPage); });
}

wdl_status wdl_print_open(const char* printer, const char* outputFile, int32_t firstPage, int32_t lastPage, wdl_print_job** job)
{
    if (!printer || !outputFile || !job) return WDL_BAD_ARGUMENT;
    *job = nullptr;
    return guarded([&] { *job = waddle::print::open(printer, outputFile, firstPage, lastPage); });
}

wdl_status wdl_print_document(wdl_document* doc, wdl_print_job* job, const char* title, int32_t pageCount,
                              int32_t* finished)
{
    return call(doc, job && title && pageCount > 0 && finished,
                [&](Document& d) { *finished = waddle::print::printDocument(*job, d, title, pageCount) ? 1 : 0; });
}

void wdl_print_cancel(wdl_print_job* job)
{
    if (job) waddle::print::cancel(*job);
}

void wdl_print_close(wdl_print_job* job)
{
    waddle::print::close(job);
}

} // extern "C"
