import Foundation

/// A display color profile expressed with the controls that macOS can
/// actually apply through the 1D gamma LUT.
///
/// `saturation` and `hue` are stored because the Adrenalin profile needs to
/// preserve them, but they are NOT applied: a per-channel 1D LUT cannot mix
/// channels. `ColorEngine` reports that explicitly.
public struct ColorProfile: Codable, Equatable, Sendable {
    public var name: String
    public var temperature: Double
    public var brightness: Double
    public var contrast: Double
    public var gamma: Double
    public var saturation: Double
    public var hue: Double
    public var enabled: Bool

    public init(
        name: String,
        temperature: Double = 6500,
        brightness: Double = 0,
        contrast: Double = 100,
        gamma: Double = 1.0,
        saturation: Double = 100,
        hue: Double = 0,
        enabled: Bool = true
    ) {
        self.name = name
        self.temperature = temperature
        self.brightness = brightness
        self.contrast = contrast
        self.gamma = gamma
        self.saturation = saturation
        self.hue = hue
        self.enabled = enabled
    }

    public static let temperatureRange: ClosedRange<Double> = 4000...10000
    public static let brightnessRange: ClosedRange<Double> = -100...100
    public static let contrastRange: ClosedRange<Double> = 0...200
    public static let gammaRange: ClosedRange<Double> = 0.5...2.5
    public static let saturationRange: ClosedRange<Double> = 0...200
    public static let hueRange: ClosedRange<Double> = -180...180

    public static let neutral = ColorProfile(name: "Neutral")

    /// Reference values requested for AMD Adrenalin. Saturation and hue are
    /// preserved in the profile but not applied by the Phase 1 engine.
    public static let adrenalin = ColorProfile(
        name: "Adrenalin",
        temperature: 7000,
        brightness: 0,
        contrast: 100,
        gamma: 1.0,
        saturation: 140,
        hue: 0,
        enabled: true
    )

    public func clamped() -> ColorProfile {
        var copy = self
        copy.temperature = Self.temperatureRange.clamping(temperature)
        copy.brightness = Self.brightnessRange.clamping(brightness)
        copy.contrast = Self.contrastRange.clamping(contrast)
        copy.gamma = Self.gammaRange.clamping(gamma)
        copy.saturation = Self.saturationRange.clamping(saturation)
        copy.hue = Self.hueRange.clamping(hue)
        return copy
    }

    public var summary: String {
        String(
            format: "%.0f K · brillo %.0f · contraste %.0f · gamma %.2f · saturación %.0f (no aplicada) · matiz %.0f (no aplicado)",
            temperature, brightness, contrast, gamma, saturation, hue
        )
    }
}

private extension ClosedRange where Bound == Double {
    func clamping(_ value: Double) -> Double {
        Swift.min(Swift.max(value, lowerBound), upperBound)
    }
}
