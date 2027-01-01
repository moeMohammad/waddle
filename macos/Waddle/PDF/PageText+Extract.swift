import AppKit
import PDFKit

/// Extracts characters and line segments from a `PDFPage`, splitting wide column gaps and
/// normalizing broken font heights with glyph ink bounds.
extension PageText {
    private struct RawChar {
        let scalar: UnicodeScalar
        let bounds: NSRect
        let cbIndex: Int
    }

    init(page: PDFPage) {
        guard let rawString = page.string, !rawString.isEmpty else { return }
        let pageRect = page.bounds(for: .cropBox).insetBy(dx: -1, dy: -1)
        let pieces = Self.extractPieces(from: page, rawString: rawString)
        let segments = Self.splitSegments(pieces)

        for seg in segments {
            let nonSpace = seg.filter { !$0.scalar.properties.isWhitespace }
            guard let firstNS = nonSpace.first, let lastNS = nonSpace.last else { continue }
            var dir = NSPoint(x: 1, y: 0)
            var isRTL = false
            if nonSpace.count >= 2 {
                let vx = lastNS.bounds.midX - firstNS.bounds.midX
                let vy = lastNS.bounds.midY - firstNS.bounds.midY
                let len = hypot(vx, vy)
                if len > 1e-4 {
                    let nx = vx / len, ny = vy / len
                    if abs(ny) < 0.05 {
                        dir = NSPoint(x: 1, y: 0)
                        isRTL = vx < 0
                    } else if abs(nx) < 0.05 {
                        dir = NSPoint(x: 0, y: vy > 0 ? 1 : -1)
                    } else {
                        dir = NSPoint(x: nx, y: ny)
                    }
                }
            }

            let frame = frameIndex(for: dir)
            let isHoriz = abs(dir.x - 1) < 1e-3 && abs(dir.y) < 1e-3
            let overrideY = isHoriz ? Self.normalizedVerticalSpan(for: nonSpace, on: page) : nil

            var line = Line(frame: frame)
            for ch in seg {
                var b = ch.bounds
                if let oy = overrideY {
                    b = NSRect(x: b.minX, y: oy.minY, width: b.width, height: oy.maxY - oy.minY)
                }
                let corners = [
                    toFrame(NSPoint(x: b.minX, y: b.maxY), frame: frame),
                    toFrame(NSPoint(x: b.maxX, y: b.maxY), frame: frame),
                    toFrame(NSPoint(x: b.minX, y: b.minY), frame: frame),
                    toFrame(NSPoint(x: b.maxX, y: b.minY), frame: frame),
                ]
                let from = corners.map { Double($0.x) }.min()!
                let to = corners.map { Double($0.x) }.max()!
                let top = corners.map { Double($0.y) }.min()!
                let bottom = corners.map { Double($0.y) }.max()!
                line.chars.append(Char(scalar: ch.scalar, from: from, to: to, top: top, bottom: bottom, rtl: isRTL))
            }
            line.measure()
            guard line.to > line.from else { continue }
            let center = toPage(along: (line.from + line.to) / 2, across: line.mid, frame: frame)
            guard pageRect.contains(center) else { continue }
            line.order = lines.count
            lines.append(line)
        }
        arrange()
    }

    private static func extractPieces(from page: PDFPage, rawString: String) -> [[RawChar]] {
        let ns = rawString as NSString
        let total = ns.length
        var pieces: [[RawChar]] = []
        var current: [RawChar] = []
        var cbIndex = 0
        var i = 0
        while i < total {
            let unit = ns.character(at: i)
            let range: NSRange
            let scalar: UnicodeScalar
            if UTF16.isLeadSurrogate(unit), i + 1 < total, UTF16.isTrailSurrogate(ns.character(at: i + 1)) {
                range = NSRange(location: i, length: 2)
                scalar = ns.substring(with: range).unicodeScalars.first ?? UnicodeScalar(0xFFFD)!
                i += 2
            } else {
                range = NSRange(location: i, length: 1)
                scalar = UnicodeScalar(unit) ?? UnicodeScalar(0xFFFD)!
                i += 1
            }
            if scalar == "\n" || scalar == "\r" {
                if !current.isEmpty { pieces.append(current); current = [] }
                continue
            }
            let myCB = cbIndex
            cbIndex += 1
            guard let b = page.selection(for: range)?.bounds(for: page),
                  !b.isNull, !b.isInfinite, (b.width > 0 || b.height > 0) else { continue }
            current.append(RawChar(scalar: scalar, bounds: b, cbIndex: myCB))
        }
        if !current.isEmpty { pieces.append(current) }
        return pieces
    }

    private static func splitSegments(_ pieces: [[RawChar]]) -> [[RawChar]] {
        var segments: [[RawChar]] = []
        for piece in pieces {
            var seg: [RawChar] = []
            var lastNonSpace: RawChar?
            var segDir = 0 // 0 unknown, 1 horiz-LTR, -1 horiz-RTL, 2 vert-up, -2 vert-down
            for ch in piece {
                if ch.scalar.properties.isWhitespace {
                    if !seg.isEmpty { seg.append(ch) }
                    continue
                }
                if let prev = lastNonSpace {
                    let dx = ch.bounds.midX - prev.bounds.midX
                    let dy = ch.bounds.midY - prev.bounds.midY
                    let minW = min(prev.bounds.width, ch.bounds.width)
                    let minH = min(prev.bounds.height, ch.bounds.height)
                    let emH = min(minH, max(minW, 1e-4) * 2.8)
                    let emV = min(minW, max(minH, 1e-4) * 2.8)
                    let sameHoriz = abs(dy) < 0.45 * max(emH, 1e-4)
                    let sameVert = abs(dx) < 0.45 * max(emV, 1e-4) && abs(dy) > 0.3 * max(minH, 1e-4)

                    var split = false
                    if segDir == 0 {
                        if sameVert && !sameHoriz {
                            segDir = dy > 0 ? 2 : -2
                        } else if sameHoriz {
                            segDir = dx < 0 ? -1 : 1
                        } else {
                            split = true
                        }
                    }
                    if !split {
                        switch segDir {
                        case 1:
                            let gap = ch.bounds.minX - prev.bounds.maxX
                            if !sameHoriz || gap < -0.5 * emH || gap > 0.85 * max(emH, 1e-4) { split = true }
                        case -1:
                            let gap = prev.bounds.minX - ch.bounds.maxX
                            if !sameHoriz || gap < -0.5 * emH || gap > 0.85 * max(emH, 1e-4) { split = true }
                        case 2:
                            let gap = ch.bounds.minY - prev.bounds.maxY
                            if !sameVert || gap < -0.5 * emV || gap > 0.85 * max(emV, 1e-4) { split = true }
                        case -2:
                            let gap = prev.bounds.minY - ch.bounds.maxY
                            if !sameVert || gap < -0.5 * emV || gap > 0.85 * max(emV, 1e-4) { split = true }
                        default:
                            break
                        }
                    }
                    if split {
                        while seg.last?.scalar.properties.isWhitespace == true { seg.removeLast() }
                        if !seg.isEmpty { segments.append(seg) }
                        seg = []
                        segDir = 0
                    }
                }
                seg.append(ch)
                lastNonSpace = ch
            }
            while seg.last?.scalar.properties.isWhitespace == true { seg.removeLast() }
            if !seg.isEmpty { segments.append(seg) }
        }
        return segments
    }

    /// Detects abnormally tall or thin PDFKit font boxes (from broken FontDescriptors / Type 3 fonts)
    /// and computes a normalized vertical span around the glyphs' actual ink boxes.
    private static func normalizedVerticalSpan(for nonSpace: [RawChar], on page: PDFPage) -> (minY: Double, maxY: Double)? {
        let widths = nonSpace.map { Double($0.bounds.width) }.filter { $0 > 0 }
        let heights = nonSpace.map { Double($0.bounds.height) }.filter { $0 > 0 }
        let usualW = median(widths)
        let sbH = median(heights)
        guard usualW > 0, (sbH > usualW * 2.8 || sbH < usualW * 1.15) else { return nil }

        var matchedCBs: [NSRect] = []
        for ch in nonSpace {
            let cb = page.characterBounds(at: ch.cbIndex)
            if cb.width > 0, cb.height > 0,
               abs(cb.midX - ch.bounds.midX) <= max(Double(ch.bounds.width), usualW) * 1.5 {
                matchedCBs.append(cb)
            }
        }
        if !matchedCBs.isEmpty {
            let inkMinY = Double(matchedCBs.map(\.minY).min()!)
            let inkMaxY = Double(matchedCBs.map(\.maxY).max()!)
            let inkH = inkMaxY - inkMinY
            let tooTall = sbH > max(inkH * 2.2, usualW * 3.5)
            let tooShort = sbH < inkH * 0.95 || sbH < usualW * 0.9
            guard tooTall || tooShort else { return nil }
            let base = median(matchedCBs.map { Double($0.minY) })
            let em = max(inkH / 0.72, usualW * 1.8)
            let up = min(max(inkMaxY - base + 0.12 * em, 0.75 * em), 1.15 * em)
            let down = min(max(base - inkMinY + 0.15 * em, 0.18 * em), 0.4 * em)
            return (base - down, base + up)
        }
        if sbH > usualW * 6.0 || sbH < usualW * 0.6 {
            let midY = median(nonSpace.map { Double($0.bounds.midY) })
            let em = usualW * 1.8
            return (midY - 0.55 * em, midY + 0.55 * em)
        }
        return nil
    }
}
