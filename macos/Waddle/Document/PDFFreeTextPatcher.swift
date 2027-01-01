import Foundation
import PDFKit

/// Ensures saved `/FreeText` annotations keep their exact `/DA` (`/Helv`, `/TiRo`, `/Cour`), `/DS`,
/// and `/RC` entries across macOS versions. On macOS 26, PDFKit overwrites `/DA` from `annotation.font`
/// (mapping `Times-Roman` to `/Helvetica`) and drops `/RC` and `/DS` on save; patching PDFKit's classic
/// xref output preserves spec-compliant rich text and fonts without relying on PDFKit's serializer.
enum PDFFreeTextPatcher {
    nonisolated struct Patch: Sendable {
        let pageIndex: Int
        let rect: NSRect
        let contents: String
        let da: String
        let ds: String?
        let rc: String?
    }

    static func hasFreeText(in pdf: PDFDocument) -> Bool {
        for i in 0..<pdf.pageCount {
            guard let page = pdf.page(at: i) else { continue }
            if page.annotations.contains(where: { AnnotationFactory.subtype($0) == "FreeText" }) { return true }
        }
        return false
    }

    static func dataRepresentation(of pdf: PDFDocument) -> Data? {
        guard let raw = pdf.dataRepresentation() else { return nil }
        return patch(pdfKitData: raw, for: pdf)
    }

    static func write(_ pdf: PDFDocument, to url: URL) -> Bool {
        guard let data = dataRepresentation(of: pdf) else { return false }
        do {
            try data.write(to: url, options: .atomic)
            return true
        } catch {
            return false
        }
    }

    static func patch(pdfKitData: Data, for pdf: PDFDocument) -> Data {
        let patches = collectPatches(from: pdf)
        guard !patches.isEmpty else { return pdfKitData }
        return apply(patches, to: pdfKitData)
    }

    private static func collectPatches(from pdf: PDFDocument) -> [Patch] {
        var result: [Patch] = []
        for i in 0..<pdf.pageCount {
            guard let page = pdf.page(at: i) else { continue }
            FreeTextAnnotation.hydrate(page: page)
            for a in page.annotations where AnnotationFactory.subtype(a) == "FreeText" {
                let snap = AnnotationFactory.snapshot(of: a)
                let da = (snap.preserveOriginalRich ? snap.rawDA : nil) ?? snap.style.defaultAppearanceString
                let ds = snap.preserveOriginalRich ? snap.rawDS : (snap.richText.isFormatted ? snap.style.defaultStyleString : nil)
                let rc = snap.preserveOriginalRich ? snap.rawRC : (snap.richText.isFormatted ? snap.richText.xhtml(style: snap.style) : nil)
                result.append(Patch(pageIndex: i, rect: a.bounds, contents: a.contents ?? "", da: da, ds: ds, rc: rc))
            }
        }
        return result
    }

    /// Patches matched `/FreeText` annotation dictionaries in an unencrypted classic-xref PDF.
    /// Returns `data` unchanged if encrypted, non-classic, or if patching cannot parse the output.
    nonisolated static func apply(_ patches: [Patch], to data: Data) -> Data {
        guard !patches.isEmpty, let parsed = PDFClassicReencryptor.parseClassicPDF(data) else { return data }
        if parsed.trailerEntries.contains(where: { $0.key == "Encrypt" }) { return data }

        guard let rootRef = parsed.trailerEntries.first(where: { $0.key == "Root" })?.value,
              case .indirectRef(let rootObj, _) = rootRef,
              let rootDict = readDict(in: data, objNum: rootObj, objects: parsed.objects),
              case .indirectRef(let pagesObj, _) = rootDict.first(where: { $0.key == "Pages" })?.value else {
            return data
        }

        var pageObjNums: [Int] = []
        var visitedPages: Set<Int> = []
        collectPageObjects(pagesObj, in: data, objects: parsed.objects, visited: &visitedPages, out: &pageObjNums)
        guard !pageObjNums.isEmpty else { return data }

        var patchesByPage: [Int: [Patch]] = [:]
        for p in patches { patchesByPage[p.pageIndex, default: []].append(p) }

        var patchedObjects: [Int: Data] = [:]
        for (pageIndex, pagePatches) in patchesByPage {
            guard pageIndex >= 0, pageIndex < pageObjNums.count else { continue }
            let annotNums = freeTextAnnotObjects(onPageObj: pageObjNums[pageIndex], in: data, objects: parsed.objects)
            guard !annotNums.isEmpty else { continue }

            var candidates: [(objNum: Int, gen: Int, entries: [PDFScanner.DictEntry], rect: NSRect?, contents: String)] = []
            for objNum in annotNums {
                guard let entry = parsed.objects[objNum],
                      let entries = readDict(in: data, objNum: objNum, objects: parsed.objects) else { continue }
                let rect = entries.first(where: { $0.key == "Rect" }).flatMap { parseRect(in: data, range: $0.valueRange) }
                let contents = entries.first(where: { $0.key == "Contents" })?.value.stringValue.map(decodePDFString) ?? ""
                candidates.append((objNum, entry.gen, entries, rect, contents))
            }

            var used: Set<Int> = []
            for (idx, patch) in pagePatches.enumerated() {
                let matchedIdx = matchCandidate(for: patch, in: candidates, excluding: used)
                    ?? (candidates.count == pagePatches.count && !used.contains(idx) ? idx : nil)
                guard let m = matchedIdx else { continue }
                used.insert(m)
                let c = candidates[m]
                patchedObjects[c.objNum] = buildPatchedObject(
                    objNum: c.objNum, genNum: c.gen, entries: c.entries, source: data, patch: patch
                )
            }
        }

        guard !patchedObjects.isEmpty,
              let rebuilt = rebuildClassicPDF(source: data, parsed: parsed, patchedObjects: patchedObjects) else {
            return data
        }
        return rebuilt
    }

    // MARK: Object matching & rewriting

    private nonisolated static func matchCandidate(
        for patch: Patch,
        in candidates: [(objNum: Int, gen: Int, entries: [PDFScanner.DictEntry], rect: NSRect?, contents: String)],
        excluding used: Set<Int>
    ) -> Int? {
        let normPatch = normalizeLineEndings(patch.contents)
        for (i, c) in candidates.enumerated() where !used.contains(i) {
            if rectsNear(c.rect, patch.rect), normalizeLineEndings(c.contents) == normPatch { return i }
        }
        for (i, c) in candidates.enumerated() where !used.contains(i) {
            if rectsNear(c.rect, patch.rect) { return i }
        }
        return nil
    }

    private nonisolated static func rectsNear(_ a: NSRect?, _ b: NSRect) -> Bool {
        guard let a else { return false }
        return abs(a.minX - b.minX) < 1 && abs(a.minY - b.minY) < 1
            && abs(a.width - b.width) < 1 && abs(a.height - b.height) < 1
    }

    private nonisolated static func normalizeLineEndings(_ s: String) -> String {
        s.replacingOccurrences(of: "\r\n", with: "\n").replacingOccurrences(of: "\r", with: "\n")
    }

    private nonisolated static func buildPatchedObject(
        objNum: Int, genNum: Int, entries: [PDFScanner.DictEntry], source: Data, patch: Patch
    ) -> Data {
        var out = Data("\(objNum) \(genNum) obj\n<<".utf8)
        for entry in entries where entry.key != "DA" && entry.key != "DS" && entry.key != "RC" {
            out.append(Data(" /\(entry.key) ".utf8))
            out.append(PDFScanner.slice(source, entry.valueRange))
        }
        out.append(Data(" /DA ".utf8))
        out.append(pdfTextString(patch.da))
        if let ds = patch.ds {
            out.append(Data(" /DS ".utf8))
            out.append(pdfTextString(ds))
        }
        if let rc = patch.rc {
            out.append(Data(" /RC ".utf8))
            out.append(pdfTextString(rc))
        }
        out.append(Data(" >>\nendobj\n".utf8))
        return out
    }

    /// Pure ASCII as a PDF literal string `(...)`, non-ASCII as a UTF-16BE hex string `<FEFF...>`.
    private nonisolated static func pdfTextString(_ s: String) -> Data {
        if s.utf8.allSatisfy({ $0 < 0x80 }) {
            var out = Data([0x28])
            for b in s.utf8 {
                switch b {
                case 0x5C, 0x28, 0x29:
                    out.append(0x5C)
                    out.append(b)
                case 0x0A:
                    out.append(contentsOf: [0x5C, 0x6E])
                case 0x0D:
                    out.append(contentsOf: [0x5C, 0x72])
                default:
                    out.append(b)
                }
            }
            out.append(0x29)
            return out
        }
        let digits: [UInt8] = Array("0123456789ABCDEF".utf8)
        var out = Data("<FEFF".utf8)
        for unit in s.utf16 {
            let hi = UInt8(unit >> 8), lo = UInt8(unit & 0xFF)
            out.append(digits[Int(hi >> 4)]); out.append(digits[Int(hi & 0x0F)])
            out.append(digits[Int(lo >> 4)]); out.append(digits[Int(lo & 0x0F)])
        }
        out.append(0x3E)
        return out
    }

    private nonisolated static func decodePDFString(_ bytes: Data) -> String {
        if bytes.count >= 2, bytes[bytes.startIndex] == 0xFE, bytes[bytes.startIndex + 1] == 0xFF {
            let rest = bytes.dropFirst(2)
            var units: [UInt16] = []
            var i = rest.startIndex
            while i + 1 < rest.endIndex {
                units.append((UInt16(rest[i]) << 8) | UInt16(rest[i + 1]))
                i += 2
            }
            return String(decoding: units, as: UTF16.self)
        }
        return String(data: bytes, encoding: .utf8) ?? String(data: bytes, encoding: .isoLatin1) ?? ""
    }

    // MARK: Classic PDF reading & rebuilding

    private nonisolated static func readDict(in data: Data, objNum: Int,
                                             objects: [Int: PDFScanner.XRefEntry]) -> [PDFScanner.DictEntry]? {
        guard let entry = objects[objNum] else { return nil }
        var scanner = PDFScanner(data: data, pos: entry.offset)
        scanner.skipWhitespaceAndComments()
        guard let header = scanner.parseIndirectHeader(), header.objNum == objNum else { return nil }
        return scanner.parseDictWithEntries()?.entries
    }

    private nonisolated static func collectPageObjects(
        _ objNum: Int, in data: Data, objects: [Int: PDFScanner.XRefEntry],
        visited: inout Set<Int>, out: inout [Int]
    ) {
        guard visited.insert(objNum).inserted,
              let entries = readDict(in: data, objNum: objNum, objects: objects) else { return }
        if entries.first(where: { $0.key == "Type" })?.value.nameValue == "Page" {
            out.append(objNum)
            return
        }
        if let kids = entries.first(where: { $0.key == "Kids" })?.value.arrayValue {
            for kid in kids {
                if case .indirectRef(let kidNum, _) = kid {
                    collectPageObjects(kidNum, in: data, objects: objects, visited: &visited, out: &out)
                }
            }
        }
    }

    private nonisolated static func freeTextAnnotObjects(
        onPageObj pageObjNum: Int, in data: Data, objects: [Int: PDFScanner.XRefEntry]
    ) -> [Int] {
        guard let pageEntries = readDict(in: data, objNum: pageObjNum, objects: objects),
              let annotsVal = pageEntries.first(where: { $0.key == "Annots" })?.value else { return [] }
        let refs: [PDFValue]
        switch annotsVal {
        case .array(let arr):
            refs = arr
        case .indirectRef(let arrObj, _):
            guard let entry = objects[arrObj] else { return [] }
            var scanner = PDFScanner(data: data, pos: entry.offset)
            scanner.skipWhitespaceAndComments()
            var unusedStrings: [(Range<Int>, Data)] = []
            var unusedRef = false
            guard scanner.parseIndirectHeader() != nil,
                  let parsed = scanner.parseValue(collectStrings: &unusedStrings, foundIndirectRef: &unusedRef),
                  case .array(let arr) = parsed.value else { return [] }
            refs = arr
        default:
            return []
        }

        return refs.compactMap { item in
            guard case .indirectRef(let annotObj, _) = item,
                  let entries = readDict(in: data, objNum: annotObj, objects: objects),
                  entries.first(where: { $0.key == "Subtype" })?.value.nameValue == "FreeText" else { return nil }
            return annotObj
        }
    }

    private nonisolated static func parseRect(in data: Data, range: Range<Int>) -> NSRect? {
        let str = String(decoding: PDFScanner.slice(data, range), as: UTF8.self)
            .trimmingCharacters(in: CharacterSet(charactersIn: "[] \t\r\n"))
        let nums = str.split(whereSeparator: \.isWhitespace).compactMap { Double($0) }
        guard nums.count == 4 else { return nil }
        return NSRect(x: min(nums[0], nums[2]), y: min(nums[1], nums[3]),
                      width: abs(nums[2] - nums[0]), height: abs(nums[3] - nums[1]))
    }

    private nonisolated static func rebuildClassicPDF(
        source: Data, parsed: PDFClassicReencryptor.ParsedClassicPDF, patchedObjects: [Int: Data]
    ) -> Data? {
        var out = PDFClassicReencryptor.buildHeader(from: source)
        var newOffsets: [Int: (offset: Int, gen: Int)] = [:]
        var maxObjNum = 0

        for objNum in parsed.objects.keys.sorted() {
            guard objNum > 0, let entry = parsed.objects[objNum] else { continue }
            newOffsets[objNum] = (out.count, entry.gen)
            maxObjNum = max(maxObjNum, objNum)
            if let patched = patchedObjects[objNum] {
                out.append(patched)
            } else if let rawObj = sliceObject(in: source, objNum: objNum, genNum: entry.gen,
                                               offset: entry.offset, allObjects: parsed.objects) {
                out.append(rawObj)
                if rawObj.last != 0x0A { out.append(0x0A) }
            } else {
                return nil
            }
        }

        let size = maxObjNum + 1
        let xrefOffset = out.count
        PDFClassicReencryptor.appendXRefTable(to: &out, size: size, offsets: newOffsets)
        let skipped: Set<String> = ["Size", "Prev", "XRefStm"]
        out.append(Data("trailer\n<<".utf8))
        for entry in parsed.trailerEntries where !skipped.contains(entry.key) {
            out.append(Data(" /\(entry.key) ".utf8))
            out.append(PDFScanner.slice(source, entry.valueRange))
        }
        out.append(Data(" /Size \(size) >>\nstartxref\n\(xrefOffset)\n%%EOF\n".utf8))
        return out
    }

    private nonisolated static func sliceObject(
        in data: Data, objNum: Int, genNum: Int, offset: Int, allObjects: [Int: PDFScanner.XRefEntry]
    ) -> Data? {
        var scanner = PDFScanner(data: data, pos: offset)
        scanner.skipWhitespaceAndComments()
        let objStart = scanner.pos
        guard let header = scanner.parseIndirectHeader(),
              header.objNum == objNum, header.genNum == genNum else { return nil }
        scanner.skipWhitespaceAndComments()
        let isDictStart = scanner.peek(0) == 0x3C && scanner.peek(1) == 0x3C
        var unusedStrings: [(Range<Int>, Data)] = []
        var unusedRef = false
        var dictEntries: [PDFScanner.DictEntry]?
        if isDictStart {
            guard let parsed = scanner.parseDictWithEntries(collectStrings: &unusedStrings) else { return nil }
            dictEntries = parsed.entries
        } else {
            guard scanner.parseValue(collectStrings: &unusedStrings, foundIndirectRef: &unusedRef) != nil else {
                return nil
            }
        }
        scanner.skipWhitespaceAndComments()
        if let entries = dictEntries, scanner.consumeKeyword("stream") {
            guard skipStreamBody(&scanner, in: data, entries: entries, allObjects: allObjects) else { return nil }
            scanner.skipWhitespaceAndComments()
        }
        guard scanner.consumeKeyword("endobj") else { return nil }
        return PDFScanner.slice(data, objStart..<scanner.pos)
    }

    private nonisolated static func skipStreamBody(
        _ scanner: inout PDFScanner, in data: Data,
        entries: [PDFScanner.DictEntry], allObjects: [Int: PDFScanner.XRefEntry]
    ) -> Bool {
        if scanner.peek(0) == 0x0D && scanner.peek(1) == 0x0A {
            scanner.pos += 2
        } else if scanner.peek(0) == 0x0A || scanner.peek(0) == 0x0D {
            scanner.pos += 1
        } else {
            return false
        }
        let start = scanner.pos
        if let lenValue = entries.first(where: { $0.key == "Length" })?.value {
            let length: Int
            switch lenValue {
            case .int(let n) where n >= 0:
                length = Int(n)
            case .indirectRef(let lenObj, let lenGen):
                guard let lenEntry = allObjects[lenObj], lenEntry.gen == lenGen,
                      let resolved = PDFClassicReencryptor.readIndirectInt(in: data, at: lenEntry.offset,
                                                                           objNum: lenObj, genNum: lenGen),
                      resolved >= 0 else { return false }
                length = resolved
            default:
                return false
            }
            guard start + length <= data.count else { return false }
            scanner.pos = start + length
            scanner.skipWhitespaceAndComments()
            return scanner.consumeKeyword("endstream")
        }
        let marker = Data("endstream".utf8)
        guard let found = data.range(of: marker, in: (data.startIndex + start)..<data.endIndex) else { return false }
        scanner.pos = found.upperBound - data.startIndex
        return true
    }
}
