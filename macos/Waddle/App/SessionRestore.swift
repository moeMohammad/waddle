import AppKit

/// Pure logic for collecting, persisting, filtering and restoring open tabs across launches.
enum SessionRestore {
    struct Snapshot: Equatable {
        var paths: [String]
        var activeIndex: Int
    }

    enum LaunchAction: Equatable {
        /// Launched with files (e.g. Finder or update restart); AppKit opens them directly.
        case none
        /// macOS window restoration (`NSQuitAlwaysKeepsWindows`) is enabled; let AppKit restore.
        case systemRestores
        /// Reopen these existing files in tab order and activate `activeIndex`.
        case restore(paths: [String], activeIndex: Int)
        /// Nothing to restore; show the Open panel.
        case showOpenPanel
    }

    /// Deduplicates paths in order while remapping `activeIndex` to the surviving active path.
    static func normalized(
        paths: [String],
        activeIndex: Int,
        include: (String) -> Bool = { _ in true }
    ) -> Snapshot {
        let activePath = paths.indices.contains(activeIndex) ? paths[activeIndex] : nil
        var seen: Set<String> = []
        var result: [String] = []
        for path in paths where !path.isEmpty && include(path) && seen.insert(path).inserted {
            result.append(path)
        }
        guard !result.isEmpty else { return Snapshot(paths: [], activeIndex: 0) }
        if let activePath, let mapped = result.firstIndex(of: activePath) {
            return Snapshot(paths: result, activeIndex: mapped)
        }
        let clamped = min(max(activeIndex, 0), result.count - 1)
        return Snapshot(paths: result, activeIndex: clamped)
    }

    /// Decides what Waddle should do on `applicationDidFinishLaunching`.
    static func launchAction(
        isDefaultLaunch: Bool,
        systemKeepsWindows: Bool,
        restoreSessionEnabled: Bool,
        saved: Snapshot,
        fileExists: (String) -> Bool = { FileManager.default.fileExists(atPath: $0) }
    ) -> LaunchAction {
        guard isDefaultLaunch else { return .none }
        if systemKeepsWindows { return .systemRestores }
        guard restoreSessionEnabled else { return .showOpenPanel }
        let existing = normalized(paths: saved.paths, activeIndex: saved.activeIndex, include: fileExists)
        if existing.paths.isEmpty { return .showOpenPanel }
        return .restore(paths: existing.paths, activeIndex: existing.activeIndex)
    }

    /// Collects open `WaddleDocument` paths in window/tab order (deduplicated) along with the
    /// index of the frontmost active document tab.
    static func capture(
        orderedWindows: [NSWindow],
        fallbackDocuments: [WaddleDocument]
    ) -> Snapshot {
        var visitedWindows: Set<ObjectIdentifier> = []
        var paths: [String] = []
        var seenPaths: Set<String> = []
        var activePath: String?

        func documentPath(for window: NSWindow) -> String? {
            guard let doc = window.windowController?.document as? WaddleDocument,
                  let path = doc.fileURL?.path, !path.isEmpty else { return nil }
            return path
        }

        for window in orderedWindows {
            let tabbed = window.tabbedWindows
            let group = (tabbed?.isEmpty == false) ? tabbed! : [window]
            if activePath == nil {
                let activeWindow = window.tabGroup?.selectedWindow ?? window
                activePath = documentPath(for: activeWindow) ?? documentPath(for: window)
            }
            for tab in group where visitedWindows.insert(ObjectIdentifier(tab)).inserted {
                if let path = documentPath(for: tab), seenPaths.insert(path).inserted {
                    paths.append(path)
                }
            }
        }

        for doc in fallbackDocuments {
            if let path = doc.fileURL?.path, !path.isEmpty, seenPaths.insert(path).inserted {
                paths.append(path)
            }
        }

        let activeIndex = activePath.flatMap { paths.firstIndex(of: $0) } ?? 0
        return Snapshot(paths: paths, activeIndex: activeIndex)
    }
}
