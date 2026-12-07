import Foundation

public struct PersistedState: Codable, Sendable {
    public var activeProfile: ColorProfile?
    public var enabled: Bool
    public var baseline: GammaTable?
    public var lastApplied: GammaTable?
    public var updatedAt: Date?

    public init(
        activeProfile: ColorProfile? = nil,
        enabled: Bool = false,
        baseline: GammaTable? = nil,
        lastApplied: GammaTable? = nil,
        updatedAt: Date? = nil
    ) {
        self.activeProfile = activeProfile
        self.enabled = enabled
        self.baseline = baseline
        self.lastApplied = lastApplied
        self.updatedAt = updatedAt
    }
}

/// Persists profiles, the active profile and the original gamma table.
///
/// The baseline is saved **before** writing the LUT, so a crash or a failed
/// write can still be undone with `--disable` or `--reset`.
public final class StateStore {
    public let directory: URL
    public let stateURL: URL
    public let profilesURL: URL

    public init(directory: URL? = nil) {
        let dir = directory ?? StateStore.defaultDirectory()
        self.directory = dir
        self.stateURL = dir.appendingPathComponent("state.json")
        self.profilesURL = dir.appendingPathComponent("profiles.json")
        try? FileManager.default.createDirectory(
            at: dir,
            withIntermediateDirectories: true,
            attributes: [.posixPermissions: 0o700]
        )
    }

    public static func defaultDirectory() -> URL {
        if let override = ProcessInfo.processInfo.environment["AMDCOLOR_STATE_DIR"],
           !override.isEmpty {
            return URL(fileURLWithPath: override, isDirectory: true)
        }
        return FileManager.default.homeDirectoryForCurrentUser
            .appendingPathComponent("Library/Application Support/AMDColorControl", isDirectory: true)
    }

    public func loadState() -> PersistedState {
        guard let data = try? Data(contentsOf: stateURL) else {
            return PersistedState()
        }
        let decoder = JSONDecoder()
        decoder.dateDecodingStrategy = .iso8601
        return (try? decoder.decode(PersistedState.self, from: data)) ?? PersistedState()
    }

    public func saveState(_ state: PersistedState) throws {
        var copy = state
        copy.updatedAt = Date()
        try write(copy, to: stateURL)
    }

    public func loadProfiles() -> [String: ColorProfile] {
        guard let data = try? Data(contentsOf: profilesURL) else { return [:] }
        return (try? JSONDecoder().decode([String: ColorProfile].self, from: data)) ?? [:]
    }

    public func saveProfiles(_ profiles: [String: ColorProfile]) throws {
        try write(profiles, to: profilesURL)
    }

    public func removeState() {
        try? FileManager.default.removeItem(at: stateURL)
    }

    private func write<T: Encodable>(_ value: T, to url: URL) throws {
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.prettyPrinted, .sortedKeys]
        encoder.dateEncodingStrategy = .iso8601
        let data = try encoder.encode(value)
        try data.write(to: url, options: [.atomic])
        try? FileManager.default.setAttributes(
            [.posixPermissions: 0o600],
            ofItemAtPath: url.path
        )
    }
}
