import CommonCrypto
import CryptoKit
import Foundation
import Security

/// Parsed metadata and verbatim dictionary of an input PDF's AES-256 (V=5, R=5/6) encryption.
nonisolated struct PDFAES256Encryption: Sendable {
    let revision: Int
    let permissions: Int32
    let encryptMetadata: Bool
    let encryptStreams: Bool
    let encryptStrings: Bool
    let u: Data
    let o: Data
    let ue: Data
    let oe: Data
    let perms: Data?
    /// Exact `<< ... >>` bytes of the original `/Encrypt` dictionary, guaranteed to contain no indirect references.
    let rawEncryptDict: Data
}

/// Pure-Swift (CryptoKit + CommonCrypto) PDF AES-256 (V=5, R=5/6) key unwrapping and AES-256-CBC encryption.
nonisolated enum PDFAES256Crypto {
    /// Parses a supported Standard V=5 (R=5 or R=6, `/CFM /AESV3`) `/Encrypt` dictionary from raw PDF bytes.
    /// Returns `nil` for unencrypted files, non-V=5 encryption, or unsupported exotic V=5 variants.
    static func parseEncryption(from pdfData: Data) -> PDFAES256Encryption? {
        guard let found = findEncryptDict(in: pdfData),
              !found.hasIndirectRef else { return nil }
        let dict = found.entries

        guard dict["Filter"]?.nameValue == "Standard",
              dict["V"]?.intValue == 5,
              let revision = dict["R"]?.intValue, revision == 5 || revision == 6,
              let pValue = dict["P"]?.intValue else { return nil }

        if let length = dict["Length"]?.intValue, length != 256 { return nil }

        let encryptMetadata = dict["EncryptMetadata"]?.boolValue ?? true
        let stmF = dict["StmF"]?.nameValue ?? "Identity"
        let strF = dict["StrF"]?.nameValue ?? "Identity"
        guard (stmF == "StdCF" || stmF == "Identity"),
              (strF == "StdCF" || strF == "Identity") else { return nil }

        if let eff = dict["EFF"]?.nameValue, eff != stmF { return nil }

        let encryptStreams = stmF == "StdCF"
        let encryptStrings = strF == "StdCF"
        guard encryptStreams || encryptStrings else { return nil }

        guard let cf = dict["CF"]?.dictValue,
              let stdCF = cf["StdCF"]?.dictValue,
              stdCF["CFM"]?.nameValue == "AESV3" else { return nil }
        if let authEvent = stdCF["AuthEvent"]?.nameValue, authEvent != "DocOpen" { return nil }
        if let cfLength = stdCF["Length"]?.intValue, cfLength != 32 && cfLength != 256 { return nil }

        guard let u = dict["U"]?.stringValue, u.count >= 48,
              let o = dict["O"]?.stringValue, o.count >= 48,
              let ue = dict["UE"]?.stringValue, ue.count == 32,
              let oe = dict["OE"]?.stringValue, oe.count == 32 else { return nil }

        let perms = dict["Perms"]?.stringValue
        if revision == 6 {
            guard let perms, perms.count == 16 else { return nil }
        } else if let perms, perms.count != 16 {
            return nil
        }

        return PDFAES256Encryption(
            revision: Int(revision),
            permissions: Int32(truncatingIfNeeded: pValue),
            encryptMetadata: encryptMetadata,
            encryptStreams: encryptStreams,
            encryptStrings: encryptStrings,
            u: u,
            o: o,
            ue: ue,
            oe: oe,
            perms: perms,
            rawEncryptDict: found.rawSlice
        )
    }

    /// Unwraps the 32-byte File Encryption Key (FEK) using either the user or owner password,
    /// validating `/U` or `/O` and (when present / required on R=6) `/Perms`.
    static func unwrapFileEncryptionKey(password: String, encryption enc: PDFAES256Encryption) -> Data? {
        let raw = Data(password.utf8.prefix(127))
        let nfkc = Data(password.precomposedStringWithCompatibilityMapping.utf8.prefix(127))
        let candidates = nfkc == raw ? [raw] : [raw, nfkc]

        for pw in candidates {
            if let fek = unwrap(passwordBytes: pw, encryption: enc) {
                return fek
            }
        }
        return nil
    }

    private static func unwrap(passwordBytes pw: Data, encryption enc: PDFAES256Encryption) -> Data? {
        let u48 = Data(enc.u.prefix(48))
        let uValHash = Data(enc.u.prefix(32))
        let uValSalt = Data(enc.u[32..<40])
        let uKeySalt = Data(enc.u[40..<48])
        let oValHash = Data(enc.o.prefix(32))
        let oValSalt = Data(enc.o[32..<40])
        let oKeySalt = Data(enc.o[40..<48])

        let zeroIV = Data(count: 16)
        let fek: Data

        if hashPassword(revision: enc.revision, password: pw, salt: oValSalt, uData: u48) == oValHash {
            let key = hashPassword(revision: enc.revision, password: pw, salt: oKeySalt, uData: u48)
            guard let unwrapped = aesCBC(encrypt: false, key: key, iv: zeroIV, data: enc.oe, pkcs7: false),
                  unwrapped.count == 32 else { return nil }
            fek = unwrapped
        } else if hashPassword(revision: enc.revision, password: pw, salt: uValSalt, uData: Data()) == uValHash {
            let key = hashPassword(revision: enc.revision, password: pw, salt: uKeySalt, uData: Data())
            guard let unwrapped = aesCBC(encrypt: false, key: key, iv: zeroIV, data: enc.ue, pkcs7: false),
                  unwrapped.count == 32 else { return nil }
            fek = unwrapped
        } else {
            return nil
        }

        if let perms = enc.perms, !validatePerms(perms, fek: fek, encryption: enc) {
            return nil
        }
        return fek
    }

    private static func hashPassword(revision: Int, password: Data, salt: Data, uData: Data) -> Data {
        revision == 5 ? hashR5(password: password, salt: salt, uData: uData)
            : hashR6(password: password, salt: salt, uData: uData)
    }

    private static func hashR5(password: Data, salt: Data, uData: Data) -> Data {
        var input = Data()
        input.reserveCapacity(password.count + salt.count + uData.count)
        input.append(password)
        input.append(salt)
        input.append(uData)
        return Data(SHA256.hash(data: input))
    }

    /// ISO 32000-2 §7.6.4.3.4 Algorithm 2.B hardened password hash for R=6.
    static func hashR6(password: Data, salt: Data, uData: Data) -> Data {
        var k = hashR5(password: password, salt: salt, uData: uData)
        var round = 0
        while true {
            var unit = Data()
            unit.reserveCapacity(password.count + k.count + uData.count)
            unit.append(password)
            unit.append(k)
            unit.append(uData)

            var k1 = Data()
            k1.reserveCapacity(unit.count * 64)
            for _ in 0..<64 { k1.append(unit) }

            let aesKey = Data(k.prefix(16))
            let aesIV = Data(k.dropFirst(16).prefix(16))
            guard let e = aesCBC(encrypt: true, key: aesKey, iv: aesIV, data: k1, pkcs7: false) else {
                return Data()
            }

            // 256 ≡ 1 (mod 3), so the 128-bit big-endian integer mod 3 equals the sum of its bytes mod 3.
            let rem = e.prefix(16).reduce(0) { $0 + Int($1) } % 3
            switch rem {
            case 0: k = Data(SHA256.hash(data: e))
            case 1: k = Data(SHA384.hash(data: e))
            default: k = Data(SHA512.hash(data: e))
            }

            round += 1
            let lastByte = Int(e[e.count - 1])
            if round >= 64 && lastByte <= round - 32 {
                break
            }
        }
        return Data(k.prefix(32))
    }

    private static func validatePerms(_ perms: Data, fek: Data, encryption enc: PDFAES256Encryption) -> Bool {
        guard perms.count == 16,
              let dec = aesECB(encrypt: false, key: fek, data: perms),
              dec.count == 16 else { return false }
        guard dec[9] == UInt8(ascii: "a"),
              dec[10] == UInt8(ascii: "d"),
              dec[11] == UInt8(ascii: "b") else { return false }
        let pDec = UInt32(dec[0])
            | (UInt32(dec[1]) << 8)
            | (UInt32(dec[2]) << 16)
            | (UInt32(dec[3]) << 24)
        guard Int32(bitPattern: pDec) == enc.permissions else { return false }
        let expectedMeta: UInt8 = enc.encryptMetadata ? UInt8(ascii: "T") : UInt8(ascii: "F")
        return dec[8] == expectedMeta
    }

    // MARK: - Symmetric primitives

    /// Encrypts plaintext with AES-256-CBC using a fresh random 16-byte IV and PKCS#7 padding (`iv || ciphertext`).
    static func encryptAES256CBC(_ plaintext: Data, key: Data) -> Data? {
        guard key.count == 32,
              let iv = randomBytes(count: 16),
              let ct = aesCBC(encrypt: true, key: key, iv: iv, data: plaintext, pkcs7: true) else { return nil }
        var result = Data(capacity: 16 + ct.count)
        result.append(iv)
        result.append(ct)
        return result
    }

    static func randomBytes(count: Int) -> Data? {
        var data = Data(count: count)
        let status = data.withUnsafeMutableBytes { buf -> OSStatus in
            guard let base = buf.baseAddress else { return errSecParam }
            return SecRandomCopyBytes(kSecRandomDefault, count, base)
        }
        return status == errSecSuccess ? data : nil
    }

    static func aesCBC(encrypt: Bool, key: Data, iv: Data, data: Data, pkcs7: Bool) -> Data? {
        guard iv.count == kCCBlockSizeAES128 else { return nil }
        let capacity = data.count + kCCBlockSizeAES128
        var out = Data(count: capacity)
        var outLen = 0
        let op = CCOperation(encrypt ? kCCEncrypt : kCCDecrypt)
        let opts = CCOptions(pkcs7 ? kCCOptionPKCS7Padding : 0)
        let status = out.withUnsafeMutableBytes { outBuf in
            data.withUnsafeBytes { inBuf in
                key.withUnsafeBytes { keyBuf in
                    iv.withUnsafeBytes { ivBuf in
                        CCCrypt(
                            op, CCAlgorithm(kCCAlgorithmAES), opts,
                            keyBuf.baseAddress, key.count, ivBuf.baseAddress,
                            inBuf.baseAddress, data.count,
                            outBuf.baseAddress, capacity, &outLen
                        )
                    }
                }
            }
        }
        guard status == kCCSuccess else { return nil }
        out.count = outLen
        return out
    }

    static func aesECB(encrypt: Bool, key: Data, data: Data) -> Data? {
        let capacity = data.count + kCCBlockSizeAES128
        var out = Data(count: capacity)
        var outLen = 0
        let op = CCOperation(encrypt ? kCCEncrypt : kCCDecrypt)
        let opts = CCOptions(kCCOptionECBMode)
        let status = out.withUnsafeMutableBytes { outBuf in
            data.withUnsafeBytes { inBuf in
                key.withUnsafeBytes { keyBuf in
                    CCCrypt(
                        op, CCAlgorithm(kCCAlgorithmAES), opts,
                        keyBuf.baseAddress, key.count, nil,
                        inBuf.baseAddress, data.count,
                        outBuf.baseAddress, capacity, &outLen
                    )
                }
            }
        }
        guard status == kCCSuccess else { return nil }
        out.count = outLen
        return out
    }

    // MARK: - Locating active /Encrypt dictionary (classic trailer or XRef stream)

    /// Locates the active `/Encrypt` dictionary from the PDF's latest `startxref` (classic trailer or XRef stream).
    static func findEncryptDict(in data: Data) -> PDFScanner.FoundEncryptDict? {
        guard var xrefOffset = PDFScanner.lastStartXRefOffset(in: data) else { return nil }
        var visited: Set<Int> = []
        var classicOffsets: [Int: PDFScanner.XRefEntry] = [:]

        for _ in 0..<32 {
            guard xrefOffset >= 0, xrefOffset < data.count, visited.insert(xrefOffset).inserted else { return nil }
            var scanner = PDFScanner(data: data, pos: xrefOffset)
            scanner.skipWhitespaceAndComments()

            let parsed: (entries: [PDFScanner.DictEntry], dictRange: Range<Int>, hasIndirectRef: Bool)
            if scanner.consumeKeyword("xref") {
                if let entries = scanner.parseClassicXRefTable() {
                    for (num, entry) in entries where classicOffsets[num] == nil { classicOffsets[num] = entry }
                }
                scanner.skipWhitespaceAndComments()
                guard scanner.consumeKeyword("trailer"), let d = scanner.parseDictWithEntries() else { return nil }
                parsed = d
            } else if scanner.parseIndirectHeader() != nil, let d = scanner.parseDictWithEntries() {
                parsed = d
            } else {
                return nil
            }

            let dict = Dictionary(parsed.entries.map { ($0.key, $0.value) }, uniquingKeysWith: { _, latest in latest })
            let ranges = Dictionary(parsed.entries.map { ($0.key, $0.valueRange) }, uniquingKeysWith: { _, latest in latest })
            if let encVal = dict["Encrypt"] {
                switch encVal {
                case .dict:
                    guard let range = ranges["Encrypt"] else { return nil }
                    var sub = PDFScanner(data: data, pos: range.lowerBound)
                    guard let encParsed = sub.parseDictWithEntries() else { return nil }
                    let encDict = Dictionary(encParsed.entries.map { ($0.key, $0.value) }, uniquingKeysWith: { _, latest in latest })
                    return PDFScanner.FoundEncryptDict(
                        entries: encDict, rawSlice: PDFScanner.slice(data, encParsed.dictRange),
                        hasIndirectRef: encParsed.hasIndirectRef
                    )
                case .indirectRef(let objNum, let genNum):
                    if let entry = classicOffsets[objNum], entry.gen == genNum,
                       let found = PDFScanner.parseEncryptObject(in: data, at: entry.offset, objNum: objNum, genNum: genNum) {
                        return found
                    }
                    // Linearized PDFs point `startxref` at the first-page xref near the start of the file while
                    // `/Encrypt` lives later in the body, so fall back to scanning the full file if not found before `xrefOffset`.
                    return findIndirectEncryptObject(in: data, objNum: objNum, genNum: genNum, before: xrefOffset)
                        ?? findIndirectEncryptObject(in: data, objNum: objNum, genNum: genNum, before: data.count)
                default:
                    return nil
                }
            }
            guard let prev = dict["Prev"]?.intValue else { return nil }
            xrefOffset = Int(prev)
        }
        return nil
    }

    /// Fallback for XRef-stream PDFs: ISO 32000 §7.5.7 forbids `/Encrypt` inside `/ObjStm`, so it is top-level.
    private static func findIndirectEncryptObject(
        in data: Data, objNum: Int, genNum: Int, before limit: Int
    ) -> PDFScanner.FoundEncryptDict? {
        let needle = Data("\(objNum) \(genNum) obj".utf8)
        let searchLimit = min(limit, data.count)
        var found: PDFScanner.FoundEncryptDict?
        var cursor = 0
        while cursor < searchLimit {
            let searchRange = (data.startIndex + cursor)..<(data.startIndex + searchLimit)
            guard let range = data.range(of: needle, in: searchRange) else { break }
            let offset = range.lowerBound - data.startIndex
            cursor = offset + 1
            if offset > 0 {
                let prev = data[data.startIndex + offset - 1]
                guard prev == 0x0A || prev == 0x0D else { continue }
            }
            if let candidate = PDFScanner.parseEncryptObject(in: data, at: offset, objNum: objNum, genNum: genNum),
               candidate.entries["Filter"]?.nameValue == "Standard",
               candidate.entries["V"]?.intValue == 5 {
                found = candidate
            }
        }
        return found
    }
}
