#pragma once

#include "FileOps.h"
#include "waddle_core.h"

#include <mupdf/fitz.h>
#include <mupdf/pdf.h>

#include <functional>
#include <list>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace waddle {

// A small LRU of MuPDF objects, keyed by page. Most recently used at the back.
template <typename T, void (*Drop)(fz_context*, T*)>
class PageObjects {
public:
    explicit PageObjects(size_t limit) : m_limit(limit) {}

    T* find(int page)
    {
        const auto found = m_items.find(page);
        if (found == m_items.end()) return nullptr;
        m_order.remove(page);
        m_order.push_back(page);
        return found->second;
    }

    void insert(fz_context* ctx, int page, T* item)
    {
        m_items[page] = item;
        m_order.push_back(page);
        while (m_order.size() > m_limit) erase(ctx, m_order.front());
    }

    void erase(fz_context* ctx, int page)
    {
        const auto found = m_items.find(page);
        if (found == m_items.end()) return;
        Drop(ctx, found->second);
        m_items.erase(found);
        m_order.remove(page);
    }

    void clear(fz_context* ctx)
    {
        for (const auto& entry : m_items) Drop(ctx, entry.second);
        m_items.clear();
        m_order.clear();
    }

private:
    size_t m_limit;
    std::list<int> m_order;
    std::unordered_map<int, T*> m_items;
};

// Wraps one fz_document. fz_document, fz_page and anything created from them may only be
// touched while holding m_mutex, and each public method takes it. Display lists are the
// exception: render() gets a kept reference and rasterizes outside the lock, in parallel.
//
// The file is read into memory and not kept open, because Windows can't replace an open
// file. Saving depends on that. It also lets other programs replace the file while it's open.
class Document {
public:
    explicit Document(const std::string& path);   // throws MuError
    ~Document();
    Document(const Document&) = delete;
    Document& operator=(const Document&) = delete;

    bool needsPassword();
    bool authenticate(const char* password);
    void finishOpen();
    int pageCount();
    wdl_rect pageBounds(int page);
    std::string pageLabel(int page);
    bool isPdf();

    void render(int page, const wdl_render_request& request, uint8_t* pixels, int width, int height, int stride);

    int highlightSelection(int page, wdl_point a, wdl_point b, wdl_quad* quads, int capacity);
    std::string copySelection(int page, wdl_point a, wdl_point b);
    void snapSelection(int page, wdl_point* a, wdl_point* b, int mode);
    int search(int page, const char* needle, wdl_quad* quads, int* starts, int capacity);
    int pageChars(int page, wdl_char* chars, int capacity);

    std::string linksJson(int page);
    void resolveLink(const char* uri, int* page, float* x, float* y);
    std::string outlineJson();

    std::string annotationsJson(int page, bool withText);
    int annotationAt(int page, wdl_point point, float tolerance);
    void addMarkup(int page, int kind, const wdl_quad* quads, int count, wdl_color color);
    void addNote(int page, wdl_point position, const char* text, wdl_color color);
    void addFreeText(int page, wdl_rect rect, const char* text, float fontSize, wdl_color color);
    void addInk(int page, const wdl_point* points, int count, float width, wdl_color color);
    void deleteAnnotation(int page, int index);
    void setAnnotationContents(int page, int index, const char* text);
    void moveAnnotation(int page, int index, float dx, float dy);
    void setAnnotationColor(int page, int index, wdl_color color);
    void setAnnotationLineWidth(int page, int index, float width);
    void setAnnotationFontSize(int page, int index, float size);

    bool canUndo();
    bool canRedo();
    void undo();
    void redo();

    bool hasSignatures();
    bool saveBreaksSignatures();
    bool changedOnDisk();
    void save();
    void saveAs(const std::string& path);
    void reload();

private:
    fz_document* openFile(fz_context* ctx, const std::string& path);
    void adopt(fz_context* ctx, fz_document* fresh);      // replaces the open document
    fz_display_list* displayList(int page);               // kept reference; the caller drops it
    fz_stext_page* textPageLocked(fz_context* ctx, int page);
    bool hasSignaturesLocked(fz_context* ctx);
    void edit(int page, const char* name, const std::function<void(fz_context*, pdf_page*)>& change);
    void writeAndReplace(fz_context* ctx, const std::string& target, bool incremental);

    std::mutex m_mutex;
    std::string m_path;
    files::Stamp m_stamp;       // the file as it was last read or written here
    std::string m_password;
    bool m_ready = false;       // finishOpen() done
    bool m_needsFullSave = false;   // undo, redo or a failed save since (re)open: an incremental save would be damaged
    fz_document* m_doc = nullptr;
    pdf_document* m_pdf = nullptr;
    std::optional<bool> m_labelsReadable;   // checked at the first page label

    PageObjects<fz_display_list, fz_drop_display_list> m_lists;
    PageObjects<fz_stext_page, fz_drop_stext_page> m_texts;
};

// The page's pixel box starts at 0,0 and *full gets its size.
fz_matrix pageMatrix(const wdl_rect& bounds, double scale, int rotation, fz_irect* full);

} // namespace waddle
