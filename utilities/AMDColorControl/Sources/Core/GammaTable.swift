import Foundation

/// One gamma table per channel, as stored by the AMD framebuffer.
public struct GammaTable: Codable, Equatable, Sendable {
    public var red: [Float]
    public var green: [Float]
    public var blue: [Float]

    public init(red: [Float], green: [Float], blue: [Float]) {
        self.red = red
        self.green = green
        self.blue = blue
    }

    public var count: Int { red.count }

    public var isValid: Bool {
        count > 1 && green.count == count && blue.count == count
    }

    public func value(at index: Int) -> (red: Double, green: Double, blue: Double) {
        (
            Double(red[index]),
            Double(green[index]),
            Double(blue[index])
        )
    }

    public func midValue() -> (red: Double, green: Double, blue: Double) {
        guard count > 0 else { return (0, 0, 0) }
        return value(at: count / 2)
    }

    public func approximatelyEquals(_ other: GammaTable, tolerance: Double = 0.002) -> Bool {
        guard isValid, other.isValid, count == other.count else { return false }
        for i in 0..<count {
            if abs(Double(red[i]) - Double(other.red[i])) > tolerance { return false }
            if abs(Double(green[i]) - Double(other.green[i])) > tolerance { return false }
            if abs(Double(blue[i]) - Double(other.blue[i])) > tolerance { return false }
        }
        return true
    }

    public static func identity(count: Int) -> GammaTable {
        let n = max(count, 2)
        var table = [Float](repeating: 0, count: n)
        for i in 0..<n {
            table[i] = Float(Double(i) / Double(n - 1))
        }
        return GammaTable(red: table, green: table, blue: table)
    }
}
