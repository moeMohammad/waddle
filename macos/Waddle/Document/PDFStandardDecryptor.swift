import CryptoKit
import Foundation

/// Decrypts Standard V=1..4 (R=2/3 RC4-40/128, R=4 RC4/AES-128) PDFs emitted by PDFKit when saving
/// an owner-unlocked AES-256 document.
nonisolated struct PDFStandardDecryptor: Sendable {
    enum Cipher: Sendable { case rc4, aes128 }

    private static let padding: [UInt8] = [
        0x28, 0xBF, 0x4E, 0x5E, 0x4E, 0x75, 0x8A, 0x41,
        0x64, 0x00, 0x4E, 0x56, 0xFF, 0xFA, 0x01, 0x08,
        0x2E, 0x2E, 0x00, 0xB6, 0xD0, 0x68, 0x3E, 0x80,
        0x2F, 0x0C, 0xA9, 0xFE, 0x64, 0x53, 0x69, 0x7A,
    ]

    let fileKey: Data
    let cipher: Cipher
    let encryptMetadata: Bool
    let encryptStreams: Bool
    let encryptStrings: Bool

    static func make(from dict: [String: PDFValue], fileID: Data, passwords: [String]) -> PDFStandardDecryptor? {
        guard dict["Filter"]?.nameValue == "Standard",
              let v = dict["V"]?.intValue, v == 1 || v == 2 || v == 4,
              let r = dict["R"]?.intValue, r == 2 || r == 3 || r == 4,
              let pValue = dict["P"]?.intValue,
              let o = dict["O"]?.stringValue, o.count == 32,
              let u = dict["U"]?.stringValue, u.count == 32 else { return nil }

        let encryptMetadata = dict["EncryptMetadata"]?.boolValue ?? true
        let cipher: Cipher
        let encryptStreams: Bool
        let encryptStrings: Bool
        let keyLengthBytes: Int

        if v == 4 {
            let stmF = dict["StmF"]?.nameValue ?? "Identity"
            let strF = dict["StrF"]?.nameValue ?? "Identity"
            guard (stmF == "StdCF" || stmF == "Identity"),
                  (strF == "StdCF" || strF == "Identity"),
                  let stdCF = dict["CF"]?.dictValue?["StdCF"]?.dictValue,
                  let cfm = stdCF["CFM"]?.nameValue else { return nil }
            switch cfm {
            case "V2": cipher = .rc4
            case "AESV2": cipher = .aes128
            default: return nil
            }
            encryptStreams = stmF == "StdCF"
            encryptStrings = strF == "StdCF"
            let bits = Int(dict["Length"]?.intValue ?? 128)
            guard bits >= 40, bits <= 128, bits % 8 == 0 else { return nil }
            keyLengthBytes = bits / 8
        } else {
            cipher = .rc4
            encryptStreams = true
            encryptStrings = true
            let bits = Int(dict["Length"]?.intValue ?? (v == 1 ? 40 : 128))
            guard bits >= 40, bits <= 128, bits % 8 == 0 else { return nil }
            keyLengthBytes = bits / 8
        }

        let pLE = Int32(truncatingIfNeeded: pValue).littleEndian
        let pBytes = withUnsafeBytes(of: pLE) { Data($0) }

        for pw in passwords {
            let padded = padPassword(Data(pw.utf8))
            if let key = deriveAndVerify(paddedUser: padded, o: o, u: u, pBytes: pBytes,
                                         fileID: fileID, r: Int(r), keyLen: keyLengthBytes,
                                         encryptMetadata: encryptMetadata) {
                return PDFStandardDecryptor(
                    fileKey: key, cipher: cipher, encryptMetadata: encryptMetadata,
                    encryptStreams: encryptStreams, encryptStrings: encryptStrings
                )
            }
            if let recoveredUser = recoverUserPassword(paddedOwner: padded, o: o, r: Int(r), keyLen: keyLengthBytes),
               let key = deriveAndVerify(paddedUser: recoveredUser, o: o, u: u, pBytes: pBytes,
                                         fileID: fileID, r: Int(r), keyLen: keyLengthBytes,
                                         encryptMetadata: encryptMetadata) {
                return PDFStandardDecryptor(
                    fileKey: key, cipher: cipher, encryptMetadata: encryptMetadata,
                    encryptStreams: encryptStreams, encryptStrings: encryptStrings
                )
            }
        }
        return nil
    }

    func decrypt(_ data: Data, objNum: Int, genNum: Int) -> Data? {
        guard !data.isEmpty else { return Data() }
        var keyInput = Data(fileKey)
        keyInput.append(UInt8(objNum & 0xFF))
        keyInput.append(UInt8((objNum >> 8) & 0xFF))
        keyInput.append(UInt8((objNum >> 16) & 0xFF))
        keyInput.append(UInt8(genNum & 0xFF))
        keyInput.append(UInt8((genNum >> 8) & 0xFF))
        if cipher == .aes128 {
            keyInput.append(contentsOf: [0x73, 0x41, 0x6C, 0x54]) // "sAlT"
        }
        let digest = Data(Insecure.MD5.hash(data: keyInput))
        let objKey = Data(digest.prefix(min(fileKey.count + 5, 16)))

        switch cipher {
        case .rc4:
            return Self.rc4(key: objKey, data: data)
        case .aes128:
            guard data.count >= 16 else { return nil }
            let iv = Data(data.prefix(16))
            let body = Data(data.dropFirst(16))
            guard !body.isEmpty else { return Data() }
            return PDFAES256Crypto.aesCBC(encrypt: false, key: objKey, iv: iv, data: body, pkcs7: true)
        }
    }

    private static func padPassword(_ raw: Data) -> Data {
        var out = Data(raw.prefix(32))
        if out.count < 32 {
            out.append(contentsOf: padding.prefix(32 - out.count))
        }
        return out
    }

    private static func deriveAndVerify(paddedUser: Data, o: Data, u: Data, pBytes: Data,
                                        fileID: Data, r: Int, keyLen: Int, encryptMetadata: Bool) -> Data? {
        var input = Data()
        input.append(paddedUser)
        input.append(o)
        input.append(pBytes)
        input.append(fileID)
        if r >= 4 && !encryptMetadata {
            input.append(contentsOf: [0xFF, 0xFF, 0xFF, 0xFF])
        }
        var digest = Data(Insecure.MD5.hash(data: input))
        if r >= 3 {
            for _ in 0..<50 {
                digest = Data(Insecure.MD5.hash(data: digest.prefix(keyLen)))
            }
        }
        let key = Data(digest.prefix(keyLen))

        if r == 2 {
            return rc4(key: key, data: Data(padding)) == u ? key : nil
        }
        var uInput = Data(padding)
        uInput.append(fileID)
        var val = rc4(key: key, data: Data(Insecure.MD5.hash(data: uInput)))
        for i in 1...19 {
            let iterKey = Data(key.map { $0 ^ UInt8(i) })
            val = rc4(key: iterKey, data: val)
        }
        return val == u.prefix(16) ? key : nil
    }

    private static func recoverUserPassword(paddedOwner: Data, o: Data, r: Int, keyLen: Int) -> Data? {
        var digest = Data(Insecure.MD5.hash(data: paddedOwner))
        if r >= 3 {
            for _ in 0..<50 {
                digest = Data(Insecure.MD5.hash(data: digest))
            }
        }
        let ownerKey = Data(digest.prefix(keyLen))
        if r == 2 {
            return rc4(key: ownerKey, data: o)
        }
        var val = o
        for i in stride(from: 19, through: 0, by: -1) {
            let iterKey = Data(ownerKey.map { $0 ^ UInt8(i) })
            val = rc4(key: iterKey, data: val)
        }
        return val
    }

    static func rc4(key: Data, data: Data) -> Data {
        guard !key.isEmpty else { return data }
        var s = Array(0..<256).map(UInt8.init)
        let keyBytes = Array(key)
        var j = 0
        for i in 0..<256 {
            j = (j + Int(s[i]) + Int(keyBytes[i % keyBytes.count])) & 0xFF
            s.swapAt(i, j)
        }
        var out = Data(count: data.count)
        var i = 0
        j = 0
        for idx in 0..<data.count {
            i = (i + 1) & 0xFF
            j = (j + Int(s[i])) & 0xFF
            s.swapAt(i, j)
            let k = s[(Int(s[i]) + Int(s[j])) & 0xFF]
            out[idx] = data[data.startIndex + idx] ^ k
        }
        return out
    }
}
