#include "PageText.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <numeric>
#include <queue>
#include <vector>

namespace waddle {
namespace {

// Between left/top and right/bottom.
struct Box {
    double left = 0, top = 0, right = 0, bottom = 0;
    double width() const { return right - left; }
    double height() const { return bottom - top; }
    Point center() const { return {(left + right) / 2, (top + bottom) / 2}; }
    bool contains(Point p) const { return p.x >= left && p.x <= right && p.y >= top && p.y <= bottom; }
};

// As QChar::isSpace on Linux.
bool isSpaceChar(int c)
{
    return c == ' ' || (c >= 0x09 && c <= 0x0D) || c == 0x85 || c == 0xA0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200A) ||
           c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000;
}

constexpr int kMaxSorted = 3000;   // comparing every line with every other one takes too long above this

double overlap(double a0, double a1, double b0, double b1) { return std::min(a1, b1) - std::max(a0, b0); }

double median(std::vector<double> v)
{
    if (v.empty()) return 0;
    const auto middle = v.begin() + std::ptrdiff_t(v.size() / 2);
    std::nth_element(v.begin(), middle, v.end());
    return *middle;
}
}

bool PageText::Char::isSpace() const { return isSpaceChar(c); }

void PageText::Line::measure()
{
    from = top = std::numeric_limits<double>::max();
    to = bottom = std::numeric_limits<double>::lowest();
    int backwards = 0, letters = 0;
    for (const Char& ch : chars) {
        if (ch.isSpace()) continue;
        from = std::min(from, ch.from);
        to = std::max(to, ch.to);
        top = std::min(top, ch.top);
        bottom = std::max(bottom, ch.bottom);
        backwards += ch.rtl;
        ++letters;
    }
    rtl = backwards * 2 > letters;
    left = from;
    right = to;
}

Point PageText::toFrame(Point p, int frame) const
{
    const Point d = m_directions[frame];
    return {p.x * d.x + p.y * d.y, p.y * d.x - p.x * d.y};
}

Point PageText::toPage(double along, double across, int frame) const
{
    const Point d = m_directions[frame];
    return {along * d.x - across * d.y, along * d.y + across * d.x};
}

PageText::PageText(fz_context* ctx, const fz_stext_page* text)
{
    const Box page{text->mediabox.x0, text->mediabox.y0, text->mediabox.x1, text->mediabox.y1};
    const auto toQ = [](fz_point p) { return Point{p.x, p.y}; };
    for (const fz_stext_block* block = text->first_block; block; block = block->next) {
        if (block->type != FZ_STEXT_BLOCK_TEXT) continue;
        for (const fz_stext_line* in = block->u.t.first_line; in; in = in->next) {
            const Point dir = toQ(in->dir);
            Line line;
            while (line.frame < int(m_directions.size()) && dot(m_directions[size_t(line.frame)], dir) < 0.9998)
                ++line.frame;
            if (line.frame == int(m_directions.size())) m_directions.push_back(dir);

            std::vector<double> widths;
            for (const fz_stext_char* ch = in->first_char; ch; ch = ch->next) {
                const double width = std::abs(toFrame(toQ(ch->quad.lr), line.frame).x -
                                              toFrame(toQ(ch->quad.ll), line.frame).x);
                if (!isSpaceChar(ch->c) && width > 0) widths.push_back(width);
            }
            const double usual = median(std::move(widths));
            for (const fz_stext_char* ch = in->first_char; ch; ch = ch->next) {
                const Point ul = toFrame(toQ(ch->quad.ul), line.frame), ur = toFrame(toQ(ch->quad.ur), line.frame);
                const Point ll = toFrame(toQ(ch->quad.ll), line.frame), lr = toFrame(toQ(ch->quad.lr), line.frame);
                const double x0 = (ul.x + ll.x) / 2, x1 = (ur.x + lr.x) / 2;
                const double base = in->wmode ? ll.y : toFrame(toQ(ch->origin), line.frame).y;
                double up = base - ul.y, down = ll.y - base;
                // The height comes from the font, and some fonts are wrong about it: the mark
                // would be a hair line, or cover the lines above.
                if (fz_font_t3_procs(ctx, ch->font)) {   // has its own units, so the size says nothing
                    if (usual > 0 && (up + down < usual * 1.2 || up + down > usual * 6)) {
                        up = usual * 1.7;
                        down = usual * 0.5;
                    }
                } else if (!in->wmode) {
                    up = std::clamp(up, ch->size * 0.65, ch->size * 1.15);
                    down = std::clamp(down, ch->size * 0.1, ch->size * 0.4);
                }
                line.chars.push_back({ch->c, std::min(x0, x1), std::max(x0, x1), base - up, base + down,
                                   (ch->bidi & 1) != 0});
            }
            line.measure();
            if (line.to < line.from) continue;   // only spaces
            if (!page.contains(toPage((line.from + line.to) / 2, line.mid(), line.frame))) continue;
            line.order = int(m_lines.size());
            m_lines.push_back(line);
        }
    }
    arrange();
}

// Side by side, as parts of one line are.
bool PageText::sameRow(const Line& a, const Line& b)
{
    return a.frame == b.frame && std::abs(a.mid() - b.mid()) < 0.4 * std::min(a.height(), b.height());
}

void PageText::arrange()
{
    joinPieces();
    if (m_lines.size() <= kMaxSorted) {
        if (m_picture) followColumns();
        sortLines();
        findColumns();
    }
}

// Files that place every word or letter on its own give lines in pieces, in any order.
void PageText::joinPieces()
{
    const int n = int(m_lines.size());
    std::vector<int> down(n);
    std::iota(down.begin(), down.end(), 0);
    std::sort(down.begin(), down.end(), [this](int a, int b) {
        const Line &x = m_lines[a], &y = m_lines[b];
        return std::make_tuple(x.frame, x.mid(), a) < std::make_tuple(y.frame, y.mid(), b);
    });
    std::vector<int> next(n, -1), previous(n, -1);
    // Text that keeps going back up the page isn't in any order, so its words belong to the line they are on.
    int ups = 0;
    for (int i = 1; i < n; ++i) ups += m_lines[i - 1].mid() - m_lines[i].mid() > 0.5 * m_lines[i].height();
    const bool scrambled = n > 8 && ups * 4 > n && !m_picture;
    // Whether lines above or below end at the same place, as in a column or a margin note.
    const auto isEdge = [&](const Line& line, double x, double Line::*side) {
        return (scrambled ? 3 : 1) <= std::count_if(m_lines.begin(), m_lines.end(), [&](const Line& other) {
            const double apart = std::abs(other.mid() - line.mid());
            return other.frame == line.frame && apart > 0.5 * line.height() && apart < 4 * line.height() &&
                   std::abs(other.*side - x) < 0.05 * line.height();
        });
    };
    const auto consider = [&](int a, int b) {   // b right of a
        const Line &x = m_lines[a], &y = m_lines[b];
        const double em = std::min(x.height(), y.height()), gap = y.from - x.to;
        if (x.rtl != y.rtl || y.from <= x.from || gap < -0.3 * em || gap > (scrambled ? 1.5 : 0.7) * em) return;
        if (gap > 0.25 * em && isEdge(x, x.to, &Line::to) && isEdge(y, y.from, &Line::from)) return;
        if (next[a] < 0 || y.from < m_lines[next[a]].from) next[a] = b;
    };
    for (int i = 0; i < n; ++i) {
        const Line& a = m_lines[down[i]];
        for (int j = i + 1; j < n; ++j) {
            const Line& b = m_lines[down[j]];
            if (b.frame != a.frame || b.mid() - a.mid() >= 0.4 * a.height()) break;
            if (!sameRow(a, b)) continue;
            consider(down[i], down[j]);
            consider(down[j], down[i]);
        }
    }
    for (int i = 0; i < n; ++i) {
        if (next[i] < 0) continue;
        int& p = previous[next[i]];
        if (p >= 0 && m_lines[p].to > m_lines[i].to) next[i] = -1;
        else {
            if (p >= 0) next[p] = -1;
            p = i;
        }
    }
    std::vector<Line> joined;
    for (int i = 0; i < n; ++i) {
        if (previous[i] >= 0) continue;   // not the leftmost piece
        std::vector<int> pieces;
        for (int k = i; k >= 0; k = next[k]) pieces.push_back(k);
        if (pieces.size() == 1) {
            joined.push_back(m_lines[i]);
            continue;
        }
        if (m_lines[i].rtl) std::reverse(pieces.begin(), pieces.end());
        Line line = m_lines[pieces[0]];
        for (size_t k = 1; k < pieces.size(); ++k) {
            const Line& piece = m_lines[pieces[k]];
            const Line& before = m_lines[pieces[k - 1]];
            const double from = std::min(before.to, piece.to), to = std::max(before.from, piece.from);
            if (to - from > 0.15 * std::min(before.height(), piece.height()) && !line.chars.back().isSpace() &&
                !piece.chars.front().isSpace())
                line.chars.push_back({' ', from, to, piece.top, piece.bottom, piece.rtl});
            line.chars.insert(line.chars.end(), piece.chars.begin(), piece.chars.end());
            line.order = std::min(line.order, piece.order);
        }
        line.measure();
        joined.push_back(line);
    }
    m_lines = std::move(joined);
}

// A picture has no order of its own: down one column, then the next one.
void PageText::followColumns()
{
    std::vector<Line> rest = m_lines;
    std::sort(rest.begin(), rest.end(), [](const Line& a, const Line& b) { return a.mid() < b.mid(); });
    int order = 0;
    m_lines.clear();
    while (!rest.empty()) {
        const auto free = [&rest](const Line& line) {   // nothing unread above it
            for (const Line& above : rest) {
                if (above.mid() >= line.mid()) return true;
                if (!sameRow(above, line) && overlap(above.from, above.to, line.from, line.to) > 0) return false;
            }
            return true;
        };
        int best = -1;
        for (int i = 0; i < rest.size() && best < 0; ++i)
            if (!m_lines.empty() && overlap(m_lines.back().from, m_lines.back().to, rest[i].from, rest[i].to) > 0 &&
                free(rest[i]))
                best = i;
        for (int i = 0; i < rest.size(); ++i) {   // the top of the next column, from the left
            if (best >= 0) break;
            if (!free(rest[i])) continue;
            best = i;
            for (int j = i + 1; j < rest.size(); ++j)
                if (sameRow(rest[i], rest[j]) && rest[j].from < rest[best].from) best = j;
        }
        const auto taken = rest.begin() + std::max(best, 0);
        Line line = std::move(*taken);
        rest.erase(taken);
        line.order = order++;
        m_lines.push_back(line);
    }
}

// The file's own order decides, for example between columns and table cells, unless it contradicts
// the page: of two lines above each other, or close together in one row, it's clear which is first.
void PageText::sortLines()
{
    const int n = int(m_lines.size());
    std::vector<std::vector<int>> after(n);
    std::vector<int> waits(n, 0);
    const auto isBefore = [](const Line& a, const Line& b) {
        if (sameRow(a, b)) {
            if (a.rtl != b.rtl) return false;
            const double gap = a.rtl ? a.from - b.to : b.from - a.to, em = std::min(a.height(), b.height());
            return gap > -0.3 * em && gap < 1.2 * em && (a.rtl ? b.from < a.from : a.from < b.from);
        }
        return a.mid() < b.mid() && a.bottom - b.top < 0.5 * std::min(a.height(), b.height()) &&
               overlap(a.from, a.to, b.from, b.to) > 0.25 * std::min(a.width(), b.width());
    };
    for (int i = 0; i < n; ++i) {
        for (int j = i + 1; j < n; ++j) {
            const Line &a = m_lines[i], &b = m_lines[j];
            if (a.frame != b.frame) continue;
            const bool first = isBefore(a, b);
            if (!first && !isBefore(b, a)) continue;
            after[first ? i : j].push_back(first ? j : i);
            ++waits[first ? j : i];
        }
    }
    using Entry = std::pair<int, int>;   // order, index
    std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> ready;
    std::vector<int> byOrder(n);
    std::iota(byOrder.begin(), byOrder.end(), 0);
    std::sort(byOrder.begin(), byOrder.end(), [this](int a, int b) { return m_lines[a].order < m_lines[b].order; });
    for (int i = 0; i < n; ++i)
        if (!waits[i]) ready.push({m_lines[i].order, i});
    std::vector<bool> done(n, false);
    std::vector<Line> sorted;
    sorted.reserve(size_t(n));
    size_t oldest = 0;
    while (int(sorted.size()) < n) {
        int i;
        if (!ready.empty()) {
            i = ready.top().second;
            ready.pop();
        } else {   // they wait for each other
            while (done[byOrder[oldest]]) ++oldest;
            i = byOrder[oldest];
        }
        if (done[i]) continue;
        done[i] = true;
        sorted.push_back(m_lines[i]);
        for (int j : after[i])
            if (--waits[j] == 0) ready.push({m_lines[j].order, j});
    }
    m_lines = std::move(sorted);
}

// The last line of a paragraph is short, but the space after it still belongs to it, not to the
// next column. So every line reaches as far as the lines around it.
void PageText::findColumns()
{
    for (Line& line : m_lines) {
        double left = line.from, right = line.to;
        double leftEnd = std::numeric_limits<double>::lowest(), rightEnd = std::numeric_limits<double>::max();
        for (const Line& other : m_lines) {
            if (&other == &line || other.frame != line.frame) continue;
            const double apart = std::abs(other.mid() - line.mid());
            if (apart < 0.4 * (other.height() + line.height())) {
                const double gap = 0.3 * line.height();
                if (other.from >= line.to) rightEnd = std::min(rightEnd, other.from - gap);
                else if (other.to <= line.from) leftEnd = std::max(leftEnd, other.to + gap);
            } else if (apart < 2.5 * std::max(other.height(), line.height()) &&
                       overlap(other.from, other.to, line.from, line.to) > 0.3 * std::min(other.width(), line.width())) {
                left = std::min(left, other.from);
                right = std::max(right, other.to);
            }
        }
        line.left = std::min(line.from, std::max(left, leftEnd));
        line.right = std::max(line.to, std::min(right, rightEnd));
    }
}

int PageText::nearestLine(Point pt, const Line* start) const
{
    int best = -1;
    double least = std::numeric_limits<double>::max();
    for (int i = 0; i < m_lines.size(); ++i) {
        const Line& line = m_lines[i];
        if (start && line.frame != start->frame) continue;
        const Point p = toFrame(pt, line.frame);
        const double away = std::abs(p.y - line.mid());
        const double aside = std::max({0.0, line.left - p.x, p.x - line.right});
        // Beside the text, the height of the pointer says which line is meant. A drag only goes on
        // to another column once it has reached it.
        double weight = 0.2;
        if (start && ((line.left >= start->right && p.x < line.left) || (line.right <= start->left && p.x > line.right)))
            weight = 3;
        const double score = weight * aside + std::max(0.0, away - line.height() / 2) + 0.1 * away +
                             0.001 * std::max({0.0, line.from - p.x, p.x - line.to});
        if (score < least) {
            least = score;
            best = i;
        }
    }
    return best;
}

double PageText::distanceTo(Point pt) const
{
    const int i = nearestLine(pt);
    if (i < 0) return std::numeric_limits<double>::max();
    const Line& line = m_lines[i];
    const Point p = toFrame(pt, line.frame);
    return std::hypot(std::max({0.0, line.left - p.x, p.x - line.right}),
                      std::max({0.0, line.top - p.y, p.y - line.bottom}));
}

std::vector<PageText::Part> PageText::between(Endpoint a, Endpoint b) const
{
    if (a && b) return between(*a, *b);
    if (!a && !b) return all();

    // On the first page take the rest of the text. On the last, take it up to the pointer.
    const Point at = a ? *a : *b;
    const int edge = nearestLine(at);
    if (edge < 0) return {};
    const Line& line = m_lines[edge];
    const Point p = toFrame(at, line.frame);
    // In either outer margin the horizontal position no longer chooses a character.
    bool above = true, below = true;
    for (const Line& other : m_lines) {
        if (other.frame != line.frame) continue;
        above = above && p.y < other.top;
        below = below && p.y > other.bottom;
    }
    if (a ? below : above) return {};
    if (a ? above : below) return all();

    std::vector<Part> parts;
    for (int i = 0; i < m_lines.size(); ++i) {
        const Line& current = m_lines[i];
        if (current.frame != line.frame) continue;
        if (a ? i < edge : i > edge) continue;
        Part part{i, current.from, current.to};
        if (i == edge) {
            if (a.has_value() != line.rtl) part.from = p.x;
            else part.to = p.x;
            // Don't copy a line break for a line with no selected letters.
            if (std::none_of(line.chars.begin(), line.chars.end(), [&](const Char& ch) {
                    return !ch.isSpace() && ch.mid() >= part.from && ch.mid() <= part.to;
                })) continue;
        }
        parts.push_back(part);
    }
    return parts;
}

std::vector<PageText::Part> PageText::between(Point a, Point b) const
{
    int first = nearestLine(a);
    if (first < 0) return {};
    const int frame = m_lines[first].frame;
    int last = nearestLine(b, &m_lines[first]);
    double start = toFrame(a, frame).x, end = toFrame(b, frame).x;
    if (first == last) return {{first, std::min(start, end), std::max(start, end)}};

    const Line *x = &m_lines[first], *y = &m_lines[last];
    const bool row = sameRow(*x, *y);
    const double left = std::min(x->left, y->left), right = std::max(x->right, y->right);
    const bool column = overlap(x->left, x->right, y->left, y->right) >
                        0.6 * std::max(x->right - x->left, y->right - y->left);
    if (row ? (x->rtl ? x->from < y->from : x->from > y->from) : column ? x->mid() > y->mid() : first > last) {
        std::swap(first, last);
        std::swap(start, end);
        std::swap(x, y);
    }
    const auto follows = [](const Line& a, const Line& b) { return a.rtl ? b.to <= a.from : b.from >= a.to; };
    const auto isBetween = [&](int i) {
        const Line& line = m_lines[i];
        if (line.frame != x->frame) return false;   // such as a watermark
        // In one row or one column the page says what is between. Otherwise only the order can.
        if (!row && !column) return i > first && i < last;
        if (!row && overlap(line.from, line.to, left, right) <= 0.5 * std::min(line.width(), right - left)) return false;
        const bool onFirst = sameRow(line, *x), onLast = sameRow(line, *y);
        if (onFirst && !follows(*x, line)) return false;
        if (onLast && !follows(line, *y)) return false;
        return onFirst || onLast || (!row && line.mid() > x->mid() && line.mid() < y->mid());
    };
    constexpr double kFar = 1e9;
    std::vector<Part> parts;
    parts.push_back(x->rtl ? Part{first, -kFar, start} : Part{first, start, kFar});
    for (int i = 0; i < m_lines.size(); ++i)
        if (i != first && i != last && isBetween(i)) parts.push_back({i, -kFar, kFar});
    parts.push_back(y->rtl ? Part{last, end, kFar} : Part{last, -kFar, end});
    return parts;
}

std::vector<PageText::Part> PageText::all() const
{
    std::vector<Part> parts;
    for (int i = 0; i < m_lines.size(); ++i) parts.push_back({i, m_lines[i].from, m_lines[i].to});
    return parts;
}

std::vector<Quad> PageText::quadsOf(const std::vector<Part>& parts) const
{
    std::vector<Quad> out;
    std::vector<Box> boxes;
    for (const Part& part : parts) {
        const Line& line = m_lines[part.line];
        std::vector<Char> chars;
        for (const Char& ch : line.chars)
            if (ch.mid() >= part.from && ch.mid() <= part.to) chars.push_back(ch);
        std::stable_sort(chars.begin(), chars.end(), [](const Char& a, const Char& b) { return a.from < b.from; });
        while (!chars.empty() && chars.front().isSpace()) chars.erase(chars.begin());
        while (!chars.empty() && chars.back().isSpace()) chars.pop_back();
        // Usually one piece, unless the line has a gap.
        std::vector<Char> merged;
        for (const Char& b : chars) {
            if (merged.empty() || b.from - merged.back().to > 0.9 * line.height()) {
                merged.push_back(b);
                continue;
            }
            Char& last = merged.back();
            last.to = std::max(last.to, b.to);
            last.top = std::min(last.top, b.top);
            last.bottom = std::max(last.bottom, b.bottom);
        }
        for (const Char& b : merged) {
            const Box box{b.from, b.top, b.to, b.bottom};
            if (box.width() <= 0) continue;
            // Text drawn twice, as a shadow or under a scan, would be marked twice as dark.
            const bool twice = std::any_of(boxes.begin(), boxes.end(), [&box](const Box& other) {
                const double wide = overlap(box.left, box.right, other.left, other.right);
                const double high = overlap(box.top, box.bottom, other.top, other.bottom);
                return wide > 0 && high > 0 && wide * high > 0.8 * box.width() * box.height();
            });
            if (twice) continue;
            boxes.push_back(box);
            out.push_back({toPage(b.from, b.top, line.frame), toPage(b.to, b.top, line.frame),
                        toPage(b.from, b.bottom, line.frame), toPage(b.to, b.bottom, line.frame)});
        }
    }
    return out;
}

std::string PageText::textOf(const std::vector<Part>& parts) const
{
    if (m_picture) return {};
    std::string out;
    for (int k = 0; k < parts.size(); ++k) {
        const Part& part = parts[k];
        if (k) out += sameRow(m_lines[parts[k - 1].line], m_lines[part.line]) ? ' ' : '\n';
        for (const Char& ch : m_lines[part.line].chars) {
            if (ch.mid() < part.from || ch.mid() > part.to) continue;
            char utf8[8];
            out.append(utf8, size_t(fz_runetochar(utf8, ch.c < 32 ? FZ_REPLACEMENT_CHARACTER : ch.c)));
        }
    }
    return out;
}

std::string PageText::textUnder(const std::vector<Quad>& quads) const
{
    std::vector<Part> parts;
    for (int i = 0; i < m_lines.size(); ++i) {
        const Line& line = m_lines[i];
        for (const Quad& q : quads) {
            const Point from = toFrame((q.ul + q.ll) / 2, line.frame), to = toFrame((q.ur + q.lr) / 2, line.frame);
            if (std::abs((from.y + to.y) / 2 - line.mid()) > 0.4 * line.height()) continue;
            const Part part{i, std::min(from.x, to.x), std::max(from.x, to.x)};
            if (part.from < line.to && part.to > line.from) parts.push_back(part);
        }
    }
    return textOf(parts);
}

void PageText::snap(Point& a, Point& b, bool toLines) const
{
    if (m_lines.empty()) return;
    const auto bounds = [&](Point pt) -> Part {
        const int i = nearestLine(pt);
        const Line& line = m_lines[i];
        if (toLines) return {i, line.from, line.to};
        const double x = toFrame(pt, line.frame).x;
        int at = 0;
        double least = std::numeric_limits<double>::max();
        for (int k = 0; k < line.chars.size(); ++k) {
            const Char& ch = line.chars[k];
            const double away = std::max({0.0, ch.from - x, x - ch.to});
            if (ch.isSpace() || away >= least) continue;
            least = away;
            at = k;
        }
        Part word{i, line.chars[at].from, line.chars[at].to};
        const auto add = [&](int k) {
            word.from = std::min(word.from, line.chars[k].from);
            word.to = std::max(word.to, line.chars[k].to);
        };
        for (int k = at - 1; k >= 0 && !line.chars[k].isSpace(); --k) add(k);
        for (int k = at + 1; k < line.chars.size() && !line.chars[k].isSpace(); ++k) add(k);
        return word;
    };
    Part first = bounds(a), last = bounds(b);
    const Line &x = m_lines[first.line], &y = m_lines[last.line];
    a = toPage(x.rtl ? first.to : first.from, x.mid(), x.frame);
    b = toPage(y.rtl ? last.from : last.to, y.mid(), y.frame);
}

// ---------------------------------------------------------------- pictures

namespace {
struct Blob {
    int x0, y0, x1, y1;   // including
    int pixels;
    int width() const { return x1 - x0 + 1; }
    int height() const { return y1 - y0 + 1; }
    double middle() const { return (y0 + y1) / 2.0; }
};

int rootOf(std::vector<int>& parent, int i)
{
    while (parent[i] != i) i = parent[i] = parent[parent[i]];
    return i;
}

// The connected spots that are clearly darker than what is around them, or lighter on a dark page.
std::vector<Blob> findBlobs(const GrayImage& gray, double scale)
{
    const int w = gray.width, h = gray.height, reach = std::max(4, int(12 * scale));
    std::vector<uint32_t> sums(size_t(w + 1) * size_t(h + 1), 0);
    for (int y = 0; y < h; ++y) {
        const uint8_t* row = gray.row(y);
        uint32_t sum = 0;
        for (int x = 0; x < w; ++x) {
            sum += row[x];
            sums[size_t(y + 1) * (w + 1) + x + 1] = sums[size_t(y) * (w + 1) + x + 1] + sum;
        }
    }
    struct Run {
        int y, x0, x1;
    };
    std::vector<Run> runs;
    std::vector<int> parent;
    size_t above = 0, aboveEnd = 0;   // the runs of the row before
    for (int y = 0; y < h; ++y) {
        const uint8_t* row = gray.row(y);
        const size_t start = runs.size();
        const int y0 = std::max(0, y - reach), y1 = std::min(h, y + reach + 1);
        for (int x = 0; x < w; ++x) {
            const int x0 = std::max(0, x - reach), x1 = std::min(w, x + reach + 1);
            const uint32_t sum = sums[size_t(y1) * (w + 1) + x1] - sums[size_t(y0) * (w + 1) + x1] -
                                sums[size_t(y1) * (w + 1) + x0] + sums[size_t(y0) * (w + 1) + x0];
            const int mean = int(sum / uint32_t((x1 - x0) * (y1 - y0)));
            if (!(mean > 110 ? row[x] < mean - 30 : row[x] > mean + 30)) continue;
            if (runs.size() > start && runs.back().x1 == x - 1) {
                runs.back().x1 = x;
                continue;
            }
            runs.push_back({y, x, x});
            parent.push_back(int(parent.size()));
        }
        size_t k = above;
        for (size_t i = start; i < runs.size(); ++i) {
            while (k < aboveEnd && runs[k].x1 < runs[i].x0 - 1) ++k;
            for (size_t j = k; j < aboveEnd && runs[j].x0 <= runs[i].x1 + 1; ++j)
                parent[rootOf(parent, int(i))] = rootOf(parent, int(j));
        }
        above = start;
        aboveEnd = runs.size();
    }
    std::vector<int> blobOf(runs.size(), -1);
    std::vector<Blob> blobs;
    for (size_t i = 0; i < runs.size(); ++i) {
        const Run& r = runs[i];
        int& blob = blobOf[size_t(rootOf(parent, int(i)))];
        if (blob < 0) {
            blob = int(blobs.size());
            blobs.push_back({r.x0, r.y, r.x1, r.y, 0});
        }
        Blob& b = blobs[size_t(blob)];
        b.x0 = std::min(b.x0, r.x0);
        b.x1 = std::max(b.x1, r.x1);
        b.y1 = std::max(b.y1, r.y);
        b.pixels += r.x1 - r.x0 + 1;
    }
    return blobs;
}

Box boundsOf(const std::vector<Box>& boxes)
{
    Box bounds = boxes.front();
    for (const Box& b : boxes)
        bounds = {std::min(bounds.left, b.left), std::min(bounds.top, b.top), std::max(bounds.right, b.right),
                  std::max(bounds.bottom, b.bottom)};
    return bounds;
}

// Whether the lines run down or up the page, as in a landscape page scanned upright: letters are
// closer to the next one in their line than to the line above or below.
bool linesAreTurned(const std::vector<Blob>& blobs, double scale)
{
    constexpr double kReach = 20;   // points
    std::vector<Blob> letters;
    for (const Blob& b : blobs) {
        const double size = std::max(b.width(), b.height()) / scale;
        if (b.pixels >= 4 && size >= 3 && size <= 60) letters.push_back(b);
    }
    if (letters.size() > 20000) return false;   // noise
    std::sort(letters.begin(), letters.end(), [](const Blob& a, const Blob& b) { return a.x0 < b.x0; });
    const size_t n = letters.size();
    std::vector<double> aside(n, kReach * scale), below(n, kReach * scale);   // the nearest one
    for (size_t i = 0; i < n; ++i) {
        const Blob& a = letters[i];
        for (size_t j = i + 1; j < n && letters[j].x0 <= a.x1 + kReach * scale; ++j) {
            const Blob& b = letters[j];
            const double x = overlap(a.x0, a.x1 + 1, b.x0, b.x1 + 1), y = overlap(a.y0, a.y1 + 1, b.y0, b.y1 + 1);
            const auto note = [&](std::vector<double>& nearest, double gap) {
                nearest[i] = std::min(nearest[i], std::max(gap, 0.0));
                nearest[j] = std::min(nearest[j], std::max(gap, 0.0));
            };
            if (y >= 0.5 * std::min(a.height(), b.height())) note(aside, -x);
            if (x >= 0.5 * std::min(a.width(), b.width())) note(below, -y);
        }
    }
    int across = 0, along = 0;
    for (size_t i = 0; i < n; ++i) {
        across += aside[i] < below[i];
        along += below[i] < aside[i];
    }
    return along > 2 * across;
}

// Which way up the lines are, from the boxes in them, sorted from left to right:
// - Full stops and commas are at the bottom, in most scripts. Unlike the dot of an i, they have no
//   letter above them.
// - More letters reach above the small ones, like b and d, than below, like p. Not in Cyrillic or Arabic.
// - More lines begin at the same place than end there. Not in Arabic or Hebrew.
bool isUpsideDown(const std::vector<std::vector<Box>>& rows)
{
    int low = 0, high = 0, above = 0, below = 0, starts = 0, ends = 0;
    std::vector<Box> lines;
    for (const std::vector<Box>& row : rows) {
        const Box line = boundsOf(row);
        lines.push_back(line);
        const auto isLetter = [&line](const Box& box) { return box.height() > 0.35 * line.height(); };
        std::vector<double> tops, bottoms;
        for (const Box& box : row) {
            if (!isLetter(box)) continue;
            tops.push_back(box.top);
            bottoms.push_back(box.bottom);
        }
        const double top = median(tops), bottom = median(bottoms), out = 0.15 * (bottom - top);
        double read = std::numeric_limits<double>::lowest();   // how far the boxes before reach
        for (size_t i = 0; i < row.size(); ++i) {
            const Box& box = row[i];
            if (isLetter(box)) {
                const bool up = box.top < top - out, down = box.bottom > bottom + out;
                above += up && !down;   // brackets do both
                below += down && !up;
            } else if (box.left >= read && (i + 1 == row.size() || row[i + 1].left >= box.right)) {
                low += box.center().y > bottom - 2 * out;
                high += box.center().y < top + 2 * out;
            }
            read = std::max(read, box.right);
        }
    }
    std::sort(lines.begin(), lines.end(), [](const Box& a, const Box& b) { return a.top < b.top; });
    for (size_t i = 0; i < lines.size(); ++i) {
        const double height = lines[i].height();
        for (size_t j = i + 1; j < lines.size() && lines[j].top < lines[i].top + 3 * height; ++j) {
            if (lines[j].top < lines[i].top + 0.6 * height) continue;
            const bool start = std::abs(lines[j].left - lines[i].left) < 0.15 * height;
            const bool end = std::abs(lines[j].right - lines[i].right) < 0.15 * height;
            starts += start && !end;
            ends += end && !start;
        }
    }
    const auto lean = [](int a, int b) { return (a - b) / (a + b + 3.0); };   // -1 to 1, near 0 if there are few
    return 2.5 * lean(low, high) + lean(above, below) + lean(starts, ends) < 0;
}
}

PageText::PageText(const GrayImage& gray, double scale, Point origin, const PageText& known)
    : m_picture(true)
{
    auto blobs = findBlobs(gray, scale);
    // Initially read turned lines up the page. In this frame letters follow each other along x.
    const bool turned = linesAreTurned(blobs, scale);
    if (turned)
        for (Blob& b : blobs) b = {-b.y1 - 1, b.x0, -b.y0 - 1, b.x1, b.pixels};

    std::vector<Blob> letters, dots;
    for (const Blob& b : blobs) {
        const double w = b.width() / scale, h = b.height() / scale;
        if (b.pixels < 4 || h > 60 || w > 250 || w > 25 * h) continue;   // dust, pictures, rules
        (h >= 3 ? letters : dots).push_back(b);
    }
    if (letters.size() > 20000) return;   // noise
    std::sort(letters.begin(), letters.end(), [](const Blob& a, const Blob& b) { return a.x0 < b.x0; });
    const int n = int(letters.size());
    std::vector<int> parent(letters.size());
    std::iota(parent.begin(), parent.end(), 0);
    for (int i = 0; i < n; ++i) {
        const Blob& a = letters[i];
        for (int j = i + 1; j < n && letters[j].x0 <= a.x1 + 90 * scale; ++j) {
            const Blob& b = letters[j];
            const int small = std::min(a.height(), b.height()), big = std::max(a.height(), b.height());
            if (b.x0 - a.x1 > 1.4 * big || big > 4 * small) continue;
            if (overlap(a.y0, a.y1 + 1, b.y0, b.y1 + 1) < 0.5 * small) continue;
            parent[rootOf(parent, j)] = rootOf(parent, i);
        }
    }
    std::vector<std::vector<Blob>> rows(letters.size());
    for (int i = 0; i < n; ++i) rows[rootOf(parent, i)].push_back(letters[i]);
    std::erase_if(rows, [](const std::vector<Blob>& row) { return row.size() < 2; });

    // A page is rarely scanned quite straight.
    std::vector<double> slopes;
    for (const std::vector<Blob>& row : rows) {
        if (row.size() < 12) continue;
        double mx = 0, my = 0, xx = 0, xy = 0;
        for (const Blob& b : row) {
            mx += (b.x0 + b.x1) / 2.0 / double(row.size());
            my += b.middle() / double(row.size());
        }
        for (const Blob& b : row) {
            const double x = (b.x0 + b.x1) / 2.0 - mx;
            xx += x * x;
            xy += x * (b.middle() - my);
        }
        if (xx > 0) slopes.push_back(xy / xx);
    }
    const double slope = slopes.size() < 3 ? 0 : median(slopes);
    const double angle = std::abs(slope) < 0.002 || std::abs(slope) > 0.2 ? 0 : std::atan(slope);
    const auto toPageAxes = [turned](Point p) { return turned ? Point{p.y, -p.x} : p; };
    m_directions = {toPageAxes({std::cos(angle), std::sin(angle)})};

    const auto toBox = [&](const Blob& b) {
        const Point middle = toFrame(origin + toPageAxes({b.x0 + b.x1 + 1.0, b.y0 + b.y1 + 1.0}) / (2 * scale), 0);
        const Point half{b.width() / (2 * scale), b.height() / (2 * scale)};
        const Point from = middle - half, to = middle + half;
        return Box{from.x, from.y, to.x, to.y};
    };
    std::vector<Box> marks;   // dots, commas and dashes: part of a line, but not enough for one
    for (const Blob& b : dots) marks.push_back(toBox(b));
    std::vector<std::vector<Box>> lines;
    for (const std::vector<Blob>& row : rows) {
        auto& boxes = lines.emplace_back();
        for (const Blob& b : row) boxes.push_back(toBox(b));
        const Box bounds = boundsOf(boxes);
        const double reach = 0.5 * bounds.height();
        for (const Box& m : marks)
            if (Box{bounds.left - reach, bounds.top, bounds.right + reach, bounds.bottom}.contains(m.center())) boxes.push_back(m);
        std::sort(boxes.begin(), boxes.end(), [](const Box& a, const Box& b) { return a.left < b.left; });
    }
    if (turned && isUpsideDown(lines)) {
        m_directions[0] = Point{} - m_directions[0];
        for (auto& boxes : lines) {
            for (Box& box : boxes) box = {-box.right, -box.bottom, -box.left, -box.top};
            std::sort(boxes.begin(), boxes.end(), [](const Box& a, const Box& b) { return a.left < b.left; });
        }
    }
    for (const auto& boxes : lines) {
        const Box bounds = boundsOf(boxes);
        const double pad = 0.08 * bounds.height(), top = bounds.top - pad, bottom = bounds.bottom + pad;
        Line line;
        for (const Box& box : boxes) {
            if (!line.chars.empty()) {
                Char& last = line.chars.back();
                if (box.left <= last.to) {
                    last.to = std::max(last.to, box.right);
                    continue;
                }
                if (box.left - last.to > 0.25 * bounds.height())
                    line.chars.push_back({' ', last.to, box.left, top, bottom, false});
            }
            line.chars.push_back({'x', box.left, box.right, top, bottom, false});
        }
        line.measure();
        line.order = int(m_lines.size());
        const Point middle = toPage((line.from + line.to) / 2, line.mid(), 0);
        if (known.distanceTo(middle) > 0) m_lines.push_back(line);
    }
    arrange();
}

} // namespace waddle
