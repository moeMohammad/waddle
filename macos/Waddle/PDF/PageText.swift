import AppKit
import PDFKit

/// Spatial layout of a page's text lines for selecting, copying and marking text.
/// PDFKit's own selection follows stream/heuristic order which breaks on two-column row-by-row PDFs,
/// out-of-order text streams, and fonts with broken metrics. All external coordinates are in PDF page space.
/// Extraction from `PDFPage` lives in `PageText+Extract.swift`; layout analysis in `PageText+Layout.swift`.
struct PageText {
    struct Char {
        var scalar: UnicodeScalar
        var from: Double
        var to: Double
        var top: Double
        var bottom: Double
        var rtl: Bool
        var isSpace: Bool { scalar.properties.isWhitespace }
        var mid: Double { (from + to) / 2 }
    }

    struct Line {
        var frame: Int = 0
        var order: Int = 0
        var chars: [Char] = []
        var from: Double = 0
        var to: Double = 0
        var top: Double = 0
        var bottom: Double = 0
        var left: Double = 0
        var right: Double = 0
        var rtl: Bool = false

        var mid: Double { (top + bottom) / 2 }
        var height: Double { bottom - top }
        var width: Double { to - from }

        mutating func measure() {
            from = .greatestFiniteMagnitude
            top = .greatestFiniteMagnitude
            to = -.greatestFiniteMagnitude
            bottom = -.greatestFiniteMagnitude
            var backwards = 0, letters = 0
            for ch in chars where !ch.isSpace {
                from = min(from, ch.from)
                to = max(to, ch.to)
                top = min(top, ch.top)
                bottom = max(bottom, ch.bottom)
                if ch.rtl { backwards += 1 }
                letters += 1
            }
            rtl = backwards * 2 > letters
            left = from
            right = to
        }
    }

    private struct Part {
        var line: Int
        var from: Double
        var to: Double
    }

    static let maxSorted = 3000
    private static let far: Double = 1e9

    var directions: [NSPoint] = []
    var lines: [Line] = []
    var isPicture: Bool = false

    init() {}

    init(lines: [Line], directions: [NSPoint], isPicture: Bool) {
        self.directions = directions
        self.lines = lines
        self.isPicture = isPicture
        arrange()
    }

    var isEmpty: Bool { lines.isEmpty }
    var lineCount: Int { lines.count }

    // MARK: Frame transforms (PDF bottom-up <-> top-down reading frame)

    mutating func frameIndex(for dir: NSPoint) -> Int {
        for (i, d) in directions.enumerated() where Double(d.x * dir.x + d.y * dir.y) >= 0.9998 {
            return i
        }
        directions.append(dir)
        return directions.count - 1
    }

    /// Maps PDF page space into reading-frame space: `x` increases along the line,
    /// `y` increases downward across lines (`top < bottom`).
    func toFrame(_ p: NSPoint, frame: Int) -> NSPoint {
        let d = directions[frame]
        return NSPoint(x: p.x * d.x + p.y * d.y, y: p.x * d.y - p.y * d.x)
    }

    func toPage(along: Double, across: Double, frame: Int) -> NSPoint {
        let d = directions[frame]
        return NSPoint(x: along * Double(d.x) + across * Double(d.y),
                       y: along * Double(d.y) - across * Double(d.x))
    }

    static func overlap(_ a0: Double, _ a1: Double, _ b0: Double, _ b1: Double) -> Double {
        min(a1, b1) - max(a0, b0)
    }

    static func median(_ values: [Double]) -> Double {
        guard !values.isEmpty else { return 0 }
        let sorted = values.sorted()
        return sorted[sorted.count / 2]
    }

    static func sameRow(_ a: Line, _ b: Line) -> Bool {
        a.frame == b.frame && abs(a.mid - b.mid) < 0.4 * min(a.height, b.height)
    }

    // MARK: Selection queries

    private func nearestLine(_ pt: NSPoint, start: Line? = nil) -> Int? {
        var best: Int?
        var least = Double.greatestFiniteMagnitude
        for (i, line) in lines.enumerated() {
            if let start, line.frame != start.frame { continue }
            let p = toFrame(pt, frame: line.frame)
            let px = Double(p.x), py = Double(p.y)
            let away = abs(py - line.mid)
            let aside = max(0.0, max(line.left - px, px - line.right))
            var weight = 0.2
            if let start,
               (line.left >= start.right && px < line.left) || (line.right <= start.left && px > line.right) {
                weight = 3
            }
            let score = weight * aside + max(0.0, away - line.height / 2) + 0.1 * away
                + 0.001 * max(0.0, max(line.from - px, px - line.to))
            if score < least {
                least = score
                best = i
            }
        }
        return best
    }

    func distanceTo(_ pt: NSPoint) -> Double {
        guard let i = nearestLine(pt) else { return .greatestFiniteMagnitude }
        let line = lines[i]
        let p = toFrame(pt, frame: line.frame)
        let dx = max(0.0, max(line.left - Double(p.x), Double(p.x) - line.right))
        let dy = max(0.0, max(line.top - Double(p.y), Double(p.y) - line.bottom))
        return hypot(dx, dy)
    }

    func quads(from a: NSPoint?, to b: NSPoint?) -> [PageQuad] { quadsOf(between(a, b)) }
    func text(from a: NSPoint?, to b: NSPoint?) -> String { textOf(between(a, b)) }
    func allQuads() -> [PageQuad] { quadsOf(allParts()) }
    func allText() -> String { textOf(allParts()) }

    private func between(_ a: NSPoint?, _ b: NSPoint?) -> [Part] {
        switch (a, b) {
        case let (a?, b?): between(a, b)
        case let (a?, nil): onFrom(a)
        case let (nil, b?): upTo(b)
        case (nil, nil): allParts()
        }
    }

    private func onFrom(_ pt: NSPoint) -> [Part] {
        guard let first = nearestLine(pt) else { return [] }
        let line = lines[first]
        let p = toFrame(pt, frame: line.frame)
        let px = Double(p.x), py = Double(p.y)
        var parts: [Part] = [line.rtl ? Part(line: first, from: -Self.far, to: px) : Part(line: first, from: px, to: Self.far)]
        var below = py > line.bottom
        for i in lines.indices where lines[i].frame == line.frame {
            below = below && py > lines[i].bottom
            if i > first { parts.append(Part(line: i, from: -Self.far, to: Self.far)) }
        }
        return below ? [] : parts
    }

    private func upTo(_ pt: NSPoint) -> [Part] {
        guard let last = nearestLine(pt) else { return [] }
        let line = lines[last]
        let p = toFrame(pt, frame: line.frame)
        let px = Double(p.x), py = Double(p.y)
        var parts: [Part] = []
        var above = py < line.top
        for i in lines.indices where lines[i].frame == line.frame {
            above = above && py < lines[i].top
            if i < last { parts.append(Part(line: i, from: -Self.far, to: Self.far)) }
        }
        parts.append(line.rtl ? Part(line: last, from: px, to: Self.far) : Part(line: last, from: -Self.far, to: px))
        return above ? [] : parts
    }

    private func between(_ a: NSPoint, _ b: NSPoint) -> [Part] {
        guard var first = nearestLine(a) else { return [] }
        let frame = lines[first].frame
        guard var last = nearestLine(b, start: lines[first]) else { return [] }
        var start = Double(toFrame(a, frame: frame).x)
        var end = Double(toFrame(b, frame: frame).x)
        if first == last { return [Part(line: first, from: min(start, end), to: max(start, end))] }

        var x = lines[first], y = lines[last]
        let row = Self.sameRow(x, y)
        let left = min(x.left, y.left), right = max(x.right, y.right)
        let column = Self.overlap(x.left, x.right, y.left, y.right) > 0.6 * max(x.right - x.left, y.right - y.left)
        let reversed = row ? (x.rtl ? x.from < y.from : x.from > y.from)
            : column ? x.mid > y.mid : first > last
        if reversed {
            swap(&first, &last); swap(&start, &end); swap(&x, &y)
        }
        func follows(_ l1: Line, _ l2: Line) -> Bool { l1.rtl ? l2.to <= l1.from : l2.from >= l1.to }
        func isBetween(_ i: Int) -> Bool {
            let line = lines[i]
            if line.frame != x.frame { return false }
            if !row && !column { return i > first && i < last }
            if !row && Self.overlap(line.from, line.to, left, right) <= 0.5 * min(line.width, right - left) { return false }
            let onFirst = Self.sameRow(line, x), onLast = Self.sameRow(line, y)
            if onFirst && !follows(x, line) { return false }
            if onLast && !follows(line, y) { return false }
            return onFirst || onLast || (!row && line.mid > x.mid && line.mid < y.mid)
        }
        var parts: [Part] = [x.rtl ? Part(line: first, from: -Self.far, to: start) : Part(line: first, from: start, to: Self.far)]
        for i in lines.indices where i != first && i != last && isBetween(i) {
            parts.append(Part(line: i, from: -Self.far, to: Self.far))
        }
        parts.append(y.rtl ? Part(line: last, from: end, to: Self.far) : Part(line: last, from: -Self.far, to: end))
        return parts
    }

    private func allParts() -> [Part] {
        lines.indices.map { Part(line: $0, from: lines[$0].from, to: lines[$0].to) }
    }

    private func quadsOf(_ parts: [Part]) -> [PageQuad] {
        var out: [PageQuad] = []
        var boxes: [NSRect] = []
        for part in parts {
            let line = lines[part.line]
            var chars = line.chars.filter { $0.mid >= part.from && $0.mid <= part.to }
            chars.sort { $0.from < $1.from }
            while chars.first?.isSpace == true { chars.removeFirst() }
            while chars.last?.isSpace == true { chars.removeLast() }
            var merged: [Char] = []
            for ch in chars {
                if let last = merged.last, ch.from - last.to <= 0.9 * line.height {
                    merged[merged.count - 1].to = max(last.to, ch.to)
                    merged[merged.count - 1].top = min(last.top, ch.top)
                    merged[merged.count - 1].bottom = max(last.bottom, ch.bottom)
                } else {
                    merged.append(ch)
                }
            }
            for b in merged {
                let box = NSRect(x: b.from, y: b.top, width: b.to - b.from, height: b.bottom - b.top)
                guard box.width > 0 else { continue }
                let twice = boxes.contains { other in
                    let both = box.intersection(other)
                    return !both.isNull && both.width * both.height > 0.8 * box.width * box.height
                }
                if twice { continue }
                boxes.append(box)
                out.append(PageQuad(
                    ul: toPage(along: b.from, across: b.top, frame: line.frame),
                    ur: toPage(along: b.to, across: b.top, frame: line.frame),
                    ll: toPage(along: b.from, across: b.bottom, frame: line.frame),
                    lr: toPage(along: b.to, across: b.bottom, frame: line.frame)))
            }
        }
        return out
    }

    private func textOf(_ parts: [Part]) -> String {
        guard !isPicture else { return "" }
        var out = ""
        for (k, part) in parts.enumerated() {
            if k > 0 {
                out.append(Self.sameRow(lines[parts[k - 1].line], lines[part.line]) ? " " : "\n")
            }
            for ch in lines[part.line].chars where ch.mid >= part.from && ch.mid <= part.to {
                out.unicodeScalars.append(ch.scalar.value < 32 ? UnicodeScalar(0xFFFD)! : ch.scalar)
            }
        }
        return out
    }

    func textUnder(_ quads: [PageQuad]) -> String {
        guard !isPicture else { return "" }
        var parts: [Part] = []
        for (i, line) in lines.enumerated() {
            for q in quads {
                let pts = q.points.map { toFrame($0, frame: line.frame) }
                let ys = pts.map { Double($0.y) }
                let xs = pts.map { Double($0.x) }
                guard let minY = ys.min(), let maxY = ys.max(), let minX = xs.min(), let maxX = xs.max() else { continue }
                if abs((minY + maxY) / 2 - line.mid) > 0.4 * line.height { continue }
                if minX < line.to && maxX > line.from {
                    parts.append(Part(line: i, from: minX, to: maxX))
                }
            }
        }
        return textOf(parts)
    }

    func snap(from a: inout NSPoint, to b: inout NSPoint, toLines: Bool) {
        guard !lines.isEmpty else { return }
        func bounds(at pt: NSPoint) -> Part? {
            guard let i = nearestLine(pt) else { return nil }
            let line = lines[i]
            if toLines { return Part(line: i, from: line.from, to: line.to) }
            let x = Double(toFrame(pt, frame: line.frame).x)
            var at = 0
            var least = Double.greatestFiniteMagnitude
            for (k, ch) in line.chars.enumerated() {
                let away = max(0.0, max(ch.from - x, x - ch.to))
                if ch.isSpace || away >= least { continue }
                least = away
                at = k
            }
            guard at < line.chars.count else { return nil }
            var word = Part(line: i, from: line.chars[at].from, to: line.chars[at].to)
            var k = at - 1
            while k >= 0 && !line.chars[k].isSpace {
                word.from = min(word.from, line.chars[k].from)
                word.to = max(word.to, line.chars[k].to)
                k -= 1
            }
            k = at + 1
            while k < line.chars.count && !line.chars[k].isSpace {
                word.from = min(word.from, line.chars[k].from)
                word.to = max(word.to, line.chars[k].to)
                k += 1
            }
            return word
        }
        guard let first = bounds(at: a), let last = bounds(at: b) else { return }
        let x = lines[first.line], y = lines[last.line]
        a = toPage(along: x.rtl ? first.to : first.from, across: x.mid, frame: x.frame)
        b = toPage(along: y.rtl ? last.from : last.to, across: y.mid, frame: y.frame)
    }
}
