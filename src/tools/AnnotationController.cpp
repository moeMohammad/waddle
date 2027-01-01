#include "AnnotationController.h"

#include "MarkupBar.h"
#include "StrokeSmoother.h"
#include "TextBoxEditor.h"
#include "view/DocumentView.h"

#include <QApplication>
#include <QColorDialog>
#include <QDialog>
#include <QDialogButtonBox>
#include <QInputDialog>
#include <QKeyEvent>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QVBoxLayout>

#include <cmath>
#include <utility>

AnnotationController::AnnotationController(std::shared_ptr<Document> doc, DocumentView* view)
    : QObject(view), m_doc(std::move(doc)), m_view(view)
{
    connect(view->verticalScrollBar(), &QScrollBar::valueChanged, this, &AnnotationController::positionEditor);
    connect(view->horizontalScrollBar(), &QScrollBar::valueChanged, this, &AnnotationController::positionEditor);
    connect(view, &DocumentView::zoomChanged, this, &AnnotationController::positionEditor);
}

namespace {
MarkupKind markupKind(ToolMode tool)
{
    return tool == ToolMode::Highlight ? MarkupKind::Highlight
         : tool == ToolMode::Underline ? MarkupKind::Underline
                                       : MarkupKind::StrikeOut;
}

// As pdf-appearance.c in MuPDF draws them.
QPainterPath markupPath(MarkupKind kind, const QuadF& q)
{
    if (kind != MarkupKind::Highlight) {
        const double up = kind == MarkupKind::Underline ? 1 / 7.0 : 3 / 7.0;
        QPainterPath line(q.ll + (q.ul - q.ll) * up);
        line.lineTo(q.lr + (q.ur - q.lr) * up);
        return line;
    }
    const QLineF base(q.ll, q.lr);
    const QPointF along = base.length() > 0 ? (q.lr - q.ll) / base.length() : QPointF(1, 0);
    const QPointF out = along * (QLineF(q.ll, q.ul).length() / 4.2425);
    const QPointF left = (q.ul - q.ll) / 4.2425, right = (q.ur - q.lr) / 4.2425;
    QPainterPath path(q.ll);   // with round ends
    path.cubicTo(q.ll - out + left, q.ul - out - left, q.ul);
    path.lineTo(q.ur);
    path.cubicTo(q.ur + out - right, q.lr + out + right, q.lr);
    path.closeSubpath();
    return path;
}

void reportFailure(QWidget* parent, Document* doc)
{
    QMessageBox::warning(parent, QObject::tr("Annotation failed"),
                         QObject::tr("The annotation could not be saved in the document:\n%1").arg(doc->lastError()));
}
}

// ---------------------------------------------------------------- markup & notes

bool AnnotationController::addMarkup(ToolMode tool, const QVector<PageQuads>& parts, bool replaceLast)
{
    if (parts.isEmpty() || !m_doc->isPdf()) return false;
    if (!m_doc->addMarkup(parts, markupKind(tool), ToolOptions::instance().color(tool), replaceLast)) {
        reportFailure(m_view, m_doc.get());
        return false;
    }
    for (const PageQuads& part : parts)
        for (const QuadF& q : part.quads) m_recent.append(markupLook(tool, part.page, q));
    return true;
}

AnnotationController::Recent AnnotationController::markupLook(ToolMode tool, int page, const QuadF& quad) const
{
    const MarkupKind kind = markupKind(tool);
    const double width = kind == MarkupKind::Highlight ? 0 : QLineF(quad.ll, quad.ul).length() / 16;
    return {page, m_doc->pageVersion(page), markupPath(kind, quad), ToolOptions::instance().color(tool), width, Qt::FlatCap};
}

void AnnotationController::paintMarkup(QPainter& p, ToolMode tool, int page, const QVector<QuadF>& quads) const
{
    for (const QuadF& q : quads) {
        if (tool != ToolMode::Highlight) {   // a line alone hardly shows which text it is
            QColor tint = ToolOptions::instance().color(tool);
            tint.setAlpha(45);
            p.setPen(Qt::NoPen);
            p.setBrush(tint);
            p.drawPolygon(m_view->pageTransform(page).map(q.polygon()));
        }
        paintMark(p, markupLook(tool, page, q));
    }
}

bool AnnotationController::isMarkup(int page, int index) const
{
    for (const AnnotInfo& a : m_doc->annotations(page))
        if (a.index == index) return isTextMarkup(a.type);
    return false;
}

QString AnnotationController::removeText(int type)
{
    switch (type) {
    case PDF_ANNOT_HIGHLIGHT: return tr("Remove Highlight");
    case PDF_ANNOT_UNDERLINE:
    case PDF_ANNOT_SQUIGGLY: return tr("Remove Underline");
    case PDF_ANNOT_STRIKE_OUT: return tr("Remove Strike-out");
    default: return tr("Delete Annotation");
    }
}

void AnnotationController::openMarkup(int page, int index, QPointF pt)
{
    selectAnnotation(page, index);
    if (!isTextMarkup(m_selInfo.type)) return;
    if (!m_markupBar) {
        m_markupBar = new MarkupBar(m_view->viewport());
        connect(m_markupBar, &MarkupBar::removeClicked, this, &AnnotationController::deleteSelected);
        connect(m_markupBar, &MarkupBar::colorChosen, this, [this](const QColor& color) {
            const int page = m_selPage, index = m_selInfo.index;
            if (!m_doc->setAnnotColor(page, index, color)) return reportFailure(m_view, m_doc.get());
            openMarkup(page, index, m_markupPos);
        });
    }
    m_markupPos = pt;
    m_markupBar->setMarkup(removeText(m_selInfo.type), m_selInfo.color);
    positionMarkupBar();
    m_markupBar->show();
    m_markupBar->raise();
}

void AnnotationController::positionMarkupBar()
{
    const QRectF click = m_view->pageRectToView(m_selPage, QRectF(m_markupPos, QSizeF()));
    const QSize size = m_markupBar->size();
    const QRect room = m_view->viewport()->rect().adjusted(4, 4, -4, -4);
    constexpr int kAway = 16;   // leaves the line that was clicked in view
    int y = qRound(click.top()) - kAway - size.height();
    if (y < room.top()) y = qRound(click.top()) + kAway;
    const int x = std::clamp(qRound(click.left()) - size.width() / 2, room.left(),
                             std::max(room.left(), room.right() - size.width()));
    m_markupBar->move(x, y);
}

void AnnotationController::createNote(int page, QPointF pt)
{
    if (!m_doc->isPdf()) return;
    QString text;
    bool del = false;
    if (!editTextDialog(tr("New Note"), &text, &del) || text.trimmed().isEmpty()) return;
    // Center the 20×20 pt icon on the click.
    if (!m_doc->addNote(page, pt - QPointF(10, 10), text, ToolOptions::instance().color(ToolMode::Note)))
        reportFailure(m_view, m_doc.get());
}

bool AnnotationController::editTextDialog(const QString& title, QString* text, bool* deleteRequested)
{
    QDialog dlg(m_view);
    dlg.setWindowTitle(title);
    auto* layout = new QVBoxLayout(&dlg);
    auto* edit = new QPlainTextEdit(*text, &dlg);
    edit->setMinimumSize(360, 180);
    layout->addWidget(edit);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dlg);
    QPushButton* delButton = nullptr;
    if (!text->isEmpty()) delButton = buttons->addButton(tr("Delete"), QDialogButtonBox::DestructiveRole);
    layout->addWidget(buttons);
    *deleteRequested = false;
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (delButton)
        connect(delButton, &QPushButton::clicked, &dlg, [&] {
            *deleteRequested = true;
            dlg.accept();
        });
    edit->setFocus();
    if (dlg.exec() != QDialog::Accepted) return false;
    *text = edit->toPlainText();
    return true;
}

void AnnotationController::editSelectedNote()
{
    if (!hasSelection()) return;
    if (m_selInfo.type == PDF_ANNOT_FREE_TEXT) return editTextBox(m_selPage, m_selInfo.index);
    QString text = m_selInfo.contents;
    bool del = false;
    if (!editTextDialog(tr("Edit Note"), &text, &del)) return;
    if (del) return deleteSelected();
    if (text == m_selInfo.contents) return;
    const int page = m_selPage, index = m_selInfo.index;
    if (!m_doc->setAnnotContents(page, index, text)) reportFailure(m_view, m_doc.get());
    selectAnnotation(page, index);   // refresh bounds/contents
}

// ---------------------------------------------------------------- text boxes

namespace {
constexpr double kFrameGap = 4;      // logical px between the text and the frame
constexpr double kHandleSize = 8;
constexpr double kGrabDistance = 7;  // from the middle of a handle or the frame

constexpr double kLineHeight = 1.2;  // font sizes, as MuPDF

// As fz_invert_pixmap_luminance does to the page.
QColor onDarkPage(const QColor& c)
{
    const int y = 259 - ((39336 * c.red() + 76884 * c.green() + 14900 * c.blue() + 32768) >> 16);
    const auto shifted = [y](int v) { return std::clamp(v + y, 0, 255); };
    return QColor(shifted(c.red()), shifted(c.green()), shifted(c.blue()));
}

// Moves `r` onto the page. One that is too big keeps its top left corner there.
QRectF onPage(QRectF r, const QRectF& page)
{
    r.moveLeft(std::clamp(r.left(), page.left(), std::max(page.left(), page.right() - r.width())));
    r.moveTop(std::clamp(r.top(), page.top(), std::max(page.top(), page.bottom() - r.height())));
    return r;
}

bool keepsTextBoxOpen(const QWidget* w)
{
    for (; w; w = w->parentWidget())
        if (w->property(AnnotationController::kKeepsTextBoxOpen).toBool()) return true;
    return false;
}
}

void AnnotationController::beginTextBox(int page, QPointF pt)
{
    commitTextBox();
    m_boxPage = page;
    m_boxStart = m_boxEnd = pt;
    m_boxDragging = true;
    emit changed();
}

void AnnotationController::updateTextBox(QPointF pt)
{
    m_boxEnd = pt;
    emit changed();
}

void AnnotationController::abandonTextBox()
{
    m_boxDragging = false;
    emit changed();
}

void AnnotationController::endTextBox()
{
    m_boxDragging = false;
    m_boxOriginal = {};
    m_boxStyle = ToolOptions::instance().textStyle();
    const QRectF page = m_doc->pageBounds(m_boxPage);
    const double line = m_boxStyle.size * kLineHeight;
    QRectF r = QRectF(m_boxStart, m_boxEnd).normalized();
    if (r.width() < 10 || r.height() < 6)   // a click: one line, which grows with the text
        r = QRectF(m_boxStart - QPointF(0, line / 2), QSizeF(std::min(m_boxStyle.size * 16, page.width()), line));
    m_boxRect = onPage(r, page);
    m_boxMinHeight = r.height();
    openEditor({});
}

bool AnnotationController::isTextBox(int page, int index) const
{
    for (const AnnotInfo& a : m_doc->annotations(page))
        if (a.index == index) return a.type == PDF_ANNOT_FREE_TEXT;
    return false;
}

void AnnotationController::editTextBox(int page, int index, std::optional<QPointF> caret)
{
    commitTextBox();
    openExisting(page, index, {});
    if (!m_editor) return;
    if (caret) {
        const QPoint p = m_editor->viewport()->mapFrom(m_view->viewport(), caret->toPoint());
        m_editor->setTextCursor(m_editor->cursorForPosition(p));
    }
}

void AnnotationController::openExisting(int page, int index, const std::optional<TextStyle>& style)
{
    AnnotInfo box;
    for (const AnnotInfo& a : m_doc->annotations(page))
        if (a.index == index && a.type == PDF_ANNOT_FREE_TEXT) box = a;
    if (box.index < 0) return;
    // The frame replaces the selection. No signal: the toolbar would switch back and forth.
    m_selPage = -1;
    m_selInfo = {};
    m_moving = false;
    m_boxPage = page;
    m_boxOriginal = box;
    m_boxOriginalStyle = box.style();
    m_boxStyle = style.value_or(m_boxOriginalStyle);
    m_boxRect = box.box;
    m_boxMinHeight = box.box.height();
    m_doc->hideAnnot(page, index);
    openEditor(box.text());
    m_boxOriginalText = m_editor->text();
}

void AnnotationController::openEditor(const RichText& text)
{
    auto* ed = new TextBoxEditor(text, m_view->viewport());
    ed->installEventFilter(this);
    m_editor = ed;
    positionEditor();
    connect(ed, &QTextEdit::textChanged, this, [this] {
        fitBox();
        positionEditor();
        emit changed();
    });
    connect(ed, &TextBoxEditor::formatChanged, this, &AnnotationController::textFormatChanged);
    connect(qApp, &QApplication::focusChanged, this, &AnnotationController::onFocusChanged);
    // Qt would otherwise move the focus to the view before it sees a press on the frame.
    m_view->setFocusPolicy(Qt::TabFocus);
    ed->show();
    ed->setFocus();
    emit changed();
    emit textBoxEditingChanged();
    emit textStyleChanged();
}

void AnnotationController::focusEditor()
{
    if (m_editor) m_editor->setFocus();
}

bool AnnotationController::isTextBoxBlank() const
{
    return m_editor && m_editor->text().isBlank();
}

// Makes the box big enough for its text, which would be cut off otherwise.
void AnnotationController::fitBox()
{
    const QRectF page = m_doc->pageBounds(m_boxPage);
    const RichText text = m_editor->text();
    const double longestWord = text.size(m_boxStyle, page.width()).width();
    m_boxRect.setWidth(std::max(m_boxRect.width(), std::min(longestWord, page.width())));
    m_boxRect.setHeight(std::max(m_boxMinHeight, text.size(m_boxStyle, m_boxRect.width()).height()));
    m_boxRect = onPage(m_boxRect, page);
}

void AnnotationController::positionEditor()
{
    if (m_markupBar && m_markupBar->isVisible()) positionMarkupBar();
    if (!m_editor) return;
    const double scale = m_view->logicalScale();
    m_editor->setLook(m_boxStyle, scale, shownColor(m_boxStyle.color), m_boxRect.width());

    // Upright and at its real size even on a rotated page, where the box itself is sideways.
    QRectF r(QPointF(), m_boxRect.size() * scale);
    r.moveCenter(m_view->pageRectToView(m_boxPage, m_boxRect).center());
    const int shift = m_editor->topShift();
    const QPoint topLeft(qRound(r.left()), qRound(r.top()) - shift);
    const int width = qCeil(r.width()) + TextBoxEditor::kCaretRoom;
    m_editor->resize(width, m_editor->height());   // the text height depends on it
    const int height = std::max(qCeil(r.height()) + shift, qCeil(m_editor->document()->size().height()));
    m_editor->setGeometry(QRect(topLeft, QSize(width, height)));
    // The part above the box has no text, but would cover the frame.
    m_editor->setMask(QRegion(0, shift, width, height - shift));
}

void AnnotationController::commitTextBox()
{
    if (!m_editor) return;
    const RichText text = m_editor->text();
    const bool blank = text.isBlank();
    const int index = m_boxOriginal.index;
    closeEditor();
    bool ok = true;
    if (index < 0) {
        if (!blank) ok = m_doc->addFreeText(m_boxPage, m_boxRect, text, m_boxStyle);
    } else if (blank && !m_boxOriginalText.isBlank()) {
        ok = m_doc->deleteAnnot(m_boxPage, index);
    } else {
        const bool sameText = text == m_boxOriginalText;
        if (!sameText || m_boxRect != m_boxOriginal.box || m_boxStyle != m_boxOriginalStyle)
            ok = m_doc->editFreeText(m_boxPage, index, m_boxRect, sameText ? m_boxOriginal.text() : text, m_boxStyle);
    }
    m_doc->showAnnots();   // after the edit, or the old text would flash up
    if (!ok) reportFailure(m_view, m_doc.get());
}

void AnnotationController::cancelTextBox()
{
    if (!m_editor) return;
    closeEditor();
    m_doc->showAnnots();
}

void AnnotationController::closeEditor()
{
    TextBoxEditor* ed = m_editor;
    m_editor.clear();   // guard against re-entry via focus changes
    m_boxDrag.active = false;
    ed->disconnect(this);
    ed->removeEventFilter(this);
    disconnect(qApp, &QApplication::focusChanged, this, nullptr);
    m_view->setFocusPolicy(Qt::StrongFocus);
    // Already false when the focus is moving to another field, which keeps it.
    const bool hadFocus = ed->window()->focusWidget() == ed;
    ed->hide();
    ed->deleteLater();
    if (hadFocus) m_view->setFocus();
    emit changed();
    emit textBoxEditingChanged();
    emit textStyleChanged();
}

// Another window or a dialog in front leaves the box open.
void AnnotationController::onFocusChanged(QWidget*, QWidget* now)
{
    if (!m_editor || !now || now == m_editor || now->window() != m_editor->window() || keepsTextBoxOpen(now)) return;
    commitTextBox();
}

bool AnnotationController::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_editor) {
        if (event->type() == QEvent::FocusOut && static_cast<QFocusEvent*>(event)->reason() == Qt::PopupFocusReason) {
            const QWidget* popup = QApplication::activePopupWidget();
            const QWidget* owner = popup ? popup->parentWidget() : nullptr;
            const bool ownMenu = owner && (owner == m_editor || m_editor->isAncestorOf(owner) || keepsTextBoxOpen(owner));
            if (!ownMenu) commitTextBox();
        } else if (event->type() == QEvent::KeyPress) {
            auto* ke = static_cast<QKeyEvent*>(event);
            if (ke->key() == Qt::Key_Escape) {
                cancelTextBox();
                return true;
            }
            if ((ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) && (ke->modifiers() & Qt::ControlModifier)) {
                commitTextBox();
                return true;
            }
        }
    }
    return QObject::eventFilter(watched, event);
}

std::optional<TextStyle> AnnotationController::textStyle() const
{
    if (m_editor) return m_boxStyle;
    if (m_selInfo.type == PDF_ANNOT_FREE_TEXT) return m_selInfo.style();
    return {};
}

void AnnotationController::setTextStyle(const TextStyle& style)
{
    if (!m_editor && m_selInfo.type == PDF_ANNOT_FREE_TEXT) {
        // The focus stays where the user is changing the style.
        const QPointer<QWidget> focus = QApplication::focusWidget();
        openExisting(m_selPage, m_selInfo.index, style);
        if (focus && keepsTextBoxOpen(focus)) focus->setFocus();
    }
    if (!m_editor) return;
    m_boxStyle = style;
    fitBox();
    positionEditor();
    emit changed();
}

bool AnnotationController::hasTextFormat(TextFormat format) const
{
    if (m_editor) return m_editor->has(format);
    return m_selInfo.type == PDF_ANNOT_FREE_TEXT && m_selInfo.text().has(format);
}

void AnnotationController::toggleTextFormat(TextFormat format)
{
    const bool closed = !m_editor;
    if (closed && m_selInfo.type == PDF_ANNOT_FREE_TEXT) openExisting(m_selPage, m_selInfo.index, {});
    if (m_editor) m_editor->toggle(format, closed);
}

// ---------------------------------------------------------------- text box frame

QRectF AnnotationController::boxFrame() const
{
    const QRectF r = m_editor ? m_view->pageRectToView(m_boxPage, m_boxRect)
                              : m_view->pageRectToView(m_selPage, m_selInfo.box);
    return r.adjusted(-kFrameGap, -kFrameGap, kFrameGap, kFrameGap);
}

// View directions from the middle of the frame. Short sides have no handle of their own.
QVector<QPoint> AnnotationController::boxHandles(const QRectF& frame) const
{
    QVector<QPoint> out;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x)
            if ((x && y) || (x && frame.height() >= 3 * kHandleSize) || (y && frame.width() >= 3 * kHandleSize))
                out.append({x, y});
    return out;
}

namespace {
QPointF handlePoint(const QRectF& frame, QPoint handle)
{
    return frame.center() + QPointF(handle.x() * frame.width() / 2, handle.y() * frame.height() / 2);
}
}

// The tab to move the box by: above it, or below where there is no room.
QRectF AnnotationController::boxGrip(const QRectF& frame) const
{
    const QSizeF size(30, 14);
    const double gap = kHandleSize / 2 + 2;
    const double above = frame.top() - gap - size.height();
    return QRectF(QPointF(frame.left(), above >= 0 ? above : frame.bottom() + gap), size);
}

// A handle, or 0,0 for the parts that move the box.
std::optional<QPoint> AnnotationController::boxPartAt(QPointF pos) const
{
    if (!m_editor && m_selInfo.type != PDF_ANNOT_FREE_TEXT) return {};
    const QRectF frame = boxFrame();
    for (QPoint h : boxHandles(frame)) {
        const QPointF d = pos - handlePoint(frame, h);
        if (std::max(std::abs(d.x()), std::abs(d.y())) <= kGrabDistance) return h;
    }
    if (boxGrip(frame).adjusted(-3, -3, 3, 3).contains(pos)) return QPoint(0, 0);
    const double g = kGrabDistance;
    // The editor itself lies over the inside.
    if (m_editor && frame.adjusted(-g, -g, g, g).contains(pos) && !frame.adjusted(g, g, -g, -g).contains(pos))
        return QPoint(0, 0);
    return {};
}

std::optional<Qt::CursorShape> AnnotationController::boxCursor(QPointF pos) const
{
    const auto part = boxPartAt(pos);
    if (!part) return {};
    if (part->isNull()) return Qt::SizeAllCursor;
    if (part->x() == 0) return Qt::SizeVerCursor;
    if (part->y() == 0) return Qt::SizeHorCursor;
    return part->x() == part->y() ? Qt::SizeFDiagCursor : Qt::SizeBDiagCursor;
}

bool AnnotationController::beginBoxDrag(QPointF pos)
{
    const auto part = boxPartAt(pos);
    if (!part) return false;
    if (!m_editor) openExisting(m_selPage, m_selInfo.index, {});
    if (!m_editor) return false;
    moveOpenBox(pos);
    // On a rotated page the handle pulls another side of the box.
    const QTransform toPage = m_view->pageTransform(m_boxPage).inverted();
    const QPointF d = (toPage.map(QPointF(*part)) - toPage.map(QPointF(0, 0))) * m_view->logicalScale();
    m_boxDrag.handle = d.toPoint();
    return true;
}

void AnnotationController::moveOpenBox(QPointF pos)
{
    if (!m_editor) return;
    m_boxDrag = {true, QPoint(0, 0), m_view->viewToPageOn(m_boxPage, pos), m_boxRect};
}

void AnnotationController::updateBoxDrag(QPointF pos)
{
    if (!m_boxDrag.active) return;
    const QPointF d = m_view->viewToPageOn(m_boxPage, pos) - m_boxDrag.start;
    const QRectF page = m_doc->pageBounds(m_boxPage);
    const QPoint h = m_boxDrag.handle;
    QRectF r = m_boxDrag.rect;
    if (h.isNull()) {
        m_boxRect = onPage(r.translated(d), page);
    } else {
        // No smaller than its text.
        const RichText text = m_editor->text();
        const double line = m_boxStyle.size * kLineHeight;
        const double minWidth = std::max(line, text.size(m_boxStyle, page.width()).width());
        if (h.x() < 0) r.setLeft(std::min(std::max(r.left() + d.x(), page.left()), r.right() - minWidth));
        if (h.x() > 0) r.setRight(std::max(std::min(r.right() + d.x(), page.right()), r.left() + minWidth));
        if (h.y() < 0) r.setTop(std::min(std::max(r.top() + d.y(), page.top()), r.bottom() - line));
        if (h.y() > 0) r.setBottom(std::max(std::min(r.bottom() + d.y(), page.bottom()), r.top() + line));
        if (h.y()) m_boxMinHeight = r.height();
        const double height = std::max(m_boxMinHeight, text.size(m_boxStyle, r.width()).height());
        if (h.y() < 0) r.setTop(r.bottom() - height);   // the other side stays where it is
        else r.setHeight(height);
        m_boxRect = onPage(r, page);
    }
    positionEditor();
    emit changed();
}

void AnnotationController::endBoxDrag()
{
    m_boxDrag.active = false;
    focusEditor();
}

// ---------------------------------------------------------------- pen

void AnnotationController::beginStroke(int page, QPointF pt, double pressure)
{
    if (!m_doc->isPdf()) return;
    m_strokePage = page;
    m_stroke = {pt};
    m_line.clear();
    m_pressureSum = pressure;
    updateLine();
}

void AnnotationController::extendStroke(QPointF pt, double pressure)
{
    if (m_strokePage < 0) return;
    const QRectF b = m_doc->pageBounds(m_strokePage);
    pt.setX(std::clamp(pt.x(), b.left(), b.right()));
    pt.setY(std::clamp(pt.y(), b.top(), b.bottom()));
    if (QLineF(pt, m_stroke.last()).length() * m_view->logicalScale() < 0.5) return;   // drop near-duplicate points
    m_stroke.append(pt);
    m_pressureSum += pressure;
    updateLine();
}

// PDF ink has one width per annotation: use the average pressure.
double AnnotationController::strokeWidth() const
{
    const double avg = m_pressureSum / m_stroke.size();
    return ToolOptions::instance().penWidth * std::clamp(avg * 2, 0.3, 2.0);
}

// Repaints only where the line is different now. The whole view would take
// too long for a fast pen on a big screen.
void AnnotationController::updateLine()
{
    const QVector<QPointF> before = std::exchange(m_line, smoothStroke(m_stroke, 1 / m_view->logicalScale()));
    const double oldWidth = std::exchange(m_lineWidth, strokeWidth());
    qsizetype same = 0;
    if (std::abs(oldWidth - m_lineWidth) * m_view->logicalScale() < 0.05) {
        m_lineWidth = oldWidth;
        const auto isSame = [](QPointF a, QPointF b) { return (a - b).manhattanLength() < 1e-6; };
        while (same < before.size() && same < m_line.size() && isSame(before[same], m_line[same])) ++same;
    }
    QPolygonF changed;
    for (const auto* line : {&before, &std::as_const(m_line)})
        changed += QPolygonF(line->mid(std::max<qsizetype>(same - 1, 0)));
    m_view->viewport()->update(viewBounds(changed.boundingRect(), std::max(oldWidth, m_lineWidth)));
}

// Where a line within `points` of the stroke's page can leave ink.
QRect AnnotationController::viewBounds(const QRectF& points, double width) const
{
    const double margin = std::max(1.0, width * m_view->logicalScale()) / 2 + 2;
    return m_view->pageRectToView(m_strokePage, points).adjusted(-margin, -margin, margin, margin).toAlignedRect();
}

void AnnotationController::endStroke()
{
    if (m_strokePage < 0) return;
    const int page = m_strokePage;
    const double width = strokeWidth();
    const QColor color = ToolOptions::instance().color(ToolMode::Pen);
    QVector<QPointF> pts = simplifiedStroke(m_line, std::min(0.05 / m_view->logicalScale(), 0.02));
    if (pts.size() == 1) pts.append(pts.first() + QPointF(0.1, 0.1));   // a dot
    m_strokePage = -1;
    m_stroke.clear();
    m_line.clear();
    if (m_doc->addInk(page, {pts}, float(width), color)) {
        QPainterPath path;
        path.addPolygon(QPolygonF(pts));
        m_recent.append({page, m_doc->pageVersion(page), path, color, width});
    } else {
        reportFailure(m_view, m_doc.get());
    }
    emit changed();
}

void AnnotationController::cancelStroke()
{
    if (m_strokePage < 0) return;
    m_strokePage = -1;
    m_stroke.clear();
    m_line.clear();
    emit changed();
}

// ---------------------------------------------------------------- eraser

void AnnotationController::eraseAt(int page, QPointF pt, double tolerance)
{
    const int hit = m_doc->annotationAt(page, pt, float(tolerance));
    if (hit < 0) return;
    if (m_selPage == page) clearSelection();
    // No message box: this runs on every mouse move of a drag.
    if (!m_doc->deleteAnnot(page, hit))
        emit m_view->statusMessage(tr("The annotation could not be deleted: %1").arg(m_doc->lastError()));
}

// ---------------------------------------------------------------- selection / move / delete

void AnnotationController::selectAnnotation(int page, int index)
{
    m_selPage = -1;
    m_selInfo = {};
    m_moving = false;
    m_moveDelta = {};
    if (m_markupBar) m_markupBar->hide();
    if (page >= 0 && index >= 0) {
        for (const AnnotInfo& a : m_doc->annotations(page)) {
            if (a.index != index) continue;
            m_selPage = page;
            m_selInfo = a;
        }
    }
    emit changed();
    emit textStyleChanged();
}

void AnnotationController::clearSelection()
{
    if (!hasSelection()) return;
    selectAnnotation(-1, -1);
}

void AnnotationController::deleteSelected()
{
    if (!hasSelection()) return;
    const int page = m_selPage, index = m_selInfo.index;
    clearSelection();
    if (!m_doc->deleteAnnot(page, index)) reportFailure(m_view, m_doc.get());
}

void AnnotationController::changeSelectedColor()
{
    if (!hasSelection()) return;
    const int page = m_selPage, index = m_selInfo.index;
    const QColor c = QColorDialog::getColor(m_selInfo.color, m_view, tr("Annotation Color"));
    if (!c.isValid()) return;
    if (!m_doc->setAnnotColor(page, index, c)) reportFailure(m_view, m_doc.get());
    selectAnnotation(page, index);   // refresh bounds and values
}

void AnnotationController::changeSelectedLineWidth()
{
    if (!hasSelection()) return;
    const int page = m_selPage, index = m_selInfo.index;
    bool ok = false;
    const double w = QInputDialog::getDouble(m_view, tr("Line Width"), tr("Width in points:"), m_selInfo.lineWidth,
                                             0.25, 48, 2, &ok);
    if (!ok) return;
    if (!m_doc->setAnnotLineWidth(page, index, float(w))) reportFailure(m_view, m_doc.get());
    selectAnnotation(page, index);
}

void AnnotationController::changeSelectedFontSize()
{
    if (!hasSelection()) return;
    const int page = m_selPage, index = m_selInfo.index;
    bool ok = false;
    const double s = QInputDialog::getDouble(m_view, tr("Font Size"), tr("Size in points:"), m_selInfo.fontSize,
                                             4, 96, 1, &ok);
    if (!ok) return;
    if (!m_doc->setAnnotFontSize(page, index, float(s))) reportFailure(m_view, m_doc.get());
    selectAnnotation(page, index);
}

void AnnotationController::beginMove(QPointF pt)
{
    m_moving = true;
    m_moveStart = pt;
    m_moveDelta = {};
}

void AnnotationController::updateMove(QPointF pt)
{
    if (!m_moving) return;
    m_moveDelta = pt - m_moveStart;
    emit changed();
}

void AnnotationController::endMove()
{
    if (!m_moving) return;
    m_moving = false;
    const QPointF d = m_moveDelta;
    m_moveDelta = {};
    if (d.manhattanLength() < 0.5) {   // just a click on the selected annotation
        if (m_selInfo.type == PDF_ANNOT_TEXT) editSelectedNote();
        emit changed();
        return;
    }
    const int page = m_selPage, index = m_selInfo.index;
    if (!m_doc->moveAnnot(page, index, d)) reportFailure(m_view, m_doc.get());
    selectAnnotation(page, index);
}

// ---------------------------------------------------------------- painting

void AnnotationController::paintOverlay(QPainter& p, int page)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    if (hasSelection() && m_selPage == page && (m_moving || m_selInfo.type != PDF_ANNOT_FREE_TEXT)) {
        QRectF r = m_view->pageRectToView(page, m_selInfo.rect.translated(m_moveDelta)).adjusted(-3, -3, 3, 3);
        QPen pen(m_view->palette().color(QPalette::Highlight), 1.5, Qt::DashLine);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        p.drawRect(r);
    }
    if (m_boxDragging && m_boxPage == page) {
        const QRectF r = m_view->pageRectToView(page, QRectF(m_boxStart, m_boxEnd).normalized());
        p.setPen(QPen(m_view->palette().color(QPalette::Highlight), 1, Qt::DashLine));
        p.setBrush(QColor(255, 255, 255, 60));
        p.drawRect(r);
    }
    p.restore();
}

void AnnotationController::paintBoxFrame(QPainter& p)
{
    if (m_moving || (!m_editor && m_selInfo.type != PDF_ANNOT_FREE_TEXT)) return;
    const QRectF frame = boxFrame();
    const QColor accent = m_view->palette().color(QPalette::Highlight);
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(accent, 1.5));
    p.setBrush(Qt::NoBrush);
    p.drawRect(frame);
    p.setBrush(Qt::white);
    for (QPoint h : boxHandles(frame)) {
        QRectF r(0, 0, kHandleSize, kHandleSize);
        r.moveCenter(handlePoint(frame, h));
        p.drawRect(r);
    }
    const QRectF grip = boxGrip(frame);
    p.setPen(Qt::NoPen);
    p.setBrush(accent);
    p.drawRoundedRect(grip, 3, 3);
    p.setBrush(Qt::white);
    for (int x = -1; x <= 1; ++x)
        for (int y : {-1, 1}) p.drawEllipse(grip.center() + QPointF(x * 6, y * 2.5), 1.3, 1.3);
    p.restore();
}

void AnnotationController::paintLive(QPainter& p, const QRectF& clip)
{
    paintBoxFrame(p);
    if (m_strokePage < 0) return;
    // Only the pieces that are being repainted: a long line takes too long to draw on every move.
    const QTransform t = m_view->pageTransform(m_strokePage);
    const double w = std::max(1.0, m_lineWidth * m_view->logicalScale());
    const QRectF near = clip.adjusted(-w, -w, w, w);
    QPainterPath path;
    if (m_line.size() == 1) {
        path.moveTo(t.map(m_line.first()));
        path.lineTo(t.map(m_line.first() + QPointF(0.1, 0.1)));
    }
    bool open = false;
    for (int i = 1; i < m_line.size(); ++i) {
        const QPointF a = t.map(m_line[i - 1]), b = t.map(m_line[i]);
        const bool visible = std::max(a.x(), b.x()) >= near.left() && std::min(a.x(), b.x()) <= near.right() &&
                             std::max(a.y(), b.y()) >= near.top() && std::min(a.y(), b.y()) <= near.bottom();
        if (visible && !open) path.moveTo(a);
        if (visible) path.lineTo(b);
        open = visible;
    }
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.strokePath(path, QPen(shownColor(ToolOptions::instance().color(ToolMode::Pen)), w, Qt::SolidLine, Qt::RoundCap,
                            Qt::RoundJoin));
    p.restore();
}

QColor AnnotationController::shownColor(const QColor& c) const
{
    return m_view->darkMode() ? onDarkPage(c) : c;
}

void AnnotationController::paintRecent(QPainter& p, int page, quint64 version) const
{
    for (const Recent& r : m_recent)
        if (r.page == page && r.version > version) paintMark(p, r);
}

void AnnotationController::paintMark(QPainter& p, const Recent& mark) const
{
    const QTransform t = m_view->pageTransform(mark.page);
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    if (mark.width > 0) {
        const double w = mark.width * m_view->logicalScale();
        p.strokePath(t.map(mark.path), QPen(shownColor(mark.color), w, Qt::SolidLine, mark.cap, Qt::RoundJoin));
    } else {
        // A dark page is inverted after the highlight is multiplied with it.
        p.setCompositionMode(m_view->darkMode() ? QPainter::CompositionMode_Screen : QPainter::CompositionMode_Multiply);
        p.fillPath(t.map(mark.path), shownColor(mark.color));
    }
    p.restore();
}

void AnnotationController::forgetRecent(int page, quint64 version)
{
    m_recent.removeIf([=](const Recent& r) { return r.page == page && r.version <= version; });
}
