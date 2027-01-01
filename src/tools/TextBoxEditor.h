#pragma once

#include "mupdf/RichText.h"

#include <QTextEdit>

// The see-through editor that lies over the page while a text box is open. It
// shows the text as MuPDF will draw it.
class TextBoxEditor : public QTextEdit {
    Q_OBJECT
public:
    TextBoxEditor(const RichText& text, QWidget* parent);

    // The font the page is drawn with. System fonts of the same name can have other widths.
    static QFont pageFont(const QString& font);   // as in TextStyle

    RichText text() const;

    // scale: logical px per point; width: of the box, in points
    void setLook(const TextStyle& style, double scale, const QColor& color, double width);
    int topShift() const;   // px from the top of the editor to that of the box

    // Of the selection, or what would be typed next.
    bool has(TextFormat format) const;
    void toggle(TextFormat format, bool everywhere = false);

    static constexpr int kCaretRoom = 2;   // px that the editor is wider than the box

signals:
    void formatChanged();   // has() may return something else

protected:
    bool event(QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    RichText textBetween(int from, int to) const;
    void toggleList(ListKind kind, const QTextCursor& range);
    void leaveList();

    TextStyle m_style;
    double m_scale = 1;
    class BoxLayout* m_layout;
};
