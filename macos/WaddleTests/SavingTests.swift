import AppKit
import CryptoKit
import PDFKit
import XCTest
@testable import Waddle

/// Saving through a real WaddleDocument and its window, the way the menus and close prompts do it.
final class SavingTests: XCTestCase {
    /// Saves like the Save button of a close or quit prompt: NSDocument calls this one, not `save(_:)`.
    /// Returns what the prompt is told, which decides whether the window closes.
    @MainActor private func saveFromPrompt(_ doc: WaddleDocument) -> Bool? {
        let reply = SaveReply()
        doc.save(withDelegate: reply, didSave: #selector(SaveReply.document(_:didSave:contextInfo:)), contextInfo: nil)
        wait { reply.saved != nil }
        return reply.saved
    }

    @MainActor private func notes(in url: URL) throws -> [String?] {
        try XCTUnwrap(PDFDocument(data: Data(contentsOf: url))?.page(at: 0)).annotations
            .filter { AnnotationFactory.subtype($0) == "Text" }.map(\.contents)
    }

    @MainActor private func type(_ text: String, into view: WaddlePDFView) throws {
        try XCTUnwrap(view.noteEditor.textView).insertText(text, replacementRange: NSRange(location: NSNotFound, length: 0))
    }

    // MARK: Notes still being typed

    @MainActor func testSaveIncludesNewNoteStillOpen() throws {
        let (doc, view, url) = try open(TestPDF.blank(pages: 1))
        view.placeOrEditNote(at: NSPoint(x: view.bounds.midX, y: view.bounds.midY))
        try type("Typed, not closed", into: view)
        doc.save(nil)
        wait { !doc.isDocumentEdited }
        XCTAssertEqual(try notes(in: url), ["Typed, not closed"])
    }

    @MainActor func testClosingIncludesEditedNoteStillOpen() throws {
        let pdf = TestPDF.blank(pages: 1)
        pdf.page(at: 0)!.addAnnotation(AnnotationFactory.note(at: NSPoint(x: 300, y: 400), color: .yellow, contents: "Old"))
        let (doc, view, url) = try open(pdf)
        let page = try XCTUnwrap(doc.pdf?.page(at: 0))
        let note = try XCTUnwrap(page.annotations.first { AnnotationFactory.subtype($0) == "Text" })
        view.noteEditor.show(note, on: page, isNew: false)
        try type(" and new", into: view)
        doc.commitEditing()                                     // the first thing canClose and Quit do
        XCTAssertTrue(doc.isDocumentEdited, "otherwise closing wouldn't offer to save")
        XCTAssertEqual(saveFromPrompt(doc), true)
        XCTAssertEqual(try notes(in: url), ["Old and new"])
    }

    /// AppKit closes the note's popover before it asks the document whether it can close.
    @MainActor func testCloseButtonAsksAboutANoteStillOpen() throws {
        let pdf = TestPDF.blank(pages: 1)
        pdf.page(at: 0)!.addAnnotation(AnnotationFactory.note(at: NSPoint(x: 300, y: 400), color: .yellow, contents: "Old"))
        let (doc, view, _) = try open(pdf)
        let window = try XCTUnwrap(doc.windowForSheet)
        window.alphaValue = 0
        window.orderFront(nil)                                  // AppKit skips the popover of a window that isn't shown
        let page = try XCTUnwrap(doc.pdf?.page(at: 0))
        let note = try XCTUnwrap(page.annotations.first { AnnotationFactory.subtype($0) == "Text" })
        view.noteEditor.show(note, on: page, isNew: false)
        try type(" and new", into: view)
        RunLoop.main.run(until: Date(timeIntervalSinceNow: 0.5))
        window.performClose(nil)
        wait { window.attachedSheet != nil }
        XCTAssertNotNil(window.attachedSheet, "closing must ask about the note")
        XCTAssertEqual(note.contents, "Old and new")
        if let sheet = window.attachedSheet { window.endSheet(sheet, returnCode: .cancel) }
    }

    /// The first popover's closing animation is still running when the second note opens.
    @MainActor func testOpeningAnotherNoteKeepsBothTexts() throws {
        let (doc, view, _) = try open(TestPDF.blank(pages: 1))
        let page = try XCTUnwrap(doc.pdf?.page(at: 0))
        let first = AnnotationFactory.note(at: NSPoint(x: 100, y: 400), color: .yellow)
        let second = AnnotationFactory.note(at: NSPoint(x: 300, y: 400), color: .yellow)
        page.addAnnotation(first)
        page.addAnnotation(second)
        view.noteEditor.show(first, on: page, isNew: true)
        try type("First", into: view)
        view.noteEditor.show(second, on: page, isNew: true)
        RunLoop.main.run(until: Date(timeIntervalSinceNow: 1))   // the first popover reports that it closed
        try type("Second", into: view)
        view.endEditing()
        XCTAssertEqual(page.annotations.filter { AnnotationFactory.subtype($0) == "Text" }.map(\.contents),
                       ["First", "Second"])
    }

    // MARK: Changed by another program

    /// AppKit asks this itself, as long as `fileModificationDate` is left alone when the file changes.
    @MainActor func testSavingAsksBeforeReplacingANewerFile() throws {
        let (doc, _, url) = try open(TestPDF.blank(pages: 1))
        doc.updateChangeCount(.changeDone)
        XCTAssertTrue(TestPDF.blank(pages: 3).write(to: url))
        try FileManager.default.setAttributes([.modificationDate: Date(timeIntervalSinceNow: 60)], ofItemAtPath: url.path)
        let newer = try Data(contentsOf: url)
        RunLoop.main.run(until: Date(timeIntervalSinceNow: 1))   // the file watcher notices

        let window = try XCTUnwrap(doc.windowForSheet)
        doc.save(nil)
        wait { window.attachedSheet != nil }
        XCTAssertNotNil(window.attachedSheet)
        XCTAssertEqual(try Data(contentsOf: url), newer)
        if let sheet = window.attachedSheet { window.endSheet(sheet, returnCode: .cancel) }
    }

    /// Replaces the file with one of `pages` pages and lets the file watcher see it.
    @MainActor private func replace(_ url: URL, pages: Int, until condition: () -> Bool) throws {
        XCTAssertTrue(TestPDF.blank(pages: pages).write(to: url))
        try FileManager.default.setAttributes([.modificationDate: Date(timeIntervalSinceNow: 60)], ofItemAtPath: url.path)
        wait(for: condition)
    }

    @MainActor func testChangedFileDoesNotReplaceTextBeingTyped() throws {
        let (doc, view, url) = try open(TestPDF.blank(pages: 1))
        view.placeOrEditNote(at: NSPoint(x: view.bounds.midX, y: view.bounds.midY))
        try type("Not closed yet", into: view)
        let window = try XCTUnwrap(view.window)
        try replace(url, pages: 3) { window.subtitle.contains("Changed on disk") }
        XCTAssertTrue(window.subtitle.contains("Changed on disk"))
        view.endEditing()
        XCTAssertEqual(doc.pdf?.page(at: 0)?.annotations.first?.contents, "Not closed yet")

        let copy = TestPDF.tempURL()
        defer { try? FileManager.default.removeItem(at: copy) }
        var saved = false
        doc.save(to: copy, ofType: "com.adobe.pdf", for: .saveAsOperation) { error in saved = error == nil }
        wait { saved }
        XCTAssertFalse(window.subtitle.contains("Changed on disk"), "nothing is unsaved any more")
    }

    @MainActor func testReloadStaysOnThePageWhenPagesAreNotRemembered() throws {
        UserDefaults.standard.set(false, forKey: Preferences.Key.rememberLastPage)
        defer { UserDefaults.standard.removeObject(forKey: Preferences.Key.rememberLastPage) }
        let (doc, view, url) = try open(TestPDF.blank(pages: 5))
        var opened = false
        DispatchQueue.main.async { opened = true }      // after the reader's own block, which goes to the first page
        wait { opened }
        view.scaleFactor = 2
        view.go(to: try XCTUnwrap(doc.pdf?.page(at: 3)))
        doc.setViewRotation(90)
        let isOnPage4 = { view.currentPage.flatMap { view.document?.index(for: $0) } == 3 }
        wait(for: isOnPage4)
        try replace(url, pages: 6) { view.document?.pageCount == 6 }
        wait(for: isOnPage4)
        XCTAssertEqual(view.document?.pageCount, 6)
        XCTAssertEqual(view.currentPage.flatMap { view.document?.index(for: $0) }, 3)
        XCTAssertEqual(view.scaleFactor, 2, accuracy: 0.001)
        XCTAssertEqual(doc.viewRotation, 90)
    }

    // MARK: Bookmarks

    @MainActor func testRemovingABookmarkInTheSidebarLeavesTheOthersAlone() throws {
        let (doc, view, url) = try open(TestPDF.blank(pages: 5))
        let copy = TestPDF.tempURL()
        defer {
            for file in [url, copy] { Preferences.setBookmarks([], for: file.path) }
            try? FileManager.default.removeItem(at: copy)
        }
        let split = try XCTUnwrap(view.window?.contentViewController as? DocumentSplitViewController)
        let list = try XCTUnwrap(split.sidebar.children.compactMap { $0 as? ListPaneViewController }.first)
        let table = try XCTUnwrap(list.view.subviews.compactMap { ($0 as? NSScrollView)?.documentView as? NSTableView }.first)

        Preferences.setBookmarks([1, 3, 89], for: url.path)     // the last one is from when the file was longer
        split.sidebar.reloadBookmarks()
        list.onRemove?(0)
        XCTAssertEqual(Preferences.bookmarks(for: url.path), [3, 89])

        var saved = false
        doc.save(to: copy, ofType: "com.adobe.pdf", for: .saveAsOperation) { error in saved = error == nil }
        wait { saved }
        XCTAssertEqual(table.numberOfRows, 1, "page 90 isn't listed: the file has 5")
        XCTAssertEqual(Preferences.bookmarks(for: copy.path), [3, 89])
        XCTAssertEqual(Preferences.bookmarks(for: url.path), [3, 89])
    }

    // MARK: Encryption

    /// Opens the saved file with `password` and says what that allows; nil if it doesn't open.
    @MainActor private func access(to url: URL, with password: String) throws -> PDFDocument? {
        let pdf = try XCTUnwrap(PDFDocument(data: Data(contentsOf: url)))
        XCTAssertTrue(pdf.isEncrypted)
        XCTAssertTrue(pdf.isLocked)
        return pdf.unlock(withPassword: password) ? pdf : nil
    }

    @MainActor func testSavingKeepsBothPasswordsAndTheRestrictions() throws {
        for password in ["user", "owner"] {
            let (doc, _, url) = try open(TestPDF.encrypted(user: "user", owner: "owner"), password: password)
            doc.askBeforeSaving = { _, reply in XCTFail("nothing to warn about"); reply(false) }
            doc.pdf?.page(at: 0)?.addAnnotation(AnnotationFactory.note(at: .zero, color: .yellow, contents: "Added"))
            XCTAssertEqual(saveFromPrompt(doc), true)

            let asUser = try XCTUnwrap(access(to: url, with: "user"), "opened with the \(password) password")
            XCTAssertEqual(asUser.permissionsStatus, .user)
            XCTAssertFalse(asUser.allowsCopying)
            XCTAssertTrue(asUser.allowsCommenting)
            XCTAssertEqual(asUser.page(at: 0)?.annotations.first?.contents, "Added")
            XCTAssertEqual(try access(to: url, with: "owner")?.permissionsStatus, .owner)
        }
    }

    /// Saving an AES-256 (V=5, R=6) PDF preserves `/AESV3`, both passwords, all permissions, and added annotations
    /// without showing a downgrade warning. The fixture's passwords are "user" and "owner", and only the owner
    /// may copy: `mutool clean -E aes-256 -U user -O owner -P -20 mupdf-annots.pdf aes256.pdf`.
    @MainActor func testSavingA256BitFileKeepsBothPasswordsPermissionsAndCipher() throws {
        let fixture = try XCTUnwrap(Bundle(for: Self.self).url(forResource: "aes256", withExtension: "pdf"))
        for password in ["user", "owner"] {
            let (doc, _, url) = try open(Data(contentsOf: fixture), password: password)
            doc.askBeforeSaving = { _, reply in XCTFail("nothing to warn about when preserving AES-256"); reply(false) }

            let noteText = "Saved (\(password)) \\123"
            doc.pdf?.page(at: 0)?.addAnnotation(AnnotationFactory.note(at: NSPoint(x: 100, y: 100), color: .yellow, contents: noteText))
            XCTAssertEqual(saveFromPrompt(doc), true)

            // A second save on the same open document must also preserve AES-256 without warning.
            doc.pdf?.page(at: 0)?.addAnnotation(AnnotationFactory.note(at: NSPoint(x: 150, y: 100), color: .yellow, contents: "Second save"))
            XCTAssertEqual(saveFromPrompt(doc), true)

            let savedBytes = try Data(contentsOf: url)
            XCTAssertNotNil(savedBytes.range(of: Data("/AESV3".utf8)), "must stay AES-256 (\(password))")
            XCTAssertNotNil(savedBytes.range(of: Data("/V 5".utf8)))
            XCTAssertNotNil(savedBytes.range(of: Data("/R 6".utf8)))

            let asUser = try XCTUnwrap(access(to: url, with: "user"), "user password must still open (\(password))")
            XCTAssertEqual(asUser.permissionsStatus, .user)
            XCTAssertFalse(asUser.allowsCopying)
            XCTAssertTrue(asUser.allowsCommenting)
            let contents = asUser.page(at: 0)?.annotations.compactMap(\.contents) ?? []
            XCTAssertTrue(contents.contains(noteText), "added annotation missing: \(contents)")
            XCTAssertTrue(contents.contains("Second save"), "second save annotation missing: \(contents)")

            let asOwner = try XCTUnwrap(access(to: url, with: "owner"), "owner password must still open (\(password))")
            XCTAssertEqual(asOwner.permissionsStatus, .owner)
            XCTAssertTrue(asOwner.allowsCopying)
            XCTAssertTrue(asOwner.allowsCommenting)
            XCTAssertNil(try access(to: url, with: "wrong"))
        }
    }

    /// Standard V=5 R=5 (SHA-256 direct) AES-256 PDFs also preserve both passwords, permissions, and `/AESV3`.
    @MainActor func testSavingA256BitR5FileKeepsBothPasswordsAndPermissions() throws {
        let data = try makeAES256PDF(revision: 5, user: "user5", owner: "owner5", permissions: -20)
        for password in ["user5", "owner5"] {
            let (doc, _, url) = try open(data, password: password)
            doc.askBeforeSaving = { _, reply in XCTFail("no warning expected for R=5 AES-256"); reply(false) }
            doc.pdf?.page(at: 0)?.addAnnotation(AnnotationFactory.note(at: .zero, color: .yellow, contents: "R5 \(password)"))
            XCTAssertEqual(saveFromPrompt(doc), true)

            let savedBytes = try Data(contentsOf: url)
            XCTAssertNotNil(savedBytes.range(of: Data("/AESV3".utf8)))
            XCTAssertNotNil(savedBytes.range(of: Data("/R 5".utf8)))

            let asUser = try XCTUnwrap(access(to: url, with: "user5"))
            XCTAssertEqual(asUser.permissionsStatus, .user)
            XCTAssertFalse(asUser.allowsCopying)
            XCTAssertTrue(asUser.page(at: 0)?.annotations.compactMap(\.contents).contains("R5 \(password)") == true)

            let asOwner = try XCTUnwrap(access(to: url, with: "owner5"))
            XCTAssertEqual(asOwner.permissionsStatus, .owner)
            XCTAssertTrue(asOwner.allowsCopying)
        }
    }

    /// When `/EncryptMetadata false` is set, `/Type /Metadata` streams remain unencrypted after saving.
    @MainActor func testSavingA256BitFileWithUnencryptedMetadataKeepsMetadataPlaintext() throws {
        let xmpMarker = "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\">WaddleTestXMP</x:xmpmeta>"
        let data = try makeAES256PDF(
            revision: 6, user: "user", owner: "owner", permissions: -20,
            encryptMetadata: false, metadataXML: xmpMarker
        )
        let enc = try XCTUnwrap(PDFAES256Crypto.parseEncryption(from: data))
        XCTAssertFalse(enc.encryptMetadata)
        let fek = try XCTUnwrap(PDFAES256Crypto.unwrapFileEncryptionKey(password: "user", encryption: enc))

        // Verify direct re-encryption skips encrypting the `/Type /Metadata` stream while encrypting strings.
        let plainWithMeta = makePlaintextPDF(metadataXML: xmpMarker, indirectLength: true)
        let reencrypted = try XCTUnwrap(PDFClassicReencryptor.reencrypt(
            pdfKitData: plainWithMeta, encryption: enc, fileEncryptionKey: fek, unlockPassword: "user"
        ))
        XCTAssertNotNil(reencrypted.range(of: Data(xmpMarker.utf8)), "metadata stream must stay plaintext")
        XCTAssertNil(reencrypted.range(of: Data("SecretTitle".utf8)), "non-metadata strings must be encrypted")

        // Also verify full WaddleDocument save round-trip with both passwords.
        for password in ["user", "owner"] {
            let (doc, _, url) = try open(data, password: password)
            doc.askBeforeSaving = { _, reply in XCTFail("no warning expected for EncryptMetadata false"); reply(false) }
            doc.pdf?.page(at: 0)?.addAnnotation(AnnotationFactory.note(at: .zero, color: .yellow, contents: "Meta \(password)"))
            XCTAssertEqual(saveFromPrompt(doc), true)

            let savedBytes = try Data(contentsOf: url)
            XCTAssertNotNil(savedBytes.range(of: Data("/EncryptMetadata false".utf8)))
            XCTAssertNotNil(savedBytes.range(of: Data("/AESV3".utf8)))
            XCTAssertEqual(try access(to: url, with: "user")?.permissionsStatus, .user)
            XCTAssertEqual(try access(to: url, with: "owner")?.permissionsStatus, .owner)
        }
    }

    /// AES-256 PDFs using `/ObjStm` object streams and `/XRef` cross-reference streams also save cleanly.
    @MainActor func testSavingA256BitObjStmAndXRefStreamFileKeepsProtection() throws {
        let data = try makeAES256PDF(
            revision: 6, user: "user", owner: "owner", permissions: -20, useObjStmAndXRefStream: true
        )
        XCTAssertNotNil(data.range(of: Data("/ObjStm".utf8)))
        XCTAssertNotNil(data.range(of: Data("/XRef".utf8)))

        for password in ["user", "owner"] {
            let (doc, _, url) = try open(data, password: password)
            doc.askBeforeSaving = { _, reply in XCTFail("no warning expected for ObjStm/XRef AES-256"); reply(false) }
            doc.pdf?.page(at: 0)?.addAnnotation(AnnotationFactory.note(at: .zero, color: .yellow, contents: "XRef \(password)"))
            XCTAssertEqual(saveFromPrompt(doc), true)

            let savedBytes = try Data(contentsOf: url)
            XCTAssertNotNil(savedBytes.range(of: Data("/AESV3".utf8)))
            let asUser = try XCTUnwrap(access(to: url, with: "user"))
            XCTAssertEqual(asUser.permissionsStatus, .user)
            XCTAssertFalse(asUser.allowsCopying)
            XCTAssertTrue(asUser.page(at: 0)?.annotations.compactMap(\.contents).contains("XRef \(password)") == true)
            XCTAssertEqual(try access(to: url, with: "owner")?.permissionsStatus, .owner)
        }
    }

    /// Linearized AES-256 PDFs point `startxref` at a first-page xref near the start of the file while the
    /// indirect `/Encrypt` object lives later in the body (indexed via `/Prev`). Saving must still preserve AES-256.
    @MainActor func testSavingLinearizedLayoutA256BitFileKeepsProtection() throws {
        let data = try makeLinearizedLayoutAES256PDF(user: "user", owner: "owner", permissions: -20)
        for password in ["user", "owner"] {
            let (doc, _, url) = try open(data, password: password)
            doc.askBeforeSaving = { _, reply in XCTFail("no warning expected for linearized AES-256"); reply(false) }
            doc.pdf?.page(at: 0)?.addAnnotation(AnnotationFactory.note(at: .zero, color: .yellow, contents: "Lin \(password)"))
            XCTAssertEqual(saveFromPrompt(doc), true)

            let savedBytes = try Data(contentsOf: url)
            XCTAssertNotNil(savedBytes.range(of: Data("/AESV3".utf8)))
            let asUser = try XCTUnwrap(access(to: url, with: "user"))
            XCTAssertEqual(asUser.permissionsStatus, .user)
            XCTAssertFalse(asUser.allowsCopying)
            XCTAssertTrue(asUser.page(at: 0)?.annotations.compactMap(\.contents).contains("Lin \(password)") == true)
            XCTAssertEqual(try access(to: url, with: "owner")?.permissionsStatus, .owner)
        }
    }

    /// Exotic/unsupported V=5 variants reject cleanly and fall back to the existing warning + 128-bit path,
    /// and re-encryption handles indirect stream `/Length`, literal escapes, hex strings, and empty strings.
    @MainActor func testUnsupportedV5VariantFallsBackAndReencryptorHandlesEdgeCases() throws {
        // An `/Encrypt` dict with a custom crypt filter name is intentionally unsupported -> warning + 128-bit fallback.
        let exotic = try makeAES256PDF(revision: 6, user: "user", owner: "owner", permissions: -20, cfName: "CustomCF")
        XCTAssertNil(PDFAES256Crypto.parseEncryption(from: exotic))

        // If PDFKit can open the exotic file, verify WaddleDocument warns and falls back cleanly.
        if let probe = PDFDocument(data: exotic), probe.isEncrypted, probe.unlock(withPassword: "user") {
            let (doc, _, url) = try open(exotic, password: "user")
            var asked = 0, answer = false
            doc.askBeforeSaving = { warning, reply in XCTAssertEqual(warning, .protection); asked += 1; reply(answer) }
            doc.updateChangeCount(.changeDone)
            XCTAssertEqual(saveFromPrompt(doc), false)
            XCTAssertEqual(try Data(contentsOf: url), exotic, "Cancel leaves the file alone")

            answer = true
            XCTAssertEqual(saveFromPrompt(doc), true)
            XCTAssertEqual(asked, 2)
            let saved = try XCTUnwrap(access(to: url, with: "user"))
            XCTAssertFalse(saved.allowsCopying)
            XCTAssertNil(try access(to: url, with: "owner"))
        }

        // Verify indirect `/Length`, nested dicts/arrays, escaped parens/octal, odd-digit hex, and empty strings.
        let fixture = try XCTUnwrap(Bundle(for: Self.self).url(forResource: "aes256", withExtension: "pdf"))
        let enc = try XCTUnwrap(PDFAES256Crypto.parseEncryption(from: Data(contentsOf: fixture)))
        let fek = try XCTUnwrap(PDFAES256Crypto.unwrapFileEncryptionKey(password: "user", encryption: enc))
        let tricky = makePlaintextPDF(metadataXML: nil, indirectLength: true)
        let out = try XCTUnwrap(PDFClassicReencryptor.reencrypt(
            pdfKitData: tricky, encryption: enc, fileEncryptionKey: fek, unlockPassword: "user"
        ))
        let doc = try XCTUnwrap(PDFDocument(data: out))
        XCTAssertTrue(doc.isEncrypted)
        XCTAssertTrue(doc.unlock(withPassword: "user"))
        XCTAssertEqual(doc.documentAttributes?[PDFDocumentAttribute.titleAttribute] as? String, "SecretTitle (a\\b)\nA")
        XCTAssertEqual(doc.documentAttributes?[PDFDocumentAttribute.authorAttribute] as? String, "P")
        // PDFKit omits empty Info strings from documentAttributes, so decrypt /Subject directly to verify 32-byte AES-CBC padding.
        let subjectMarker = Data("/Subject <".utf8)
        let subjectStart = try XCTUnwrap(out.range(of: subjectMarker)).upperBound
        var subjScanner = PDFScanner(data: out, pos: subjectStart - out.startIndex - 1)
        var collected: [(Range<Int>, Data)] = []
        var hasRef = false
        let parsedSubj = try XCTUnwrap(subjScanner.parseValue(collectStrings: &collected, foundIndirectRef: &hasRef))
        let subjCipher = try XCTUnwrap(parsedSubj.value.stringValue)
        XCTAssertEqual(subjCipher.count, 32, "empty string must be 16-byte IV + 16-byte PKCS#7 padding")
        let subjPlain = try XCTUnwrap(PDFAES256Crypto.aesCBC(
            encrypt: false, key: fek, iv: Data(subjCipher.prefix(16)), data: Data(subjCipher.dropFirst(16)), pkcs7: true
        ))
        XCTAssertEqual(subjPlain, Data())
    }

    // MARK: Signatures

    @MainActor func testEverySaveWarnsAboutSignaturesOnce() throws {
        let (doc, _, url) = try open(TestPDF.withSignatureField())
        let original = try Data(contentsOf: url)
        var asked = 0, answer = false
        doc.askBeforeSaving = { warning, reply in XCTAssertEqual(warning, .signatures); asked += 1; reply(answer) }

        doc.updateChangeCount(.changeDone)
        XCTAssertEqual(saveFromPrompt(doc), false, "Cancel must also cancel the close or quit")
        XCTAssertEqual(asked, 1)
        XCTAssertEqual(try Data(contentsOf: url), original)
        XCTAssertTrue(doc.isDocumentEdited)

        doc.save(nil)
        XCTAssertEqual(asked, 2, "a cancelled save warns again")
        XCTAssertEqual(try Data(contentsOf: url), original)

        answer = true
        XCTAssertEqual(saveFromPrompt(doc), true)
        XCTAssertEqual(asked, 3)
        XCTAssertNotEqual(try Data(contentsOf: url), original)
        XCTAssertFalse(doc.isDocumentEdited)

        doc.updateChangeCount(.changeDone)
        doc.save(nil)
        wait { !doc.isDocumentEdited }
        XCTAssertFalse(doc.isDocumentEdited)
        XCTAssertEqual(asked, 3, "once the user agreed, it isn't asked again")
    }

    @MainActor func testNoSignatureWarningWithoutSignatureField() throws {
        let (doc, _, _) = try open(TestPDF.blank(pages: 1))
        doc.askBeforeSaving = { _, reply in XCTFail("nothing to warn about"); reply(false) }
        doc.updateChangeCount(.changeDone)
        XCTAssertEqual(saveFromPrompt(doc), true)
    }
}

/// NSDocument reports the result of a save through an Objective-C selector.
private final class SaveReply: NSObject {
    var saved: Bool?
    @objc func document(_ document: NSDocument, didSave: Bool, contextInfo: UnsafeMutableRawPointer?) { saved = didSave }
}

// MARK: - Pure-Swift AES-256 PDF builders for tests

private func hexEncode(_ data: Data) -> String {
    data.map { String(format: "%02X", $0) }.joined()
}

private func makePlaintextPDF(metadataXML: String?, indirectLength: Bool) -> Data {
    let streamBody = Data("BT /F1 12 Tf 72 720 Td (Hello) Tj ET".utf8)
    var objects: [Data] = [
        Data("<< /Type /Catalog /Pages 2 0 R\(metadataXML != nil ? " /Metadata 7 0 R" : "") >>".utf8),
        Data("<< /Type /Pages /Kids [3 0 R] /Count 1 >>".utf8),
        Data("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Contents 4 0 R >>".utf8),
    ]
    let lenToken = indirectLength ? "6 0 R" : "\(streamBody.count)"
    var sObj = Data("<< /Length \(lenToken) >>\nstream\n".utf8)
    sObj.append(streamBody)
    sObj.append(Data("\nendstream".utf8))
    objects.append(sObj)
    // Includes escaped parens, backslash, octal \101 ('A'), line continuation, empty string, and odd-digit hex <5>.
    objects.append(Data("<< /Title (SecretTitle \\(a\\\\b\\)\\n\\\n\\101) /Subject () /Author <5> >>".utf8))
    objects.append(Data("\(streamBody.count)".utf8))
    if let xml = metadataXML {
        let xmlData = Data(xml.utf8)
        var mObj = Data("<< /Type /Metadata /Subtype /XML /Length \(xmlData.count) >>\nstream\n".utf8)
        mObj.append(xmlData)
        mObj.append(Data("\nendstream".utf8))
        objects.append(mObj)
    }

    var out = Data("%PDF-1.7\n".utf8)
    var offsets: [Int] = []
    for (i, body) in objects.enumerated() {
        offsets.append(out.count)
        out.append(Data("\(i + 1) 0 obj\n".utf8))
        out.append(body)
        out.append(Data("\nendobj\n".utf8))
    }
    let xref = out.count
    out.append(Data("xref\n0 \(objects.count + 1)\n0000000000 65535 f \n".utf8))
    for off in offsets { out.append(Data(String(format: "%010d 00000 n \n", off).utf8)) }
    out.append(Data("trailer\n<< /Size \(objects.count + 1) /Root 1 0 R /Info 5 0 R >>\nstartxref\n\(xref)\n%%EOF\n".utf8))
    return out
}

private func makeAES256PDF(
    revision: Int, user: String, owner: String, permissions: Int32,
    encryptMetadata: Bool = true, metadataXML: String? = nil,
    useObjStmAndXRefStream: Bool = false, cfName: String = "StdCF"
) throws -> Data {
    let fek = try XCTUnwrap(PDFAES256Crypto.randomBytes(count: 32))
    let uValSalt = try XCTUnwrap(PDFAES256Crypto.randomBytes(count: 8))
    let uKeySalt = try XCTUnwrap(PDFAES256Crypto.randomBytes(count: 8))
    let oValSalt = try XCTUnwrap(PDFAES256Crypto.randomBytes(count: 8))
    let oKeySalt = try XCTUnwrap(PDFAES256Crypto.randomBytes(count: 8))
    let userBytes = Data(user.utf8)
    let ownerBytes = Data(owner.utf8)
    func hash(_ pw: Data, _ salt: Data, _ u: Data) -> Data {
        revision == 5 ? Data(SHA256.hash(data: pw + salt + u))
            : PDFAES256Crypto.hashR6(password: pw, salt: salt, uData: u)
    }

    let u = hash(userBytes, uValSalt, Data()) + uValSalt + uKeySalt
    let o = hash(ownerBytes, oValSalt, u) + oValSalt + oKeySalt
    let zeroIV = Data(count: 16)
    let ue = try XCTUnwrap(PDFAES256Crypto.aesCBC(encrypt: true, key: hash(userBytes, uKeySalt, Data()), iv: zeroIV, data: fek, pkcs7: false))
    let oe = try XCTUnwrap(PDFAES256Crypto.aesCBC(encrypt: true, key: hash(ownerBytes, oKeySalt, u), iv: zeroIV, data: fek, pkcs7: false))

    var permsPlain = Data(count: 16)
    let pLE = permissions.littleEndian
    withUnsafeBytes(of: pLE) { permsPlain.replaceSubrange(0..<4, with: $0) }
    permsPlain.replaceSubrange(4..<8, with: [0xFF, 0xFF, 0xFF, 0xFF])
    permsPlain[8] = encryptMetadata ? UInt8(ascii: "T") : UInt8(ascii: "F")
    permsPlain.replaceSubrange(9..<12, with: Data("adb".utf8))
    permsPlain.replaceSubrange(12..<16, with: Data("1234".utf8))
    let perms = try XCTUnwrap(PDFAES256Crypto.aesECB(encrypt: true, key: fek, data: permsPlain))

    let encryptDict = Data("""
    << /Filter /Standard /V 5 /R \(revision) /Length 256 /P \(permissions) \
    /EncryptMetadata \(encryptMetadata ? "true" : "false") /StmF /\(cfName) /StrF /\(cfName) \
    /CF << /\(cfName) << /AuthEvent /DocOpen /CFM /AESV3 /Length 32 >> >> \
    /U <\(hexEncode(u))> /O <\(hexEncode(o))> /UE <\(hexEncode(ue))> /OE <\(hexEncode(oe))> \
    /Perms <\(hexEncode(perms))> >>
    """.utf8)

    if useObjStmAndXRefStream {
        let obj1 = Data("<< /Type /Catalog /Pages 2 0 R >>".utf8)
        let obj2 = Data("<< /Type /Pages /Kids [3 0 R] /Count 1 >>".utf8)
        let obj3 = Data("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>".utf8)
        let header = Data("2 0 3 \(obj2.count + 1)\n".utf8)
        var stmPlain = header
        stmPlain.append(obj2); stmPlain.append(0x0A)
        stmPlain.append(obj3)
        let stmEnc = try XCTUnwrap(PDFAES256Crypto.encryptAES256CBC(stmPlain, key: fek))

        var out = Data("%PDF-1.7\n".utf8)
        let off1 = out.count
        out.append(Data("1 0 obj\n".utf8))
        out.append(obj1)
        out.append(Data("\nendobj\n".utf8))
        let off4 = out.count
        out.append(Data("4 0 obj\n<< /Type /ObjStm /N 2 /First \(header.count) /Length \(stmEnc.count) >>\nstream\n".utf8))
        out.append(stmEnc)
        out.append(Data("\nendstream\nendobj\n".utf8))
        let off5 = out.count
        out.append(Data("5 0 obj\n".utf8))
        out.append(encryptDict)
        out.append(Data("\nendobj\n".utf8))
        let off6 = out.count

        func xrefEntry(_ type: UInt8, _ f2: UInt32, _ f3: UInt16) -> Data {
            var d = Data([type])
            var b2 = f2.bigEndian; var b3 = f3.bigEndian
            withUnsafeBytes(of: &b2) { d.append(contentsOf: $0) }
            withUnsafeBytes(of: &b3) { d.append(contentsOf: $0) }
            return d
        }
        var xrefData = Data()
        xrefData.append(xrefEntry(0, 0, 65535))
        xrefData.append(xrefEntry(1, UInt32(off1), 0))
        xrefData.append(xrefEntry(2, 4, 0))
        xrefData.append(xrefEntry(2, 4, 1))
        xrefData.append(xrefEntry(1, UInt32(off4), 0))
        xrefData.append(xrefEntry(1, UInt32(off5), 0))
        xrefData.append(xrefEntry(1, UInt32(off6), 0))

        let idHex = hexEncode(try XCTUnwrap(PDFAES256Crypto.randomBytes(count: 16)))
        out.append(Data("6 0 obj\n<< /Type /XRef /Size 7 /Root 1 0 R /Encrypt 5 0 R /ID [<\(idHex)> <\(idHex)>] /W [1 4 2] /Length \(xrefData.count) >>\nstream\n".utf8))
        out.append(xrefData)
        out.append(Data("\nendstream\nendobj\nstartxref\n\(off6)\n%%EOF\n".utf8))
        return out
    }

    // Classic xref AES-256 PDF (works even for custom CF names).
    let plain = makePlaintextPDF(metadataXML: metadataXML, indirectLength: false)
    let enc = PDFAES256Encryption(
        revision: revision, permissions: permissions, encryptMetadata: encryptMetadata,
        encryptStreams: true, encryptStrings: true, u: u, o: o, ue: ue, oe: oe, perms: perms,
        rawEncryptDict: encryptDict
    )
    return try XCTUnwrap(PDFClassicReencryptor.reencrypt(
        pdfKitData: plain, encryption: enc, fileEncryptionKey: fek, unlockPassword: ""
    ))
}

/// Builds a linearized-layout AES-256 PDF where the final `startxref` points to a first-page `xref`/`trailer`
/// near the start of the file (with `/Encrypt 4 0 R` and `/Prev` pointing to the main `xref`), while `4 0 obj`
/// (`/Encrypt`) lives *after* that first-page `xref`.
private func makeLinearizedLayoutAES256PDF(user: String, owner: String, permissions: Int32) throws -> Data {
    let base = try makeAES256PDF(revision: 6, user: user, owner: owner, permissions: permissions)
    let enc = try XCTUnwrap(PDFAES256Crypto.parseEncryption(from: base))
    let idHex = hexEncode(try XCTUnwrap(PDFAES256Crypto.randomBytes(count: 16)))

    // Reserve fixed-width `/Prev` digits in the first-page trailer near the top of the file.
    var out = Data("%PDF-1.7\n".utf8)
    let off1 = out.count
    out.append(Data("1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n".utf8))
    let firstXRefOffset = out.count
    out.append(Data("xref\n1 1\n".utf8))
    out.append(Data(String(format: "%010d 00000 n \n", off1).utf8))
    let prevPlaceholder = "0000000000"
    let prevMarker = Data("/Prev \(prevPlaceholder)".utf8)
    out.append(Data("trailer\n<< /Size 5 /Root 1 0 R /Encrypt 4 0 R /ID [<\(idHex)> <\(idHex)>] /Prev \(prevPlaceholder) >>\n".utf8))
    out.append(Data("startxref\n0\n%%EOF\n".utf8))

    // Remaining body objects (including `/Encrypt` = 4 0 obj) appear AFTER `firstXRefOffset`.
    let off2 = out.count
    out.append(Data("2 0 obj\n<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n".utf8))
    let off3 = out.count
    out.append(Data("3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>\nendobj\n".utf8))
    let off4 = out.count
    out.append(Data("4 0 obj\n".utf8))
    out.append(enc.rawEncryptDict)
    out.append(Data("\nendobj\n".utf8))

    let mainXRefOffset = out.count
    out.append(Data("xref\n0 1\n0000000000 65535 f \n2 3\n".utf8))
    out.append(Data(String(format: "%010d 00000 n \n", off2).utf8))
    out.append(Data(String(format: "%010d 00000 n \n", off3).utf8))
    out.append(Data(String(format: "%010d 00000 n \n", off4).utf8))
    out.append(Data("trailer\n<< /Size 5 >>\nstartxref\n\(firstXRefOffset)\n%%EOF\n".utf8))

    let prevRange = try XCTUnwrap(out.range(of: prevMarker))
    out.replaceSubrange(prevRange, with: Data(String(format: "/Prev %010d", mainXRefOffset).utf8))
    return out
}
