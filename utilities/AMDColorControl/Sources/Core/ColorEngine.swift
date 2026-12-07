import Foundation

public struct SampleValue: Codable, Sendable {
    public var red: Double
    public var green: Double
    public var blue: Double

    public init(red: Double, green: Double, blue: Double) {
        self.red = red
        self.green = green
        self.blue = blue
    }

    public init(_ tuple: (red: Double, green: Double, blue: Double)) {
        self.init(red: tuple.red, green: tuple.green, blue: tuple.blue)
    }
}

public struct EngineStatus: Codable, Sendable {
    public var displayID: UInt32
    public var builtin: Bool
    public var active: Bool
    public var online: Bool
    public var gammaCapacity: Int
    public var enabled: Bool
    public var profile: ColorProfile?
    public var baselinePresent: Bool
    public var currentMid: SampleValue?
    public var baselineMid: SampleValue?
    public var saturationApplied: Bool
    public var hueApplied: Bool
    public var lutScope: String
    public var supportedControls: [String]
    public var unsupportedControls: [String]
}

public struct ApplyResult: Sendable {
    public var profile: ColorProfile
    public var tableCount: Int
    public var beforeMid: SampleValue
    public var afterMid: SampleValue
    public var baselineCaptured: Bool
}

/// Applies a profile to the main display and keeps the original table so the
/// change can be undone exactly.
public final class ColorEngine {
    public let controller: GammaController
    public let store: StateStore

    public init(
        controller: GammaController = GammaController(),
        store: StateStore = StateStore()
    ) {
        self.controller = controller
        self.store = store
    }

    public func status() throws -> EngineStatus {
        let state = store.loadState()
        let current = try? controller.read()
        return EngineStatus(
            displayID: controller.displayID,
            builtin: controller.isBuiltin,
            active: controller.isActive,
            online: controller.isOnline,
            gammaCapacity: controller.capacity,
            enabled: state.enabled,
            profile: state.activeProfile,
            baselinePresent: state.baseline != nil,
            currentMid: current.map { SampleValue($0.midValue()) },
            baselineMid: state.baseline.map { SampleValue($0.midValue()) },
            saturationApplied: false,
            hueApplied: false,
            lutScope: "salida física post-compositor (gamma post-CSC del display pipe)",
            supportedControls: ["temperatura", "brillo digital", "contraste", "gamma"],
            unsupportedControls: ["saturación", "matiz", "juegos vívidos", "corrección de daltonismo"]
        )
    }

    @discardableResult
    public func apply(_ profile: ColorProfile) throws -> ApplyResult {
        var p = profile.clamped()
        p.enabled = true

        let current = try controller.read()
        var state = store.loadState()

        let baseline: GammaTable
        let captured: Bool

        if let savedBaseline = state.baseline, state.enabled {
            if let last = state.lastApplied,
               current.approximatelyEquals(last, tolerance: 0.004) {
                baseline = savedBaseline
                captured = false
            } else if let active = state.activeProfile,
                      state.lastApplied == nil,
                      current.approximatelyEquals(
                        ColorMath.makeTable(base: savedBaseline, profile: active),
                        tolerance: 0.004
                      ) {
                // A previous run saved the baseline and wrote the LUT but did
                // not persist the readback before exiting.
                baseline = savedBaseline
                captured = false
            } else {
                baseline = current
                captured = true
            }
        } else {
            baseline = current
            captured = true
        }

        // Save the baseline before touching the hardware.
        state.activeProfile = p
        state.enabled = true
        state.baseline = baseline
        state.lastApplied = nil
        try store.saveState(state)

        let table = ColorMath.makeTable(base: baseline, profile: p)
        try controller.write(table)
        let readback = try controller.read()

        state.lastApplied = readback
        try store.saveState(state)

        return ApplyResult(
            profile: p,
            tableCount: readback.count,
            beforeMid: SampleValue(current.midValue()),
            afterMid: SampleValue(readback.midValue()),
            baselineCaptured: captured
        )
    }

    public func disable() throws {
        var state = store.loadState()
        if let baseline = state.baseline {
            try controller.write(baseline)
        } else {
            controller.restoreColorSyncDefaults()
        }
        state.enabled = false
        state.lastApplied = nil
        try store.saveState(state)
    }

    /// Restores the ColorSync profile tables, clears the baseline and the
    /// active profile. This is the "reset" action.
    public func reset() throws {
        controller.restoreColorSyncDefaults()
        var state = store.loadState()
        state.enabled = false
        state.activeProfile = nil
        state.baseline = nil
        state.lastApplied = nil
        try store.saveState(state)
    }

    @discardableResult
    public func applySaved() throws -> ApplyResult? {
        let state = store.loadState()
        guard state.enabled, let profile = state.activeProfile else { return nil }
        return try apply(profile)
    }
}
