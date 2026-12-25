import XCTest
@testable import Waddle

// Update check and install logic, driven by local strings and temporary files. Never touches the
// network or the app's real settings.
final class UpdateTests: XCTestCase {
    private static let dmgHash = String(repeating: "ab", count: 32)

    private static func feed(tag: String = "v0.3.0",
                             assets: [String] = ["Waddle-0.3.0-macos-arm64.dmg", "SHA256SUMS",
                                                 "Waddle-0.3.0-windows-x64-setup.exe"]) -> Data {
        let assetJSON = assets.map { name in
            #"{"name": "\#(name)", "size": 1234, "browser_download_url": "https://github.com/moeMohammad/waddle/releases/download/v0.3.0/\#(name)", "content_type": "application/octet-stream"}"#
        }.joined(separator: ", ")
        let json = """
            {"tag_name": "\(tag)", "name": "Waddle", "draft": false, "prerelease": false,
             "html_url": "https://github.com/moeMohammad/waddle/releases/tag/\(tag)",
             "body": "### Added\\n- Updates\\n\\n## Downloads\\n| x |", "assets": [\(assetJSON)]}
            """
        return Data(json.utf8)
    }

    private static func release(assets: [String]? = nil) throws -> Release {
        try UpdateFeed.parse(assets.map { feed(assets: $0) } ?? feed())
    }

    // MARK: Versions

    @MainActor func testVersionParsing() {
        XCTAssertEqual(AppVersion("0.2.0")?.description, "0.2.0")
        XCTAssertEqual(AppVersion("v1.10.3")?.description, "1.10.3")
        XCTAssertEqual(AppVersion(" 2.0.1\n")?.description, "2.0.1")
        for bad in ["", "v", "1.2", "1.2.3.4", "1.2.x", "1.2.3-beta", "1..3", "v1.2.-3", "latest", "1.2.3 "+"x"] {
            XCTAssertNil(AppVersion(bad), bad)
        }
    }

    @MainActor func testVersionOrdering() {
        let v = { (s: String) in AppVersion(s)! }
        XCTAssertGreaterThan(v("1.10.0"), v("1.9.9"))
        XCTAssertGreaterThan(v("0.3.0"), v("0.2.10"))
        XCTAssertGreaterThan(v("0.2.1"), v("0.2.0"))
        XCTAssertEqual(v("v0.2.0"), v("0.2.0"))
        XCTAssertLessThan(v("0.2.0"), v("1.0.0"))
    }

    // MARK: Feed

    @MainActor func testParsesFeed() throws {
        let release = try Self.release()
        XCTAssertEqual(release.tag, "v0.3.0")
        XCTAssertEqual(release.version?.description, "0.3.0")
        XCTAssertEqual(release.pageURL.absoluteString, "https://github.com/moeMohammad/waddle/releases/tag/v0.3.0")
        XCTAssertEqual(release.notes, "### Added\n- Updates")
        XCTAssertEqual(release.assets.count, 3)
        XCTAssertEqual(release.diskImage?.name, "Waddle-0.3.0-macos-arm64.dmg")
        XCTAssertEqual(release.diskImage?.size, 1234)
        XCTAssertEqual(release.checksums?.downloadURL.lastPathComponent, "SHA256SUMS")
    }

    @MainActor func testBadFeedThrows() {
        XCTAssertThrowsError(try UpdateFeed.parse(Data("not json".utf8))) {
            XCTAssertEqual($0 as? UpdateError, .badFeed)
        }
        XCTAssertThrowsError(try UpdateFeed.parse(Data(#"{"message": "Not Found"}"#.utf8)))
    }

    @MainActor func testMissingBodyAndAssets() throws {
        let data = Data(#"{"tag_name": "v0.3.0", "html_url": "https://example.com/r", "body": null}"#.utf8)
        let release = try UpdateFeed.parse(data)
        XCTAssertEqual(release.notes, "")
        XCTAssertNil(release.diskImage)
    }

    @MainActor func testUnparsableTagIsNoUpdate() throws {
        let release = try UpdateFeed.parse(Self.feed(tag: "nightly"))
        XCTAssertNil(release.version)
        XCTAssertNil(release.diskImage)
        XCTAssertFalse(UpdateFeed.shouldOffer(release, current: AppVersion("0.2.0"), skippedVersion: nil, automatic: false))
    }

    @MainActor func testFeedURLOverride() {
        XCTAssertEqual(UpdateFeed.feedURL(environment: [:]), UpdateFeed.defaultFeedURL)
        XCTAssertEqual(UpdateFeed.feedURL(environment: ["WADDLE_UPDATE_FEED": ""]), UpdateFeed.defaultFeedURL)
        XCTAssertEqual(UpdateFeed.feedURL(environment: ["WADDLE_UPDATE_FEED": "file:///tmp/feed.json"]).path, "/tmp/feed.json")
        let path = UpdateFeed.feedURL(environment: ["WADDLE_UPDATE_FEED": "/tmp/feed.json"])
        XCTAssertTrue(path.isFileURL)
        XCTAssertEqual(path.path, "/tmp/feed.json")
    }

    @MainActor func testDownloadsMustUseHTTPS() {
        let github = UpdateFeed.defaultFeedURL
        XCTAssertTrue(UpdateFeed.isAllowedDownloadURL(URL(string: "https://github.com/a.dmg")!, feedURL: github))
        XCTAssertFalse(UpdateFeed.isAllowedDownloadURL(URL(string: "http://github.com/a.dmg")!, feedURL: github))
        // A local test feed may point at local files.
        let local = URL(fileURLWithPath: "/tmp/feed.json")
        XCTAssertTrue(UpdateFeed.isAllowedDownloadURL(URL(fileURLWithPath: "/tmp/a.dmg"), feedURL: local))
    }

    // MARK: Release notes

    @MainActor func testNotesStopAtDownloads() {
        let body = "### Added\r\n- One\r\n- Two\r\n\r\n## Downloads\r\n\r\n| Platform | File |\r\n"
        XCTAssertEqual(UpdateFeed.releaseNotes(from: body), "### Added\n- One\n- Two")
        XCTAssertEqual(UpdateFeed.releaseNotes(from: "\n### Fixed\n- Bug\n"), "### Fixed\n- Bug")
        // Only a line that is exactly the heading ends the notes.
        XCTAssertEqual(UpdateFeed.releaseNotes(from: "- ## Downloads are faster\n## Downloads\nx"),
                       "- ## Downloads are faster")
    }

    @MainActor func testNoteLines() {
        let lines = UpdateFeed.noteLines("### Added\n- **Bold** item\n* `code` and [link](https://x.y)\n\nPlain text")
        XCTAssertEqual(lines, [.heading("Added"), .bullet("Bold item"), .bullet("code and link"), .blank,
                               .text("Plain text")])
        XCTAssertEqual(UpdateFeed.noteLines(""), [])
        XCTAssertEqual(UpdateFeed.noteLines("#hashtag"), [.text("#hashtag")])
    }

    // MARK: Decisions

    @MainActor func testShouldOffer() throws {
        let release = try Self.release()
        let offer = { (current: String, skipped: String?, automatic: Bool) in
            UpdateFeed.shouldOffer(release, current: AppVersion(current), skippedVersion: skipped, automatic: automatic)
        }
        XCTAssertTrue(offer("0.2.0", nil, true))
        XCTAssertFalse(offer("0.3.0", nil, false), "same version")
        XCTAssertFalse(offer("0.4.0", nil, false), "older release")
        XCTAssertFalse(offer("0.2.0", "0.3.0", true), "skipped: automatic checks stay quiet")
        XCTAssertTrue(offer("0.2.0", "0.3.0", false), "skipped: manual checks still offer it")
        XCTAssertTrue(offer("0.2.0", "0.2.5", true), "an older skipped version doesn't hide a newer one")
        XCTAssertFalse(UpdateFeed.shouldOffer(release, current: nil, skippedVersion: nil, automatic: false))
    }

    @MainActor func testAutomaticCheckDue() {
        let now = Date(timeIntervalSince1970: 1_800_000_000)
        XCTAssertTrue(UpdateFeed.isAutomaticCheckDue(enabled: true, lastCheck: nil, now: now))
        XCTAssertFalse(UpdateFeed.isAutomaticCheckDue(enabled: false, lastCheck: nil, now: now))
        XCTAssertFalse(UpdateFeed.isAutomaticCheckDue(enabled: true, lastCheck: now.addingTimeInterval(-23 * 3600), now: now))
        XCTAssertTrue(UpdateFeed.isAutomaticCheckDue(enabled: true, lastCheck: now.addingTimeInterval(-24 * 3600), now: now))
        XCTAssertTrue(UpdateFeed.isAutomaticCheckDue(enabled: true, lastCheck: now.addingTimeInterval(3600), now: now),
                      "a check in the future means the clock changed")
    }

    @MainActor func testAutomaticOutcome() {
        XCTAssertEqual(UpdateFeed.automaticOutcome(offer: false, interfaceIsBusy: false), .recordOnly)
        XCTAssertEqual(UpdateFeed.automaticOutcome(offer: false, interfaceIsBusy: true), .recordOnly)
        XCTAssertEqual(UpdateFeed.automaticOutcome(offer: true, interfaceIsBusy: false), .prompt)
        XCTAssertEqual(UpdateFeed.automaticOutcome(offer: true, interfaceIsBusy: true), .retryLater)
    }

    @MainActor func testInstallBlocker() throws {
        let release = try Self.release()
        let app = "/Applications/Waddle.app"
        XCTAssertNil(UpdateFeed.installBlocker(for: release, bundlePath: app, folderIsWritable: true, isAppleSilicon: true))
        XCTAssertEqual(UpdateFeed.installBlocker(for: release, bundlePath: app, folderIsWritable: true, isAppleSilicon: false),
                       .notAppleSilicon)
        XCTAssertEqual(UpdateFeed.installBlocker(for: release, bundlePath: app, folderIsWritable: false, isAppleSilicon: true),
                       .folderNotWritable)
        let translocated = "/private/var/folders/xy/T/AppTranslocation/1234-5678/d/Waddle.app"
        XCTAssertEqual(UpdateFeed.installBlocker(for: release, bundlePath: translocated, folderIsWritable: false,
                                                 isAppleSilicon: true), .translocated)

        let noDmg = try Self.release(assets: ["SHA256SUMS", "Waddle-0.3.0-x86_64.AppImage"])
        XCTAssertEqual(UpdateFeed.installBlocker(for: noDmg, bundlePath: app, folderIsWritable: true, isAppleSilicon: true),
                       .noDiskImage)
        let wrongVersionDmg = try Self.release(assets: ["Waddle-0.2.9-macos-arm64.dmg", "SHA256SUMS"])
        XCTAssertEqual(UpdateFeed.installBlocker(for: wrongVersionDmg, bundlePath: app, folderIsWritable: true,
                                                 isAppleSilicon: true), .noDiskImage)
        let noSums = try Self.release(assets: ["Waddle-0.3.0-macos-arm64.dmg"])
        XCTAssertEqual(UpdateFeed.installBlocker(for: noSums, bundlePath: app, folderIsWritable: true, isAppleSilicon: true),
                       .noChecksums)
    }

    // MARK: SHA256SUMS and verification

    @MainActor func testParseChecksums() {
        let upper = String(repeating: "CD", count: 32)
        let text = """
            \(Self.dmgHash)  Waddle-0.3.0-macos-arm64.dmg\r
            \(upper) *Waddle-0.3.0-windows-x64-setup.exe
            not a checksum line
            \(String(repeating: "a", count: 63))  short.txt
            \(String(repeating: "z", count: 64))  nothex.txt
            \(String(repeating: "1", count: 64))nospace.txt

            """
        let sums = UpdateFeed.parseChecksums(text)
        XCTAssertEqual(sums, ["Waddle-0.3.0-macos-arm64.dmg": Self.dmgHash,
                              "Waddle-0.3.0-windows-x64-setup.exe": upper.lowercased()])
    }

    @MainActor func testVerification() throws {
        let dir = FileManager.default.temporaryDirectory.appendingPathComponent("WaddleTests-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: dir) }
        let abcHash = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
        let file = dir.appendingPathComponent("abc.dmg")

        try Data("abc".utf8).write(to: file)
        XCTAssertEqual(try UpdateVerification.sha256Hex(of: file), abcHash)
        XCTAssertNoThrow(try UpdateVerification.verify(file, size: 3, sha256: abcHash.uppercased()))

        XCTAssertThrowsError(try UpdateVerification.verify(file, size: 4, sha256: abcHash)) {
            XCTAssertEqual($0 as? UpdateError, .sizeMismatch)
        }

        try Data("abd".utf8).write(to: file)
        XCTAssertThrowsError(try UpdateVerification.verify(file, size: 3, sha256: abcHash)) {
            XCTAssertEqual($0 as? UpdateError, .checksumMismatch)
        }
    }

    // MARK: Downloading (from a server on this Mac)

    /// Runs one download into a new folder. Returns the file's contents, nil if there is no file.
    @MainActor private func download(_ url: URL, cancelAfter: Duration? = nil, 
                                    onProgress: @escaping @MainActor @Sendable (Int64) -> Void = { _ in })
        async throws -> (data: Data?, error: (any Error)?) {
        let dir = FileManager.default.temporaryDirectory.appendingPathComponent("WaddleTests-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: dir) }
        let file = dir.appendingPathComponent("a.dmg")
        let download = Task {
            try await FileDownload.run(URLRequest(url: url), in: URLSession(configuration: .ephemeral), to: file,
                                       progress: onProgress)
        }
        if let cancelAfter {
            try await Task.sleep(for: cancelAfter)
            download.cancel()
        }
        var failure: (any Error)?
        do { try await download.value } catch { failure = error }
        return (try? Data(contentsOf: file), failure)
    }

    /// URLSession's own temporary files.
    private func leftovers() throws -> Set<String> {
        Set(try FileManager.default.contentsOfDirectory(atPath: NSTemporaryDirectory()).filter { $0.hasPrefix("CFNetworkDownload") })
    }

    @MainActor func testDownloadReportsProgressAndMovesTheFile() async throws {
        let server = try await LocalServer.start()
        let before = try leftovers()
        var progress: [Int64] = []
        let (data, error) = try await download(server.url("slow")) { progress.append($0) }
        XCTAssertNil(error)
        XCTAssertEqual(data, LocalServer.body)
        XCTAssertEqual(try leftovers(), before)
        try await Task.sleep(for: .milliseconds(100))       // progress arrives through the main actor
        XCTAssertGreaterThan(Set(progress).count, 3, "\(progress)")
        XCTAssertEqual(progress, progress.sorted())
        XCTAssertEqual(progress.last, Int64(LocalServer.body.count))
    }

    @MainActor func testDownloadFromAFile() async throws {
        let source = FileManager.default.temporaryDirectory.appendingPathComponent("WaddleTests-\(UUID().uuidString).dmg")
        try LocalServer.body.write(to: source)
        defer { try? FileManager.default.removeItem(at: source) }
        let (data, error) = try await download(source)
        XCTAssertNil(error)
        XCTAssertEqual(data, LocalServer.body)
        XCTAssertEqual(try Data(contentsOf: source), LocalServer.body, "the original stays")
    }

    @MainActor func testFailedDownloads() async throws {
        let server = try await LocalServer.start()
        let before = try leftovers()
        let missing = try await download(server.url("missing"))
        XCTAssertEqual(missing.error as? UpdateError, .server(404))
        XCTAssertNil(missing.data)
        XCTAssertEqual(try leftovers(), before)
        let cut = try await download(server.url("cut"))
        XCTAssertEqual((cut.error as? URLError)?.code, .networkConnectionLost)
        XCTAssertNil(cut.data)
    }

    @MainActor func testCancelledDownload() async throws {
        let server = try await LocalServer.start()
        for delay in [Duration.zero, .milliseconds(150)] {
            let start = ContinuousClock.now
            let (data, error) = try await download(server.url("endless"), cancelAfter: delay)
            // The controller ignores exactly these two.
            XCTAssertTrue(error is CancellationError || (error as? URLError)?.code == .cancelled,
                          "after \(delay): \(String(describing: error))")
            XCTAssertNil(data)
            XCTAssertLessThan(ContinuousClock.now - start, .seconds(5))
        }
    }

    // MARK: Staging and swapping (temporary folders only)

    private func makeBundle(_ url: URL, id: String, version: String) throws {
        let contents = url.appendingPathComponent("Contents")
        try FileManager.default.createDirectory(at: contents, withIntermediateDirectories: true)
        let info: [String: Any] = ["CFBundleIdentifier": id, "CFBundleShortVersionString": version]
        try PropertyListSerialization.data(fromPropertyList: info, format: .xml, options: 0)
            .write(to: contents.appendingPathComponent("Info.plist"))
    }

    @MainActor func testCheckBundle() throws {
        let dir = FileManager.default.temporaryDirectory.appendingPathComponent("WaddleTests-\(UUID().uuidString)")
        defer { try? FileManager.default.removeItem(at: dir) }
        let app = dir.appendingPathComponent("Waddle.app")
        try makeBundle(app, id: "io.github.moeMohammad.Waddle", version: "0.3.0")
        let v = try XCTUnwrap(AppVersion("0.3.0"))
        XCTAssertNoThrow(try UpdateInstaller.checkBundle(app, bundleIdentifier: "io.github.moeMohammad.Waddle", version: v))
        XCTAssertThrowsError(try UpdateInstaller.checkBundle(app, bundleIdentifier: "com.example.Other", version: v))
        XCTAssertThrowsError(try UpdateInstaller.checkBundle(app, bundleIdentifier: "io.github.moeMohammad.Waddle",
                                                             version: try XCTUnwrap(AppVersion("0.3.1"))))
    }

    /// Runs the real swap script with no failure note, against an exited PID. Relaunching only writes the arguments
    /// that `open` would get to `openLog`.
    private func runSwap(app: URL, staged: URL, old: URL, files: [URL] = [], openLog: URL? = nil) throws -> Int32 {
        let finished = Process()
        finished.executableURL = URL(fileURLWithPath: "/usr/bin/true")
        try finished.run()
        finished.waitUntilExit()

        let swap = Process()
        swap.executableURL = URL(fileURLWithPath: "/bin/sh")
        swap.arguments = UpdateInstaller.swapArguments(pid: finished.processIdentifier, app: app, staged: staged,
                                                       old: old, domain: "", version: "0.3.0",
                                                       relaunch: openLog != nil, files: files)
        if let openLog {
            swap.arguments![1] = "record() { printf '%s\\n' \"$@\" > '\(openLog.path)'; }\n"
                + UpdateInstaller.swapScript.replacingOccurrences(of: "/usr/bin/open", with: "record")
        }
        try swap.run()
        swap.waitUntilExit()
        return swap.terminationStatus
    }

    @MainActor func testSwapScriptReplacesApp() throws {
        let dir = FileManager.default.temporaryDirectory.appendingPathComponent("Waddle Tests \(UUID().uuidString)")
        defer { try? FileManager.default.removeItem(at: dir) }
        let app = dir.appendingPathComponent("Waddle.app")
        let staged = dir.appendingPathComponent(".Waddle-update-1.app")
        let old = dir.appendingPathComponent(".Waddle-old-1.app")
        try makeBundle(app, id: "io.github.moeMohammad.Waddle", version: "0.2.0")
        try makeBundle(staged, id: "io.github.moeMohammad.Waddle", version: "0.3.0")

        let files = ["one two.pdf", "three.pdf"].map(dir.appendingPathComponent)
        let openLog = dir.appendingPathComponent("open.log")
        XCTAssertEqual(try runSwap(app: app, staged: staged, old: old, files: files, openLog: openLog), 0)
        XCTAssertEqual(try String(contentsOf: openLog, encoding: .utf8).split(separator: "\n").map(String.init),
                       ["-a", app.path] + files.map(\.path), "the open documents come back")
        XCTAssertNoThrow(try UpdateInstaller.checkBundle(app, bundleIdentifier: "io.github.moeMohammad.Waddle",
                                                         version: try XCTUnwrap(AppVersion("0.3.0"))))
        XCTAssertFalse(FileManager.default.fileExists(atPath: staged.path))
        XCTAssertFalse(FileManager.default.fileExists(atPath: old.path))
    }

    @MainActor func testSwapScriptKeepsOldAppWhenStagedCopyIsMissing() throws {
        let dir = FileManager.default.temporaryDirectory.appendingPathComponent("Waddle Tests \(UUID().uuidString)")
        defer { try? FileManager.default.removeItem(at: dir) }
        let app = dir.appendingPathComponent("Waddle.app")
        let old = dir.appendingPathComponent(".Waddle-old-1.app")
        try makeBundle(app, id: "io.github.moeMohammad.Waddle", version: "0.2.0")

        XCTAssertNotEqual(try runSwap(app: app, staged: dir.appendingPathComponent(".missing.app"), old: old), 0)
        XCTAssertNoThrow(try UpdateInstaller.checkBundle(app, bundleIdentifier: "io.github.moeMohammad.Waddle",
                                                         version: try XCTUnwrap(AppVersion("0.2.0"))))
        XCTAssertFalse(FileManager.default.fileExists(atPath: old.path))
    }

    // MARK: Unsaved changes before an update

    /// Answers the save prompt itself.
    private final class PromptedDocument: NSDocument {
        var closes = true
        override func canClose(withDelegate delegate: Any, shouldClose: Selector?, contextInfo: UnsafeMutableRawPointer?) {
            typealias Reply = @convention(c) (AnyObject, Selector, NSDocument, Bool, UnsafeMutableRawPointer?) -> Void
            let target = delegate as AnyObject
            unsafeBitCast(target.method(for: shouldClose!), to: Reply.self)(target, shouldClose!, self, closes, contextInfo)
        }
    }

    @MainActor func testCancelledUpdateKeepsDocumentsEdited() async {
        let first = PromptedDocument(), second = PromptedDocument()
        for document in [first, second] { document.updateChangeCount(.changeDone) }
        second.closes = false                                       // Don't Save, then Cancel
        let cancelled = await UpdateController.askAboutChanges(in: [first, second])
        XCTAssertNil(cancelled)
        XCTAssertTrue(first.isDocumentEdited)
        second.closes = true
        let discarded = await UpdateController.askAboutChanges(in: [first, second])
        XCTAssertEqual(discarded, [first, second])
    }

    // MARK: Settings migration (a test suite, never the app's domain)

    @MainActor func testSettingsMigrationCopiesMissingKeysOnce() throws {
        let dir = FileManager.default.temporaryDirectory.appendingPathComponent("WaddleTests-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: dir) }
        // A path keeps the plist in this folder. A plain name would leave an empty one in ~/Library/Preferences.
        let suite = dir.appendingPathComponent("settings").path
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        defer { defaults.removePersistentDomain(forName: suite) }

        let plist = dir.appendingPathComponent("old.plist")
        SettingsMigration.migrate(from: plist, into: defaults, domain: suite)
        XCTAssertFalse(defaults.bool(forKey: SettingsMigration.flagKey), "no old settings")

        let old: [String: Any] = ["highlightColor": "#00FF00", "penWidth": 3.5,
                                  "bookmarks": ["/a.pdf": [1, 4]]]
        try PropertyListSerialization.data(fromPropertyList: old, format: .binary, options: 0).write(to: plist)
        defaults.set("#000000", forKey: "highlightColor")

        SettingsMigration.migrate(from: plist, into: defaults, domain: suite)
        XCTAssertEqual(defaults.string(forKey: "highlightColor"), "#000000", "existing keys are kept")
        XCTAssertEqual(defaults.double(forKey: "penWidth"), 3.5)
        XCTAssertEqual((defaults.dictionary(forKey: "bookmarks") as? [String: [Int]])?["/a.pdf"], [1, 4])
        XCTAssertTrue(defaults.bool(forKey: SettingsMigration.flagKey))

        defaults.removeObject(forKey: "penWidth")
        SettingsMigration.migrate(from: plist, into: defaults, domain: suite)
        // object(forKey:) would also see the app's registered defaults, so check what's stored.
        XCTAssertNil(defaults.persistentDomain(forName: suite)?["penWidth"], "runs only once")
    }

    @MainActor func testContainerPreferencesPath() {
        let url = SettingsMigration.containerPreferencesURL(bundleIdentifier: "io.github.moeMohammad.Waddle",
                                                            home: URL(fileURLWithPath: "/Users/duck"))
        XCTAssertEqual(url.path, "/Users/duck/Library/Containers/io.github.moeMohammad.Waddle/Data/Library/"
                       + "Preferences/io.github.moeMohammad.Waddle.plist")
    }
}
