// The C API: argument checks and error conversion around Document. Nothing here may let an
// exception escape, because the caller is managed code.
#include "Document.h"
#include "MuContext.h"

#include <algorithm>
#include <cstring>
#include <exception>
#include <new>
#include <string>

using waddle::Document;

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

} // namespace

extern "C" {

const char* wdl_last_error(void)
{
    return t_lastError.c_str();
}

wdl_status wdl_open(const char* path, wdl_document** out)
{
    if (!path || !out) return WDL_BAD_ARGUMENT;
    *out = nullptr;
    return guarded([&] { *out = new wdl_document(path); });
}

void wdl_close(wdl_document* doc)
{
    guarded([&] { delete doc; });
}

wdl_status wdl_needs_password(wdl_document* doc, int32_t* needs)
{
    if (!doc || !needs) return WDL_BAD_ARGUMENT;
    return guarded([&] { *needs = doc->impl.needsPassword() ? 1 : 0; });
}

wdl_status wdl_authenticate(wdl_document* doc, const char* password, int32_t* ok)
{
    if (!doc || !password || !ok) return WDL_BAD_ARGUMENT;
    return guarded([&] { *ok = doc->impl.authenticate(password) ? 1 : 0; });
}

wdl_status wdl_page_count(wdl_document* doc, int32_t* count)
{
    if (!doc || !count) return WDL_BAD_ARGUMENT;
    return guarded([&] { *count = doc->impl.pageCount(); });
}

wdl_status wdl_page_bounds(wdl_document* doc, int32_t page, wdl_rect* bounds)
{
    if (!doc || !bounds || page < 0) return WDL_BAD_ARGUMENT;
    return guarded([&] { *bounds = doc->impl.pageBounds(page); });
}

wdl_status wdl_title(wdl_document* doc, char* buffer, int32_t capacity, int32_t* length)
{
    if (!doc || !length || capacity < 0 || (!buffer && capacity > 0)) return WDL_BAD_ARGUMENT;
    return guarded([&] {
        const std::string title = doc->impl.title();
        *length = int32_t(title.size()) + 1;
        if (capacity > 0) {
            const size_t count = std::min(title.size(), size_t(capacity) - 1);
            std::memcpy(buffer, title.data(), count);
            buffer[count] = 0;
        }
    });
}

wdl_status wdl_is_pdf(wdl_document* doc, int32_t* isPdf)
{
    if (!doc || !isPdf) return WDL_BAD_ARGUMENT;
    return guarded([&] { *isPdf = doc->impl.isPdf() ? 1 : 0; });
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
    if (!doc || !request || !pixels || page < 0 || width <= 0 || height <= 0 || width > kMaxPixelSide ||
        height > kMaxPixelSide || stride < width * 4)
        return WDL_BAD_ARGUMENT;
    return guarded([&] { doc->impl.render(page, *request, pixels, width, height, stride); });
}

} // extern "C"
