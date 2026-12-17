import Foundation

// Pure update logic: the release feed, version numbers, release notes, SHA256SUMS and the
// decision whether this copy can update itself. No UI, no network, no UserDefaults, so the
// tests can drive all of it with local strings. Everything is nonisolated so it can run on any
// thread (the app's default isolation is MainActor).

/// A MAJOR.MINOR.PATCH version number. A leading "v" (as in git tags) is allowed.
nonisolated struct AppVersion: Comparable, CustomStringConvertible, Sendable {
    let major: Int
    let minor: Int
    let patch: Int

    /// Nil unless the string is exactly three dot-separated whole numbers, like "0.3.0" or "v0.3.0".
    init?(_ string: String) {
        var s = Substring(string.trimmingCharacters(in: .whitespacesAndNewlines))
        if s.first == "v" || s.first == "V" { s = s.dropFirst() }
        let parts = s.split(separator: ".", omittingEmptySubsequences: false)
        guard parts.count == 3 else { return nil }
        var numbers: [Int] = []
        for part in parts {
            guard !part.isEmpty, part.allSatisfy({ $0.isASCII && $0.isNumber }),
                  let n = Int(part) else { return nil }
            numbers.append(n)
        }
        major = numbers[0]
        minor = numbers[1]
        patch = numbers[2]
    }

    static func < (a: AppVersion, b: AppVersion) -> Bool {
        (a.major, a.minor, a.patch) < (b.major, b.minor, b.patch)
    }

    var description: String { "\(major).\(minor).\(patch)" }
}

nonisolated struct ReleaseAsset: Decodable, Sendable {
    let name: String
    let downloadURL: URL
    let size: Int64

    enum CodingKeys: String, CodingKey {
        case name
        case downloadURL = "browser_download_url"
        case size
    }
}

/// The latest release, as the GitHub API describes it.
nonisolated struct Release: Sendable {
    let tag: String
    /// Nil when the tag isn't a plain version number. Such a release is never offered.
    let version: AppVersion?
    let pageURL: URL
    /// The release body up to its "## Downloads" section.
    let notes: String
    let assets: [ReleaseAsset]

    func asset(named name: String) -> ReleaseAsset? { assets.first { $0.name == name } }

    var diskImage: ReleaseAsset? { version.flatMap { asset(named: UpdateFeed.diskImageName(for: $0)) } }
    var checksums: ReleaseAsset? { asset(named: UpdateFeed.checksumsName) }
}

/// Why this copy of Waddle can't replace itself. The prompt then offers the download page.
nonisolated enum InstallBlocker: Equatable, Sendable {
    case notAppleSilicon, noDiskImage, noChecksums, translocated, folderNotWritable

    var reason: String {
        switch self {
        case .notAppleSilicon: "Updates are only built for Macs with Apple silicon."
        case .noDiskImage: "This release has no download for the Mac."
        case .noChecksums: "This release has no SHA256SUMS file, so the download can't be checked."
        case .translocated: "Move Waddle to the Applications folder to enable updates."
        case .folderNotWritable: "Waddle can't update itself because its folder isn't writable."
        }
    }
}

nonisolated enum UpdateError: LocalizedError, Equatable, Sendable {
    case badFeed
    case server(Int)
    case insecureURL
    case noChecksumEntry
    case sizeMismatch
    case checksumMismatch
    case wrongApp
    case toolFailed(String, String)
    case cancelled

    var errorDescription: String? {
        switch self {
        case .badFeed: "The update information from GitHub couldn't be read."
        case .server(let status): "GitHub answered with HTTP status \(status)."
        case .insecureURL: "The download link doesn't use HTTPS."
        case .noChecksumEntry: "SHA256SUMS has no entry for the Mac download."
        case .sizeMismatch: "The download doesn't have the expected size."
        case .checksumMismatch: "The download doesn't match its SHA-256 checksum."
        case .wrongApp: "The disk image doesn't contain the expected version of Waddle."
        case .toolFailed(let tool, let message): message.isEmpty ? "\(tool) failed." : "\(tool) failed: \(message)"
        case .cancelled: "The update was cancelled."
        }
    }
}

nonisolated enum UpdateFeed {
    static let defaultFeedURL = URL(string: "https://api.github.com/repos/moeMohammad/waddle/releases/latest")!
    static let feedEnvironmentKey = "WADDLE_UPDATE_FEED"
    static let checksumsName = "SHA256SUMS"
    static let checkInterval: TimeInterval = 24 * 60 * 60

    static func diskImageName(for version: AppVersion) -> String { "Waddle-\(version)-macos-arm64.dmg" }

    /// `WADDLE_UPDATE_FEED` (a URL or a file path) replaces the GitHub feed, for manual testing.
    static func feedURL(environment: [String: String]) -> URL {
        guard let value = environment[feedEnvironmentKey], !value.isEmpty else { return defaultFeedURL }
        if let url = URL(string: value), url.scheme != nil { return url }
        return URL(fileURLWithPath: value)
    }

    // MARK: Feed

    private nonisolated struct RawRelease: Decodable {
        let tag_name: String
        let html_url: URL
        let body: String?
        let assets: [ReleaseAsset]?
    }

    static func parse(_ data: Data) throws -> Release {
        let raw: RawRelease
        do {
            raw = try JSONDecoder().decode(RawRelease.self, from: data)
        } catch {
            throw UpdateError.badFeed
        }
        return Release(tag: raw.tag_name, version: AppVersion(raw.tag_name), pageURL: raw.html_url,
                       notes: releaseNotes(from: raw.body ?? ""), assets: raw.assets ?? [])
    }

    /// Throws for an HTTP error status. Other responses (file:// in tests) pass.
    static func checkStatus(_ response: URLResponse) throws {
        if let http = response as? HTTPURLResponse, !(200..<300).contains(http.statusCode) {
            throw UpdateError.server(http.statusCode)
        }
    }

    /// Downloads must use HTTPS, unless the feed itself was replaced by a local file for testing.
    static func isAllowedDownloadURL(_ url: URL, feedURL: URL) -> Bool {
        url.scheme?.lowercased() == "https" || feedURL.isFileURL
    }

    // MARK: Decisions

    /// Offer only a strictly newer release. Automatic checks also skip the version the user skipped.
    static func shouldOffer(_ release: Release, current: AppVersion?, skippedVersion: String?,
                            automatic: Bool) -> Bool {
        guard let new = release.version, let current, new > current else { return false }
        if automatic, let skippedVersion, AppVersion(skippedVersion) == new { return false }
        return true
    }

    /// Automatic checks run at launch and every hour, but only reach the network when the setting
    /// is on and the last successful check was at least 24 hours ago.
    static func isAutomaticCheckDue(enabled: Bool, lastCheck: Date?, now: Date) -> Bool {
        guard enabled else { return false }
        guard let lastCheck else { return true }
        // A last check in the future means the clock was changed: check rather than wait.
        return lastCheck > now || now.timeIntervalSince(lastCheck) >= checkInterval
    }

    nonisolated enum AutomaticOutcome: Equatable, Sendable {
        /// Nothing to offer: remember the successful check.
        case recordOnly
        /// Remember the check and show the prompt.
        case prompt
        /// The user is presenting, in full screen or in a dialog: don't record the check, so the
        /// next hourly run asks again.
        case retryLater
    }

    /// What an automatic check that succeeded does next. Manual checks always record and show.
    static func automaticOutcome(offer: Bool, interfaceIsBusy: Bool) -> AutomaticOutcome {
        guard offer else { return .recordOnly }
        return interfaceIsBusy ? .retryLater : .prompt
    }

    /// Nil when this copy can download, verify and swap in the release by itself.
    static func installBlocker(for release: Release, bundlePath: String, folderIsWritable: Bool,
                               isAppleSilicon: Bool) -> InstallBlocker? {
        if !isAppleSilicon { return .notAppleSilicon }
        if release.diskImage == nil { return .noDiskImage }
        if release.checksums == nil { return .noChecksums }
        // Gatekeeper runs a quarantined app from a random read-only copy until it is moved.
        if bundlePath.contains("/AppTranslocation/") { return .translocated }
        if !folderIsWritable { return .folderNotWritable }
        return nil
    }

    // MARK: Release notes

    /// The body up to, not including, the first line that is exactly "## Downloads".
    static func releaseNotes(from body: String) -> String {
        let text = body.replacingOccurrences(of: "\r\n", with: "\n")
        var kept: [Substring] = []
        for line in text.split(separator: "\n", omittingEmptySubsequences: false) {
            if line.trimmingCharacters(in: .whitespaces) == "## Downloads" { break }
            kept.append(line)
        }
        return kept.joined(separator: "\n").trimmingCharacters(in: .whitespacesAndNewlines)
    }

    nonisolated enum NoteLine: Equatable, Sendable {
        case heading(String), bullet(String), text(String), blank
    }

    /// Splits notes into lines to show, with inline Markdown (bold, code, links) reduced to text.
    static func noteLines(_ notes: String) -> [NoteLine] {
        guard !notes.isEmpty else { return [] }
        return notes.split(separator: "\n", omittingEmptySubsequences: false).map { raw in
            let line = raw.trimmingCharacters(in: .whitespaces)
            if line.isEmpty { return .blank }
            if line.hasPrefix("#") {
                let title = line.drop { $0 == "#" }
                if title.first == " " { return .heading(plainText(title.trimmingCharacters(in: .whitespaces))) }
            }
            if line.hasPrefix("- ") || line.hasPrefix("* ") {
                return .bullet(plainText(String(line.dropFirst(2))))
            }
            return .text(plainText(line))
        }
    }

    static func plainText(_ inlineMarkdown: String) -> String {
        let options = AttributedString.MarkdownParsingOptions(interpretedSyntax: .inlineOnlyPreservingWhitespace)
        guard let parsed = try? AttributedString(markdown: inlineMarkdown, options: options) else {
            return inlineMarkdown
        }
        return String(parsed.characters)
    }

    // MARK: SHA256SUMS

    /// File name → lowercase hex digest, from `sha256sum` output ("<hash>  <name>" or "<hash> *<name>").
    static func parseChecksums(_ text: String) -> [String: String] {
        var result: [String: String] = [:]
        for raw in text.replacingOccurrences(of: "\r\n", with: "\n").split(separator: "\n") {
            let line = raw.trimmingCharacters(in: .whitespaces)
            let hash = line.prefix(64)
            guard hash.count == 64, hash.allSatisfy(\.isHexDigit) else { continue }
            var rest = line.dropFirst(64)
            guard rest.first == " " || rest.first == "\t" else { continue }
            rest = rest.drop { $0 == " " || $0 == "\t" }
            if rest.first == "*" { rest = rest.dropFirst() }
            guard !rest.isEmpty else { continue }
            result[String(rest)] = hash.lowercased()
        }
        return result
    }
}
