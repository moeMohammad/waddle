import AppKit
import PDFKit

/// Pure geometry and hit-testing for a text box's resize handles, frame border and move tab.
enum TextBoxFrame {
    static let frameGap: CGFloat = 4
    static let handleSize: CGFloat = 8
    static let grabDistance: CGFloat = 7
    static let gripSize = NSSize(width: 30, height: 14)

    /// Direction in view coordinates: `x` in {-1, 0, 1} (left..right), `y` in {-1, 0, 1} (bottom..top in unflipped view).
    /// `(0, 0)` represents moving the whole box (via the drag tab or open frame border).
    struct Part: Equatable, Hashable {
        let x: Int
        let y: Int

        static let move = Part(x: 0, y: 0)
        var isMove: Bool { x == 0 && y == 0 }
    }

    static func frame(for viewRect: NSRect) -> NSRect {
        viewRect.insetBy(dx: -frameGap, dy: -frameGap)
    }

    /// Up to 8 resize handles around `frame`. Midpoint handles are omitted on very short sides.
    static func handles(for frame: NSRect) -> [Part] {
        var out: [Part] = []
        for y in -1...1 {
            for x in -1...1 {
                guard x != 0 || y != 0 else { continue }
                if (x != 0 && y != 0)
                    || (x != 0 && frame.height >= 3 * handleSize)
                    || (y != 0 && frame.width >= 3 * handleSize) {
                    out.append(Part(x: x, y: y))
                }
            }
        }
        return out
    }

    static func handleCenter(_ part: Part, in frame: NSRect) -> NSPoint {
        NSPoint(x: frame.midX + CGFloat(part.x) * frame.width / 2,
                y: frame.midY + CGFloat(part.y) * frame.height / 2)
    }

    /// Drag tab above the box (or below when there isn't room above in `viewBounds`).
    static func gripRect(for frame: NSRect, in viewBounds: NSRect, isFlipped: Bool) -> NSRect {
        let gap = handleSize / 2 + 2
        let y: CGFloat
        if isFlipped {
            let above = frame.minY - gap - gripSize.height
            y = above >= viewBounds.minY ? above : frame.maxY + gap
        } else {
            let above = frame.maxY + gap
            y = above + gripSize.height <= viewBounds.maxY ? above : frame.minY - gap - gripSize.height
        }
        return NSRect(origin: NSPoint(x: frame.minX, y: y), size: gripSize)
    }

    /// Returns the handle or move area at view point `point`, or nil.
    static func hitTest(_ point: NSPoint, viewRect: NSRect, viewBounds: NSRect,
                        isFlipped: Bool, includeFrameBorder: Bool) -> Part? {
        let f = frame(for: viewRect)
        for h in handles(for: f) {
            let c = handleCenter(h, in: f)
            if max(abs(point.x - c.x), abs(point.y - c.y)) <= grabDistance { return h }
        }
        if gripRect(for: f, in: viewBounds, isFlipped: isFlipped).insetBy(dx: -3, dy: -3).contains(point) {
            return .move
        }
        if includeFrameBorder {
            let outer = f.insetBy(dx: -grabDistance, dy: -grabDistance)
            let inner = f.insetBy(dx: grabDistance, dy: grabDistance)
            if outer.contains(point) && !inner.contains(point) { return .move }
        }
        return nil
    }

    static func cursor(for part: Part) -> NSCursor {
        if part.isMove { return .openHand }
        if part.x == 0 { return .resizeUpDown }
        if part.y == 0 { return .resizeLeftRight }
        if #available(macOS 15.0, *) {
            let pos: NSCursor.FrameResizePosition = switch (part.x > 0, part.y > 0) {
            case (true, true): .topRight
            case (false, true): .topLeft
            case (true, false): .bottomRight
            case (false, false): .bottomLeft
            }
            return .frameResize(position: pos, directions: .all)
        }
        return .crosshair
    }

    /// Maps a view-space handle direction into PDF page-space edge signs `(-1, 0, +1)` (handles rotated pages).
    static func pageDirection(for part: Part, on page: PDFPage, in pdfView: PDFView) -> (x: Int, y: Int) {
        guard !part.isMove else { return (0, 0) }
        let p0 = pdfView.convert(NSPoint.zero, to: page)
        let px = pdfView.convert(NSPoint(x: 1, y: 0), to: page)
        let py = pdfView.convert(NSPoint(x: 0, y: 1), to: page)
        let vx = NSPoint(x: px.x - p0.x, y: px.y - p0.y)
        let vy = NSPoint(x: py.x - p0.x, y: py.y - p0.y)
        let dx = CGFloat(part.x) * vx.x + CGFloat(part.y) * vy.x
        let dy = CGFloat(part.x) * vx.y + CGFloat(part.y) * vy.y
        return (sign(dx), sign(dy))
    }

    private static func sign(_ v: CGFloat) -> Int {
        abs(v) < 1e-4 ? 0 : (v > 0 ? 1 : -1)
    }

    /// Moves `rect` onto `pageBounds` without shrinking it. If larger than the page, keeps its top-left on the page.
    static func clampedToPage(_ rect: NSRect, pageBounds: NSRect) -> NSRect {
        var r = rect
        let maxOriginX = max(pageBounds.minX, pageBounds.maxX - r.width)
        r.origin.x = min(max(r.origin.x, pageBounds.minX), maxOriginX)
        // PDF page space: top is maxY, bottom is minY.
        let maxOriginY = max(pageBounds.minY, pageBounds.maxY - r.height)
        if r.height <= pageBounds.height {
            r.origin.y = min(max(r.origin.y, pageBounds.minY), maxOriginY)
        } else {
            r.origin.y = pageBounds.maxY - r.height
        }
        return r
    }

    /// Computes resized page-space rect from `original` with delta `delta` along page-space handle `(hx, hy)`,
    /// never smaller than the text and never leaving `pageBounds`.
    static func resized(from original: NSRect, delta: NSPoint, pageHandle: (x: Int, y: Int),
                        richText: RichText, style: TextBoxStyle, minHeight: inout CGFloat,
                        pageBounds: NSRect) -> NSRect {
        if pageHandle.x == 0 && pageHandle.y == 0 {
            return clampedToPage(original.offsetBy(dx: delta.x, dy: delta.y), pageBounds: pageBounds)
        }
        let lineHeight = style.size * RichText.lineHeightFactor
        let minWidth = min(pageBounds.width, max(lineHeight, richText.size(style: style, width: pageBounds.width).width + 2))
        var left = original.minX
        var right = original.maxX
        var bottom = original.minY
        var top = original.maxY

        if pageHandle.x < 0 {
            left = min(max(left + delta.x, pageBounds.minX), right - minWidth)
        } else if pageHandle.x > 0 {
            right = max(min(right + delta.x, pageBounds.maxX), left + minWidth)
        }
        if pageHandle.y < 0 {
            bottom = min(max(bottom + delta.y, pageBounds.minY), top - lineHeight)
        } else if pageHandle.y > 0 {
            top = max(min(top + delta.y, pageBounds.maxY), bottom + lineHeight)
        }

        let width = max(minWidth, right - left)
        if pageHandle.y != 0 {
            minHeight = max(lineHeight, top - bottom)
        }
        let neededHeight = max(minHeight, richText.size(style: style, width: width).height)
        var r = NSRect(x: left, y: bottom, width: width, height: neededHeight)
        if pageHandle.y > 0 {
            // Dragging the top edge keeps the bottom edge anchored.
            r.origin.y = bottom
        } else {
            // Dragging the bottom or a side keeps the top edge anchored.
            r.origin.y = top - neededHeight
        }
        return clampedToPage(r, pageBounds: pageBounds)
    }

    /// Grows `rect` if needed to fit `richText` (width for longest word, height for wrapped lines), clamped to `pageBounds`.
    static func fitted(_ rect: NSRect, minHeight: CGFloat, richText: RichText, style: TextBoxStyle,
                       pageBounds: NSRect) -> NSRect {
        var r = rect
        let longest = richText.size(style: style, width: pageBounds.width).width + 2
        if longest > r.width {
            r.size.width = min(pageBounds.width, longest)
        }
        let neededHeight = max(minHeight, richText.size(style: style, width: r.width).height)
        let top = r.maxY
        r.size.height = neededHeight
        r.origin.y = top - neededHeight
        return clampedToPage(r, pageBounds: pageBounds)
    }
}
