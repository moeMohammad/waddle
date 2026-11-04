import Foundation

/// Calls `onChange` after a file is modified or replaced. A file that disappears (deleted, or
/// replaced by a build) is polled for until it is back, however long that takes.
final class FileWatcher {
    let url: URL
    private let onChange: () -> Void
    private var source: DispatchSourceFileSystemObject?
    private var poll: Timer?
    private var debounce: Task<Void, Never>?
    private var stopped = false

    init(url: URL, onChange: @escaping () -> Void) {
        self.url = url
        self.onChange = onChange
    }

    func start() {
        stopped = false
        watch()
    }

    func stop() {
        stopped = true
        source?.cancel()
        source = nil
        poll?.invalidate()
        poll = nil
        debounce?.cancel()
    }

    private func watch() {
        let fd = open(url.path, O_EVTONLY)
        guard fd >= 0 else { waitForFile(); return }
        let s = DispatchSource.makeFileSystemObjectSource(
            fileDescriptor: fd, eventMask: [.write, .extend, .delete, .rename, .revoke], queue: .main)
        s.setEventHandler { [weak self, weak s] in
            let events = s?.data ?? []
            MainActor.assumeIsolated { self?.handle(events) }
        }
        s.setCancelHandler { close(fd) }
        s.resume()
        source = s
    }

    private func handle(_ events: DispatchSource.FileSystemEvent) {
        guard !stopped else { return }
        if !events.isDisjoint(with: [.delete, .rename, .revoke]) {
            // The descriptor still points at the old file, so start again from the path.
            source?.cancel()
            source = nil
            if FileManager.default.fileExists(atPath: url.path) {
                watch()
            } else {
                waitForFile()
                return
            }
        }
        notifySoon()
    }

    private func waitForFile() {
        guard poll == nil else { return }
        poll = Timer.scheduledTimer(withTimeInterval: 1, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated { self?.checkFile() }
        }
    }

    private func checkFile() {
        guard !stopped, FileManager.default.fileExists(atPath: url.path) else { return }
        poll?.invalidate()
        poll = nil
        watch()
        notifySoon()
    }

    /// The writer may still be busy, and a single save can produce several events.
    private func notifySoon() {
        debounce?.cancel()
        debounce = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(400))
            guard !Task.isCancelled else { return }
            self?.onChange()
        }
    }
}
