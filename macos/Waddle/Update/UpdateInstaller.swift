import Foundation

/// Stages a verified disk image's Waddle.app next to the running app, and after Waddle quits
/// swaps it in with a small shell script. Blocking work: call `stage` off the main thread.
nonisolated enum UpdateInstaller {
    /// Written by the swap script when it couldn't replace the app; read at the next launch.
    static let failedVersionKey = "updateFailedVersion"

    /// Mounts the disk image, copies its Waddle.app into a hidden bundle in the running app's
    /// folder (so the swap is a rename on one volume), unmounts it and checks the copy.
    static func stage(diskImage: URL, workDirectory: URL, nextTo app: URL, bundleIdentifier: String,
                      version: AppVersion) throws -> URL {
        let fm = FileManager.default
        let mountPoint = workDirectory.appendingPathComponent("mount", isDirectory: true)
        try fm.createDirectory(at: mountPoint, withIntermediateDirectories: true)
        try run("/usr/bin/hdiutil", ["attach", "-nobrowse", "-readonly", "-noautoopen",
                                     "-mountpoint", mountPoint.path, diskImage.path])
        let staged = app.deletingLastPathComponent()
            .appendingPathComponent(".Waddle-update-\(UUID().uuidString).app", isDirectory: true)
        let copied = Result {
            let source = mountPoint.appendingPathComponent("Waddle.app", isDirectory: true)
            guard fm.fileExists(atPath: source.path) else { throw UpdateError.wrongApp }
            try run("/usr/bin/ditto", [source.path, staged.path])
        }
        detach(mountPoint)
        do {
            try copied.get()
            try checkBundle(staged, bundleIdentifier: bundleIdentifier, version: version)
        } catch {
            try? fm.removeItem(at: staged)
            throw error
        }
        // Belt and braces: nothing should have set it, but a quarantined copy would hit Gatekeeper.
        try? run("/usr/bin/xattr", ["-dr", "com.apple.quarantine", staged.path])
        return staged
    }

    private static func detach(_ mountPoint: URL) {
        do {
            try run("/usr/bin/hdiutil", ["detach", mountPoint.path, "-quiet"])
        } catch {
            try? run("/usr/bin/hdiutil", ["detach", mountPoint.path, "-force", "-quiet"])
        }
    }

    /// The copy must be Waddle (same bundle identifier) at the version the release promised.
    static func checkBundle(_ bundle: URL, bundleIdentifier: String, version: AppVersion) throws {
        let plist = bundle.appendingPathComponent("Contents/Info.plist")
        guard let data = try? Data(contentsOf: plist),
              let info = try? PropertyListSerialization.propertyList(from: data, format: nil) as? [String: Any],
              info["CFBundleIdentifier"] as? String == bundleIdentifier,
              let short = info["CFBundleShortVersionString"] as? String,
              AppVersion(short) == version else { throw UpdateError.wrongApp }
    }

    /// Runs a tool and waits for it. Throws with its error output when it exits non-zero.
    static func run(_ tool: String, _ arguments: [String]) throws {
        let process = Process()
        process.executableURL = URL(fileURLWithPath: tool)
        process.arguments = arguments
        let errors = Pipe()
        process.standardInput = FileHandle.nullDevice
        process.standardOutput = FileHandle.nullDevice
        process.standardError = errors
        try process.run()
        let output = errors.fileHandleForReading.readDataToEndOfFile()
        process.waitUntilExit()
        guard process.terminationStatus == 0 else {
            let message = String(decoding: output, as: UTF8.self).trimmingCharacters(in: .whitespacesAndNewlines)
            throw UpdateError.toolFailed(URL(fileURLWithPath: tool).lastPathComponent, message)
        }
    }

    // MARK: Swap after quitting

    /// Arguments: $1 pid to wait for, $2 app, $3 staged copy, $4 name to move the old app to,
    /// $5 defaults domain for the failure note ("" for none), $6 new version, $7 "1" to relaunch,
    /// and after that the files to open again.
    /// If the staged copy can't be moved into place, the old app is put back.
    static let swapScript = """
        pid=$1 app=$2 staged=$3 old=$4 domain=$5 version=$6 launch=$7
        shift 7
        relaunch() {
          if [ "$launch" = 1 ]; then /usr/bin/open -a "$app" "$@" || /usr/bin/open "$app"; fi
        }
        failed() {
          /bin/rm -rf "$staged"
          if [ -n "$domain" ]; then
            /usr/bin/defaults write "$domain" \(failedVersionKey) -string "$version"
          fi
          relaunch "$@"
          exit 1
        }
        i=0
        while kill -0 "$pid" 2>/dev/null; do
          i=$((i + 1))
          if [ "$i" -gt 600 ]; then failed "$@"; fi
          /bin/sleep 0.1
        done
        /bin/mv "$app" "$old" || failed "$@"
        if ! /bin/mv "$staged" "$app"; then
          /bin/mv "$old" "$app"
          failed "$@"
        fi
        /bin/rm -rf "$old"
        relaunch "$@"
        """

    static func swapArguments(pid: Int32, app: URL, staged: URL, old: URL, domain: String,
                              version: String, relaunch: Bool, files: [URL] = []) -> [String] {
        ["-c", swapScript, "waddle-update", String(pid), app.path, staged.path, old.path, domain, version,
         relaunch ? "1" : "0"] + files.map(\.path)
    }

    /// Starts the swap script in the background. Call it only once the app is certain to quit.
    static func launchSwap(staged: URL, replacing app: URL, bundleIdentifier: String, version: String,
                           reopening files: [URL]) throws {
        let old = app.deletingLastPathComponent()
            .appendingPathComponent(".Waddle-old-\(UUID().uuidString).app", isDirectory: true)
        let process = Process()
        process.executableURL = URL(fileURLWithPath: "/bin/sh")
        process.arguments = swapArguments(pid: ProcessInfo.processInfo.processIdentifier, app: app,
                                          staged: staged, old: old, domain: bundleIdentifier,
                                          version: version, relaunch: true, files: files)
        process.standardInput = FileHandle.nullDevice
        process.standardOutput = FileHandle.nullDevice
        process.standardError = FileHandle.nullDevice
        try process.run()
    }
}
