#pragma once

#include <QColor>
#include <QHash>
#include <QString>

enum class ToolMode {
    Browse,      // drag to pan
    Select,      // select text, follow links, select/move/delete annotations
    Highlight,
    Underline,
    StrikeOut,
    Note,
    FreeText,
    Pen,
    Eraser,
};

inline bool toolNeedsPdf(ToolMode m)
{
    return m != ToolMode::Browse && m != ToolMode::Select;
}

inline bool toolHasColor(ToolMode m)
{
    return m != ToolMode::Browse && m != ToolMode::Select && m != ToolMode::Eraser;
}

inline bool toolMarksText(ToolMode m)
{
    return m == ToolMode::Highlight || m == ToolMode::Underline || m == ToolMode::StrikeOut;
}

// A text box's font is one of the standard PDF fonts, by its name in the annotation:
// Helv (Helvetica), TiRo (Times) or Cour (Courier).
struct TextStyle {
    QString font = QStringLiteral("Helv");
    double size = 12.0;   // points
    QColor color = Qt::black;
    bool operator==(const TextStyle&) const = default;
};

// What parts of a text box can have.
enum class TextFormat { Bold, Italic, Underline, BulletedList, NumberedList };

// Options shared by every view (one set per application).
struct ToolOptions {
    QHash<int, QColor> colors{
        {int(ToolMode::Highlight), QColor(255, 235, 59)},
        {int(ToolMode::Underline), QColor(33, 150, 243)},
        {int(ToolMode::StrikeOut), QColor(229, 57, 53)},
        {int(ToolMode::Note), QColor(255, 213, 79)},
        {int(ToolMode::FreeText), QColor(0, 0, 0)},
        {int(ToolMode::Pen), QColor(229, 57, 53)},
    };
    double penWidth = 2.0;      // points
    double fontSize = 12.0;     // points
    QString textFont = QStringLiteral("Helv");

    QColor color(ToolMode m) const { return colors.value(int(m), Qt::black); }

    TextStyle textStyle() const { return {textFont, fontSize, color(ToolMode::FreeText)}; }
    void setTextStyle(const TextStyle& s)
    {
        textFont = s.font;
        fontSize = s.size;
        colors[int(ToolMode::FreeText)] = s.color;
    }

    static ToolOptions& instance()
    {
        static ToolOptions o;
        return o;
    }
};
