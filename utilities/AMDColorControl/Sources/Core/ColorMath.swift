import Foundation

/// Color math for the 1D per-channel LUT.
///
/// The transform is intentionally simple and inspectable:
///
///     value -> value^gamma -> contrast around 0.5 -> brightness gain -> temperature scale
///
/// Saturation and hue are absent because they cannot be expressed as three
/// independent 1D functions.
public enum ColorMath {
    /// Approximate black-body RGB in [0,1] (Tanner Helland fit).
    public static func blackbodyRGB(kelvin: Double) -> (red: Double, green: Double, blue: Double) {
        let temperature = min(max(kelvin, 1000), 40000) / 100.0
        var red: Double
        var green: Double
        var blue: Double

        if temperature <= 66 {
            red = 255
            green = 99.4708025861 * log(temperature) - 161.1195681661
            if temperature <= 19 {
                blue = 0
            } else {
                blue = 138.5177312231 * log(temperature - 10) - 305.0447927307
            }
        } else {
            red = 329.698727446 * pow(temperature - 60, -0.1332047592)
            green = 288.1221695283 * pow(temperature - 60, -0.0755148492)
            blue = 255
        }

        return (
            clamp(red / 255.0, 0, 1),
            clamp(green / 255.0, 0, 1),
            clamp(blue / 255.0, 0, 1)
        )
    }

    /// Per-channel gain relative to 6500 K, normalised on green so the
    /// overall luminance stays approximately constant.
    public static func temperatureScale(kelvin: Double) -> (red: Double, green: Double, blue: Double) {
        let reference = blackbodyRGB(kelvin: 6500)
        let current = blackbodyRGB(kelvin: kelvin)

        var red = current.red / max(reference.red, 1e-6)
        var green = current.green / max(reference.green, 1e-6)
        var blue = current.blue / max(reference.blue, 1e-6)

        let normaliser = max(green, 1e-6)
        red /= normaliser
        green = 1.0
        blue /= normaliser

        // Avoid extremes that would destroy the panel image.
        return (clamp(red, 0.5, 1.5), 1.0, clamp(blue, 0.5, 1.5))
    }

    public static func makeTable(base: GammaTable, profile: ColorProfile) -> GammaTable {
        let p = profile.clamped()
        let scale = temperatureScale(kelvin: p.temperature)
        let gain = 1.0 + p.brightness / 200.0
        let contrast = p.contrast / 100.0
        let gamma = p.gamma

        func transform(_ value: Float, _ channelScale: Double) -> Float {
            var x = Double(value)
            x = pow(max(x, 0), gamma)
            x = (x - 0.5) * contrast + 0.5
            x *= gain
            x *= channelScale
            return Float(clamp(x, 0, 1))
        }

        let n = base.count
        var red = [Float](repeating: 0, count: n)
        var green = [Float](repeating: 0, count: n)
        var blue = [Float](repeating: 0, count: n)

        for i in 0..<n {
            red[i] = transform(base.red[i], scale.red)
            green[i] = transform(base.green[i], scale.green)
            blue[i] = transform(base.blue[i], scale.blue)
        }

        return GammaTable(red: red, green: green, blue: blue)
    }

    private static func clamp(_ value: Double, _ lower: Double, _ upper: Double) -> Double {
        min(max(value, lower), upper)
    }
}
