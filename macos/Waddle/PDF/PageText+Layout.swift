import AppKit

/// Spatial line joining, column ordering, topological reading-order sorting and column bounds.
/// Matches Linux `PageText::arrange()`.
extension PageText {
    mutating func arrange() {
        joinPieces()
        if lines.count <= Self.maxSorted {
            if isPicture { followColumns() }
            sortLines()
            findColumns()
        }
    }

    private mutating func joinPieces() {
        let n = lines.count
        guard n > 1 else { return }
        let down = (0..<n).sorted { a, b in
            let x = lines[a], y = lines[b]
            return (x.frame, x.mid, a) < (y.frame, y.mid, b)
        }
        var next = [Int](repeating: -1, count: n)
        var previous = [Int](repeating: -1, count: n)

        var ups = 0
        for i in 1..<n where lines[i - 1].mid - lines[i].mid > 0.5 * lines[i].height { ups += 1 }
        let scrambled = n > 8 && ups * 4 > n && !isPicture

        func isEdge(_ line: Line, x: Double, side: KeyPath<Line, Double>) -> Bool {
            var count = 0
            for other in lines {
                let apart = abs(other.mid - line.mid)
                if other.frame == line.frame && apart > 0.5 * line.height && apart < 4 * line.height
                    && abs(other[keyPath: side] - x) < 0.05 * line.height {
                    count += 1
                    if count >= (scrambled ? 3 : 1) { return true }
                }
            }
            return false
        }

        func consider(_ a: Int, _ b: Int) {
            let x = lines[a], y = lines[b]
            let em = min(x.height, y.height), gap = y.from - x.to
            if x.rtl != y.rtl || y.from <= x.from || gap < -0.3 * em || gap > (scrambled ? 1.5 : 0.7) * em { return }
            if gap > 0.25 * em && isEdge(x, x: x.to, side: \.to) && isEdge(y, x: y.from, side: \.from) { return }
            if next[a] < 0 || y.from < lines[next[a]].from { next[a] = b }
        }

        for i in 0..<n {
            let a = lines[down[i]]
            for j in (i + 1)..<n {
                let b = lines[down[j]]
                if b.frame != a.frame || b.mid - a.mid >= 0.4 * a.height { break }
                if !Self.sameRow(a, b) { continue }
                consider(down[i], down[j])
                consider(down[j], down[i])
            }
        }
        for i in 0..<n where next[i] >= 0 {
            let target = next[i]
            let p = previous[target]
            if p >= 0 && lines[p].to > lines[i].to {
                next[i] = -1
            } else {
                if p >= 0 { next[p] = -1 }
                previous[target] = i
            }
        }
        var joined: [Line] = []
        joined.reserveCapacity(n)
        for i in 0..<n where previous[i] < 0 {
            var chain: [Int] = []
            var k = i
            while k >= 0 { chain.append(k); k = next[k] }
            if chain.count == 1 {
                joined.append(lines[i])
                continue
            }
            if lines[i].rtl { chain.reverse() }
            var line = lines[chain[0]]
            for idx in 1..<chain.count {
                let piece = lines[chain[idx]]
                let before = lines[chain[idx - 1]]
                let from = min(before.to, piece.to), to = max(before.from, piece.from)
                if to - from > 0.15 * min(before.height, piece.height),
                   line.chars.last?.isSpace == false, piece.chars.first?.isSpace == false {
                    line.chars.append(Char(scalar: " ", from: from, to: to,
                                           top: piece.top, bottom: piece.bottom, rtl: piece.rtl))
                }
                line.chars.append(contentsOf: piece.chars)
                line.order = min(line.order, piece.order)
            }
            line.measure()
            joined.append(line)
        }
        lines = joined
    }

    private mutating func followColumns() {
        var rest = lines.sorted { $0.mid < $1.mid }
        var order = 0
        lines.removeAll(keepingCapacity: true)
        func free(_ line: Line) -> Bool {
            for above in rest {
                if above.mid >= line.mid { return true }
                if !Self.sameRow(above, line) && Self.overlap(above.from, above.to, line.from, line.to) > 0 {
                    return false
                }
            }
            return true
        }
        while !rest.isEmpty {
            var best = -1
            if let last = lines.last {
                for i in rest.indices where Self.overlap(last.from, last.to, rest[i].from, rest[i].to) > 0 && free(rest[i]) {
                    best = i
                    break
                }
            }
            if best < 0 {
                for i in rest.indices where free(rest[i]) {
                    best = i
                    for j in (i + 1)..<rest.count where Self.sameRow(rest[i], rest[j]) && rest[j].from < rest[best].from {
                        best = j
                    }
                    break
                }
            }
            var line = rest.remove(at: max(best, 0))
            line.order = order
            order += 1
            lines.append(line)
        }
    }

    private mutating func sortLines() {
        let n = lines.count
        guard n > 1 else { return }
        var after = [[Int]](repeating: [], count: n)
        var waits = [Int](repeating: 0, count: n)

        func isBefore(_ a: Line, _ b: Line) -> Bool {
            if Self.sameRow(a, b) {
                if a.rtl != b.rtl { return false }
                let gap = a.rtl ? a.from - b.to : b.from - a.to
                let em = min(a.height, b.height)
                return gap > -0.3 * em && gap < 1.2 * em && (a.rtl ? b.from < a.from : a.from < b.from)
            }
            return a.mid < b.mid && a.bottom - b.top < 0.5 * min(a.height, b.height)
                && Self.overlap(a.from, a.to, b.from, b.to) > 0.25 * min(a.width, b.width)
        }

        for i in 0..<n {
            for j in (i + 1)..<n {
                let a = lines[i], b = lines[j]
                if a.frame != b.frame { continue }
                let first = isBefore(a, b)
                if !first && !isBefore(b, a) { continue }
                let u = first ? i : j, v = first ? j : i
                after[u].append(v)
                waits[v] += 1
            }
        }

        var heap: [(order: Int, index: Int)] = []
        func push(_ entry: (order: Int, index: Int)) {
            heap.append(entry)
            var idx = heap.count - 1
            while idx > 0 {
                let parent = (idx - 1) / 2
                if heap[parent].order <= heap[idx].order { break }
                heap.swapAt(parent, idx)
                idx = parent
            }
        }
        func pop() -> Int {
            let top = heap[0].index
            if heap.count == 1 { heap.removeLast(); return top }
            heap[0] = heap.removeLast()
            var idx = 0
            while true {
                let l = idx * 2 + 1, r = l + 1
                var s = idx
                if l < heap.count && heap[l].order < heap[s].order { s = l }
                if r < heap.count && heap[r].order < heap[s].order { s = r }
                if s == idx { break }
                heap.swapAt(idx, s)
                idx = s
            }
            return top
        }

        let byOrder = (0..<n).sorted { lines[$0].order < lines[$1].order }
        for i in 0..<n where waits[i] == 0 { push((lines[i].order, i)) }
        var done = [Bool](repeating: false, count: n)
        var sorted: [Line] = []
        sorted.reserveCapacity(n)
        var oldest = 0
        while sorted.count < n {
            let i: Int
            if !heap.isEmpty {
                i = pop()
            } else {
                while done[byOrder[oldest]] { oldest += 1 }
                i = byOrder[oldest]
            }
            if done[i] { continue }
            done[i] = true
            sorted.append(lines[i])
            for j in after[i] {
                waits[j] -= 1
                if waits[j] == 0 { push((lines[j].order, j)) }
            }
        }
        lines = sorted
    }

    private mutating func findColumns() {
        for i in lines.indices {
            let line = lines[i]
            var left = line.from, right = line.to
            var leftEnd = -Double.greatestFiniteMagnitude
            var rightEnd = Double.greatestFiniteMagnitude
            for j in lines.indices where j != i {
                let other = lines[j]
                if other.frame != line.frame { continue }
                let apart = abs(other.mid - line.mid)
                if apart < 0.4 * (other.height + line.height) {
                    let gap = 0.3 * line.height
                    if other.from >= line.to { rightEnd = min(rightEnd, other.from - gap) }
                    else if other.to <= line.from { leftEnd = max(leftEnd, other.to + gap) }
                } else if apart < 2.5 * max(other.height, line.height)
                    && Self.overlap(other.from, other.to, line.from, line.to) > 0.3 * min(other.width, line.width) {
                    left = min(left, other.from)
                    right = max(right, other.to)
                }
            }
            lines[i].left = min(line.from, max(left, leftEnd))
            lines[i].right = max(line.to, min(right, rightEnd))
        }
    }
}
