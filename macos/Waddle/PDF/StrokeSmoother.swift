import Foundation

/// Smooths and simplifies a pen stroke, matching Linux's StrokeSmoother (see docs/shared-spec.md).
/// Points are resampled evenly along a centripetal Catmull-Rom curve in screen pixels so smoothing
/// does not depend on pen speed, blurred over ~3 screen pixels without shrinking small letters,
/// endpoints are preserved, and redundant points are dropped before storing in `/InkList`.
enum StrokeSmoother {
    private static let sigma: Double = 3.0       // Gaussian blur sigma along the line, in screen pixels
    private static let maxStep: Double = 1.0     // max points between samples, so curves hold up when zoomed in
    private static let samePoint: Double = 1e-6
    static let dotLength: CGFloat = 0.1

    private struct Vec {
        var x: Double
        var y: Double

        init(x: Double, y: Double) {
            self.x = x
            self.y = y
        }

        init(_ p: NSPoint) {
            self.x = Double(p.x)
            self.y = Double(p.y)
        }

        var point: NSPoint { NSPoint(x: x, y: y) }
        var length: Double { hypot(x, y) }

        static func + (lhs: Vec, rhs: Vec) -> Vec { Vec(x: lhs.x + rhs.x, y: lhs.y + rhs.y) }
        static func - (lhs: Vec, rhs: Vec) -> Vec { Vec(x: lhs.x - rhs.x, y: lhs.y - rhs.y) }
        static func * (lhs: Vec, rhs: Double) -> Vec { Vec(x: lhs.x * rhs, y: lhs.y * rhs) }
        static func dot(_ a: Vec, _ b: Vec) -> Double { a.x * b.x + a.y * b.y }
    }

    /// Returns the smoothed line through `input` (in PDF page points). Both endpoints stay where
    /// the pen was, and adding a point only changes the tail so the stroke can be shown live.
    /// `pixel` is the size of one screen pixel in page points (`1 / scaleFactor`).
    static func smooth(_ input: [NSPoint], pixel: CGFloat) -> [NSPoint] {
        var pts: [Vec] = []
        pts.reserveCapacity(input.count)
        for p in input {
            let v = Vec(p)
            if let last = pts.last, (v - last).length <= samePoint { continue }
            pts.append(v)
        }
        guard pts.count >= 3 else { return pts.map(\.point) }

        // Even spacing first, or the blur would depend on how fast the pen moved.
        let px = max(Double(pixel), samePoint)
        let step = min(px, maxStep)
        let even = resample(pts, step: step)

        // A plain blur shrinks small letters. What a second blur takes away is about what the
        // first one took too much, so that goes back in.
        let blurSigma = sigma * px / step
        let once = blur(even, sigma: blurSigma)
        let twice = blur(once, sigma: blurSigma)
        var out: [NSPoint] = []
        out.reserveCapacity(once.count)
        for i in 0..<once.count {
            out.append((once[i] * 2 - twice[i]).point)
        }
        // Mirroring preserves both ends mathematically; snap them to avoid floating-point drift.
        out[0] = pts[0].point
        out[out.count - 1] = pts[pts.count - 1].point
        return out
    }

    /// Drops points within `tolerance` of the line without them (Douglas-Peucker).
    static func simplify(_ points: [NSPoint], tolerance: CGFloat) -> [NSPoint] {
        guard points.count >= 3 else { return points }
        let tol = Double(tolerance)
        var keep = [Bool](repeating: false, count: points.count)
        keep[0] = true
        keep[points.count - 1] = true
        var todo: [(Int, Int)] = [(0, points.count - 1)]
        while let (from, to) = todo.popLast() {
            let a = Vec(points[from])
            let ab = Vec(points[to]) - a
            let length2 = Vec.dot(ab, ab)
            var farthest = tol
            var at = -1
            if from + 1 < to {
                for i in (from + 1)..<to {
                    let offset = Vec(points[i]) - a
                    let f = length2 > 0 ? min(max(Vec.dot(offset, ab) / length2, 0), 1) : 0
                    let d = (offset - ab * f).length
                    if d > farthest {
                        farthest = d
                        at = i
                    }
                }
            }
            if at < 0 { continue }
            keep[at] = true
            todo.append((from, at))
            todo.append((at, to))
        }
        var out: [NSPoint] = []
        out.reserveCapacity(points.count)
        for i in 0..<points.count where keep[i] { out.append(points[i]) }
        return out
    }

    /// First index where `before` and `after` differ, for narrow dirty-rect invalidation.
    static func firstDifference(between before: [NSPoint], and after: [NSPoint]) -> Int {
        let limit = min(before.count, after.count)
        var i = 0
        while i < limit {
            if abs(before[i].x - after[i].x) + abs(before[i].y - after[i].y) >= samePoint { break }
            i += 1
        }
        return i
    }

    private static func resample(_ points: [Vec], step: Double) -> [Vec] {
        var even = [points[0]]
        var left = step
        for i in 0..<(points.count - 1) {
            let b = points[i], c = points[i + 1]
            let a = i > 0 ? points[i - 1] : b * 2 - c
            let d = i + 2 < points.count ? points[i + 2] : c * 2 - b
            let pieces = max(1, Int(ceil((c - b).length / step * 2)))
            var from = b
            for k in 1...pieces {
                let to = k == pieces ? c : onSpline(a, b, c, d, fraction: Double(k) / Double(pieces))
                let length = (to - from).length
                var at = left
                if length > 0 {
                    while at <= length {
                        even.append(from + (to - from) * (at / length))
                        at += step
                    }
                }
                left = at - length
                from = to
            }
        }
        if (points[points.count - 1] - even[even.count - 1]).length > step / 2 {
            even.append(points[points.count - 1])
        } else {
            even[even.count - 1] = points[points.count - 1]
        }
        return even
    }

    // Centripetal Catmull-Rom from b to c: no loops or overshoot on unevenly spaced points.
    private static func onSpline(_ a: Vec, _ b: Vec, _ c: Vec, _ d: Vec, fraction f: Double) -> Vec {
        let t1 = sqrt((b - a).length)
        let t2 = t1 + sqrt((c - b).length)
        let t3 = t2 + sqrt((d - c).length)
        let t = t1 + (t2 - t1) * f
        func mix(_ p: Vec, _ q: Vec, _ from: Double, _ to: Double) -> Vec {
            to - from < 1e-9 ? p : p + (q - p) * ((t - from) / (to - from))
        }
        let ab = mix(a, b, 0, t1)
        let bc = mix(b, c, t1, t2)
        let cd = mix(c, d, t2, t3)
        return mix(mix(ab, bc, 0, t2), mix(bc, cd, t1, t3), t1, t2)
    }

    // Gaussian blur over evenly spaced points, mirrored through both ends to keep them fixed.
    private static func blur(_ points: [Vec], sigma: Double) -> [Vec] {
        let reach = Int(ceil(3 * sigma))
        var weights = [Double](repeating: 0, count: reach + 1)
        weights[0] = 1.0
        var total = 1.0
        if reach >= 1 {
            let denom = 2 * sigma * sigma
            for k in 1...reach {
                let w = exp(-Double(k * k) / denom)
                weights[k] = w
                total += 2 * w
            }
        }
        let invTotal = 1.0 / total
        let last = points.count - 1
        func sample(_ i: Int) -> Vec {
            if i < 0 { return points[0] * 2 - points[min(-i, last)] }
            if i > last { return points[last] * 2 - points[max(2 * last - i, 0)] }
            return points[i]
        }
        var out: [Vec] = []
        out.reserveCapacity(points.count)
        for i in 0...last {
            var sum = points[i] * weights[0]
            if reach >= 1 {
                for k in 1...reach {
                    sum = sum + (sample(i - k) + sample(i + k)) * weights[k]
                }
            }
            out.append(sum * invTotal)
        }
        return out
    }
}
