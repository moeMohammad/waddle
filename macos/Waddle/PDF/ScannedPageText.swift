import AppKit
import PDFKit

/// Finds lines of writing in a rendered picture of a page (for scanned PDFs without text,
/// or text inside images away from embedded PDF text), including skewed and 90°-rotated scans.
/// Produces quads without OCR, matching Linux `PageText`.
enum ScannedPageText {
    private struct Blob {
        var x0: Int
        var y0: Int
        var x1: Int
        var y1: Int
        var pixels: Int
        var width: Int { x1 - x0 + 1 }
        var height: Int { y1 - y0 + 1 }
        var middle: Double { Double(y0 + y1) / 2.0 }
    }

    private struct Run {
        var y: Int
        var x0: Int
        var x1: Int
    }

    /// Renders `page` (without annotations or view rotation) to grayscale and detects lines of writing.
    static func detect(on page: PDFPage, excluding known: PageText) -> PageText {
        let box = page.bounds(for: .cropBox)
        guard box.width > 0, box.height > 0 else { return PageText() }
        let scale = min(2.0, 3000.0 / max(1.0, max(Double(box.width), Double(box.height))))
        let w = Int(ceil(Double(box.width) * scale))
        let h = Int(ceil(Double(box.height) * scale))
        guard w > 0, h > 0 else { return PageText() }

        var pixels = [UInt8](repeating: 255, count: w * h)
        let colorSpace = CGColorSpaceCreateDeviceGray()
        guard let ctx = CGContext(data: &pixels, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w,
                                  space: colorSpace, bitmapInfo: CGImageAlphaInfo.none.rawValue) else {
            return PageText()
        }
        ctx.setFillColor(gray: 1, alpha: 1)
        ctx.fill(CGRect(x: 0, y: 0, width: w, height: h))
        ctx.scaleBy(x: scale, y: scale)
        ctx.translateBy(x: -box.minX, y: -box.minY)
        if let cgPage = page.pageRef {
            ctx.drawPDFPage(cgPage)
        } else {
            let saved = page.rotation
            if saved != 0 { page.rotation = 0 }
            page.draw(with: .cropBox, to: ctx)
            if saved != 0 { page.rotation = saved }
        }
        // Row 0 of `pixels` corresponds to the top of the page: y_pdf = box.minY + h / scale.
        let topLeft = NSPoint(x: box.minX, y: box.minY + CGFloat(Double(h) / scale))
        return detect(gray: pixels, width: w, height: h, scale: scale, topLeft: topLeft, excluding: known)
    }

    static func detect(gray: [UInt8], width w: Int, height h: Int, scale: Double,
                       topLeft: NSPoint, excluding known: PageText) -> PageText {
        var blobs = findBlobs(gray: gray, width: w, height: h, scale: scale)
        let turned = linesAreTurned(blobs: blobs, scale: scale)
        // In PDF bottom-up coordinates: image-right = (1, 0), image-down = (0, -1).
        // Turned lines are read as if they ran up the page: image-up = (0, 1), image-right = (1, 0).
        let right = turned ? NSPoint(x: 0, y: 1) : NSPoint(x: 1, y: 0)
        let down = turned ? NSPoint(x: 1, y: 0) : NSPoint(x: 0, y: -1)
        if turned {
            for i in blobs.indices {
                let b = blobs[i]
                blobs[i] = Blob(x0: -b.y1 - 1, y0: b.x0, x1: -b.y0 - 1, y1: b.x1, pixels: b.pixels)
            }
        }

        var letters: [Blob] = []
        var dots: [Blob] = []
        for b in blobs {
            let bw = Double(b.width) / scale, bh = Double(b.height) / scale
            if b.pixels < 4 || bh > 60 || bw > 250 || bw > 25 * bh { continue }
            if bh >= 3 { letters.append(b) } else { dots.append(b) }
        }
        guard letters.count <= 20_000, !letters.isEmpty else { return PageText() }

        letters.sort { $0.x0 < $1.x0 }
        let n = letters.count
        var parent = Array(0..<n)
        for i in 0..<n {
            let a = letters[i]
            let limit = a.x1 + Int(90 * scale)
            var j = i + 1
            while j < n && letters[j].x0 <= limit {
                let b = letters[j]
                let small = min(a.height, b.height), big = max(a.height, b.height)
                if Double(b.x0 - a.x1) <= 1.4 * Double(big), big <= 4 * small,
                   Double(min(a.y1, b.y1) - max(a.y0, b.y0) + 1) >= 0.5 * Double(small) {
                    parent[rootOf(&parent, j)] = rootOf(&parent, i)
                }
                j += 1
            }
        }
        var grouped = [[Blob]](repeating: [], count: n)
        for i in 0..<n { grouped[rootOf(&parent, i)].append(letters[i]) }
        let rows = grouped.filter { $0.count >= 2 }
        guard !rows.isEmpty else { return PageText() }

        // Estimate scan skew from longer rows.
        var slopes: [Double] = []
        for row in rows where row.count >= 12 {
            let inv = 1.0 / Double(row.count)
            var mx = 0.0, my = 0.0
            for b in row {
                mx += Double(b.x0 + b.x1) / 2.0 * inv
                my += b.middle * inv
            }
            var xx = 0.0, xy = 0.0
            for b in row {
                let x = Double(b.x0 + b.x1) / 2.0 - mx
                xx += x * x
                xy += x * (b.middle - my)
            }
            if xx > 0 { slopes.append(xy / xx) }
        }
        let slope = slopes.count < 3 ? 0.0 : PageText.median(slopes)
        let angle = (abs(slope) < 0.002 || abs(slope) > 0.2) ? 0.0 : atan(slope)
        var dir = NSPoint(x: right.x * cos(angle) + down.x * sin(angle),
                          y: right.y * cos(angle) + down.y * sin(angle))

        func toFrame(_ p: NSPoint) -> NSPoint {
            NSPoint(x: p.x * dir.x + p.y * dir.y, y: p.x * dir.y - p.y * dir.x)
        }
        func toPage(along: Double, across: Double) -> NSPoint {
            NSPoint(x: along * Double(dir.x) + across * Double(dir.y),
                    y: along * Double(dir.y) - across * Double(dir.x))
        }
        func toBox(_ b: Blob) -> NSRect {
            let bx = Double(b.x0 + b.x1 + 1) / (2 * scale)
            let by = Double(b.y0 + b.y1 + 1) / (2 * scale)
            let pageMid = NSPoint(x: topLeft.x + right.x * bx + down.x * by,
                                  y: topLeft.y + right.y * bx + down.y * by)
            let m = toFrame(pageMid)
            let hw = Double(b.width) / (2 * scale), hh = Double(b.height) / (2 * scale)
            return NSRect(x: Double(m.x) - hw, y: Double(m.y) - hh, width: 2 * hw, height: 2 * hh)
        }

        var marks = dots.map(toBox)
        func boxesOf(_ row: [Blob]) -> (bounds: NSRect, boxes: [NSRect]) {
            var boxes = row.map(toBox)
            var bounds = boxes[0]
            for b in boxes.dropFirst() { bounds = bounds.union(b) }
            let reach = 0.5 * bounds.height
            let expanded = bounds.insetBy(dx: -reach, dy: 0)
            for m in marks where expanded.contains(NSPoint(x: m.midX, y: m.midY)) { boxes.append(m) }
            boxes.sort { $0.minX < $1.minX }
            return (bounds, boxes)
        }

        if turned {
            let rowBoxes = rows.map { boxesOf($0).boxes }
            if isUpsideDown(rowBoxes) {
                dir = NSPoint(x: -dir.x, y: -dir.y)
                marks = dots.map(toBox)
            }
        }

        var lines: [PageText.Line] = []
        for row in rows {
            let (bounds, boxes) = boxesOf(row)
            let pad = 0.08 * Double(bounds.height)
            let top = Double(bounds.minY) - pad, bottom = Double(bounds.maxY) + pad
            var line = PageText.Line(frame: 0)
            for box in boxes {
                let bx0 = Double(box.minX), bx1 = Double(box.maxX)
                if let last = line.chars.last {
                    if bx0 <= last.to {
                        line.chars[line.chars.count - 1].to = max(last.to, bx1)
                        continue
                    }
                    if bx0 - last.to > 0.25 * Double(bounds.height) {
                        line.chars.append(PageText.Char(scalar: " ", from: last.to, to: bx0,
                                                        top: top, bottom: bottom, rtl: false))
                    }
                }
                line.chars.append(PageText.Char(scalar: "x", from: bx0, to: bx1, top: top, bottom: bottom, rtl: false))
            }
            line.measure()
            line.order = lines.count
            let middle = toPage(along: (line.from + line.to) / 2, across: line.mid)
            if known.distanceTo(middle) > 0 { lines.append(line) }
        }
        return PageText(lines: lines, directions: [dir], isPicture: true)
    }

    // MARK: Blob detection & orientation

    private static func rootOf(_ parent: inout [Int], _ index: Int) -> Int {
        var i = index
        while parent[i] != i {
            parent[i] = parent[parent[i]]
            i = parent[i]
        }
        return i
    }

    private static func findBlobs(gray: [UInt8], width w: Int, height h: Int, scale: Double) -> [Blob] {
        let reach = max(4, Int(12 * scale))
        let stride = w + 1
        var sums = [UInt32](repeating: 0, count: stride * (h + 1))
        gray.withUnsafeBufferPointer { gPtr in
            sums.withUnsafeMutableBufferPointer { sPtr in
                for y in 0..<h {
                    let rowOff = y * w
                    let prevRow = y * stride
                    let curRow = (y + 1) * stride
                    var sum: UInt32 = 0
                    for x in 0..<w {
                        sum &+= UInt32(gPtr[rowOff + x])
                        sPtr[curRow + x + 1] = sPtr[prevRow + x + 1] &+ sum
                    }
                }
            }
        }

        var runs: [Run] = []
        var parent: [Int] = []
        var above = 0, aboveEnd = 0
        gray.withUnsafeBufferPointer { gPtr in
            sums.withUnsafeBufferPointer { sPtr in
                for y in 0..<h {
                    let rowOff = y * w
                    let start = runs.count
                    let y0 = max(0, y - reach), y1 = min(h, y + reach + 1)
                    let y0Off = y0 * stride, y1Off = y1 * stride
                    let dy = y1 - y0
                    for x in 0..<w {
                        let x0 = max(0, x - reach), x1 = min(w, x + reach + 1)
                        let s = sPtr[y1Off + x1] &- sPtr[y0Off + x1] &- sPtr[y1Off + x0] &+ sPtr[y0Off + x0]
                        let mean = Int(s / UInt32((x1 - x0) * dy))
                        let px = Int(gPtr[rowOff + x])
                        guard mean > 110 ? px < mean - 30 : px > mean + 30 else { continue }
                        if runs.count > start && runs[runs.count - 1].x1 == x - 1 {
                            runs[runs.count - 1].x1 = x
                            continue
                        }
                        runs.append(Run(y: y, x0: x, x1: x))
                        parent.append(parent.count)
                    }
                    var k = above
                    for i in start..<runs.count {
                        let rx0 = runs[i].x0, rx1 = runs[i].x1
                        while k < aboveEnd && runs[k].x1 < rx0 - 1 { k += 1 }
                        var j = k
                        while j < aboveEnd && runs[j].x0 <= rx1 + 1 {
                            parent[rootOf(&parent, i)] = rootOf(&parent, j)
                            j += 1
                        }
                    }
                    above = start
                    aboveEnd = runs.count
                }
            }
        }

        var blobOf = [Int](repeating: -1, count: runs.count)
        var blobs: [Blob] = []
        for i in runs.indices {
            let r = runs[i]
            let root = rootOf(&parent, i)
            var idx = blobOf[root]
            if idx < 0 {
                idx = blobs.count
                blobOf[root] = idx
                blobs.append(Blob(x0: r.x0, y0: r.y, x1: r.x1, y1: r.y, pixels: 0))
            }
            blobs[idx].x0 = min(blobs[idx].x0, r.x0)
            blobs[idx].x1 = max(blobs[idx].x1, r.x1)
            blobs[idx].y1 = max(blobs[idx].y1, r.y)
            blobs[idx].pixels += r.x1 - r.x0 + 1
        }
        return blobs
    }

    private static func linesAreTurned(blobs: [Blob], scale: Double) -> Bool {
        let reach = 20.0 * scale
        var letters = blobs.filter { b in
            let size = Double(max(b.width, b.height)) / scale
            return b.pixels >= 4 && size >= 3 && size <= 60
        }
        guard letters.count <= 20_000, !letters.isEmpty else { return false }
        letters.sort { $0.x0 < $1.x0 }
        let n = letters.count
        var aside = [Double](repeating: reach, count: n)
        var below = [Double](repeating: reach, count: n)
        for i in 0..<n {
            let a = letters[i]
            let limit = Double(a.x1) + reach
            var j = i + 1
            while j < n && Double(letters[j].x0) <= limit {
                let b = letters[j]
                let ox = Double(min(a.x1 + 1, b.x1 + 1) - max(a.x0, b.x0))
                let oy = Double(min(a.y1 + 1, b.y1 + 1) - max(a.y0, b.y0))
                if oy >= 0.5 * Double(min(a.height, b.height)) {
                    let g = max(-ox, 0.0)
                    if g < aside[i] { aside[i] = g }
                    if g < aside[j] { aside[j] = g }
                }
                if ox >= 0.5 * Double(min(a.width, b.width)) {
                    let g = max(-oy, 0.0)
                    if g < below[i] { below[i] = g }
                    if g < below[j] { below[j] = g }
                }
                j += 1
            }
        }
        var across = 0, along = 0
        for i in 0..<n {
            if aside[i] < below[i] { across += 1 }
            if below[i] < aside[i] { along += 1 }
        }
        return along > 2 * across
    }

    private static func isUpsideDown(_ rows: [[NSRect]]) -> Bool {
        var low = 0, high = 0, above = 0, below = 0, starts = 0, ends = 0
        var lineRects: [NSRect] = []
        for row in rows where !row.isEmpty {
            var line = row[0]
            for b in row.dropFirst() { line = line.union(b) }
            lineRects.append(line)
            func isLetter(_ box: NSRect) -> Bool { box.height > 0.35 * line.height }
            let tops = row.filter(isLetter).map { Double($0.minY) }
            let bottoms = row.filter(isLetter).map { Double($0.maxY) }
            let top = PageText.median(tops), bottom = PageText.median(bottoms)
            let out = 0.15 * (bottom - top)
            var read = -Double.greatestFiniteMagnitude
            for (i, box) in row.enumerated() {
                if isLetter(box) {
                    let up = Double(box.minY) < top - out
                    let down = Double(box.maxY) > bottom + out
                    if up && !down { above += 1 }
                    if down && !up { below += 1 }
                } else if Double(box.minX) >= read && (i + 1 == row.count || row[i + 1].minX >= box.maxX) {
                    if Double(box.midY) > bottom - 2 * out { low += 1 }
                    if Double(box.midY) < top + 2 * out { high += 1 }
                }
                read = max(read, Double(box.maxX))
            }
        }
        lineRects.sort { $0.minY < $1.minY }
        for i in lineRects.indices {
            let h = lineRects[i].height
            var j = i + 1
            while j < lineRects.count && lineRects[j].minY < lineRects[i].minY + 3 * h {
                if lineRects[j].minY >= lineRects[i].minY + 0.6 * h {
                    let s = abs(lineRects[j].minX - lineRects[i].minX) < 0.15 * h
                    let e = abs(lineRects[j].maxX - lineRects[i].maxX) < 0.15 * h
                    if s && !e { starts += 1 }
                    if e && !s { ends += 1 }
                }
                j += 1
            }
        }
        func lean(_ a: Int, _ b: Int) -> Double { Double(a - b) / Double(a + b + 3) }
        return 2.5 * lean(low, high) + lean(above, below) + lean(starts, ends) < 0
    }
}
