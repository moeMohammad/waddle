import AppKit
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

    /// PDFKit can't write 256-bit encryption again. The fixture's passwords are "user" and "owner", and only the
    /// owner may copy: mutool clean -E aes-256 -U user -O owner -P -20 mupdf-annots.pdf aes256.pdf
    @MainActor func testSavingA256BitFileWarnsAndKeepsThePasswordThatOpenedIt() throws {
        let fixture = try XCTUnwrap(Bundle(for: Self.self).url(forResource: "aes256", withExtension: "pdf"))
        for (password, other) in [("user", "owner"), ("owner", "user")] {
            let (doc, _, url) = try open(Data(contentsOf: fixture), password: password)
            var asked = 0, answer = false
            doc.askBeforeSaving = { warning, reply in XCTAssertEqual(warning, .protection); asked += 1; reply(answer) }
            doc.updateChangeCount(.changeDone)
            XCTAssertEqual(saveFromPrompt(doc), false)
            XCTAssertEqual(try Data(contentsOf: url), try Data(contentsOf: fixture), "Cancel leaves the file alone")

            answer = true
            XCTAssertEqual(saveFromPrompt(doc), true)
            XCTAssertEqual(saveFromPrompt(doc), true)
            XCTAssertEqual(asked, 2, "once the user agreed, it isn't asked again")
            let saved = try XCTUnwrap(access(to: url, with: password))
            XCTAssertEqual(saved.allowsCopying, password == "owner")
            XCTAssertNil(try access(to: url, with: other))
        }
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
