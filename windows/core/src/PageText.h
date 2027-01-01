#pragma once

#include <mupdf/fitz.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace waddle {

struct Point {
    double x = 0, y = 0;
};
inline Point operator+(Point a, Point b) { return {a.x + b.x, a.y + b.y}; }
inline Point operator-(Point a, Point b) { return {a.x - b.x, a.y - b.y}; }
inline Point operator/(Point a, double d) { return {a.x / d, a.y / d}; }
inline double dot(Point a, Point b) { return a.x * b.x + a.y * b.y; }

// A quadrilateral in PDF page space (points), as MuPDF reports text runs.
struct Quad {
    Point ul, ur, ll, lr;
};

// Gray pixels, one byte each, without padding between the rows.
struct GrayImage {
    int width = 0, height = 0;
    std::vector<uint8_t> pixels;
    const uint8_t* row(int y) const { return pixels.data() + size_t(y) * size_t(width); }
};

// The lines of a page where the reader sees them, for selecting and marking text. MuPDF's own
// selection takes everything between two points in the order the file draws it, which in many
// files has little to do with the page. All positions are in page space.
// Follows src/mupdf/PageText.cpp of the Linux app, so fix problems in both.
class PageText {
public:
    PageText() = default;
    PageText(fz_context* ctx, const fz_stext_page* text);
    // Finds the lines of writing in a picture of the page, for scans without text.
    // `scale` is pixels per point. Lines that `known` already has are left out.
    PageText(const GrayImage& gray, double scale, Point origin, const PageText& known);

    bool isEmpty() const { return m_lines.empty(); }
    size_t lineCount() const { return m_lines.size(); }
    double distanceTo(Point pt) const;   // from the nearest line

    // An absent endpoint means the start or end of the page.
    using Endpoint = std::optional<Point>;
    std::vector<Quad> quads(Endpoint a, Endpoint b) const { return quadsOf(between(a, b)); }
    std::string text(Endpoint a, Endpoint b) const { return textOf(between(a, b)); }   // UTF-8
    void snap(Point& a, Point& b, bool toLines) const;   // to whole words or lines

    std::vector<Quad> allQuads() const { return quadsOf(all()); }
    std::string allText() const { return textOf(all()); }
    std::string textUnder(const std::vector<Quad>& quads) const;

private:
    // Positions along (from, to) and across (top, bottom) the direction of the text.
    struct Char {
        int c;
        double from, to, top, bottom;
        bool rtl;
        bool isSpace() const;
        double mid() const { return (from + to) / 2; }
    };
    struct Line {
        int frame = 0;             // index into m_directions
        int order = 0;             // where the file draws it
        std::vector<Char> chars;   // in the order they are read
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
    Point toFrame(Point p, int frame) const;
    Point toPage(double along, double across, int frame) const;
    void arrange();                // after the lines are read: joins, sorts and measures them
    void joinPieces();
    void followColumns();
    void sortLines();
    void findColumns();
    int nearestLine(Point pt, const Line* start = nullptr) const;   // start: where the drag began
    std::vector<Part> between(Endpoint a, Endpoint b) const;
    std::vector<Part> between(Point a, Point b) const;
    std::vector<Part> all() const;
    std::vector<Quad> quadsOf(const std::vector<Part>& parts) const;
    std::string textOf(const std::vector<Part>& parts) const;

    std::vector<Point> m_directions;
    std::vector<Line> m_lines;     // in reading order
    bool m_picture = false;        // found in a picture: the characters are unknown
};

} // namespace waddle
