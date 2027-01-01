#pragma once

#include <mupdf/fitz.h>

#include <QPointF>
#include <QPolygonF>
#include <QRectF>
#include <QString>
#include <QVector>

#include <optional>

class QImage;

// A quadrilateral in PDF page space (points), as MuPDF reports text runs.
struct QuadF {
    QPointF ul, ur, ll, lr;
    QPolygonF polygon() const { return QPolygonF({ul, ur, lr, ll}); }
    QRectF bounds() const { return polygon().boundingRect(); }
};

// The lines of a page where the reader sees them, for selecting and marking text. MuPDF's own
// selection takes everything between two points in the order the file draws it, which in many
// files has little to do with the page. All positions are in page space.
class PageText {
public:
    PageText() = default;
    PageText(fz_context* ctx, const fz_stext_page* text);
    // Finds the lines of writing in a picture of the page, for scans without text.
    // `scale` is pixels per point. Lines that `known` already has are left out.
    PageText(const QImage& gray, double scale, QPointF origin, const PageText& known);

    bool isEmpty() const { return m_lines.isEmpty(); }
    int lineCount() const { return int(m_lines.size()); }
    double distanceTo(QPointF pt) const;   // from the nearest line

    // What lies between two points: one quad per line. Without the first point it's all from the
    // start of the page, and without the second one all to its end.
    using Point = std::optional<QPointF>;
    QVector<QuadF> quads(Point a, Point b) const { return quadsOf(between(a, b)); }
    QString text(Point a, Point b) const { return textOf(between(a, b)); }
    void snap(QPointF& a, QPointF& b, bool toLines) const;   // to whole words or lines

    QVector<QuadF> allQuads() const { return quadsOf(all()); }
    QString allText() const { return textOf(all()); }
    QString textUnder(const QVector<QuadF>& quads) const;

private:
    // Positions along (from, to) and across (top, bottom) the direction of the text.
    struct Char {
        char32_t c;
        double from, to, top, bottom;
        bool rtl;
        bool isSpace() const;
        double mid() const { return (from + to) / 2; }
    };
    struct Line {
        int frame = 0;             // index into m_directions
        int order = 0;             // where the file draws it
        QVector<Char> chars;       // in the order they are read
        double from = 0, to = 0, top = 0, bottom = 0;
        double left = 0, right = 0;   // of the column it is in
        bool rtl = false;
        double mid() const { return (top + bottom) / 2; }
        double height() const { return bottom - top; }
        double width() const { return to - from; }
        void measure();
    };
    struct Part {                  // the characters of a line between two places
        int line;
        double from, to;
    };

    static bool sameRow(const Line& a, const Line& b);
    QPointF toFrame(QPointF p, int frame) const;
    QPointF toPage(double along, double across, int frame) const;
    void arrange();                // after the lines are read: joins, sorts and measures them
    void joinPieces();
    void followColumns();
    void sortLines();
    void findColumns();
    int nearestLine(QPointF pt, const Line* start = nullptr) const;   // start: where the drag began
    QVector<Part> between(Point a, Point b) const;
    QVector<Part> between(QPointF a, QPointF b) const;
    QVector<Part> upTo(QPointF pt) const;
    QVector<Part> onFrom(QPointF pt) const;
    QVector<Part> all() const;
    QVector<QuadF> quadsOf(const QVector<Part>& parts) const;
    QString textOf(const QVector<Part>& parts) const;

    QVector<QPointF> m_directions;
    QVector<Line> m_lines;         // in reading order
    bool m_picture = false;        // found in a picture: the characters are unknown
};
