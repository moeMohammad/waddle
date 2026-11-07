// The C API of waddle_core.dll. Everything the C# app knows about MuPDF goes through here.
//
// Rules for this boundary:
//  - Plain C types and opaque handles only. Strings are UTF-8.
//  - No C++ exception or MuPDF error crosses it. Every call returns a wdl_status, and
//    wdl_last_error() holds the message for the calling thread.
//  - Every call may be made from any thread. See core/src/Document.h for how.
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

typedef enum wdl_status {
    WDL_OK = 0,
    WDL_ERROR = 1,          // see wdl_last_error()
    WDL_BAD_ARGUMENT = 2,
} wdl_status;

// PDF page space, in points. The origin may be non-zero (CropBox).
typedef struct wdl_rect {
    float x0, y0, x1, y1;
} wdl_rect;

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

// The message for the last failed call on this thread. Valid until the next call on it.
WDL_API const char* wdl_last_error(void);

// Keeps a reference until wdl_close, so close it after the last call that uses it.
WDL_API wdl_status wdl_open(const char* utf8_path, wdl_document** out);
WDL_API void wdl_close(wdl_document* doc);

WDL_API wdl_status wdl_needs_password(wdl_document* doc, int32_t* needs);
WDL_API wdl_status wdl_authenticate(wdl_document* doc, const char* utf8_password, int32_t* ok);

WDL_API wdl_status wdl_page_count(wdl_document* doc, int32_t* count);
WDL_API wdl_status wdl_page_bounds(wdl_document* doc, int32_t page, wdl_rect* bounds);

// Writes a NUL-terminated string. *length gets the size needed, including the NUL.
// The title is empty when the document has none.
WDL_API wdl_status wdl_title(wdl_document* doc, char* buffer, int32_t capacity, int32_t* length);

WDL_API wdl_status wdl_is_pdf(wdl_document* doc, int32_t* is_pdf);

// Size of the page image at this scale and rotation, in physical pixels.
WDL_API wdl_status wdl_page_pixel_size(const wdl_rect* bounds, double scale, int32_t rotation,
                                       int32_t* width, int32_t* height);

// Draws into an opaque BGRA buffer owned by the caller: stride * height bytes, where
// stride is at least width * 4. width and height are the tile's, or the page's when there
// is no tile, and must match the request. Runs in parallel with other renders.
WDL_API wdl_status wdl_render(wdl_document* doc, int32_t page, const wdl_render_request* request,
                              uint8_t* pixels, int32_t width, int32_t height, int32_t stride);

#ifdef __cplusplus
}
#endif
