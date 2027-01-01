import AppKit

/// Checks GitHub for a newer release, asks the user, and installs it in place.
/// The decisions are in `UpdateFeed`; see docs/macos.md (Updates) for the whole flow.
final class UpdateController {
    private let feedURL = UpdateFeed.feedURL(environment: ProcessInfo.processInfo.environment)
    private let currentVersion = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString")
        as? String ?? "0.0.0"
    private let session = URLSession(configuration: .ephemeral)
    private var isBusy = false
    /// Set once the user agreed to quit; installed by `applicationWillTerminate`.
    private var pendingSwap: (staged: URL, version: String)?

    static let releasesPage = URL(string: "https://github.com/moeMohammad/waddle/releases/latest")!

    var canCheck: Bool { !isBusy }

    // MARK: Scheduling

    /// A few seconds after launch, then every hour. Each run reaches the network only when the
    /// setting is on and the last successful check was 24 hours ago or more.
    func start() {
        Task { [weak self] in
            try? await Task.sleep(for: .seconds(5))
            await self?.reportFailedInstallIfNeeded()
            while true {
                await self?.check(manual: false)
                try? await Task.sleep(for: .seconds(60 * 60))
            }
        }
    }

    func checkNow() {
        Task { await self.check(manual: true) }
    }

    /// A presentation, a full-screen window, a modal window or a sheet is up. Automatic checks
    /// don't interrupt those.
    private var interfaceIsBusy: Bool {
        cannotQuit || NSApp.windows.contains { $0.isVisible && $0.styleMask.contains(.fullScreen) }
    }

    /// AppKit ignores `terminate` while a modal window or a sheet is up. A presentation shouldn't end by itself.
    private var cannotQuit: Bool {
        NSApp.modalWindow != nil || NSApp.windows.contains { window in
            window.isVisible && (window is PresentationWindow || window.isSheet || window.attachedSheet != nil)
        }
    }

    // MARK: Checking

    private func check(manual: Bool) async {
        guard !isBusy else { return }
        if !manual, !UpdateFeed.isAutomaticCheckDue(enabled: Preferences.checkForUpdatesAutomatically,
                                                    lastCheck: Preferences.lastUpdateCheck, now: Date()) {
            return
        }
        isBusy = true
        defer { isBusy = false }

        let release: Release
        do {
            let (data, response) = try await session.data(for: request(feedURL, accept: "application/vnd.github+json"))
            try UpdateFeed.checkStatus(response)
            release = try UpdateFeed.parse(data)
        } catch {
            // Automatic checks are silent on errors, and an error never counts as a check.
            if manual { showError("Couldn't Check for Updates", error) }
            return
        }

        let offer = UpdateFeed.shouldOffer(release, current: AppVersion(currentVersion),
                                           skippedVersion: Preferences.skippedUpdateVersion, automatic: !manual)
        if !manual {
            switch UpdateFeed.automaticOutcome(offer: offer, interfaceIsBusy: interfaceIsBusy) {
            case .recordOnly:
                Preferences.lastUpdateCheck = Date()
                return
            case .retryLater:
                return
            case .prompt:
                break
            }
        }
        Preferences.lastUpdateCheck = Date()
        guard offer, let version = release.version else {
            showMessage("You're using the latest version (\(currentVersion)).")
            return
        }
        await prompt(for: release, version: version)
    }

    private func request(_ url: URL, accept: String? = nil) -> URLRequest {
        var request = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 60)
        if let accept { request.setValue(accept, forHTTPHeaderField: "Accept") }
        request.setValue("Waddle/\(currentVersion)", forHTTPHeaderField: "User-Agent")
        request.setValue("en", forHTTPHeaderField: "Accept-Language")       // else macOS sends the user's languages
        return request
    }

    // MARK: Prompt

    private func prompt(for release: Release, version: AppVersion) async {
        let app = Bundle.main.bundleURL
        let blocker = UpdateFeed.installBlocker(
            for: release, bundlePath: app.path,
            folderIsWritable: FileManager.default.isWritableFile(atPath: app.deletingLastPathComponent().path),
            isAppleSilicon: Self.isAppleSilicon)

        let alert = NSAlert()
        alert.messageText = "Update Available"
        var text = "Waddle \(version) is available. You have \(currentVersion)."
        if let blocker { text += "\n\n" + blocker.reason }
        alert.informativeText = text
        alert.addButton(withTitle: blocker == nil ? "Install and Restart" : "Open Download Page")
        alert.addButton(withTitle: "Skip This Version")
        alert.addButton(withTitle: "Later").keyEquivalent = "\u{1b}"
        alert.accessoryView = notesView(release.notes)

        switch alert.runModal() {
        case .alertFirstButtonReturn:
            if blocker == nil {
                await install(release, version: version)
            } else {
                NSWorkspace.shared.open(release.pageURL)
            }
        case .alertSecondButtonReturn:
            Preferences.skippedUpdateVersion = version.description
        default:
            break
        }
    }

    private func notesView(_ notes: String) -> NSView? {
        let lines = UpdateFeed.noteLines(notes)
        guard !lines.isEmpty else { return nil }
        let size = NSFont.smallSystemFontSize
        let body: [NSAttributedString.Key: Any] = [.font: NSFont.systemFont(ofSize: size),
                                                   .foregroundColor: NSColor.labelColor]
        var heading = body
        heading[.font] = NSFont.boldSystemFont(ofSize: size)
        let text = NSMutableAttributedString()
        for (i, line) in lines.enumerated() {
            if i > 0 { text.append(NSAttributedString(string: "\n", attributes: body)) }
            switch line {
            case .heading(let s): text.append(NSAttributedString(string: s, attributes: heading))
            case .bullet(let s): text.append(NSAttributedString(string: "•  " + s, attributes: body))
            case .text(let s): text.append(NSAttributedString(string: s, attributes: body))
            case .blank: break
            }
        }
        let scroll = NSTextView.scrollableTextView()
        scroll.frame = NSRect(x: 0, y: 0, width: 420, height: 180)
        scroll.borderType = .bezelBorder
        guard let textView = scroll.documentView as? NSTextView else { return nil }
        textView.isEditable = false
        textView.textContainerInset = NSSize(width: 4, height: 6)
        textView.textStorage?.setAttributedString(text)
        return scroll
    }

    /// The release has no Intel build, so look at the hardware, not at how this copy runs
    /// (a universal build may run under Rosetta on Apple silicon).
    private static var isAppleSilicon: Bool {
        var value: Int32 = 0
        var size = MemoryLayout<Int32>.size
        return sysctlbyname("hw.optional.arm64", &value, &size, nil, 0) == 0 && value == 1
    }

    // MARK: Installing

    private func install(_ release: Release, version: AppVersion) async {
        let staged: URL
        do {
            staged = try await downloadAndStage(release, version: version)
        } catch is CancellationError {
            return
        } catch URLError.cancelled {
            return
        } catch {
            showError("Couldn't Install the Update", error)
            return
        }
        await quitAndSwap(staged: staged, version: version.description)
    }

    /// Downloads, verifies and stages the update. Returns the staged Waddle.app.
    private func downloadAndStage(_ release: Release, version: AppVersion) async throws -> URL {
        guard let image = release.diskImage, let sums = release.checksums else { throw UpdateError.wrongApp }
        guard UpdateFeed.isAllowedDownloadURL(image.downloadURL, feedURL: feedURL),
              UpdateFeed.isAllowedDownloadURL(sums.downloadURL, feedURL: feedURL)
        else { throw UpdateError.insecureURL }

        let fm = FileManager.default
        let work = fm.temporaryDirectory.appendingPathComponent("WaddleUpdate-\(UUID().uuidString)", isDirectory: true)
        let window = UpdateProgressWindow(message: "Downloading Waddle \(version)…")
        defer {
            window.close()
            try? fm.removeItem(at: work)
        }
        try fm.createDirectory(at: work, withIntermediateDirectories: true)

        let dmg = work.appendingPathComponent(image.name)
        let total = image.size
        let download = Task {
            let (sumsData, sumsResponse) = try await session.data(for: request(sums.downloadURL))
            try UpdateFeed.checkStatus(sumsResponse)
            guard let expected = UpdateFeed.parseChecksums(String(decoding: sumsData, as: UTF8.self))[image.name]
            else { throw UpdateError.noChecksumEntry }
            try await FileDownload.run(request(image.downloadURL), in: session, to: dmg) { received in
                window.setProgress(total > 0 ? Double(received) / Double(total) : 0)
            }
            return expected
        }
        window.onCancel = { download.cancel() }
        window.showWindow(nil)
        let expected = try await download.value

        window.showPreparing("Preparing Waddle \(version)…")
        let app = Bundle.main.bundleURL
        let bundleIdentifier = Bundle.main.bundleIdentifier ?? ""
        return try await Task.detached(priority: .userInitiated) {
            try UpdateVerification.verify(dmg, size: total, sha256: expected)
            return try UpdateInstaller.stage(diskImage: dmg, workDirectory: work, nextTo: app,
                                             bundleIdentifier: bundleIdentifier, version: version)
        }.value
    }

    /// Asks about unsaved changes the way closing a window does, then quits. The swap itself
    /// starts in `applicationWillTerminate`. If the user cancels, the staged copy is deleted.
    private func quitAndSwap(staged: URL, version: String) async {
        pendingSwap = (staged, version)             // already now, in case the user quits during the wait
        while cannotQuit { try? await Task.sleep(for: .seconds(1)) }
        let documents = NSDocumentController.shared.documents
        for document in documents { (document as? WaddleDocument)?.commitEditing() }
        guard let discarded = await Self.askAboutChanges(in: documents) else {
            pendingSwap = nil
            try? FileManager.default.removeItem(at: staged)
            return
        }
        // Clean, so that quitting doesn't ask again. The windows stay open, and the files on disk open
        // after the relaunch.
        for document in discarded { document.updateChangeCount(.changeCleared) }
        NSApp.terminate(nil)
        // terminate(_:) doesn't return when the app quits. Still here: something stopped it.
        pendingSwap = nil
        for document in discarded { document.updateChangeCount(.changeDone) }
        try? FileManager.default.removeItem(at: staged)
        showMessage("Waddle \(version) wasn't installed, because Waddle couldn't quit.")
    }

    /// Returns the documents whose changes the user doesn't want to save, or nil if the user cancelled. Those
    /// documents are still marked edited: a Cancel for a later one keeps them open.
    static func askAboutChanges(in documents: [NSDocument]) async -> [NSDocument]? {
        var discarded: [NSDocument] = []
        for document in documents where document.isDocumentEdited {
            document.windowControllers.first?.window?.makeKeyAndOrderFront(nil)
            guard await canClose(document) else { return nil }
            if document.isDocumentEdited { discarded.append(document) }
        }
        return discarded
    }

    private static func canClose(_ document: NSDocument) async -> Bool {
        let callback = CloseCallback()
        let result = await withCheckedContinuation { (c: CheckedContinuation<Bool, Never>) in
            callback.continuation = c
            document.canClose(withDelegate: callback,
                              shouldClose: #selector(CloseCallback.document(_:shouldClose:contextInfo:)),
                              contextInfo: nil)
        }
        withExtendedLifetime(callback) {}
        return result
    }

    /// Called from the app delegate once quitting is certain.
    func applicationWillTerminate() {
        guard let swap = pendingSwap else { return }
        pendingSwap = nil
        // macOS restores the windows itself only when "Close windows when quitting an application" is off.
        // Otherwise pass open files in tab order so update restarts still reopen them even if restoreSession is off;
        // opening via `open -a Waddle <files>` is not a default launch, so AppDelegate won't duplicate them.
        let snapshot = SessionRestore.capture(
            orderedWindows: NSApp.orderedWindows,
            fallbackDocuments: NSDocumentController.shared.documents.compactMap { $0 as? WaddleDocument }
        )
        let files = UserDefaults.standard.bool(forKey: "NSQuitAlwaysKeepsWindows") ? []
            : snapshot.paths
                .filter { FileManager.default.fileExists(atPath: $0) }     // `open` opens none if one is missing
                .map { URL(fileURLWithPath: $0) }
        do {
            try UpdateInstaller.launchSwap(staged: swap.staged, replacing: Bundle.main.bundleURL,
                                           bundleIdentifier: Bundle.main.bundleIdentifier ?? "",
                                           version: swap.version, reopening: files)
        } catch {
            Preferences.updateFailedVersion = swap.version      // no alert can be shown while quitting
            try? FileManager.default.removeItem(at: swap.staged)
        }
    }

    // MARK: Messages

    /// Quitting to update leaves a note when the app couldn't be replaced.
    private func reportFailedInstallIfNeeded() async {
        guard let version = Preferences.updateFailedVersion else { return }
        while interfaceIsBusy { try? await Task.sleep(for: .seconds(2)) }
        Preferences.updateFailedVersion = nil
        let alert = NSAlert()
        alert.alertStyle = .warning
        alert.messageText = "Waddle \(version) Couldn't Be Installed"
        alert.informativeText = "macOS didn't let Waddle replace itself, so you still have \(currentVersion). "
            + "Download the update and install it by hand."
        alert.addButton(withTitle: "Open Download Page")
        alert.addButton(withTitle: "OK").keyEquivalent = "\u{1b}"
        if alert.runModal() == .alertFirstButtonReturn { NSWorkspace.shared.open(Self.releasesPage) }
    }

    private func showMessage(_ message: String) {
        let alert = NSAlert()
        alert.messageText = message
        alert.runModal()
    }

    private func showError(_ title: String, _ error: any Error) {
        let alert = NSAlert()
        alert.alertStyle = .warning
        alert.messageText = title
        alert.informativeText = error.localizedDescription
        alert.runModal()
    }
}

/// NSDocument reports `canClose` through an Objective-C selector.
private final class CloseCallback: NSObject {
    var continuation: CheckedContinuation<Bool, Never>?

    @objc func document(_ document: NSDocument, shouldClose: Bool, contextInfo: UnsafeMutableRawPointer?) {
        continuation?.resume(returning: shouldClose)
        continuation = nil
    }
}
