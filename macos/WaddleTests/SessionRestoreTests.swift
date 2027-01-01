import AppKit
import XCTest
@testable import Waddle

final class SessionRestoreTests: XCTestCase {
    @MainActor func testPreferencesSessionPersistenceAndDefault() throws {
        let suiteName = "WaddleSessionTest-\(UUID().uuidString)"
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suiteName))
        defer { defaults.removePersistentDomain(forName: suiteName) }

        Preferences.registerDefaults(in: defaults)
        XCTAssertTrue(defaults.bool(forKey: Preferences.Key.restoreSession))

        // Empty defaults load an empty snapshot.
        XCTAssertEqual(Preferences.loadSession(from: defaults), SessionRestore.Snapshot(paths: [], activeIndex: 0))

        // Saving deduplicates paths while preserving order and remapping activeIndex.
        let snapshot = SessionRestore.Snapshot(paths: ["/a.pdf", "/b.pdf", "/a.pdf", "/c.pdf"], activeIndex: 3)
        Preferences.saveSession(snapshot, in: defaults)
        XCTAssertEqual(
            Preferences.loadSession(from: defaults),
            SessionRestore.Snapshot(paths: ["/a.pdf", "/b.pdf", "/c.pdf"], activeIndex: 2)
        )

        // Out-of-bounds active index clamps safely.
        defaults.set(99, forKey: Preferences.Key.sessionActiveIndex)
        XCTAssertEqual(Preferences.loadSession(from: defaults).activeIndex, 2)
        defaults.set(-5, forKey: Preferences.Key.sessionActiveIndex)
        XCTAssertEqual(Preferences.loadSession(from: defaults).activeIndex, 0)

        // Saving an empty session clears previous paths.
        Preferences.saveSession(SessionRestore.Snapshot(paths: [], activeIndex: 0), in: defaults)
        XCTAssertEqual(Preferences.loadSession(from: defaults), SessionRestore.Snapshot(paths: [], activeIndex: 0))
    }

    @MainActor func testLaunchActionDecisions() {
        let saved = SessionRestore.Snapshot(paths: ["/a.pdf", "/b.pdf", "/c.pdf"], activeIndex: 2)
        let allExist: (String) -> Bool = { _ in true }

        // File-open launch (Finder or update relaunch) never restores or shows Open panel.
        XCTAssertEqual(
            SessionRestore.launchAction(
                isDefaultLaunch: false,
                systemKeepsWindows: false,
                restoreSessionEnabled: true,
                saved: saved,
                fileExists: allExist
            ),
            .none
        )

        // NSQuitAlwaysKeepsWindows lets macOS restore windows without double-opening or showing Open panel.
        XCTAssertEqual(
            SessionRestore.launchAction(
                isDefaultLaunch: true,
                systemKeepsWindows: true,
                restoreSessionEnabled: true,
                saved: saved,
                fileExists: allExist
            ),
            .systemRestores
        )
        XCTAssertEqual(
            SessionRestore.launchAction(
                isDefaultLaunch: true,
                systemKeepsWindows: true,
                restoreSessionEnabled: false,
                saved: SessionRestore.Snapshot(paths: [], activeIndex: 0),
                fileExists: allExist
            ),
            .systemRestores
        )

        // Preference disabled -> Open panel.
        XCTAssertEqual(
            SessionRestore.launchAction(
                isDefaultLaunch: true,
                systemKeepsWindows: false,
                restoreSessionEnabled: false,
                saved: saved,
                fileExists: allExist
            ),
            .showOpenPanel
        )

        // Empty session -> Open panel.
        XCTAssertEqual(
            SessionRestore.launchAction(
                isDefaultLaunch: true,
                systemKeepsWindows: false,
                restoreSessionEnabled: true,
                saved: SessionRestore.Snapshot(paths: [], activeIndex: 0),
                fileExists: allExist
            ),
            .showOpenPanel
        )

        // All saved files missing -> Open panel.
        XCTAssertEqual(
            SessionRestore.launchAction(
                isDefaultLaunch: true,
                systemKeepsWindows: false,
                restoreSessionEnabled: true,
                saved: saved,
                fileExists: { _ in false }
            ),
            .showOpenPanel
        )

        // Missing file before active tab remaps activeIndex to the same active document.
        XCTAssertEqual(
            SessionRestore.launchAction(
                isDefaultLaunch: true,
                systemKeepsWindows: false,
                restoreSessionEnabled: true,
                saved: saved,
                fileExists: { $0 != "/a.pdf" }
            ),
            .restore(paths: ["/b.pdf", "/c.pdf"], activeIndex: 1)
        )

        // Missing active tab clamps to a valid remaining index.
        XCTAssertEqual(
            SessionRestore.launchAction(
                isDefaultLaunch: true,
                systemKeepsWindows: false,
                restoreSessionEnabled: true,
                saved: saved,
                fileExists: { $0 != "/c.pdf" }
            ),
            .restore(paths: ["/a.pdf", "/b.pdf"], activeIndex: 1)
        )
    }

    @MainActor func testMissingFileFilteringWithRealFiles() throws {
        let a = TestPDF.tempURL("session-a")
        let b = TestPDF.tempURL("session-b")
        let c = TestPDF.tempURL("session-c")
        defer {
            for url in [a, b, c] { try? FileManager.default.removeItem(at: url) }
        }
        let data = try XCTUnwrap(TestPDF.blank(pages: 1).dataRepresentation())
        try data.write(to: b)
        try data.write(to: c)
        // `a` intentionally does not exist on disk.

        let action = SessionRestore.launchAction(
            isDefaultLaunch: true,
            systemKeepsWindows: false,
            restoreSessionEnabled: true,
            saved: SessionRestore.Snapshot(paths: [a.path, b.path, c.path], activeIndex: 2)
        )
        XCTAssertEqual(action, .restore(paths: [b.path, c.path], activeIndex: 1))
    }

    @MainActor func testCapturePreservesTabOrderAndActiveTab() throws {
        let (docA, viewA, urlA) = try open(TestPDF.blank(pages: 1))
        let (docB, viewB, urlB) = try open(TestPDF.blank(pages: 1))
        let (docC, viewC, urlC) = try open(TestPDF.blank(pages: 1))
        let winA = try XCTUnwrap(viewA.window)
        let winB = try XCTUnwrap(viewB.window)
        let winC = try XCTUnwrap(viewC.window)

        winA.addTabbedWindow(winB, ordered: .above)
        winB.addTabbedWindow(winC, ordered: .above)
        winA.tabGroup?.selectedWindow = winB

        let settingsWindow = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 300, height: 200),
            styleMask: [.titled],
            backing: .buffered,
            defer: false
        )

        // Front non-document window is ignored; tab bar order [A, B, C] wins over fallbackDocuments order.
        let snapshotB = SessionRestore.capture(
            orderedWindows: [settingsWindow, winB],
            fallbackDocuments: [docC, docA, docB]
        )
        XCTAssertEqual(snapshotB, SessionRestore.Snapshot(paths: [urlA.path, urlB.path, urlC.path], activeIndex: 1))

        // Changing the active tab updates activeIndex while keeping tab order.
        winA.tabGroup?.selectedWindow = winC
        let snapshotC = SessionRestore.capture(
            orderedWindows: [winC],
            fallbackDocuments: [docA, docB, docC]
        )
        XCTAssertEqual(snapshotC, SessionRestore.Snapshot(paths: [urlA.path, urlB.path, urlC.path], activeIndex: 2))

        // Empty windows and documents capture an empty session.
        XCTAssertEqual(
            SessionRestore.capture(orderedWindows: [settingsWindow], fallbackDocuments: []),
            SessionRestore.Snapshot(paths: [], activeIndex: 0)
        )
    }

    @MainActor func testCaptureOrdersMultipleWindowsFrontToBack() throws {
        let (docA, viewA, urlA) = try open(TestPDF.blank(pages: 1))
        let (docB, viewB, urlB) = try open(TestPDF.blank(pages: 1))
        let winA = try XCTUnwrap(viewA.window)
        let winB = try XCTUnwrap(viewB.window)

        let snapshot = SessionRestore.capture(
            orderedWindows: [winB, winA],
            fallbackDocuments: [docA, docB]
        )
        XCTAssertEqual(snapshot, SessionRestore.Snapshot(paths: [urlB.path, urlA.path], activeIndex: 0))
    }
}
