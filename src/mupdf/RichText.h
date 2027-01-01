#pragma once

#include "tools/ToolMode.h"

#include <QByteArray>
#include <QSizeF>
#include <QString>
#include <QVector>

enum class ListKind { None, Bulleted, Numbered };

struct TextRun {
    QString text;
    bool bold = false, italic = false, underline = false;
    bool operator==(const TextRun&) const = default;
};

struct TextParagraph {
    QVector<TextRun> runs;
    ListKind list = ListKind::None;
    int number = 0;   // numbered lists only
    bool operator==(const TextParagraph&) const = default;

    void add(const TextRun& run);   // joins it with the last one if they look the same
    QString text() const;
    TextRun marker() const;         // "• " or "1. ", as bold and italic as the text after it
};

// The text of a text box. A PDF keeps it as plain text in /Contents, and if it is
// formatted also as XHTML in /RC with the default style in /DS. See docs/shared-spec.md.
class RichText {
public:
    RichText(const QString& plain = {});
    // From an annotation. Falls back to the plain text if the XHTML is broken or says something else.
    static RichText read(const QString& contents, const QString& xhtml, const QString& defaultStyle);

    QVector<TextParagraph> paragraphs;
    bool operator==(const RichText&) const = default;

    bool isFormatted() const;
    bool has(TextFormat format) const;   // everywhere, except in blank paragraphs next to others
    bool isBlank() const;                // list markers don't count

    QString plain() const;
    QString xhtml(const TextStyle& style) const;
    static QString defaultStyle(const TextStyle& style);

    // The font file that MuPDF draws this font of a TextStyle with.
    static QByteArray fontData(const QString& font, bool bold, bool italic);

    // In points. All list items of a box have the same indent, and their markers end there.
    double listIndent(const TextStyle& style) const;
    static double width(const TextRun& run, const TextStyle& style);
    // The size a box needs to show all of the text: the width of the longest word,
    // and the height of the text wrapped at `width`.
    QSizeF size(const TextStyle& style, double width) const;
    // Where each line of a paragraph starts in a box of this width, if nothing in the box is formatted.
    static QVector<int> lineStarts(const QString& paragraph, const TextStyle& style, double width);
};
