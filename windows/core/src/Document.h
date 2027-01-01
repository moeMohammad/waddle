#pragma once

#include "FileOps.h"
#include "PageText.h"
#include "TextBox.h"
#include "waddle_core.h"

#include <mupdf/fitz.h>
#include <mupdf/pdf.h>

#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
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

// A page's text. The layouts are made from it when they're first needed.
struct CachedText {
    fz_stext_page* text = nullptr;
    std::unique_ptr<PageText> layout;    // the same text, for selecting it
    std::unique_ptr<PageText> picture;   // the lines of writing found in the page's picture
};
void dropCachedText(fz_context* ctx, CachedText* cached);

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

    int highlightSelection(int page, const wdl_point* a, const wdl_point* b, wdl_quad* quads, int capacity);
    std::string copySelection(int page, const wdl_point* a, const wdl_point* b);
    std::string pageText(int page, std::vector<wdl_quad>* quads);   // all of it, in reading order; one quad per line
    void snapSelection(int page, wdl_point* a, wdl_point* b, int mode);
    int search(int page, const char* needle, wdl_quad* quads, int* starts, int capacity);
    int pageChars(int page, wdl_char* chars, int capacity);

    std::string linksJson(int page);
    void resolveLink(const char* uri, int* page, float* x, float* y);
    std::string outlineJson();

    std::string annotationsJson(int page, bool withText);
    int annotationAt(int page, wdl_point point, float tolerance);
    // replaceLast: instead of the annotation that was added to the page last
    void addMarkup(std::span<const int> pages, const int* counts, int kind, const wdl_quad* quads, int count,
                   wdl_color color, bool replaceLast);
    void addNote(int page, wdl_point position, const char* text, wdl_color color);
    void addFreeText(int page, wdl_rect rect, const wdl_box_text& text);
    void editFreeText(int page, int index, wdl_rect rect, const wdl_box_text* text);   // null text: as it is
    std::unique_ptr<TextBox> openTextBox(int page, int index);
    void addInk(int page, const wdl_point* points, int count, float width, wdl_color color);
    void deleteAnnotation(int page, int index);
    void setAnnotationContents(int page, int index, const char* text);
    void moveAnnotation(int page, int index, float dx, float dy);
    void setAnnotationColor(int page, int index, wdl_color color);
    void setAnnotationLineWidth(int page, int index, float width);
    // Leaves one annotation out of the rendered page, for example while an editor shows it
    // instead. Lasts until the next edit of the page, undo or reload, or until another is hidden. -1 for none.
    void hideAnnotation(int page, int index);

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
    // What the page draws, and the annotations and form fields over it. Separate, because only the
    // second one changes here. Kept references; the caller drops them.
    fz_display_list* displayList(int page);
    fz_display_list* annotationList(int page);
    CachedText* textLocked(fz_context* ctx, int page);
    const PageText& layoutLocked(fz_context* ctx, int page);
    const PageText& pictureLocked(fz_context* ctx, int page);
    const PageText& textAtLocked(fz_context* ctx, int page, const wdl_point* at);   // one of the two
    void forgetEdits(fz_context* ctx);   // after undo or redo
    bool hasSignaturesLocked(fz_context* ctx);
    void edit(int page, const char* name, const std::function<void(fz_context*, pdf_page*)>& change);
    void edit(std::span<const int> pages, const char* name, const std::function<void(fz_context*, pdf_page*, size_t)>& change);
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

    // Edits only touch annotations, so only m_annotationLists notices them.
    PageObjects<fz_display_list, fz_drop_display_list> m_lists;
    PageObjects<fz_display_list, fz_drop_display_list> m_annotationLists;
    PageObjects<CachedText, dropCachedText> m_texts;
    int m_hiddenPage = -1, m_hiddenIndex = -1;   // see hideAnnotation()
};

// The page's pixel box starts at 0,0 and *full gets its size.
fz_matrix pageMatrix(const wdl_rect& bounds, double scale, int rotation, fz_irect* full);

} // namespace waddle
