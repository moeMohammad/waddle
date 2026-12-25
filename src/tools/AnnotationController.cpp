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
#include <QTextEdit>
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
    QString text = m_selInfo.contents;
    bool del = false;
    const QString title = m_selInfo.type == PDF_ANNOT_FREE_TEXT ? tr("Edit Text Box") : tr("Edit Note");
    if (!editTextDialog(title, &text, &del)) return;
    if (del) return deleteSelected();
    if (text == m_selInfo.contents) return;
    const int page = m_selPage, index = m_selInfo.index;
    if (!m_doc->setAnnotContents(page, index, text)) reportFailure(m_view, m_doc.get());
    selectAnnotation(page, index);   // refresh bounds/contents
}

// ---------------------------------------------------------------- text boxes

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

void AnnotationController::endTextBox()
{
    m_boxDragging = false;
    QRectF r = QRectF(m_boxStart, m_boxEnd).normalized();
    const double fs = ToolOptions::instance().fontSize;
    if (r.width() < 10 || r.height() < 6) r = QRectF(m_boxStart, QSizeF(fs * 16, fs * 2.2));   // a click
    // Keep it on the page.
    const QRectF b = m_doc->pageBounds(m_boxPage);
    r.moveLeft(std::clamp(r.left(), b.left(), std::max(b.left(), b.right() - r.width())));
    r.moveTop(std::clamp(r.top(), b.top(), std::max(b.top(), b.bottom() - r.height())));
    m_boxRect = r;

    auto* ed = new QTextEdit(m_view->viewport());
    ed->setAcceptRichText(false);
    ed->setFrameShape(QFrame::Box);
    ed->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    ed->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    ed->document()->setDocumentMargin(1);
    QPalette pal = ed->palette();
    pal.setColor(QPalette::Base, QColor(255, 255, 255, 230));
    pal.setColor(QPalette::Text, ToolOptions::instance().color(ToolMode::FreeText));
    ed->setPalette(pal);
    ed->setPlaceholderText(tr("Type, then click outside or press Ctrl+Enter"));
    ed->installEventFilter(this);
    m_editor = ed;
    positionEditor();
    ed->show();
    ed->setFocus();
    emit changed();
    emit textBoxEditingChanged();
}

void AnnotationController::positionEditor()
{
    if (!m_editor) return;
    const QRectF v = m_view->pageRectToView(m_boxPage, m_boxRect);
    m_editor->setGeometry(v.toAlignedRect());
    QFont f(QStringLiteral("Helvetica"));
    f.setStyleHint(QFont::SansSerif);
    f.setPixelSize(std::max(4, int(std::round(ToolOptions::instance().fontSize * m_view->logicalScale()))));
    m_editor->setFont(f);
}

void AnnotationController::commitTextBox()
{
    if (!m_editor) return;
    const QString text = m_editor->toPlainText();
    cancelTextBox();   // closes the editor
    if (!text.trimmed().isEmpty()) {
        if (!m_doc->addFreeText(m_boxPage, m_boxRect, text, float(ToolOptions::instance().fontSize),
                                ToolOptions::instance().color(ToolMode::FreeText)))
            reportFailure(m_view, m_doc.get());
    }
}

void AnnotationController::cancelTextBox()
{
    if (!m_editor) return;
    QTextEdit* ed = m_editor;
    m_editor.clear();   // guard against re-entry via focus-out
    ed->removeEventFilter(this);
    // Already false when the focus is moving to another field, which keeps it.
    const bool hadFocus = ed->window()->focusWidget() == ed;
    ed->hide();
    ed->deleteLater();
    if (hadFocus) m_view->setFocus();
    emit changed();
    emit textBoxEditingChanged();
}

bool AnnotationController::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_editor) {
        if (event->type() == QEvent::FocusOut) {
            const QWidget* popup = QApplication::activePopupWidget();
            const QWidget* owner = popup ? popup->parentWidget() : nullptr;
            const bool ownMenu = owner && (owner == m_editor || m_editor->isAncestorOf(owner));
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
    if (hasSelection() && m_selPage == page) {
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

void AnnotationController::paintLive(QPainter& p)
{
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
