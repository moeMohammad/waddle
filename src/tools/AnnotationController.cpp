#include "AnnotationController.h"

#include "view/DocumentView.h"

#include <QApplication>
#include <QColorDialog>
#include <QDialog>
#include <QDialogButtonBox>
#include <QInputDialog>
#include <QKeyEvent>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QTextBlock>
#include <QTextEdit>
#include <QTextFrame>
#include <QVBoxLayout>

#include <cmath>

AnnotationController::AnnotationController(std::shared_ptr<Document> doc, DocumentView* view)
    : QObject(view), m_doc(std::move(doc)), m_view(view)
{
    connect(view->verticalScrollBar(), &QScrollBar::valueChanged, this, &AnnotationController::positionEditor);
    connect(view->horizontalScrollBar(), &QScrollBar::valueChanged, this, &AnnotationController::positionEditor);
    connect(view, &DocumentView::zoomChanged, this, &AnnotationController::positionEditor);
}

namespace {
void reportFailure(QWidget* parent, Document* doc)
{
    QMessageBox::warning(parent, QObject::tr("Annotation failed"),
                         QObject::tr("The annotation could not be saved in the document:\n%1").arg(doc->lastError()));
}
}

// ---------------------------------------------------------------- markup & notes

bool AnnotationController::addMarkup(ToolMode tool, int page, const QVector<QuadF>& quads, bool replaceLast)
{
    if (quads.isEmpty() || !m_doc->isPdf()) return false;
    const MarkupKind kind = tool == ToolMode::Highlight ? MarkupKind::Highlight
                          : tool == ToolMode::Underline ? MarkupKind::Underline
                                                        : MarkupKind::StrikeOut;
    if (m_doc->addMarkup(page, kind, quads, ToolOptions::instance().color(tool), replaceLast)) return true;
    reportFailure(m_view, m_doc.get());
    return false;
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
constexpr int kCaretRoom = 2;
constexpr double kGrabDistance = 7;  // from the middle of a handle or the frame

// How MuPDF places text in a box: lines are 1.2 font sizes apart, and the first
// baseline is 0.8 font sizes from the top.
constexpr double kLineHeight = 1.2;
constexpr double kFirstBaseline = 0.8;
// Qt puts the baseline of a fixed-height line at 4/5 of its height.
constexpr double kEditorShift = kLineHeight * 4 / 5 - kFirstBaseline;

QFont editorFont(const TextStyle& style, double scale)
{
    // These names resolve to fonts with the same metrics as the PDF ones.
    const bool times = style.font == QLatin1String("TiRo"), courier = style.font == QLatin1String("Cour");
    QFont f(times ? QStringLiteral("Times") : courier ? QStringLiteral("Courier") : QStringLiteral("Helvetica"));
    f.setStyleHint(times ? QFont::Serif : courier ? QFont::TypeWriter : QFont::SansSerif);
    f.setHintingPreference(QFont::PreferNoHinting);
    // Qt rounds the size to whole pixels. The spacing makes up for it, so lines break where they will on the page.
    const double wanted = style.size * scale;
    f.setPixelSize(std::max(1, qRound(wanted)));
    f.setLetterSpacing(QFont::PercentageSpacing, 100 * wanted / f.pixelSize());
    return f;
}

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
    openEditor(QString());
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
    m_boxOriginalStyle = {box.font, box.fontSize > 0 ? box.fontSize : 12.0, box.color};
    m_boxStyle = style.value_or(m_boxOriginalStyle);
    m_boxRect = box.box;
    m_boxMinHeight = box.box.height();
    m_doc->hideAnnot(page, index);
    openEditor(box.contents);
    m_boxOriginalText = m_editor->toPlainText();   // the editor turns \r into \n, for one
}

void AnnotationController::openEditor(const QString& text)
{
    auto* ed = new QTextEdit(m_view->viewport());
    // See-through, so that the page looks as it will with the text on it.
    ed->setFrameShape(QFrame::NoFrame);
    ed->viewport()->setAutoFillBackground(false);
    ed->setAcceptRichText(false);
    ed->setWordWrapMode(QTextOption::WordWrap);
    ed->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    ed->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    ed->document()->setDocumentMargin(0);
    ed->document()->setUseDesignMetrics(true);
    ed->setPlaceholderText(tr("Type here"));
    ed->setPlainText(text);
    // Keeps the text as wide as the box, while the editor has room for the caret.
    QTextFrameFormat frame = ed->document()->rootFrame()->frameFormat();
    frame.setRightMargin(kCaretRoom + 0.5);   // on average, the width is rounded up by half a pixel
    ed->document()->rootFrame()->setFrameFormat(frame);
    ed->moveCursor(QTextCursor::End);
    ed->installEventFilter(this);
    m_editor = ed;
    positionEditor();
    connect(ed, &QTextEdit::textChanged, this, [this] {
        fitBox();
        positionEditor();
        emit changed();
    });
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
    return m_editor && m_editor->toPlainText().trimmed().isEmpty();
}

// Makes the box big enough for its text, which would be cut off otherwise.
void AnnotationController::fitBox()
{
    const QRectF page = m_doc->pageBounds(m_boxPage);
    const QString text = m_editor->toPlainText();
    const double longestWord = Document::textBoxSize(text, m_boxStyle, page.width()).width();
    m_boxRect.setWidth(std::max(m_boxRect.width(), std::min(longestWord, page.width())));
    m_boxRect.setHeight(std::max(m_boxMinHeight, Document::textBoxSize(text, m_boxStyle, m_boxRect.width()).height()));
    m_boxRect = onPage(m_boxRect, page);
}

void AnnotationController::positionEditor()
{
    if (!m_editor) return;
    const double scale = m_view->logicalScale();
    const QFont f = editorFont(m_boxStyle, scale);
    if (m_editor->font() != f) m_editor->setFont(f);
    const QColor color = m_view->darkMode() ? onDarkPage(m_boxStyle.color) : m_boxStyle.color;
    QPalette pal = m_editor->palette();
    if (pal.color(QPalette::Text) != color) {
        pal.setColor(QPalette::Text, color);
        QColor faint = color;
        faint.setAlpha(110);
        pal.setColor(QPalette::PlaceholderText, faint);
        m_editor->setPalette(pal);
    }
    applyLineHeight();

    // Upright and at its real size even on a rotated page, where the box itself is sideways.
    QRectF r(QPointF(), m_boxRect.size() * scale);
    r.moveCenter(m_view->pageRectToView(m_boxPage, m_boxRect).center());
    const int shift = qRound(kEditorShift * m_boxStyle.size * scale);
    const QPoint topLeft(qRound(r.left()), qRound(r.top()) - shift);
    const int width = qCeil(r.width()) + kCaretRoom;
    m_editor->resize(width, m_editor->height());   // the text height depends on it
    const int height = std::max(qCeil(r.height()) + shift, qCeil(m_editor->document()->size().height()));
    m_editor->setGeometry(QRect(topLeft, QSize(width, height)));
    // The part above the box has no text, but would cover the frame.
    m_editor->setMask(QRegion(0, shift, width, height - shift));
}

void AnnotationController::applyLineHeight()
{
    QTextDocument* doc = m_editor->document();
    const double height = m_boxStyle.size * m_view->logicalScale() * kLineHeight;
    const QTextBlockFormat now = doc->firstBlock().blockFormat();
    if (now.lineHeightType() == QTextBlockFormat::FixedHeight && qFuzzyCompare(now.lineHeight(), height)) return;
    QTextBlockFormat format;
    format.setLineHeight(height, QTextBlockFormat::FixedHeight);
    const QSignalBlocker blocker(m_editor);   // the text stays the same
    QTextCursor all(doc);
    all.select(QTextCursor::Document);
    all.mergeBlockFormat(format);
    doc->clearUndoRedoStacks();   // or Ctrl+Z would undo the line height, not the typing
}

void AnnotationController::commitTextBox()
{
    if (!m_editor) return;
    const QString text = m_editor->toPlainText();
    const bool blank = text.trimmed().isEmpty();
    const int index = m_boxOriginal.index;
    closeEditor();
    bool ok = true;
    if (index < 0) {
        if (!blank) ok = m_doc->addFreeText(m_boxPage, m_boxRect, text, m_boxStyle);
    } else if (blank && !m_boxOriginalText.trimmed().isEmpty()) {
        ok = m_doc->deleteAnnot(m_boxPage, index);
    } else {
        const bool sameText = text == m_boxOriginalText;
        if (!sameText || m_boxRect != m_boxOriginal.box || m_boxStyle != m_boxOriginalStyle)
            ok = m_doc->editFreeText(m_boxPage, index, m_boxRect, sameText ? m_boxOriginal.contents : text, m_boxStyle);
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
    QTextEdit* ed = m_editor;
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
    if (m_selInfo.type == PDF_ANNOT_FREE_TEXT)
        return TextStyle{m_selInfo.font, m_selInfo.fontSize > 0 ? m_selInfo.fontSize : 12.0, m_selInfo.color};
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
        const QString text = m_editor->toPlainText();
        const double line = m_boxStyle.size * kLineHeight;
        const double minWidth = std::max(line, Document::textBoxSize(text, m_boxStyle, page.width()).width());
        if (h.x() < 0) r.setLeft(std::min(std::max(r.left() + d.x(), page.left()), r.right() - minWidth));
        if (h.x() > 0) r.setRight(std::max(std::min(r.right() + d.x(), page.right()), r.left() + minWidth));
        if (h.y() < 0) r.setTop(std::min(std::max(r.top() + d.y(), page.top()), r.bottom() - line));
        if (h.y() > 0) r.setBottom(std::max(std::min(r.bottom() + d.y(), page.bottom()), r.top() + line));
        if (h.y()) m_boxMinHeight = r.height();
        const double height = std::max(m_boxMinHeight, Document::textBoxSize(text, m_boxStyle, r.width()).height());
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
    m_pressureSum = pressure;
    emit changed();
}

void AnnotationController::extendStroke(QPointF pt, double pressure)
{
    if (m_strokePage < 0) return;
    const QRectF b = m_doc->pageBounds(m_strokePage);
    pt.setX(std::clamp(pt.x(), b.left(), b.right()));
    pt.setY(std::clamp(pt.y(), b.top(), b.bottom()));
    if (QLineF(pt, m_stroke.last()).length() < 0.5) return;   // drop near-duplicate points
    m_stroke.append(pt);
    m_pressureSum += pressure;
    emit changed();
}

// PDF ink has one width per annotation: use the average pressure.
double AnnotationController::strokeWidth() const
{
    const double avg = m_pressureSum / m_stroke.size();
    return ToolOptions::instance().penWidth * std::clamp(avg * 2, 0.3, 2.0);
}

void AnnotationController::endStroke()
{
    if (m_strokePage < 0) return;
    const int page = m_strokePage;
    const double width = strokeWidth();
    QVector<QPointF> pts = m_stroke;
    m_strokePage = -1;
    m_stroke.clear();
    // Light smoothing: 3-point moving average, endpoints kept.
    if (pts.size() > 3) {
        QVector<QPointF> s = pts;
        for (int i = 1; i + 1 < pts.size(); ++i) s[i] = (pts[i - 1] + pts[i] * 2 + pts[i + 1]) / 4;
        pts = s;
    }
    if (pts.size() == 1) pts.append(pts.first() + QPointF(0.1, 0.1));   // a dot
    if (!m_doc->addInk(page, {pts}, float(width), ToolOptions::instance().color(ToolMode::Pen)))
        reportFailure(m_view, m_doc.get());
    emit changed();
}

void AnnotationController::cancelStroke()
{
    if (m_strokePage < 0) return;
    m_strokePage = -1;
    m_stroke.clear();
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

void AnnotationController::paintLive(QPainter& p)
{
    paintBoxFrame(p);
    if (m_strokePage < 0) return;
    const QTransform t = m_view->pageTransform(m_strokePage);
    QPainterPath path(t.map(m_stroke.first()));
    for (int i = 1; i < m_stroke.size(); ++i) path.lineTo(t.map(m_stroke[i]));
    const double w = strokeWidth() * m_view->logicalScale();
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(ToolOptions::instance().color(ToolMode::Pen), std::max(1.0, w), Qt::SolidLine, Qt::RoundCap,
                  Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    p.drawPath(path);
    p.restore();
}
