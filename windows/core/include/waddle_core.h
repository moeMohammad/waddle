// The C API of waddle_core.dll. Everything the C# app knows about MuPDF goes through here.
//
// Rules for this boundary:
//  - Plain C types and opaque handles only. Strings are UTF-8.
//  - No C++ exception or MuPDF error crosses it. Every call returns a wdl_status, and
//    wdl_last_error() holds the message for the calling thread.
//  - Every call may be made from any thread. See core/src/Document.h for how.
//  - A char** result is either NULL or a string the caller frees with wdl_free. Structured
//    results that aren't hot paths (links, outline, annotations) are JSON strings.
#pragma once

#include <stdint.h>

#ifdef WADDLE_CORE_BUILD
#define WDL_API __declspec(dllexport)
#else
#define WDL_API __declspec(dllimport)
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct wdl_document wdl_document;
typedef struct wdl_print_job wdl_print_job;
typedef struct wdl_text_box wdl_text_box;

typedef enum wdl_status {
    WDL_OK = 0,
    WDL_ERROR = 1,          // see wdl_last_error()
    WDL_BAD_ARGUMENT = 2,
} wdl_status;

typedef enum wdl_markup_kind {
    WDL_MARKUP_HIGHLIGHT = 0,
    WDL_MARKUP_UNDERLINE = 1,
    WDL_MARKUP_STRIKE_OUT = 2,
} wdl_markup_kind;

typedef enum wdl_snap_mode {
    WDL_SNAP_WORDS = 1,
    WDL_SNAP_LINES = 2,
} wdl_snap_mode;

// PDF page space, in points. The origin may be non-zero (CropBox).
typedef struct wdl_rect {
    float x0, y0, x1, y1;
} wdl_rect;

typedef struct wdl_point {
    float x, y;
} wdl_point;

typedef struct wdl_quad {
    wdl_point ul, ur, ll, lr;
} wdl_quad;

typedef struct wdl_color {
    float r, g, b;          // 0 to 1
} wdl_color;

// One character of a page's text, for searches MuPDF can't do itself.
typedef struct wdl_char {
    int32_t codepoint;
    int32_t line;           // increases with each text line on the page
    wdl_quad quad;
} wdl_char;

// The text of a text box. docs/shared-spec.md describes how it is stored.
typedef struct wdl_box_text {
    const char* plain;      // UTF-8, lines separated by \n
    const char* xhtml;      // for /RC, and
    const char* style;      // for /DS. Both null if nothing is formatted.
    const char* font;       // Helv, TiRo or Cour
    float size;             // points
    wdl_color color;
} wdl_box_text;

// One character as it is drawn: where it starts and ends on its baseline, in page space.
typedef struct wdl_glyph {
    int32_t codepoint;
    wdl_point start;
    wdl_point end;
} wdl_glyph;

typedef struct wdl_render_request {
    wdl_rect bounds;        // from wdl_page_bounds
    double scale;           // PDF points to physical pixels
    int32_t rotation;       // 0, 90, 180 or 270
    int32_t dark;           // non-zero inverts lightness, keeping hue
    int32_t tile_x;         // part of the page image to draw, in physical pixels;
    int32_t tile_y;         // a zero width means the whole page
    int32_t tile_width;
    int32_t tile_height;
} wdl_render_request;

// The message for the last WDL_ERROR on this thread. Valid until the next call on it.
WDL_API const char* wdl_last_error(void);
WDL_API void wdl_free(void* memory);

// ---- Document ----------------------------------------------------------------------------

// Reads the whole file into memory, so MuPDF holds no file handle. Saving depends on that:
// Windows can't replace a file that's open.
WDL_API wdl_status wdl_open(const char* utf8_path, wdl_document** out);
WDL_API void wdl_close(wdl_document* doc);

WDL_API wdl_status wdl_needs_password(wdl_document* doc, int32_t* needs);
WDL_API wdl_status wdl_authenticate(wdl_document* doc, const char* utf8_password, int32_t* ok);
// Call once the document is unlocked. Turns on undo for PDFs.
WDL_API wdl_status wdl_finish_open(wdl_document* doc);

WDL_API wdl_status wdl_page_count(wdl_document* doc, int32_t* count);
WDL_API wdl_status wdl_page_bounds(wdl_document* doc, int32_t page, wdl_rect* bounds);
WDL_API wdl_status wdl_page_label(wdl_document* doc, int32_t page, char** label);
WDL_API wdl_status wdl_is_pdf(wdl_document* doc, int32_t* is_pdf);

// ---- Rendering ---------------------------------------------------------------------------

// Size of the page image at this scale and rotation, in physical pixels.
WDL_API wdl_status wdl_page_pixel_size(const wdl_rect* bounds, double scale, int32_t rotation,
                                       int32_t* width, int32_t* height);

// Draws into an opaque BGRA buffer owned by the caller: stride * height bytes, where
// stride is at least width * 4. width and height are the tile's, or the page's when there
// is no tile, and must match the request. Runs in parallel with other renders.
WDL_API wdl_status wdl_render(wdl_document* doc, int32_t page, const wdl_render_request* request,
                              uint8_t* pixels, int32_t width, int32_t height, int32_t stride);

// ---- Text --------------------------------------------------------------------------------

// What lies between two points on the page, whatever order the file stores it in. Where there is no
// text, the lines of writing in the page's picture count, which have quads but nothing to copy.
// Null a or b means the start or end of the page. *count is the total number of quads,
// even when only the first capacity fit.
WDL_API wdl_status wdl_highlight_selection(wdl_document* doc, int32_t page, const wdl_point* a, const wdl_point* b,
                                           wdl_quad* quads, int32_t capacity, int32_t* count);
WDL_API wdl_status wdl_copy_selection(wdl_document* doc, int32_t page, const wdl_point* a, const wdl_point* b, char** text);
// All of the page's text in reading order, and one quad per line. *count is the number written.
WDL_API wdl_status wdl_page_text(wdl_document* doc, int32_t page, wdl_quad* quads, int32_t capacity, int32_t* count, char** text);
WDL_API wdl_status wdl_snap_selection(wdl_document* doc, int32_t page, wdl_point* a, wdl_point* b, int32_t mode);

// Ignores case. A non-zero starts[i] means quads[i] begins a new match.
WDL_API wdl_status wdl_search(wdl_document* doc, int32_t page, const char* utf8_needle,
                              wdl_quad* quads, int32_t* starts, int32_t capacity, int32_t* count);

// Every character on the page. Pass a null buffer to get the count first.
WDL_API wdl_status wdl_page_chars(wdl_document* doc, int32_t page, wdl_char* chars, int32_t capacity, int32_t* count);

// ---- Navigation --------------------------------------------------------------------------

// JSON: [{"rect":[x0,y0,x1,y1],"uri":"..."}]
WDL_API wdl_status wdl_links(wdl_document* doc, int32_t page, char** json);
// *page gets -1 when the link goes outside the document. x and y are NaN if unset.
WDL_API wdl_status wdl_resolve_link(wdl_document* doc, const char* utf8_uri, int32_t* page, float* x, float* y);
// JSON: [{"title":"...","page":3,"x":0,"y":0,"children":[...]}]. x and y are null if unset.
WDL_API wdl_status wdl_outline(wdl_document* doc, char** json);

// ---- Annotations (PDF only) --------------------------------------------------------------

// JSON: [{"index":0,"type":8,"rect":[...],"contents":"...","movable":true,"color":"#RRGGBB",
//         "lineWidth":0,"fontSize":0,"font":"","box":[...],"xhtml":"","xhtmlStyle":"","quoted":"..."}].
// quoted is filled only when with_text is set. fontSize to xhtmlStyle are about text boxes. box is where
// the text goes; rect also covers a callout line.
WDL_API wdl_status wdl_annotations(wdl_document* doc, int32_t page, int32_t with_text, char** json);
// The topmost annotation at the point, or -1.
WDL_API wdl_status wdl_annotation_at(wdl_document* doc, int32_t page, wdl_point point, float tolerance, int32_t* index);

// One undo step. Each of the page_count pages takes counts[i] consecutive quads from quads.
// On a single page replace_last can also delete the annotation added last.
WDL_API wdl_status wdl_add_markup(wdl_document* doc, const int32_t* pages, const int32_t* counts, int32_t page_count,
                                  int32_t kind, const wdl_quad* quads, int32_t count, wdl_color color, int32_t replace_last);
WDL_API wdl_status wdl_add_note(wdl_document* doc, int32_t page, wdl_point position, const char* utf8_text, wdl_color color);
WDL_API wdl_status wdl_add_free_text(wdl_document* doc, int32_t page, wdl_rect rect, const wdl_box_text* text);
// One undo step. Writes only what is different, so the rest of a box from another program stays.
// A null text leaves the text as it is.
WDL_API wdl_status wdl_edit_free_text(wdl_document* doc, int32_t page, int32_t index, wdl_rect rect, const wdl_box_text* text);
// One stroke through the points.
WDL_API wdl_status wdl_add_ink(wdl_document* doc, int32_t page, const wdl_point* points, int32_t count,
                               float width, wdl_color color);

WDL_API wdl_status wdl_delete_annotation(wdl_document* doc, int32_t page, int32_t index);
WDL_API wdl_status wdl_set_annotation_contents(wdl_document* doc, int32_t page, int32_t index, const char* utf8_text);
WDL_API wdl_status wdl_move_annotation(wdl_document* doc, int32_t page, int32_t index, float dx, float dy);
// Not for text boxes: their colour is part of the text, see wdl_edit_free_text.
WDL_API wdl_status wdl_set_annotation_color(wdl_document* doc, int32_t page, int32_t index, wdl_color color);
WDL_API wdl_status wdl_set_annotation_line_width(wdl_document* doc, int32_t page, int32_t index, float width);

// Leaves one annotation out of the rendered page until the next edit of the page, undo or reload, or
// until this is called again. An index of -1 shows them all.
WDL_API wdl_status wdl_hide_annotation(wdl_document* doc, int32_t page, int32_t index);

WDL_API wdl_status wdl_can_undo(wdl_document* doc, int32_t* can);
WDL_API wdl_status wdl_can_redo(wdl_document* doc, int32_t* can);
WDL_API wdl_status wdl_undo(wdl_document* doc);
WDL_API wdl_status wdl_redo(wdl_document* doc);

// ---- Open text boxes -----------------------------------------------------------------------

// Widths of characters in one of the text box fonts, in font sizes. Measured like MuPDF does when it breaks lines.
WDL_API wdl_status wdl_char_widths(const char* font, int32_t bold, int32_t italic, const int32_t* codepoints,
                                   int32_t count, float* widths);
// How high formatted text gets in a box of this width, in points.
WDL_API wdl_status wdl_formatted_height(const char* utf8_xhtml, const char* utf8_style, float font_size, float width, float* height);

// A text box that is being edited, drawn as it will be on the page. It doesn't change the document. An index
// of -1 is for a new box; otherwise it looks like that one, with its border. *rotation gets how far the text is
// turned on the page, in degrees counterclockwise, and *padding the room between the box and its text, in points.
// Use the box from one thread.
WDL_API wdl_status wdl_text_box_open(wdl_document* doc, int32_t page, int32_t index, wdl_text_box** out,
                                     int32_t* rotation, float* padding);
WDL_API void wdl_text_box_close(wdl_text_box* box);
WDL_API wdl_status wdl_text_box_set(wdl_text_box* box, wdl_rect rect, const wdl_box_text* text);
// The characters in the order they are drawn. Pass a null buffer to get the count first.
WDL_API wdl_status wdl_text_box_glyphs(wdl_text_box* box, wdl_glyph* glyphs, int32_t capacity, int32_t* count);
// Like wdl_render, but premultiplied BGRA that is see-through where the box is empty. Needs a tile.
WDL_API wdl_status wdl_text_box_render(wdl_text_box* box, const wdl_render_request* request,
                                       uint8_t* pixels, int32_t width, int32_t height, int32_t stride);

// ---- Saving ------------------------------------------------------------------------------

WDL_API wdl_status wdl_has_signatures(wdl_document* doc, int32_t* has);
// Non-zero when wdl_save would rewrite the whole file, which invalidates signatures.
WDL_API wdl_status wdl_save_breaks_signatures(wdl_document* doc, int32_t* breaks);
// Non-zero when another program has written the file since this document last read or saved it,
// so wdl_save would replace that version. Zero if the file is gone.
WDL_API wdl_status wdl_changed_on_disk(wdl_document* doc, int32_t* changed);
// Both write a temp file beside the target and swap it in, then reopen the document.
// Undo history resets. If they fail, the open document is unchanged, and so is the
// file on disk unless only the reopening failed.
WDL_API wdl_status wdl_save(wdl_document* doc);
WDL_API wdl_status wdl_save_as(wdl_document* doc, const char* utf8_path);
// Discards unsaved changes and reads the file again.
WDL_API wdl_status wdl_reload(wdl_document* doc);

// ---- Printing ----------------------------------------------------------------------------

// Shows the print dialog. *job stays null if the user cancels. Call it on the UI thread.
WDL_API wdl_status wdl_print_dialog(void* owner_window, int32_t page_count, int32_t current_page, wdl_print_job** job);
// A named printer, without the dialog. A non-empty output path suits file printers, and a
// negative first_page means every page.
WDL_API wdl_status wdl_print_open(const char* utf8_printer, const char* utf8_output_file, int32_t first_page,
                                  int32_t last_page, wdl_print_job** job);
// Renders and sends the job's pages, so call it from a worker. *finished gets 0 if it was cancelled.
WDL_API wdl_status wdl_print_document(wdl_document* doc, wdl_print_job* job, const char* utf8_title, int32_t page_count,
                                      int32_t* finished);
// Stops wdl_print_document after the page it is at, and takes the job back from the printer. From any thread.
WDL_API void wdl_print_cancel(wdl_print_job* job);
WDL_API void wdl_print_close(wdl_print_job* job);

#ifdef __cplusplus
}
#endif
