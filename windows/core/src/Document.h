#pragma once

#include "waddle_core.h"

#include <mupdf/fitz.h>
#include <mupdf/pdf.h>

#include <list>
#include <mutex>
#include <string>
#include <unordered_map>

namespace waddle {

// Wraps one fz_document. fz_document, fz_page and anything created from them may only be
// touched while holding m_mutex, and each public method takes it. Display lists are the
// exception: render() gets a kept reference and rasterizes outside the lock, in parallel.
class Document {
public:
    explicit Document(const std::string& path);   // throws MuError
    ~Document();
    Document(const Document&) = delete;
    Document& operator=(const Document&) = delete;

    bool needsPassword();
    bool authenticate(const char* password);
    int pageCount();
    wdl_rect pageBounds(int page);
    std::string title();
    bool isPdf();
    void render(int page, const wdl_render_request& request, uint8_t* pixels, int width, int height, int stride);

private:
    fz_display_list* displayList(int page);   // kept reference; the caller drops it

    std::mutex m_mutex;
    fz_document* m_doc = nullptr;
    pdf_document* m_pdf = nullptr;

    // A small LRU of display lists, most recently used at the back.
    std::list<int> m_listOrder;
    std::unordered_map<int, fz_display_list*> m_lists;
};

// The page's pixel box starts at 0,0 and *full gets its size.
fz_matrix pageMatrix(const wdl_rect& bounds, double scale, int rotation, fz_irect* full);

} // namespace waddle
