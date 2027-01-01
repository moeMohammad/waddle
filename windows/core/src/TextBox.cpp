#include "TextBox.h"

#include "Document.h"
#include "MuContext.h"

#include <cstring>

namespace waddle {
namespace {

// Without a glyph another font steps in, whose width is a guess.
constexpr float kUnknownWidth = 0.6f;
constexpr float kUnknownWideWidth = 1.0f;
constexpr int kFirstWideCharacter = 0x2E80;   // where the scripts of East Asia start

const char* fontName(const char* font, bool bold, bool italic)
{
    static constexpr const char* names[3][4] = {
        {"Helvetica", "Helvetica-Bold", "Helvetica-Oblique", "Helvetica-BoldOblique"},
        {"Times-Roman", "Times-Bold", "Times-Italic", "Times-BoldItalic"},
        {"Courier", "Courier-Bold", "Courier-Oblique", "Courier-BoldOblique"}};
    const int family = std::strcmp(font, "TiRo") == 0 ? 1 : std::strcmp(font, "Cour") == 0 ? 2 : 0;
    return names[family][(bold ? 1 : 0) + (italic ? 2 : 0)];
}

// A device that only notes where the characters go.
struct GlyphRecorder {
    fz_device super;
    std::vector<wdl_glyph>* glyphs;
};

void recordText(fz_context*, fz_device* dev, const fz_text* text, fz_matrix ctm, fz_colorspace*, const float*, float, fz_color_params)
{
    for (const fz_text_span* span = text->head; span; span = span->next) {
        for (int i = 0; i < span->len; ++i) {
            const fz_text_item& item = span->items[i];
            if (item.ucs < 0) continue;   // one more glyph of the same character
            fz_matrix trm = span->trm;
            trm.e = item.x;
            trm.f = item.y;
            trm = fz_concat(trm, ctm);
            const float advance = item.gid < 0 ? 0 : item.adv;
            reinterpret_cast<GlyphRecorder*>(dev)->glyphs->push_back(
                {item.ucs, {trm.e, trm.f}, {trm.e + trm.a * advance, trm.f + trm.b * advance}});
        }
    }
}

} // namespace

void setFreeText(fz_context* ctx, pdf_annot* a, const wdl_box_text& text)
{
    const float color[3] = {text.color.r, text.color.g, text.color.b};
    pdf_set_annot_default_appearance(ctx, a, text.font, text.size, 3, color);   // also removes /RC and /DS
    if (text.xhtml && text.style) {
        pdf_set_annot_rich_defaults(ctx, a, text.style);
        pdf_set_annot_rich_contents(ctx, a, text.plain, text.xhtml);
    } else if (std::strcmp(pdf_annot_contents(ctx, a), text.plain) != 0) {
        pdf_set_annot_contents(ctx, a, text.plain);
    }
}

void charWidths(const char* font, bool bold, bool italic, const int32_t* codepoints, int count, float* widths)
{
    fz_context* ctx = muContext();
    fz_font* volatile face = nullptr;
    fz_try(ctx)
    {
        face = fz_new_base14_font(ctx, fontName(font, bold, italic));
        for (int i = 0; i < count; ++i) {
            const int glyph = fz_encode_character(ctx, face, codepoints[i]);
            widths[i] = glyph ? fz_advance_glyph(ctx, face, glyph, 0)
                              : codepoints[i] >= kFirstWideCharacter ? kUnknownWideWidth : kUnknownWidth;
        }
    }
    fz_always(ctx) { fz_drop_font(ctx, face); }
    fz_catch(ctx) { throw MuError(fz_caught_message(ctx)); }
}

// Lays the text out as write_rich_content() in MuPDF's pdf-appearance.c does.
float formattedHeight(const char* xhtml, const char* style, float fontSize, float width)
{
    fz_context* ctx = muContext();
    fz_buffer* volatile buffer = nullptr;
    fz_story* volatile story = nullptr;
    char* volatile css = nullptr;
    fz_rect filled = fz_empty_rect;
    fz_try(ctx)
    {
        css = fz_asprintf(ctx, "@page{margin:0} body{margin:0;line-height:1.2;white-space:pre-wrap;} p{margin:0} body{%s}", style);
        buffer = fz_new_buffer_from_copied_data(ctx, reinterpret_cast<const unsigned char*>(xhtml), std::strlen(xhtml) + 1);
        story = fz_new_story(ctx, buffer, css, fontSize, nullptr);
        fz_place_story(ctx, story, fz_make_rect(0, 0, width, 1e6f), &filled);
    }
    fz_always(ctx)
    {
        fz_drop_story(ctx, story);
        fz_drop_buffer(ctx, buffer);
        fz_free(ctx, css);
    }
    fz_catch(ctx) { throw MuError(fz_caught_message(ctx)); }
    return filled.y1;
}

TextBox::TextBox(const wdl_rect& page) : m_bounds(page)
{
    fz_context* ctx = muContext();
    pdf_obj* volatile resources = nullptr;
    pdf_obj* volatile object = nullptr;
    fz_buffer* volatile contents = nullptr;
    fz_try(ctx)
    {
        m_pdf = pdf_create_document(ctx);
        resources = pdf_new_dict(ctx, m_pdf, 1);
        contents = fz_new_buffer(ctx, 1);
        object = pdf_add_page(ctx, m_pdf, fz_make_rect(0, 0, page.x1 - page.x0, page.y1 - page.y0), 0, resources, contents);
        pdf_insert_page(ctx, m_pdf, -1, object);
        m_page = pdf_load_page(ctx, m_pdf, 0);
        m_look = pdf_new_dict(ctx, m_pdf, 4);
    }
    fz_always(ctx)
    {
        pdf_drop_obj(ctx, object);
        pdf_drop_obj(ctx, resources);
        fz_drop_buffer(ctx, contents);
    }
    fz_catch(ctx)
    {
        fz_drop_page(ctx, reinterpret_cast<fz_page*>(m_page));
        pdf_drop_document(ctx, m_pdf);
        throw MuError(fz_caught_message(ctx));
    }
}

TextBox::~TextBox()
{
    fz_context* ctx = muContext();
    fz_drop_display_list(ctx, m_list);
    pdf_drop_obj(ctx, m_look);
    fz_drop_page(ctx, reinterpret_cast<fz_page*>(m_page));
    pdf_drop_document(ctx, m_pdf);
}

void TextBox::copyLook(fz_context* ctx, pdf_annot* from, int pageRotation)
{
    // Not a callout line, whose points are elsewhere on the page.
    pdf_obj* const keys[] = {PDF_NAME(BS), PDF_NAME(Border), PDF_NAME(C), PDF_NAME(Q), PDF_NAME(CA)};
    pdf_obj* const annotation = pdf_annot_obj(ctx, from);
    for (pdf_obj* key : keys)
        if (pdf_obj* value = pdf_dict_get(ctx, annotation, key)) pdf_dict_put_drop(ctx, m_look, key, pdf_graft_object(ctx, m_pdf, value));
    // MuPDF turns the text by /Rotate, which makes it upright on a page that is turned as far.
    m_rotation = ((pdf_dict_get_int(ctx, annotation, PDF_NAME(Rotate)) - pageRotation) % 360 + 360) % 360;
    m_padding = 2 * pdf_annot_border_width(ctx, from);   // as in pdf-appearance.c
    if (m_rotation) pdf_dict_put_int(ctx, m_look, PDF_NAME(Rotate), m_rotation);
}

void TextBox::set(const wdl_rect& rect, const wdl_box_text& text)
{
    fz_context* ctx = muContext();
    const fz_rect box = fz_make_rect(rect.x0 - m_bounds.x0, rect.y0 - m_bounds.y0, rect.x1 - m_bounds.x0, rect.y1 - m_bounds.y0);
    std::vector<wdl_glyph> glyphs;
    pdf_annot* volatile created = nullptr;
    fz_display_list* volatile list = nullptr;
    fz_device* volatile dev = nullptr;
    fz_try(ctx)
    {
        while (pdf_annot* old = pdf_first_annot(ctx, m_page)) pdf_delete_annot(ctx, m_page, old);
        created = pdf_create_annot(ctx, m_page, PDF_ANNOT_FREE_TEXT);
        pdf_obj* const object = pdf_annot_obj(ctx, created);
        for (int i = 0; i < pdf_dict_len(ctx, m_look); ++i)
            pdf_dict_put(ctx, object, pdf_dict_get_key(ctx, m_look, i), pdf_dict_get_val(ctx, m_look, i));
        pdf_set_annot_rect(ctx, created, box);
        setFreeText(ctx, created, text);
        pdf_update_annot(ctx, created);

        list = fz_new_display_list(ctx, fz_make_rect(0, 0, m_bounds.x1 - m_bounds.x0, m_bounds.y1 - m_bounds.y0));
        dev = fz_new_list_device(ctx, list);
        pdf_run_annot(ctx, created, dev, fz_identity, nullptr);
        fz_close_device(ctx, dev);
        fz_drop_device(ctx, dev);
        dev = nullptr;

        dev = fz_new_device_of_size(ctx, int(sizeof(GlyphRecorder)));
        dev->fill_text = recordText;
        reinterpret_cast<GlyphRecorder*>(static_cast<fz_device*>(dev))->glyphs = &glyphs;
        fz_run_display_list(ctx, list, dev, fz_translate(m_bounds.x0, m_bounds.y0), fz_infinite_rect, nullptr);
        fz_close_device(ctx, dev);
    }
    fz_always(ctx)
    {
        fz_drop_device(ctx, dev);
        pdf_drop_annot(ctx, created);
    }
    fz_catch(ctx)
    {
        fz_drop_display_list(ctx, list);
        throw MuError(fz_caught_message(ctx));
    }
    fz_drop_display_list(ctx, m_list);
    m_list = list;
    m_glyphs = std::move(glyphs);
}

void TextBox::render(const wdl_render_request& request, uint8_t* pixels, int width, int height, int stride)
{
    fz_context* ctx = muContext();
    if (!m_list) throw MuError("The text box is empty");
    fz_irect full;
    wdl_rect bounds = request.bounds;
    bounds.x1 -= bounds.x0;
    bounds.y1 -= bounds.y0;
    bounds.x0 = bounds.y0 = 0;
    const fz_matrix ctm = pageMatrix(bounds, request.scale, request.rotation, &full);
    fz_pixmap* volatile pix = nullptr;
    fz_device* volatile dev = nullptr;
    fz_try(ctx)
    {
        // Premultiplied BGRA, as Direct2D wants it.
        pix = fz_new_pixmap_with_data(ctx, fz_device_bgr(ctx), width, height, nullptr, 1, stride, pixels);
        pix->x = request.tile_x;
        pix->y = request.tile_y;
        fz_clear_pixmap(ctx, pix);
        dev = fz_new_draw_device(ctx, fz_identity, pix);
        fz_run_display_list(ctx, m_list, dev, ctm, fz_infinite_rect, nullptr);
        fz_close_device(ctx, dev);
    }
    fz_always(ctx)
    {
        fz_drop_device(ctx, dev);
        fz_drop_pixmap(ctx, pix);
    }
    fz_catch(ctx) { throw MuError(fz_caught_message(ctx)); }
}

} // namespace waddle
