#pragma once

#include "waddle_core.h"

#include <mupdf/fitz.h>
#include <mupdf/pdf.h>

#include <vector>

namespace waddle {

// The text, font, size and colour of a text box. Without xhtml and style (/RC and /DS) it has no formatting.
void setFreeText(fz_context* ctx, pdf_annot* a, const wdl_box_text& text);

// For measuring: how wide characters are in one of the standard fonts, in font sizes.
void charWidths(const char* font, bool bold, bool italic, const int32_t* codepoints, int count, float* widths);
// How high MuPDF lays out formatted text in a box of this width, in points.
float formattedHeight(const char* xhtml, const char* style, float fontSize, float width);

// An open text box, drawn by the same code of MuPDF that will draw it on the page, so that the text
// looks the same while it is typed. It lives on a page of its own in a document of its own, and
// positions are those of the page it will be on. Use it from one thread at a time.
class TextBox {
public:
    explicit TextBox(const wdl_rect& page);   // throws MuError
    ~TextBox();
    TextBox(const TextBox&) = delete;
    TextBox& operator=(const TextBox&) = delete;

    // Takes over the border and such of a text box that is already on a page. Runs inside fz_try,
    // while the document of `from` is locked.
    void copyLook(fz_context* ctx, pdf_annot* from, int pageRotation);
    int rotation() const { return m_rotation; }   // of the text, counterclockwise
    float padding() const { return m_padding; }   // between the box and its text

    void set(const wdl_rect& rect, const wdl_box_text& text);
    const std::vector<wdl_glyph>& glyphs() const { return m_glyphs; }   // in the order they are drawn
    // Like Document::render, but see-through where the box is empty.
    void render(const wdl_render_request& request, uint8_t* pixels, int width, int height, int stride);

private:
    wdl_rect m_bounds;
    pdf_document* m_pdf = nullptr;
    pdf_page* m_page = nullptr;
    pdf_obj* m_look = nullptr;
    int m_rotation = 0;
    float m_padding = 0;
    fz_display_list* m_list = nullptr;
    std::vector<wdl_glyph> m_glyphs;
};

} // namespace waddle
