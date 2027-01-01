import Foundation

/// Re-encrypts PDFKit's classic-xref output with AES-256-CBC while preserving the original `/Encrypt`
/// dictionary verbatim, keeping both user and owner passwords and all permissions intact.
nonisolated enum PDFClassicReencryptor {
    private struct ParsedClassicPDF {
        let objects: [Int: PDFScanner.XRefEntry]
        let trailerEntries: [PDFScanner.DictEntry]
    }

    /// Decrypts PDFKit's output (if PDFKit emitted a Standard RC4/AES-128 layer), re-encrypts all strings
    /// and streams with AES-256-CBC using `fileEncryptionKey`, appends `encryption.rawEncryptDict` verbatim,
    /// and rebuilds the classic `xref` table and `trailer`.
    static func reencrypt(pdfKitData: Data, encryption: PDFAES256Encryption,
                          fileEncryptionKey: Data, unlockPassword: String) -> Data? {
        guard fileEncryptionKey.count == 32,
              let parsedPDF = parseClassicPDF(pdfKitData) else { return nil }

        let pdfKitDecryptor: PDFStandardDecryptor?
        var oldEncryptObjNum: Int?
        if let encEntry = parsedPDF.trailerEntries.first(where: { $0.key == "Encrypt" }) {
            let encDict: [String: PDFValue]
            switch encEntry.value {
            case .dict(let d):
                encDict = d
            case .indirectRef(let objNum, let genNum):
                oldEncryptObjNum = objNum
                guard let entry = parsedPDF.objects[objNum], entry.gen == genNum,
                      let found = PDFScanner.parseEncryptObject(in: pdfKitData, at: entry.offset,
                                                                objNum: objNum, genNum: genNum) else {
                    return nil
                }
                encDict = found.entries
            default:
                return nil
            }
            let fileID = parsedPDF.trailerEntries.first(where: { $0.key == "ID" })?.value.arrayValue?.first?.stringValue ?? Data()
            let passwords = unlockPassword.isEmpty ? [""] : [unlockPassword, ""]
            guard let dec = PDFStandardDecryptor.make(from: encDict, fileID: fileID, passwords: passwords) else {
                return nil
            }
            pdfKitDecryptor = dec
        } else {
            pdfKitDecryptor = nil
        }

        var out = buildHeader(from: pdfKitData)
        var newOffsets: [Int: (offset: Int, gen: Int)] = [:]
        var maxObjNum = 0

        for objNum in parsedPDF.objects.keys.sorted() {
            guard objNum > 0, objNum != oldEncryptObjNum, let entry = parsedPDF.objects[objNum] else { continue }
            guard let rewritten = rewriteObject(
                in: pdfKitData, objNum: objNum, genNum: entry.gen, offset: entry.offset,
                allObjects: parsedPDF.objects, decryptor: pdfKitDecryptor,
                encryption: encryption, fek: fileEncryptionKey
            ) else { return nil }
            newOffsets[objNum] = (out.count, entry.gen)
            maxObjNum = max(maxObjNum, objNum)
            out.append(rewritten)
        }

        let encryptObjNum = oldEncryptObjNum ?? (maxObjNum + 1)
        maxObjNum = max(maxObjNum, encryptObjNum)
        newOffsets[encryptObjNum] = (out.count, 0)
        out.append(Data("\(encryptObjNum) 0 obj\n".utf8))
        out.append(encryption.rawEncryptDict)
        out.append(Data("\nendobj\n".utf8))

        let size = maxObjNum + 1
        let xrefOffset = out.count
        appendXRefTable(to: &out, size: size, offsets: newOffsets)
        appendTrailer(to: &out, sourceData: pdfKitData, trailerEntries: parsedPDF.trailerEntries,
                      size: size, encryptObjNum: encryptObjNum)
        out.append(Data("startxref\n\(xrefOffset)\n%%EOF\n".utf8))
        return out
    }

    private static func rewriteObject(
        in data: Data, objNum: Int, genNum: Int, offset: Int,
        allObjects: [Int: PDFScanner.XRefEntry], decryptor: PDFStandardDecryptor?,
        encryption: PDFAES256Encryption, fek: Data
    ) -> Data? {
        var scanner = PDFScanner(data: data, pos: offset)
        scanner.skipWhitespaceAndComments()
        guard let header = scanner.parseIndirectHeader(),
              header.objNum == objNum, header.genNum == genNum else { return nil }

        scanner.skipWhitespaceAndComments()
        let isDictStart = scanner.peek(0) == 0x3C && scanner.peek(1) == 0x3C
        var strings: [(Range<Int>, Data)] = []
        var unusedRef = false

        var dictEntries: [PDFScanner.DictEntry]?
        let valueRange: Range<Int>
        if isDictStart {
            guard let parsed = scanner.parseDictWithEntries(collectStrings: &strings) else { return nil }
            dictEntries = parsed.entries
            valueRange = parsed.dictRange
        } else {
            guard let parsed = scanner.parseValue(collectStrings: &strings, foundIndirectRef: &unusedRef) else {
                return nil
            }
            valueRange = parsed.range
        }

        scanner.skipWhitespaceAndComments()
        let isStream = dictEntries != nil && scanner.consumeKeyword("stream")

        var replacements: [(Range<Int>, Data)] = []
        for (strRange, rawBytes) in strings {
            let plain: Data
            if let decryptor, decryptor.encryptStrings {
                guard let dec = decryptor.decrypt(rawBytes, objNum: objNum, genNum: genNum) else { return nil }
                plain = dec
            } else {
                plain = rawBytes
            }
            if encryption.encryptStrings {
                guard let enc = PDFAES256Crypto.encryptAES256CBC(plain, key: fek) else { return nil }
                replacements.append((strRange, hexStringToken(enc)))
            } else if decryptor != nil {
                replacements.append((strRange, hexStringToken(plain)))
            }
        }

        var out = Data()
        out.append(Data("\(objNum) \(genNum) obj\n".utf8))

        if isStream, let entries = dictEntries {
            guard let streamBytes = readStreamBody(&scanner, in: data, entries: entries, allObjects: allObjects) else {
                return nil
            }
            scanner.skipWhitespaceAndComments()
            guard scanner.consumeKeyword("endobj") else { return nil }

            let isMetadata = entries.first(where: { $0.key == "Type" })?.value.nameValue == "Metadata"
            guard let cryptIdentity = inspectCryptFilter(entries) else { return nil }

            let plainStream: Data
            if let decryptor, decryptor.encryptStreams, !cryptIdentity, !(isMetadata && !decryptor.encryptMetadata) {
                guard let dec = decryptor.decrypt(streamBytes, objNum: objNum, genNum: genNum) else { return nil }
                plainStream = dec
            } else {
                plainStream = streamBytes
            }

            let finalStream: Data
            if encryption.encryptStreams, !cryptIdentity, !(isMetadata && !encryption.encryptMetadata) {
                guard let enc = PDFAES256Crypto.encryptAES256CBC(plainStream, key: fek) else { return nil }
                finalStream = enc
            } else {
                finalStream = plainStream
            }

            if let lenEntry = entries.first(where: { $0.key == "Length" }) {
                replacements.append((lenEntry.valueRange, Data("\(finalStream.count)".utf8)))
            } else {
                let insertPos = valueRange.upperBound - 2
                replacements.append((insertPos..<insertPos, Data(" /Length \(finalStream.count) ".utf8)))
            }

            out.append(applyReplacements(to: data, within: valueRange, replacements: replacements))
            out.append(Data("\nstream\n".utf8))
            out.append(finalStream)
            out.append(Data("\nendstream\nendobj\n".utf8))
        } else {
            guard scanner.consumeKeyword("endobj") else { return nil }
            out.append(applyReplacements(to: data, within: valueRange, replacements: replacements))
            out.append(Data("\nendobj\n".utf8))
        }
        return out
    }

    private static func inspectCryptFilter(_ entries: [PDFScanner.DictEntry]) -> Bool? {
        guard let filter = entries.first(where: { $0.key == "Filter" })?.value else { return false }
        let cryptIndex: Int?
        switch filter {
        case .name("Crypt"): cryptIndex = 0
        case .array(let arr): cryptIndex = arr.firstIndex { $0.nameValue == "Crypt" }
        default: cryptIndex = nil
        }
        guard let idx = cryptIndex else { return false }
        let parms = entries.first(where: { $0.key == "DecodeParms" })?.value
        let target: [String: PDFValue]?
        switch parms {
        case .dict(let d): target = d
        case .array(let arr) where idx < arr.count: target = arr[idx].dictValue
        default: target = nil
        }
        let name = target?["Name"]?.nameValue ?? "Identity"
        return name == "Identity" ? true : nil
    }

    private static func readStreamBody(_ scanner: inout PDFScanner, in data: Data,
                                       entries: [PDFScanner.DictEntry],
                                       allObjects: [Int: PDFScanner.XRefEntry]) -> Data? {
        if scanner.peek(0) == 0x0D && scanner.peek(1) == 0x0A {
            scanner.pos += 2
        } else if scanner.peek(0) == 0x0A || scanner.peek(0) == 0x0D {
            scanner.pos += 1
        } else {
            return nil
        }

        let start = scanner.pos
        if let lenValue = entries.first(where: { $0.key == "Length" })?.value {
            let length: Int
            switch lenValue {
            case .int(let n) where n >= 0:
                length = Int(n)
            case .indirectRef(let lenObj, let lenGen):
                guard let lenEntry = allObjects[lenObj], lenEntry.gen == lenGen,
                      let resolved = readIndirectInt(in: data, at: lenEntry.offset, objNum: lenObj, genNum: lenGen),
                      resolved >= 0 else { return nil }
                length = resolved
            default:
                return nil
            }
            guard start + length <= data.count else { return nil }
            let body = PDFScanner.slice(data, start..<(start + length))
            scanner.pos = start + length
            scanner.skipWhitespaceAndComments()
            guard scanner.consumeKeyword("endstream") else { return nil }
            return body
        }

        let marker = Data("endstream".utf8)
        guard let found = data.range(of: marker, in: (data.startIndex + start)..<data.endIndex) else { return nil }
        var end = found.lowerBound - data.startIndex
        if end >= start + 2 && data[data.startIndex + end - 2] == 0x0D && data[data.startIndex + end - 1] == 0x0A {
            end -= 2
        } else if end >= start + 1 && (data[data.startIndex + end - 1] == 0x0A || data[data.startIndex + end - 1] == 0x0D) {
            end -= 1
        }
        scanner.pos = found.upperBound - data.startIndex
        return PDFScanner.slice(data, start..<end)
    }

    private static func readIndirectInt(in data: Data, at offset: Int, objNum: Int, genNum: Int) -> Int? {
        var scanner = PDFScanner(data: data, pos: offset)
        scanner.skipWhitespaceAndComments()
        guard let header = scanner.parseIndirectHeader(),
              header.objNum == objNum, header.genNum == genNum else { return nil }
        var strings: [(Range<Int>, Data)] = []
        var hasRef = false
        guard let parsed = scanner.parseValue(collectStrings: &strings, foundIndirectRef: &hasRef),
              case .int(let value) = parsed.value else { return nil }
        scanner.skipWhitespaceAndComments()
        guard scanner.consumeKeyword("endobj") else { return nil }
        return Int(value)
    }

    private static func parseClassicPDF(_ data: Data) -> ParsedClassicPDF? {
        guard var xrefOffset = PDFScanner.lastStartXRefOffset(in: data) else { return nil }
        var visited: Set<Int> = []
        var objects: [Int: PDFScanner.XRefEntry] = [:]
        var latestTrailer: [PDFScanner.DictEntry]?

        for _ in 0..<32 {
            guard xrefOffset >= 0, xrefOffset < data.count, visited.insert(xrefOffset).inserted else { return nil }
            var scanner = PDFScanner(data: data, pos: xrefOffset)
            scanner.skipWhitespaceAndComments()
            guard scanner.consumeKeyword("xref"), let table = scanner.parseClassicXRefTable() else { return nil }
            for (num, entry) in table where objects[num] == nil { objects[num] = entry }
            scanner.skipWhitespaceAndComments()
            guard scanner.consumeKeyword("trailer"), let parsed = scanner.parseDictWithEntries() else { return nil }
            if latestTrailer == nil { latestTrailer = parsed.entries }
            if let prev = parsed.entries.first(where: { $0.key == "Prev" })?.value.intValue {
                xrefOffset = Int(prev)
            } else {
                break
            }
        }
        guard let trailerEntries = latestTrailer else { return nil }
        return ParsedClassicPDF(objects: objects, trailerEntries: trailerEntries)
    }

    private static func buildHeader(from source: Data) -> Data {
        var header = "%PDF-1.7"
        if source.count >= 8,
           let line = String(data: source.prefix(8), encoding: .ascii),
           line.hasPrefix("%PDF-"),
           let major = Int(String(line.dropFirst(5).prefix(1))),
           let minor = Int(String(line.dropFirst(7).prefix(1))),
           major > 1 || (major == 1 && minor >= 7) {
            header = line
        }
        var out = Data("\(header)\n%".utf8)
        out.append(contentsOf: [0xE2, 0xE3, 0xCF, 0xD3, 0x0A])
        return out
    }

    private static func appendXRefTable(to out: inout Data, size: Int, offsets: [Int: (offset: Int, gen: Int)]) {
        let freeNums = (1..<size).filter { offsets[$0] == nil }
        var nextFree: [Int: Int] = [0: freeNums.first ?? 0]
        for (idx, num) in freeNums.enumerated() {
            nextFree[num] = (idx + 1 < freeNums.count) ? freeNums[idx + 1] : 0
        }
        out.append(Data("xref\n0 \(size)\n".utf8))
        for i in 0..<size {
            if let entry = offsets[i] {
                out.append(Data(String(format: "%010d %05d n \n", entry.offset, entry.gen).utf8))
            } else {
                out.append(Data(String(format: "%010d 65535 f \n", nextFree[i] ?? 0).utf8))
            }
        }
    }

    private static func appendTrailer(to out: inout Data, sourceData: Data,
                                      trailerEntries: [PDFScanner.DictEntry],
                                      size: Int, encryptObjNum: Int) {
        let skipped: Set<String> = ["Size", "Encrypt", "Prev", "XRefStm"]
        out.append(Data("trailer\n<<".utf8))
        var hasID = false
        for entry in trailerEntries where !skipped.contains(entry.key) {
            if entry.key == "ID" { hasID = true }
            out.append(Data(" /\(entry.key) ".utf8))
            out.append(PDFScanner.slice(sourceData, entry.valueRange))
        }
        if !hasID, let randomID = PDFAES256Crypto.randomBytes(count: 16) {
            let hex = hexStringToken(randomID)
            out.append(Data(" /ID [ ".utf8))
            out.append(hex)
            out.append(Data(" ".utf8))
            out.append(hex)
            out.append(Data(" ]".utf8))
        }
        out.append(Data(" /Size \(size) /Encrypt \(encryptObjNum) 0 R >>\n".utf8))
    }

    private static func applyReplacements(to data: Data, within range: Range<Int>,
                                          replacements: [(Range<Int>, Data)]) -> Data {
        let sorted = replacements.sorted { $0.0.lowerBound < $1.0.lowerBound }
        var out = Data()
        var cursor = range.lowerBound
        for (repRange, bytes) in sorted {
            if repRange.lowerBound > cursor {
                out.append(PDFScanner.slice(data, cursor..<repRange.lowerBound))
            }
            out.append(bytes)
            cursor = repRange.upperBound
        }
        if cursor < range.upperBound {
            out.append(PDFScanner.slice(data, cursor..<range.upperBound))
        }
        return out
    }

    private static func hexStringToken(_ bytes: Data) -> Data {
        let digits: [UInt8] = Array("0123456789ABCDEF".utf8)
        var out = Data(capacity: bytes.count * 2 + 2)
        out.append(0x3C)
        for b in bytes {
            out.append(digits[Int(b >> 4)])
            out.append(digits[Int(b & 0x0F)])
        }
        out.append(0x3E)
        return out
    }
}
