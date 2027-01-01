#include "RichText.h"

#include "MuContext.h"

#include <mupdf/fitz.h>

#include <QRegularExpression>
#include <QStringList>
#include <QXmlStreamReader>

#include <algorithm>
#include <vector>

namespace {
constexpr QChar kNoBreakSpace(0xA0);
constexpr double kListIndent = 1.5;   // font sizes; more if a marker is wider

const char* fontName(const QString& font, bool bold, bool italic)
{
    static constexpr const char* names[3][4] = {
        {"Helvetica", "Helvetica-Bold", "Helvetica-Oblique", "Helvetica-BoldOblique"},
        {"Times-Roman", "Times-Bold", "Times-Italic", "Times-BoldItalic"},
        {"Courier", "Courier-Bold", "Courier-Oblique", "Courier-BoldOblique"}};
    const int family = font == QLatin1String("TiRo") ? 1 : font == QLatin1String("Cour") ? 2 : 0;
    return names[family][bold + 2 * italic];
}

// The widths of one of the standard PDF fonts in its four variants.
class FontWidths {
public:
    explicit FontWidths(const TextStyle& style) : m_style(style) {}
    ~FontWidths()
    {
        for (fz_font* f : m_fonts) fz_drop_font(m_ctx, f);
    }
    FontWidths(const FontWidths&) = delete;
    FontWidths& operator=(const FontWidths&) = delete;

    double of(uint ch, bool bold = false, bool italic = false)
    {
        // Without a glyph another font steps in, whose width is a guess.
        double advance = ch >= 0x2E80 ? 1.0 : 0.6;
        fz_font*& font = m_fonts[bold + 2 * italic];
        fz_try(m_ctx)
        {
            if (!font) font = fz_new_base14_font(m_ctx, fontName(m_style.font, bold, italic));
            if (const int glyph = fz_encode_character(m_ctx, font, int(ch)))
                advance = fz_advance_glyph(m_ctx, font, glyph, 0);
        }
        fz_catch(m_ctx) { fz_report_error(m_ctx); }
        return m_style.size * advance;
    }

private:
    fz_context* m_ctx = MuContext::get();
    TextStyle m_style;
    fz_font* m_fonts[4] = {};
};

// Where the lines of a paragraph start. Follows break_string() in MuPDF's pdf-appearance.c: lines
// break only at spaces. `longest` is raised to the width of the longest word.
QVector<int> lineStarts(const QString& paragraph, FontWidths& widths, double width, double* longest)
{
    QVector<int> starts{0};
    double x = 0, word = 0;   // word: since the last space
    int space = -1;           // after the last space of the line
    for (int i = 0; i < paragraph.size(); ++i) {
        uint c = paragraph[i].unicode();
        if (paragraph[i].isHighSurrogate() && i + 1 < paragraph.size() && paragraph[i + 1].isLowSurrogate())
            c = QChar::surrogateToUcs4(paragraph[i], paragraph[i + 1]), ++i;
        const double advance = widths.of(c);
        x += advance;
        if (c == ' ') {
            word = 0;
            space = i + 1;
        } else {
            word += advance;
            *longest = std::max(*longest, word);
        }
        if (space >= 0 && x > width) {
            if (space < paragraph.size()) starts.append(space);   // a space at the very end starts no line
            x = word;
            space = -1;
        }
    }
    return starts;
}

// Lines are 1.2 times the font size apart, as in write_variable_text().
QSizeF plainSize(const QString& text, const TextStyle& style, double width)
{
    FontWidths widths(style);
    double longest = 0;
    qsizetype lines = 0;
    for (const QString& paragraph : text.split(u'\n')) lines += lineStarts(paragraph, widths, width, &longest).size();
    return {longest, double(lines) * style.size * 1.2};
}

// Lays the text out as write_rich_content() in MuPDF's pdf-appearance.c does.
double formattedHeight(const QByteArray& xhtml, const QByteArray& defaultStyle, double fontSize, double width)
{
    fz_context* ctx = MuContext::get();
    const QByteArray css = "@page{margin:0} body{margin:0;line-height:1.2;white-space:pre-wrap;} p{margin:0} body{"
                           + defaultStyle + '}';
    fz_buffer* volatile buf = nullptr;
    fz_story* volatile story = nullptr;
    fz_rect filled = fz_empty_rect;
    fz_try(ctx)
    {
        buf = fz_new_buffer_from_copied_data(ctx, reinterpret_cast<const unsigned char*>(xhtml.constData()),
                                             size_t(xhtml.size()) + 1);
        story = fz_new_story(ctx, buf, css.constData(), float(fontSize), nullptr);
        fz_place_story(ctx, story, fz_make_rect(0, 0, float(width), 1e6f), &filled);
    }
    fz_always(ctx)
    {
        fz_drop_story(ctx, story);
        fz_drop_buffer(ctx, buf);
    }
    fz_catch(ctx)
    {
        fz_report_error(ctx);
        return 0;
    }
    return filled.y1;
}

QString points(double v) { return QString::number(v, 'f', 2) + QStringLiteral("pt"); }

// The formatting that an XHTML element passes on to what is in it.
struct Inherited {
    TextRun run;
    bool hanging = false;   // a negative text-indent, as our list items have
};

void applyCss(const QString& css, Inherited* to)
{
    for (const QString& part : css.split(u';', Qt::SkipEmptyParts)) {
        const qsizetype colon = part.indexOf(u':');
        const QString name = part.left(colon).trimmed().toLower(), value = part.mid(colon + 1).trimmed().toLower();
        static const QRegularExpression bold(QStringLiteral("\\b(bold|bolder|[6-9]00)\\b"));
        static const QRegularExpression italic(QStringLiteral("\\b(italic|oblique)\\b"));
        if (name == QLatin1String("font-weight") || name == QLatin1String("font"))
            to->run.bold = value.contains(bold);
        if (name == QLatin1String("font-style") || name == QLatin1String("font"))
            to->run.italic = value.contains(italic);
        if (name == QLatin1String("text-decoration"))
            to->run.underline = value.contains(QLatin1String("underline")) || value == QLatin1String("word");
        if (name == QLatin1String("text-indent")) to->hanging = value.startsWith(u'-');
    }
}

// Turns "• " or "1. " at the start into a list item.
void findMarker(TextParagraph* p)
{
    static const QRegularExpression marker(QStringLiteral("^(?:\u2022|(\\d{1,9})\\.) "));
    const auto match = marker.match(p->text());
    if (!match.hasMatch()) return;
    p->list = match.hasCaptured(1) ? ListKind::Numbered : ListKind::Bulleted;
    p->number = match.captured(1).toInt();
    for (qsizetype left = match.capturedLength(); left > 0;) {
        const qsizetype n = std::min(left, p->runs.first().text.size());
        p->runs.first().text.remove(0, n);
        if (p->runs.first().text.isEmpty()) p->runs.removeFirst();
        left -= n;
    }
}

QString withoutSpaces(QString s)
{
    s.removeIf([](QChar c) { return c.isSpace(); });
    return s;
}
}

void TextParagraph::add(const TextRun& run)
{
    if (run.text.isEmpty()) return;
    if (!runs.isEmpty()) {
        TextRun& last = runs.last();
        if (last.bold == run.bold && last.italic == run.italic && last.underline == run.underline) {
            last.text += run.text;
            return;
        }
    }
    runs.append(run);
}

QString TextParagraph::text() const
{
    QString out;
    for (const TextRun& r : runs) out += r.text;
    return out;
}

TextRun TextParagraph::marker() const
{
    TextRun m = runs.value(0);
    m.underline = false;
    m.text = list == ListKind::None       ? QString()
             : list == ListKind::Bulleted ? QStringLiteral("\u2022 ")
                                          : QStringLiteral("%1. ").arg(number);
    return m;
}

RichText::RichText(const QString& plain)
{
    QString text = plain;
    text.replace(QLatin1String("\r\n"), QLatin1String("\n")).replace(u'\r', u'\n');
    for (const QString& line : text.split(u'\n')) {
        paragraphs.append(TextParagraph{});
        paragraphs.last().add({line});
    }
}

RichText RichText::read(const QString& contents, const QString& xhtml, const QString& defaultStyle)
{
    const RichText plain(contents);
    if (xhtml.isEmpty()) return plain;

    RichText out;
    out.paragraphs.clear();
    bool open = false, hanging = false;
    const auto begin = [&](const Inherited& in) {
        out.paragraphs.append(TextParagraph{});
        open = true;
        hanging = in.hanging;
    };
    const auto end = [&] {
        if (!open) return;
        open = false;
        TextParagraph& p = out.paragraphs.last();
        if (p.text() == kNoBreakSpace) p.runs.clear();   // how an empty line keeps its height
        if (hanging) findMarker(&p);
    };

    QVector<Inherited> stack(1);
    applyCss(defaultStyle, &stack.last());
    QString source = xhtml;
    source.replace(QLatin1String("&nbsp;"), QLatin1String("&#160;"));   // XML has no such name
    QXmlStreamReader xml(source);
    const auto isBlock = [&xml] {
        const auto n = xml.name();
        return n == QLatin1String("p") || n == QLatin1String("div") || n == QLatin1String("li");
    };
    while (!xml.atEnd()) {
        switch (xml.readNext()) {
        case QXmlStreamReader::StartElement: {
            const auto name = xml.name();
            Inherited in = stack.last();
            if (name == QLatin1String("b") || name == QLatin1String("strong")) in.run.bold = true;
            if (name == QLatin1String("i") || name == QLatin1String("em")) in.run.italic = true;
            if (name == QLatin1String("u")) in.run.underline = true;
            applyCss(xml.attributes().value(QLatin1String("style")).toString(), &in);
            stack.append(in);
            if (isBlock()) {
                end();
                begin(in);
            } else if (name == QLatin1String("br")) {
                end();
                begin(in);
            }
            break;
        }
        case QXmlStreamReader::EndElement:
            if (isBlock()) end();
            stack.removeLast();
            break;
        case QXmlStreamReader::Characters: {
            if (!open && xml.isWhitespace()) break;   // between the paragraphs
            if (!open) begin(stack.last());
            TextRun run = stack.last().run;
            run.text = xml.text().toString();
            for (QChar& c : run.text)
                if (c == u'\n' || c == u'\r' || c == u'\t') c = u' ';
            out.paragraphs.last().add(run);
            break;
        }
        default: break;
        }
    }
    end();
    if (xml.hasError() || out.paragraphs.isEmpty()) return plain;
    // A program that doesn't know /RC may have changed the plain text only.
    if (!contents.isEmpty() && withoutSpaces(out.plain()) != withoutSpaces(contents)) return plain;
    return out;
}

bool RichText::isFormatted() const
{
    return std::any_of(paragraphs.begin(), paragraphs.end(), [](const TextParagraph& p) {
        return p.list != ListKind::None || std::any_of(p.runs.begin(), p.runs.end(), [](const TextRun& r) {
            return r.bold || r.italic || r.underline;
        });
    });
}

bool RichText::isBlank() const
{
    return std::all_of(paragraphs.begin(), paragraphs.end(),
                       [](const TextParagraph& p) { return p.text().trimmed().isEmpty(); });
}

bool RichText::has(TextFormat format) const
{
    const bool list = format == TextFormat::BulletedList || format == TextFormat::NumberedList;
    const bool blank = isBlank();
    if (blank && !list) return false;
    for (const TextParagraph& p : paragraphs) {
        if (list) {
            if (!blank && p.text().trimmed().isEmpty()) continue;
            if (p.list != (format == TextFormat::BulletedList ? ListKind::Bulleted : ListKind::Numbered)) return false;
            continue;
        }
        for (const TextRun& r : p.runs) {
            if (r.text.trimmed().isEmpty()) continue;
            if (!(format == TextFormat::Bold ? r.bold : format == TextFormat::Italic ? r.italic : r.underline)) return false;
        }
    }
    return true;
}

QString RichText::plain() const
{
    QStringList lines;
    for (const TextParagraph& p : paragraphs) lines += p.marker().text + p.text();
    return lines.join(u'\n');
}

QString RichText::defaultStyle(const TextStyle& style)
{
    const QLatin1String family(style.font == QLatin1String("TiRo")   ? "Times"
                               : style.font == QLatin1String("Cour") ? "Courier"
                                                                     : "Helvetica");
    return QStringLiteral("font-family:%1;font-size:%2;color:%3").arg(family, points(style.size), style.color.name());
}

QString RichText::xhtml(const TextStyle& style) const
{
    const QString indent = points(listIndent(style));
    QString out = QStringLiteral("<?xml version=\"1.0\"?><body xmlns=\"http://www.w3.org/1999/xhtml\" style=\"%1\">")
                      .arg(defaultStyle(style));
    for (const TextParagraph& p : paragraphs) {
        TextParagraph all;
        if (p.list != ListKind::None) {
            const TextRun marker = p.marker();
            all.add(marker);
            out += QStringLiteral("<p style=\"margin-left:%1;text-indent:-%2\">").arg(indent, points(width(marker, style)));
        } else {
            out += QStringLiteral("<p>");
        }
        for (const TextRun& r : p.runs) all.add(r);
        if (all.runs.isEmpty()) all.add({QString(kNoBreakSpace)});
        for (const TextRun& r : all.runs) {
            QString text;
            for (QChar c : r.text)   // XML allows no other control characters
                if (c >= u' ') text += c;
                else if (c == u'\t') text += u' ';
            text = text.toHtmlEscaped();
            QStringList css;
            if (r.bold) css += QStringLiteral("font-weight:bold");
            if (r.italic) css += QStringLiteral("font-style:italic");
            if (r.underline) css += QStringLiteral("text-decoration:underline");
            out += css.isEmpty() ? text : QStringLiteral("<span style=\"%1\">").arg(css.join(u';')) + text + QStringLiteral("</span>");
        }
        out += QStringLiteral("</p>");
    }
    return out + QStringLiteral("</body>");
}

QByteArray RichText::fontData(const QString& font, bool bold, bool italic)
{
    int size = 0;
    const unsigned char* data = fz_lookup_base14_font(MuContext::get(), fontName(font, bold, italic), &size);
    return data ? QByteArray::fromRawData(reinterpret_cast<const char*>(data), size) : QByteArray();
}

double RichText::width(const TextRun& run, const TextStyle& style)
{
    FontWidths widths(style);
    double w = 0;
    for (uint c : run.text.toUcs4()) w += widths.of(c, run.bold, run.italic);
    return w;
}

double RichText::listIndent(const TextStyle& style) const
{
    double indent = kListIndent * style.size;
    for (const TextParagraph& p : paragraphs)
        if (p.list != ListKind::None) indent = std::max(indent, width(p.marker(), style));
    return indent;
}

QVector<int> RichText::lineStarts(const QString& paragraph, const TextStyle& style, double width)
{
    FontWidths widths(style);
    double longest = 0;
    return ::lineStarts(paragraph, widths, width, &longest);
}

QSizeF RichText::size(const TextStyle& style, double width) const
{
    if (!isFormatted()) return plainSize(plain(), style, width);
    FontWidths widths(style);
    const double indent = listIndent(style);
    double longest = 0;
    for (const TextParagraph& p : paragraphs) {
        double word = 0;
        for (const TextRun& r : p.runs) {
            for (uint c : r.text.toUcs4()) {
                word = c == ' ' ? 0 : word + widths.of(c, r.bold, r.italic);
                longest = std::max(longest, word + (p.list != ListKind::None ? indent : 0));
            }
        }
    }
    return {longest, formattedHeight(xhtml(style).toUtf8(), defaultStyle(style).toUtf8(), style.size, width)};
}
