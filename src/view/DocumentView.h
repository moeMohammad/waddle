#pragma once

#include "tools/ToolMode.h"
#include "view/SmoothScroller.h"

#include <QAbstractScrollArea>
#include <QElapsedTimer>
#include <QPointer>
#include <QTimer>
#include <QTransform>

#include <atomic>
#include <memory>

class Document;
class SelectionController;
class SearchController;
class AnnotationController;
class QTabletEvent;

// Continuous vertical view of a document. Pages are laid out in logical
// pixels; images are rendered at logical scale × devicePixelRatio so they are
// sharp on every monitor, including fractional scales.
class DocumentView : public QAbstractScrollArea {
    Q_OBJECT
public:
    enum class ZoomMode { FitWidth = 0, FitPage = 1, Custom = 2 };

    explicit DocumentView(std::shared_ptr<Document> doc, QWidget* parent = nullptr);
    ~DocumentView() override;

    Document* document() const { return m_doc.get(); }
    SearchController* search() const { return m_search; }
    AnnotationController* annotations() const { return m_annots; }

    ZoomMode zoomMode() const { return m_zoomMode; }
    double zoom() const { return m_zoom; }
    void setZoomMode(ZoomMode mode);
    void setZoom(double zoom, QPointF anchor = QPointF(-1, -1));
    void zoomIn();
    void zoomOut();

    int rotation() const { return m_rotation; }
    void setRotation(int degrees);
    void rotateBy(int delta) { setRotation(m_rotation + delta); }

    bool darkMode() const { return m_dark; }
    void setDarkMode(bool on);

    ToolMode tool() const { return m_tool; }
    void setTool(ToolMode tool);

    int currentPage() const { return m_currentPage; }
    void goToPage(int page);
    void goToLocation(int page, QPointF pt);   // pt in page space; NaN y = top of page, NaN x = its edge
    // Like goToPage/goToLocation, for jumps the user may want to come back from.
    void jumpToPage(int page);
    void jumpToLocation(int page, QPointF pt);
    bool canGoBack() const { return !m_back.isEmpty(); }
    bool canGoForward() const { return !m_forward.isEmpty(); }
    void goBack();
    void goForward();
    bool twoPage() const { return m_twoPage; }
    void setTwoPage(bool on);
    void revealAnnotation(int page, int index);
    void nextPage();
    void previousPage();
    void scrollToRect(int page, const QRectF& rectPt);

    // Coordinate helpers (view = viewport logical px, page = PDF points)
    double logicalScale() const { return m_zoom * 96.0 / 72.0; }
    QTransform pageTransform(int page) const;                    // page -> view
    QPointF viewToPage(QPointF viewPos, int* pageOut) const;     // nearest page
    QPointF viewToPageOn(int page, QPointF viewPos) const;       // on a given page
    QPointF pageToView(int page, QPointF pt) const;
    QRectF pageRectToView(int page, const QRectF& r) const;
    int pageAt(QPointF viewPos) const;                           // -1 if between pages
    QRectF pageViewRect(int page) const;

    bool isBusy() const;   // a mouse or pen drag is going on, or a text box is open

    void copySelection();
    void markSelection(ToolMode tool);   // as if the text had been selected with that tool
    void selectAll();

signals:
    void currentPageChanged(int page);
    void zoomChanged();
    void statusMessage(const QString& message);
    void historyChanged();

protected:
    bool event(QEvent* e) override;
    bool viewportEvent(QEvent* e) override;
    bool eventFilter(QObject* watched, QEvent* e) override;
    void paintEvent(QPaintEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;
    void scrollContentsBy(int dx, int dy) override;
    void wheelEvent(QWheelEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void mouseDoubleClickEvent(QMouseEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;
    void contextMenuEvent(QContextMenuEvent* e) override;

private:
    enum class Press { None, Pan, SelectText, MoveAnnot, TextBox, OpenTextBox, BoxDrag, Pen, Erase, Note, WordSelected };
    struct Position {
        int page = 0;
        QPointF pt;   // page space, shown at the top of the viewport
    };

    Position currentPosition() const;
    void restorePosition(const Position& pos);
    void rememberPosition(const Position& from);
    void scrollToTop(double viewY);

    void relayout(bool keepPosition);
    void updateScrollBars();
    double fitZoom(ZoomMode mode) const;
    QSizeF rotatedSizePt(int page) const;
    QPointF contentOffset() const;
    void visibleRange(int* first, int* last) const;
    QVector<QRect> visibleTiles(int page) const;
    void updateCurrentPage();
    void onDprChanged();
    void applyZoom(double zoom);
    void invalidateRenders();
    void requestPages(int first, int last);
    void paintPage(QPainter& p, int page, const QRect& clip);
    void updateCursor(QPointF pos);
    bool followLinkAt(QPointF pos);
    void openExternalLink(const QString& uri);
    void handleTablet(QTabletEvent* e);
    // Wheel and key scrolling glide; everything else (jumps, dragging, the
    // scroll bars) sets the scroll bars directly, which ends a glide.
    void glideBy(QPointF delta, SmoothScroller::Input input = SmoothScroller::Input::Key);
    void glideFrame();
    void stopGlide();
    bool glideInterrupted() const;

    std::shared_ptr<Document> m_doc;
    SelectionController* m_selection = nullptr;
    SearchController* m_search = nullptr;
    AnnotationController* m_annots = nullptr;

    ZoomMode m_zoomMode = ZoomMode::FitWidth;
    double m_zoom = 1.0;
    int m_rotation = 0;
    bool m_dark = false;
    ToolMode m_tool = ToolMode::Select;

    QVector<QRectF> m_pageRects;    // content coordinates, logical px
    QVector<double> m_rowBottoms;   // per page: the bottom of its row, which always increases
    bool m_twoPage = false;
    QVector<Position> m_back, m_forward;
    QSizeF m_contentSize;
    int m_currentPage = 0;
    qreal m_lastDpr = 0;
    std::shared_ptr<std::atomic<int>> m_generation;
    QTimer m_zoomSettle;   // running while the zoom is still changing
    int m_lastFirst = -1, m_lastLast = -1;
    int m_pendingPage = -1;
    int m_scrollDir = 1;   // last vertical scroll direction, for prefetching

    // smooth scrolling
    SmoothScroller m_glide;
    QTimer m_glideTimer;
    QPointer<QWindow> m_glideWindow;
    int m_frameMs = 0;
    QElapsedTimer m_glideClock;
    QPointF m_glidePos;    // exact position; the scroll bars hold it rounded
    QPoint m_glideSet;     // the scroll bar values the glide last set

    // input state
    Press m_press = Press::None;
    Qt::MouseButton m_pressButton = Qt::NoButton;   // the one that ends m_press
    QPointF m_pressPos;
    QPoint m_panLast;
    int m_pressPage = -1;
    int m_pressAnnot = -1;
    bool m_dragging = false;
    bool m_finishedTextBox = false;   // the press closed a text box
    QElapsedTimer m_lastDoubleClick;
    QPointF m_lastDoubleClickPos;
    int m_markedPage = -1;           // where a double click last marked a word,
    quint64 m_markedVersion = 0;     // and the page's version after that
    bool m_replaceMarkedWord = false;
    bool m_tabletDown = false;
    bool m_linkHintShown = false;   // the status bar shows the link under the cursor
};
