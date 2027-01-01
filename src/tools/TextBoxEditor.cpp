#include "TextBoxEditor.h"

#include <QAbstractTextDocumentLayout>
#include <QFontDatabase>
#include <QHash>
#include <QKeyEvent>
#include <QPainter>
#include <QTextBlock>
#include <QTextFrame>
#include <QTextLayout>
#include <QTextList>

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace {
// How MuPDF places text in a box: lines are 1.2 font sizes apart, and the first
// baseline is 0.8 font sizes from the top, or 0.9 if the text is formatted.
constexpr double kLineHeight = 1.2;
constexpr double kPlainBaseline = 0.8, kFormattedBaseline = 0.9;
// Where the editor has it. TextBoxEditor::topShift() makes up for the difference.
constexpr double kEditorBaseline = 0.8 * kLineHeight;

// The document's lists. Qt draws no marker for an undefined style, and paintEvent()
// draws them where MuPDF does.
constexpr int kListKind = QTextFormat::UserProperty, kListStart = QTextFormat::UserProperty + 1;

QTextListFormat listFormat(ListKind kind, int start)
{
    QTextListFormat f;
    f.setStyle(QTextListFormat::ListStyleUndefined);
    f.setProperty(kListKind, int(kind));
    f.setProperty(kListStart, start);
    return f;
}

ListKind kindOf(const QTextList* list)
{
    return list ? ListKind(list->format().intProperty(kListKind)) : ListKind::None;
}

QFont editorFont(const TextStyle& style, double scale)
{
    QFont f = TextBoxEditor::pageFont(style.font);
    f.setHintingPreference(QFont::PreferNoHinting);
    f.setKerning(false);   // MuPDF doesn't do it
    // Qt rounds the size to whole pixels. The spacing makes up for it, so lines break where they will on the page.
    const double wanted = style.size * scale;
    f.setPixelSize(std::max(1, qRound(wanted)));
    f.setLetterSpacing(QFont::PercentageSpacing, 100 * wanted / f.pixelSize());
    return f;
}

QTextCharFormat charFormat(const TextRun& run)
{
    QTextCharFormat f;
    if (run.bold) f.setFontWeight(QFont::Bold);
    if (run.italic) f.setFontItalic(true);
    if (run.underline) f.setFontUnderline(true);
    return f;
}

TextRun asRun(const QTextCharFormat& f, const QString& text)
{
    return {text, f.fontWeight() >= QFont::DemiBold, f.fontItalic(), f.fontUnderline()};
}

void setList(const QTextBlock& block, QTextList* list)
{
    if (list) return list->add(block);
    QTextCursor c(block);
    QTextBlockFormat f = c.blockFormat();
    f.setObjectIndex(-1);
    c.setBlockFormat(f);
}
}

// Places the lines where MuPDF will. Qt's own layout can't: it also breaks lines after hyphens,
// slashes and the like, and MuPDF does that only for formatted text. Everything is laid out again
// after each change, as there is never much text in a box.
class BoxLayout : public QAbstractTextDocumentLayout {
public:
    using QAbstractTextDocumentLayout::QAbstractTextDocumentLayout;

    void setBox(const TextStyle& style, double scale, double width)
    {
        if (style == m_style && scale == m_scale && width == m_width) return;
        m_style = style;
        m_scale = scale;
        m_width = width;
        layOut();
    }

    void draw(QPainter* painter, const PaintContext& context) override
    {
        painter->setPen(context.palette.color(QPalette::Text));
        for (QTextBlock b = document()->firstBlock(); b.isValid(); b = b.next()) {
            const int start = b.position(), length = b.length();
            QList<QTextLayout::FormatRange> selected;
            for (const Selection& s : context.selections) {
                const int from = std::max(0, s.cursor.selectionStart() - start);
                const int to = std::min(length, s.cursor.selectionEnd() - start);
                if (from < to) selected.append({from, to - from, s.format});
            }
            b.layout()->draw(painter, QPointF(), selected, context.clip);
            int caret = context.cursorPosition - start;
            if (context.cursorPosition < -1 && !b.layout()->preeditAreaText().isEmpty())   // in what an input method composes
                caret = b.layout()->preeditAreaPosition() - (context.cursorPosition + 2);
            else if (context.cursorPosition < 0 || caret < 0 || caret >= length)
                continue;
            b.layout()->drawCursor(painter, QPointF(), caret, property("cursorWidth").toInt());
        }
    }

    int hitTest(const QPointF& point, Qt::HitTestAccuracy accuracy) const override
    {
        for (QTextBlock b = document()->firstBlock(); b.isValid(); b = b.next()) {
            const QTextLayout* layout = b.layout();
            for (int i = 0; i < layout->lineCount(); ++i) {
                const bool last = !b.next().isValid() && i + 1 == layout->lineCount();
                if (!last && point.y() >= layout->position().y() + (i + 1) * m_lineHeight) continue;
                const QTextLine line = layout->lineAt(i);
                const QPointF p = point - layout->position();
                if (accuracy == Qt::ExactHit && !line.naturalTextRect().contains(p)) return -1;
                const auto side = accuracy == Qt::ExactHit ? QTextLine::CursorOnCharacter : QTextLine::CursorBetweenCharacters;
                return b.position() + std::min(line.xToCursor(p.x(), side), b.length() - 1);
            }
        }
        return accuracy == Qt::ExactHit ? -1 : 0;
    }

    int pageCount() const override { return 1; }
    QSizeF documentSize() const override { return m_size; }
    QRectF frameBoundingRect(QTextFrame*) const override { return {QPointF(), m_size}; }
    QRectF blockBoundingRect(const QTextBlock& block) const override
    {
        if (!block.isValid()) return {};
        const QTextLayout* layout = block.layout();
        return {layout->position(), QSizeF(m_size.width() - layout->position().x(), layout->lineCount() * m_lineHeight)};
    }

protected:
    void documentChanged(int, int, int) override { layOut(); }

private:
    void layOut()
    {
        const QTextDocument* doc = document();
        const double margin = doc->rootFrame()->frameFormat().rightMargin();
        const double width = std::max(0.0, doc->pageSize().width() - margin);
        bool formatted = false;
        for (QTextBlock b = doc->firstBlock(); b.isValid() && !formatted; b = b.next()) {
            formatted = b.textList();
            for (auto it = b.begin(); !it.atEnd() && !formatted; ++it) {
                const TextRun run = asRun(it.fragment().charFormat(), {});
                formatted = run.bold || run.italic || run.underline;
            }
        }
        m_lineHeight = m_style.size * m_scale * kLineHeight;
        double y = 0;
        for (QTextBlock b = doc->firstBlock(); b.isValid(); b = b.next()) {
            const double indent = b.textList() ? doc->indentWidth() : 0;
            const bool rightToLeft = b.textDirection() == Qt::RightToLeft;
            QTextLayout* layout = b.layout();
            QTextOption option = doc->defaultTextOption();
            option.setTextDirection(b.textDirection());
            option.setAlignment(rightToLeft ? Qt::AlignRight : Qt::AlignLeft);
            layout->setPosition(QPointF(rightToLeft ? 0 : indent, y));
            const QVector<double> widths = formatted ? QVector<double>() : lineWidths(b, option);
            layout->setTextOption(option);
            layout->beginLayout();
            int count = 0;
            for (QTextLine line = layout->createLine(); line.isValid(); line = layout->createLine()) {
                line.setLineWidth(widths.value(count, width - indent));
                // Measured from above, where the baseline is, so that the height of the font doesn't matter.
                line.setPosition(QPointF(0, count * m_lineHeight + kEditorBaseline / kLineHeight * m_lineHeight - line.ascent()));
                ++count;
            }
            layout->endLayout();
            y += count * m_lineHeight;
        }
        const QSizeF size(width + margin, y);
        if (size != m_size) {
            m_size = size;
            emit documentSizeChanged(size);
        }
        emit update();
    }

    // How wide each line but the last has to be for Qt to break it where MuPDF does.
    QVector<double> lineWidths(const QTextBlock& block, QTextOption option) const
    {
        QTextLayout* layout = block.layout();
        QString text = block.text();
        text.insert(std::max(0, layout->preeditAreaPosition()), layout->preeditAreaText());
        // MuPDF doesn't draw such text in the right order anyway.
        if (std::any_of(text.cbegin(), text.cend(), [](QChar c) {
                return c.direction() == QChar::DirR || c.direction() == QChar::DirAL;
            }))
            return {};
        QVector<int> starts;
        int from = 0;
        for (const QString& part : text.split(QChar::LineSeparator)) {   // pasted line breaks
            for (int start : RichText::lineStarts(part, m_style, m_width)) starts.append(from + start);
            from += int(part.size()) + 1;
        }
        option.setWrapMode(QTextOption::NoWrap);
        layout->setTextOption(option);
        layout->beginLayout();
        for (QTextLine line = layout->createLine(); line.isValid(); line = layout->createLine()) line.setLineWidth(1e6);
        layout->endLayout();
        QVector<double> out;
        for (int i = 0; i + 1 < starts.size(); ++i) {
            int end = starts[i + 1];
            while (end > starts[i] && text[end - 1].isSpace()) --end;
            const QTextLine line = layout->lineForTextPosition(starts[i]);
            // With some room for rounding, but not enough for a space and more.
            out.append(line.cursorToX(end) - line.cursorToX(starts[i]) + 0.25 * m_style.size * m_scale);
        }
        const QTextLine line = layout->lineForTextPosition(starts.last());
        out.append(std::max(m_width * m_scale, line.cursorToX(int(text.size())) - line.cursorToX(starts.last()) + 1));
        return out;
    }

    TextStyle m_style;
    double m_scale = 1, m_width = 0;
    double m_lineHeight = 0;
    QSizeF m_size;
};

QFont TextBoxEditor::pageFont(const QString& font)
{
    static QHash<QString, QString> families;
    const bool times = font == QLatin1String("TiRo"), courier = font == QLatin1String("Cour");
    QString& family = families[font];
    if (family.isEmpty()) {
        for (const auto& [bold, italic] : {std::pair(false, false), {true, false}, {false, true}, {true, true}}) {
            const int id = QFontDatabase::addApplicationFontFromData(RichText::fontData(font, bold, italic));
            const QStringList names = QFontDatabase::applicationFontFamilies(id);
            if (family.isEmpty() && !names.isEmpty()) family = names.first();
        }
        if (family.isEmpty())
            family = times ? QStringLiteral("Times") : courier ? QStringLiteral("Courier") : QStringLiteral("Helvetica");
    }
    QFont f(family);
    f.setStyleHint(times ? QFont::Serif : courier ? QFont::TypeWriter : QFont::SansSerif);
    return f;
}

TextBoxEditor::TextBoxEditor(const RichText& text, QWidget* parent) : QTextEdit(parent)
{
    // See-through, so that the page looks as it will with the text on it.
    setFrameShape(QFrame::NoFrame);
    viewport()->setAutoFillBackground(false);
    setAcceptRichText(false);
    setWordWrapMode(QTextOption::WordWrap);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    document()->setDocumentMargin(0);
    document()->setUseDesignMetrics(true);
    m_layout = new BoxLayout(document());
    m_layout->setProperty("cursorWidth", cursorWidth());   // where QTextEdit keeps it
    document()->setDocumentLayout(m_layout);

    QTextCursor c(document());
    QTextList *bullets = nullptr, *numbers = nullptr;
    int lastNumber = 0;
    for (qsizetype i = 0; i < text.paragraphs.size(); ++i) {
        const TextParagraph& p = text.paragraphs[i];
        if (i) c.insertBlock(QTextBlockFormat(), QTextCharFormat());
        if (p.list == ListKind::Bulleted) {
            if (bullets) bullets->add(c.block());
            else bullets = c.createList(listFormat(p.list, 0));
        } else if (p.list == ListKind::Numbered) {
            // The same list goes on after other paragraphs, if the numbers do.
            if (numbers && p.number == lastNumber + 1) numbers->add(c.block());
            else numbers = c.createList(listFormat(p.list, p.number));
            lastNumber = p.number;
        }
        if (p.list != ListKind::Bulleted) bullets = nullptr;
        for (const TextRun& r : p.runs) c.insertText(r.text, charFormat(r));
    }

    // Keeps the text as wide as the box, while the editor has room for the caret.
    QTextFrameFormat frame = document()->rootFrame()->frameFormat();
    frame.setRightMargin(kCaretRoom + 0.5);   // on average, the width is rounded up by half a pixel
    document()->rootFrame()->setFrameFormat(frame);
    document()->clearUndoRedoStacks();   // or Ctrl+Z would take out the text the box came with
    moveCursor(QTextCursor::End);

    for (auto signal : {&QTextEdit::cursorPositionChanged, &QTextEdit::selectionChanged, &QTextEdit::textChanged})
        connect(this, signal, this, &TextBoxEditor::formatChanged);
}

RichText TextBoxEditor::text() const
{
    return textBetween(0, document()->characterCount());
}

RichText TextBoxEditor::textBetween(int from, int to) const
{
    RichText out;
    out.paragraphs.clear();
    for (QTextBlock b = document()->findBlock(from); b.isValid() && b.position() <= to; b = b.next()) {
        TextParagraph p;
        const QTextList* list = b.textList();
        p.list = kindOf(list);
        if (p.list == ListKind::Numbered) p.number = list->format().intProperty(kListStart) + list->itemNumber(b);
        for (auto it = b.begin(); !it.atEnd(); ++it) {
            const QTextFragment f = it.fragment();
            const int start = std::max(from, f.position()), end = std::min(to, f.position() + f.length());
            if (start >= end) continue;
            // Pasted text can have line breaks inside a paragraph.
            const QStringList lines = f.text().mid(start - f.position(), end - start).split(QChar::LineSeparator);
            for (qsizetype i = 0; i < lines.size(); ++i) {
                if (i) {
                    out.paragraphs.append(p);
                    p = {};
                }
                p.add(asRun(f.charFormat(), lines[i]));
            }
        }
        out.paragraphs.append(p);
    }
    return out;
}

void TextBoxEditor::setLook(const TextStyle& style, double scale, const QColor& color, double width)
{
    m_style = style;
    m_scale = scale;
    const QFont f = editorFont(style, scale);
    if (font() != f) setFont(f);
    QPalette pal = palette();
    if (pal.color(QPalette::Text) != color) {
        pal.setColor(QPalette::Text, color);
        QColor faint = color;
        faint.setAlpha(110);
        pal.setColor(QPalette::PlaceholderText, faint);
        setPalette(pal);
    }
    const double indent = text().listIndent(style) * scale;
    if (!qFuzzyCompare(document()->indentWidth(), indent)) document()->setIndentWidth(indent);
    // It would cover the marker of a list.
    const QString placeholder = document()->firstBlock().textList() ? QString() : tr("Type here");
    if (placeholderText() != placeholder) setPlaceholderText(placeholder);

    m_layout->setBox(style, scale, width);
}

int TextBoxEditor::topShift() const
{
    const double baseline = text().isFormatted() ? kFormattedBaseline : kPlainBaseline;
    return qRound((kEditorBaseline - baseline) * m_style.size * m_scale);
}

// ---------------------------------------------------------------- formatting

bool TextBoxEditor::has(TextFormat format) const
{
    const QTextCursor c = textCursor();
    if (c.hasSelection()) {
        const RichText selected = textBetween(c.selectionStart(), c.selectionEnd());
        if (!selected.isBlank()) return selected.has(format);
    }
    const TextRun next = asRun(currentCharFormat(), {});
    switch (format) {
    case TextFormat::Bold: return next.bold;
    case TextFormat::Italic: return next.italic;
    case TextFormat::Underline: return next.underline;
    case TextFormat::BulletedList: return kindOf(c.currentList()) == ListKind::Bulleted;
    case TextFormat::NumberedList: return kindOf(c.currentList()) == ListKind::Numbered;
    }
    return false;
}

void TextBoxEditor::toggle(TextFormat format, bool everywhere)
{
    QTextCursor range = textCursor();
    if (everywhere) range.select(QTextCursor::Document);
    if (format == TextFormat::BulletedList) return toggleList(ListKind::Bulleted, range);
    if (format == TextFormat::NumberedList) return toggleList(ListKind::Numbered, range);

    const bool on = !(everywhere ? text().has(format) : has(format));
    QTextCharFormat change;
    if (format == TextFormat::Bold) change.setFontWeight(on ? QFont::Bold : QFont::Normal);
    if (format == TextFormat::Italic) change.setFontItalic(on);
    if (format == TextFormat::Underline) change.setFontUnderline(on);
    if (!range.hasSelection()) {
        // Inside a word it is for all of the word.
        QTextCursor word = range;
        word.select(QTextCursor::WordUnderCursor);
        if (word.selectionStart() < range.position() && range.position() < word.selectionEnd()) range = word;
    }
    if (range.hasSelection()) range.mergeCharFormat(change);
    else mergeCurrentCharFormat(change);   // for what is typed next
    emit formatChanged();
}

void TextBoxEditor::toggleList(ListKind kind, const QTextCursor& range)
{
    QVector<QTextBlock> blocks;
    for (QTextBlock b = document()->findBlock(range.selectionStart()); b.isValid(); b = b.next()) {
        if (!blocks.isEmpty() && b.position() >= range.selectionEnd()) break;
        blocks.append(b);
    }
    // Empty lines between paragraphs get no marker.
    const auto isBlank = [](const QTextBlock& b) { return b.text().trimmed().isEmpty(); };
    if (!std::all_of(blocks.begin(), blocks.end(), isBlank)) blocks.removeIf(isBlank);

    QTextCursor edit(document());
    edit.beginEditBlock();
    if (std::all_of(blocks.begin(), blocks.end(), [kind](const QTextBlock& b) { return kindOf(b.textList()) == kind; })) {
        for (const QTextBlock& b : std::as_const(blocks)) setList(b, nullptr);
    } else {
        // Goes on with the list next to it.
        QTextList* list = nullptr;
        for (const QTextBlock& b : {blocks.first().previous(), blocks.last().next()})
            if (!list && b.isValid() && kindOf(b.textList()) == kind) list = b.textList();
        for (const QTextBlock& b : std::as_const(blocks)) {
            if (list) setList(b, list);
            else list = QTextCursor(b).createList(listFormat(kind, 1));
        }
    }
    edit.endEditBlock();
    emit formatChanged();
}

void TextBoxEditor::leaveList()
{
    setList(textCursor().block(), nullptr);
    emit formatChanged();
}

// ---------------------------------------------------------------- events

namespace {
std::optional<TextFormat> formatOf(const QKeyEvent* e)
{
    if (e->matches(QKeySequence::Bold)) return TextFormat::Bold;
    if (e->matches(QKeySequence::Italic)) return TextFormat::Italic;
    if (e->matches(QKeySequence::Underline)) return TextFormat::Underline;
    return {};
}
}

bool TextBoxEditor::event(QEvent* event)
{
    // Ctrl+B would otherwise be the window's, and set a bookmark.
    if (event->type() == QEvent::ShortcutOverride && formatOf(static_cast<QKeyEvent*>(event))) {
        event->accept();
        return true;
    }
    return QTextEdit::event(event);
}

void TextBoxEditor::keyPressEvent(QKeyEvent* event)
{
    if (const auto format = formatOf(event)) return toggle(*format);
    const QTextCursor c = textCursor();
    const bool inList = c.currentList() && !c.hasSelection();
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        if (inList && c.block().text().isEmpty()) return leaveList();
        if (event->modifiers() & Qt::ShiftModifier) {   // a PDF text box has one kind of line break
            QTextCursor(c).insertBlock();
            return ensureCursorVisible();
        }
    }
    if (event->key() == Qt::Key_Backspace && inList && c.atBlockStart()) return leaveList();
    QTextEdit::keyPressEvent(event);
}

void TextBoxEditor::paintEvent(QPaintEvent* event)
{
    QTextEdit::paintEvent(event);
    const RichText all = text();
    if (!all.isFormatted()) return;
    QPainter p(viewport());
    p.setPen(palette().color(QPalette::Text));
    // Not by paragraph number: a paragraph with line breaks is several in `all`.
    for (QTextBlock b = document()->firstBlock(); b.isValid(); b = b.next()) {
        if (!b.textList() || !b.layout()->lineCount()) continue;
        const TextRun marker = textBetween(b.position(), b.position() + b.length()).paragraphs.first().marker();
        QFont f = font();
        f.setBold(marker.bold);
        f.setItalic(marker.italic);
        p.setFont(f);
        const QTextLine line = b.layout()->lineAt(0);
        const QPointF start = b.layout()->position() + line.position() + QPointF(0, line.ascent());
        p.drawText(start - QPointF(RichText::width(marker, m_style) * m_scale, 0), marker.text);
    }
}
