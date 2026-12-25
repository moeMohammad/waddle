#pragma once

#include "mupdf/Document.h"
#include "tools/ToolMode.h"

#include <QObject>
#include <QPointer>

#include <memory>

class DocumentView;
class QPainter;
class QTextEdit;

// Creates, selects, moves and deletes annotations for one view. Strokes and
// drags are previewed in Qt and committed to MuPDF once, on release.
class AnnotationController : public QObject {
    Q_OBJECT
public:
    AnnotationController(std::shared_ptr<Document> doc, DocumentView* view);

    // Text markup
    bool addMarkup(ToolMode tool, int page, const QVector<QuadF>& quads, bool replaceLast = false);   // true if added

    // Sticky notes
    void createNote(int page, QPointF pt);

    // Text boxes: drag a rectangle, then type into an overlay editor
    void beginTextBox(int page, QPointF pt);
    void updateTextBox(QPointF pt);
    void endTextBox();
    void commitTextBox();
    void cancelTextBox();
    bool isEditingTextBox() const { return !m_editor.isNull(); }

    // Pen
    void beginStroke(int page, QPointF pt, double pressure);
    void extendStroke(QPointF pt, double pressure);
    void endStroke();
    void cancelStroke();
    int strokePage() const { return m_strokePage; }

    // Eraser
    void eraseAt(int page, QPointF pt, double tolerance);

    // Selection of existing annotations (Select tool)
    void selectAnnotation(int page, int index);
    void clearSelection();
    bool hasSelection() const { return m_selInfo.index >= 0; }
    int selectedPage() const { return m_selPage; }
    int selectedIndex() const { return m_selInfo.index; }
    int selectedType() const { return m_selInfo.type; }
    bool selectedMovable() const { return m_selInfo.movable; }
    void beginMove(QPointF pt);
    void updateMove(QPointF pt);
    void endMove();

    void paintOverlay(QPainter& p, int page);   // per page, after the page image
    void paintLive(QPainter& p);                // in-progress pen stroke

public slots:
    void editSelectedNote();
    void deleteSelected();
    void changeSelectedColor();
    void changeSelectedLineWidth();
    void changeSelectedFontSize();

signals:
    void changed();
    void textBoxEditingChanged();   // an overlay editor opened or closed

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void positionEditor();
    bool editTextDialog(const QString& title, QString* text, bool* deleteRequested);
    double strokeWidth() const;

    std::shared_ptr<Document> m_doc;
    DocumentView* m_view;

    // pen
    int m_strokePage = -1;
    QVector<QPointF> m_stroke;
    double m_pressureSum = 0;

    // text box
    int m_boxPage = -1;
    QPointF m_boxStart, m_boxEnd;
    bool m_boxDragging = false;
    QRectF m_boxRect;
    QPointer<QTextEdit> m_editor;

    // selected annotation
    int m_selPage = -1;
    AnnotInfo m_selInfo;
    bool m_moving = false;
    QPointF m_moveStart, m_moveDelta;
};
