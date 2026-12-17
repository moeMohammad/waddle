import Foundation

/// Waddle 0.2.0 and earlier ran in the App Sandbox, which kept the settings in the app's container
/// (`~/Library/Containers/<bundle id>/Data/Library/Preferences/<bundle id>.plist`). Without the
/// sandbox the app reads `~/Library/Preferences` instead, so the first launch copies the old
/// settings over once. The app stores nothing else in its container (no Application Support or
/// Caches files of its own).
nonisolated enum SettingsMigration {
    static let flagKey = "didMigrateSandboxSettings"

    static func containerPreferencesURL(bundleIdentifier: String, home: URL) -> URL {
        home.appendingPathComponent(
            "Library/Containers/\(bundleIdentifier)/Data/Library/Preferences/\(bundleIdentifier).plist")
    }

    /// Copies every key of the old plist that `domain` doesn't have yet into `defaults`, then sets
    /// the flag so it never runs again. Does nothing when the flag is set or the plist is missing.
    /// Returns the copied keys, sorted.
    @discardableResult
    static func migrate(from plist: URL, into defaults: UserDefaults, domain: String) -> [String] {
        guard !defaults.bool(forKey: flagKey), FileManager.default.fileExists(atPath: plist.path) else { return [] }
        // Set the flag even when the file can't be read (macOS may refuse access to the
        // container), so a refusal isn't asked again on every launch.
        defer { defaults.set(true, forKey: flagKey) }
        guard let data = try? Data(contentsOf: plist),
              let old = try? PropertyListSerialization.propertyList(from: data, format: nil) as? [String: Any]
        else { return [] }
        let existing = defaults.persistentDomain(forName: domain) ?? [:]
        var copied: [String] = []
        for (key, value) in old where existing[key] == nil && key != flagKey {
            defaults.set(value, forKey: key)
            copied.append(key)
        }
        return copied.sorted()
    }

    /// Runs the migration for the real app. Call it before anything reads the settings.
    static func migrateFromSandboxContainer() {
        guard let bundleIdentifier = Bundle.main.bundleIdentifier else { return }
        let plist = containerPreferencesURL(bundleIdentifier: bundleIdentifier,
                                            home: FileManager.default.homeDirectoryForCurrentUser)
        migrate(from: plist, into: .standard, domain: bundleIdentifier)
    }
}
