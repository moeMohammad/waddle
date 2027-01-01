import Foundation

/// Minimal PDF value representation used when inspecting `/Encrypt`, trailer, and stream dictionaries.
nonisolated enum PDFValue: Sendable {
    case name(String)
    case int(Int64)
    case bool(Bool)
    case string(Data)
    case indirectRef(Int, Int)
    case array([PDFValue])
    case dict([String: PDFValue])
    case other

    var nameValue: String? { if case .name(let s) = self { s } else { nil } }
    var intValue: Int64? { if case .int(let n) = self { n } else { nil } }
    var boolValue: Bool? { if case .bool(let b) = self { b } else { nil } }
    var stringValue: Data? { if case .string(let d) = self { d } else { nil } }
    var arrayValue: [PDFValue]? { if case .array(let a) = self { a } else { nil } }
    var dictValue: [String: PDFValue]? { if case .dict(let d) = self { d } else { nil } }
}

/// Binary PDF tokenizer and parser supporting classic `xref` tables, dictionaries, arrays,
/// literal/hex strings, indirect references, and active `/Encrypt` dictionary lookup.
nonisolated struct PDFScanner {
    struct DictEntry {
        let key: String
        let value: PDFValue
        let valueRange: Range<Int>
    }

    struct XRefEntry {
        let offset: Int
        let gen: Int
    }

    struct FoundEncryptDict: Sendable {
        let entries: [String: PDFValue]
        let rawSlice: Data
        let hasIndirectRef: Bool
    }

    let data: Data
    let base: Int
    let count: Int
    var pos: Int

    init(data: Data, pos: Int = 0) {
        self.data = data
        self.base = data.startIndex
        self.count = data.count
        self.pos = pos
    }

    @inline(__always) func peek(_ offset: Int = 0) -> UInt8? {
        let idx = pos + offset
        return idx >= 0 && idx < count ? data[base + idx] : nil
    }

    private static func isWhitespace(_ b: UInt8) -> Bool {
        b == 0x00 || b == 0x09 || b == 0x0A || b == 0x0C || b == 0x0D || b == 0x20
    }

    private static func isDelimiter(_ b: UInt8) -> Bool {
        b == 0x28 || b == 0x29 || b == 0x3C || b == 0x3E || b == 0x5B || b == 0x5D
            || b == 0x7B || b == 0x7D || b == 0x2F || b == 0x25
    }

    private static func isRegular(_ b: UInt8) -> Bool { !isWhitespace(b) && !isDelimiter(b) }

    mutating func skipWhitespaceAndComments() {
        while pos < count {
            let b = data[base + pos]
            if Self.isWhitespace(b) {
                pos += 1
            } else if b == 0x25 { // '%'
                pos += 1
                while pos < count && data[base + pos] != 0x0A && data[base + pos] != 0x0D { pos += 1 }
            } else {
                break
            }
        }
    }

    mutating func consumeKeyword(_ keyword: String) -> Bool {
        let bytes = Array(keyword.utf8)
        guard pos + bytes.count <= count else { return false }
        for i in 0..<bytes.count where data[base + pos + i] != bytes[i] { return false }
        if let after = peek(bytes.count), Self.isRegular(after) { return false }
        pos += bytes.count
        return true
    }

    mutating func readUnsignedInt() -> Int? {
        skipWhitespaceAndComments()
        let start = pos
        var value = 0
        while pos < count {
            let b = data[base + pos]
            guard b >= 0x30 && b <= 0x39 else { break }
            let (mul, ov1) = value.multipliedReportingOverflow(by: 10)
            let (add, ov2) = mul.addingReportingOverflow(Int(b - 0x30))
            guard !ov1 && !ov2 else { pos = start; return nil }
            value = add
            pos += 1
        }
        guard pos > start else { return nil }
        if let next = peek(0), Self.isRegular(next) { pos = start; return nil }
        return value
    }

    mutating func readName() -> String? {
        skipWhitespaceAndComments()
        guard peek(0) == 0x2F else { return nil } // '/'
        pos += 1
        var bytes: [UInt8] = []
        while pos < count {
            let b = data[base + pos]
            guard Self.isRegular(b) else { break }
            if b == 0x23, let h1 = hexNibble(peek(1)), let h2 = hexNibble(peek(2)) {
                bytes.append((h1 << 4) | h2)
                pos += 3
            } else {
                bytes.append(b)
                pos += 1
            }
        }
        return String(decoding: bytes, as: UTF8.self)
    }

    mutating func parseIndirectHeader() -> (objNum: Int, genNum: Int)? {
        let saved = pos
        skipWhitespaceAndComments()
        guard let objNum = readUnsignedInt(), let genNum = readUnsignedInt() else {
            pos = saved
            return nil
        }
        skipWhitespaceAndComments()
        guard consumeKeyword("obj") else {
            pos = saved
            return nil
        }
        return (objNum, genNum)
    }

    mutating func parseDictWithEntries(
        collectStrings: inout [(Range<Int>, Data)]
    ) -> (entries: [DictEntry], dictRange: Range<Int>, hasIndirectRef: Bool)? {
        skipWhitespaceAndComments()
        let start = pos
        guard peek(0) == 0x3C && peek(1) == 0x3C else { return nil }
        pos += 2
        var entries: [DictEntry] = []
        var hasIndirectRef = false

        while true {
            skipWhitespaceAndComments()
            if peek(0) == 0x3E && peek(1) == 0x3E {
                pos += 2
                return (entries, start..<pos, hasIndirectRef)
            }
            guard let key = readName(),
                  let parsed = parseValue(collectStrings: &collectStrings, foundIndirectRef: &hasIndirectRef) else {
                return nil
            }
            entries.append(DictEntry(key: key, value: parsed.value, valueRange: parsed.range))
        }
    }

    mutating func parseDictWithEntries() -> (entries: [DictEntry], dictRange: Range<Int>, hasIndirectRef: Bool)? {
        var unused: [(Range<Int>, Data)] = []
        return parseDictWithEntries(collectStrings: &unused)
    }

    mutating func parseValue(
        collectStrings: inout [(Range<Int>, Data)],
        foundIndirectRef: inout Bool
    ) -> (value: PDFValue, range: Range<Int>)? {
        skipWhitespaceAndComments()
        guard let b = peek(0) else { return nil }
        let start = pos

        if b == 0x3C && peek(1) == 0x3C {
            pos += 2
            var dict: [String: PDFValue] = [:]
            while true {
                skipWhitespaceAndComments()
                if peek(0) == 0x3E && peek(1) == 0x3E {
                    pos += 2
                    return (.dict(dict), start..<pos)
                }
                guard let key = readName(),
                      let val = parseValue(collectStrings: &collectStrings, foundIndirectRef: &foundIndirectRef) else {
                    return nil
                }
                dict[key] = val.value
            }
        }
        if b == 0x5B {
            pos += 1
            var items: [PDFValue] = []
            while true {
                skipWhitespaceAndComments()
                if peek(0) == 0x5D {
                    pos += 1
                    return (.array(items), start..<pos)
                }
                guard let val = parseValue(collectStrings: &collectStrings, foundIndirectRef: &foundIndirectRef) else {
                    return nil
                }
                items.append(val.value)
            }
        }
        if b == 0x28 {
            guard let bytes = readLiteralString() else { return nil }
            let range = start..<pos
            collectStrings.append((range, bytes))
            return (.string(bytes), range)
        }
        if b == 0x3C {
            guard let bytes = readHexString() else { return nil }
            let range = start..<pos
            collectStrings.append((range, bytes))
            return (.string(bytes), range)
        }
        if b == 0x2F {
            guard let name = readName() else { return nil }
            return (.name(name), start..<pos)
        }

        let tokStart = pos
        while pos < count && Self.isRegular(data[base + pos]) { pos += 1 }
        guard pos > tokStart else { return nil }
        let token = String(decoding: data[(base + tokStart)..<(base + pos)], as: UTF8.self)

        if token == "true" { return (.bool(true), start..<pos) }
        if token == "false" { return (.bool(false), start..<pos) }
        if let intVal = Int64(token) {
            if intVal >= 0 && !token.hasPrefix("+") && !token.hasPrefix("-") {
                let afterFirst = pos
                if let gen = readUnsignedInt() {
                    skipWhitespaceAndComments()
                    if consumeKeyword("R") {
                        foundIndirectRef = true
                        return (.indirectRef(Int(intVal), gen), start..<pos)
                    }
                }
                pos = afterFirst
            }
            return (.int(intVal), start..<pos)
        }
        return (.other, start..<pos)
    }

    mutating func parseClassicXRefTable() -> [Int: XRefEntry]? {
        var entries: [Int: XRefEntry] = [:]
        while true {
            skipWhitespaceAndComments()
            let saved = pos
            guard let startNum = readUnsignedInt(), let count = readUnsignedInt() else {
                pos = saved
                break
            }
            for i in 0..<count {
                skipWhitespaceAndComments()
                guard let offset = readUnsignedInt(), let gen = readUnsignedInt() else { return nil }
                skipWhitespaceAndComments()
                guard let flag = peek(0) else { return nil }
                pos += 1
                if flag == UInt8(ascii: "n") {
                    entries[startNum + i] = XRefEntry(offset: offset, gen: gen)
                } else if flag != UInt8(ascii: "f") {
                    return nil
                }
            }
        }
        return entries
    }

    private mutating func readLiteralString() -> Data? {
        guard peek(0) == 0x28 else { return nil }
        pos += 1
        var depth = 1
        var out = Data()
        while pos < count {
            let b = data[base + pos]
            pos += 1
            if b == 0x5C {
                guard pos < count else { return nil }
                let esc = data[base + pos]
                pos += 1
                switch esc {
                case 0x6E: out.append(0x0A)
                case 0x72: out.append(0x0D)
                case 0x74: out.append(0x09)
                case 0x62: out.append(0x08)
                case 0x66: out.append(0x0C)
                case 0x28, 0x29, 0x5C: out.append(esc)
                case 0x0D: if peek(0) == 0x0A { pos += 1 }
                case 0x0A: break
                case 0x30...0x37:
                    var val = Int(esc - 0x30)
                    for _ in 0..<2 {
                        if let next = peek(0), next >= 0x30 && next <= 0x37 {
                            val = val * 8 + Int(next - 0x30)
                            pos += 1
                        } else {
                            break
                        }
                    }
                    out.append(UInt8(val & 0xFF))
                default: out.append(esc)
                }
            } else if b == 0x28 {
                depth += 1
                out.append(b)
            } else if b == 0x29 {
                depth -= 1
                if depth == 0 { return out }
                out.append(b)
            } else if b == 0x0D {
                if peek(0) == 0x0A { pos += 1 }
                out.append(0x0A)
            } else {
                out.append(b)
            }
        }
        return nil
    }

    private mutating func readHexString() -> Data? {
        guard peek(0) == 0x3C else { return nil }
        pos += 1
        var out = Data()
        var high: UInt8?
        while pos < count {
            let b = data[base + pos]
            pos += 1
            if b == 0x3E {
                if let h = high { out.append(h << 4) }
                return out
            }
            if Self.isWhitespace(b) { continue }
            guard let nibble = hexNibble(b) else { return nil }
            if let h = high {
                out.append((h << 4) | nibble)
                high = nil
            } else {
                high = nibble
            }
        }
        return nil
    }

    private func hexNibble(_ b: UInt8?) -> UInt8? {
        guard let b else { return nil }
        switch b {
        case 0x30...0x39: return b - 0x30
        case 0x41...0x46: return b - 0x41 + 10
        case 0x61...0x66: return b - 0x61 + 10
        default: return nil
        }
    }

    // MARK: - Active /Encrypt lookup (classic trailer or XRef stream)

    static func lastStartXRefOffset(in data: Data) -> Int? {
        let marker = Data("startxref".utf8)
        let searchStart = max(0, data.count - 4096)
        let tailRange = (data.startIndex + searchStart)..<data.endIndex
        guard let range = data.range(of: marker, options: .backwards, in: tailRange)
                ?? data.range(of: marker, options: .backwards) else { return nil }
        var scanner = PDFScanner(data: data, pos: range.upperBound - data.startIndex)
        scanner.skipWhitespaceAndComments()
        return scanner.readUnsignedInt()
    }

    static func slice(_ data: Data, _ range: Range<Int>) -> Data {
        data[(data.startIndex + range.lowerBound)..<(data.startIndex + range.upperBound)]
    }

    static func parseEncryptObject(in data: Data, at offset: Int, objNum: Int, genNum: Int) -> FoundEncryptDict? {
        guard offset >= 0, offset < data.count else { return nil }
        var scanner = PDFScanner(data: data, pos: offset)
        scanner.skipWhitespaceAndComments()
        guard let header = scanner.parseIndirectHeader(),
              header.objNum == objNum, header.genNum == genNum,
              let parsed = scanner.parseDictWithEntries() else { return nil }
        scanner.skipWhitespaceAndComments()
        guard scanner.consumeKeyword("endobj") else { return nil }
        let dict = Dictionary(parsed.entries.map { ($0.key, $0.value) }, uniquingKeysWith: { _, latest in latest })
        return FoundEncryptDict(entries: dict, rawSlice: slice(data, parsed.dictRange), hasIndirectRef: parsed.hasIndirectRef)
    }
}
