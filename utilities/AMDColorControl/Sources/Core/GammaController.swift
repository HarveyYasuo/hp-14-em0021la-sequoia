import CoreGraphics
import Foundation

public enum GammaError: LocalizedError {
    case noDisplay
    case noTable
    case invalidTable(String)
    case cgError(CGError, String)

    public var errorDescription: String? {
        switch self {
        case .noDisplay:
            return "No hay un display principal válido."
        case .noTable:
            return "El framebuffer no expone una tabla gamma utilizable."
        case .invalidTable(let detail):
            return "Tabla gamma inválida: \(detail)"
        case .cgError(let code, let operation):
            return "\(operation) falló con CGError \(code.rawValue)."
        }
    }
}

/// Thin wrapper over the public CoreGraphics gamma-table API.
///
/// This is the only color mechanism used by the prototype: it programs the
/// post-CSC gamma LUT of the display pipe. It does not touch MMIO, ColorSync
/// profiles, the EFI or the kernel.
public final class GammaController {
    public let displayID: CGDirectDisplayID

    public init(displayID: CGDirectDisplayID = CGMainDisplayID()) {
        self.displayID = displayID
    }

    public var capacity: Int {
        Int(CGDisplayGammaTableCapacity(displayID))
    }

    public var isBuiltin: Bool {
        CGDisplayIsBuiltin(displayID) != 0
    }

    public var isActive: Bool {
        CGDisplayIsActive(displayID) != 0
    }

    public var isOnline: Bool {
        CGDisplayIsOnline(displayID) != 0
    }

    public func read() throws -> GammaTable {
        let n = capacity
        guard n > 1 else { throw GammaError.noTable }

        var red = [CGGammaValue](repeating: 0, count: n)
        var green = [CGGammaValue](repeating: 0, count: n)
        var blue = [CGGammaValue](repeating: 0, count: n)
        var sampleCount: UInt32 = 0

        let error: CGError = red.withUnsafeMutableBufferPointer { redBuffer in
            green.withUnsafeMutableBufferPointer { greenBuffer in
                blue.withUnsafeMutableBufferPointer { blueBuffer in
                    CGGetDisplayTransferByTable(
                        displayID,
                        UInt32(n),
                        redBuffer.baseAddress,
                        greenBuffer.baseAddress,
                        blueBuffer.baseAddress,
                        &sampleCount
                    )
                }
            }
        }

        guard error == .success else {
            throw GammaError.cgError(error, "CGGetDisplayTransferByTable")
        }
        let written = Int(sampleCount)
        guard written > 1 else { throw GammaError.noTable }

        return GammaTable(
            red: Array(red.prefix(written)),
            green: Array(green.prefix(written)),
            blue: Array(blue.prefix(written))
        )
    }

    public func write(_ table: GammaTable) throws {
        guard table.isValid else {
            throw GammaError.invalidTable("los tres canales deben tener el mismo tamaño y al menos 2 entradas")
        }
        for value in table.red + table.green + table.blue {
            if !value.isFinite || value < 0 || value > 1 {
                throw GammaError.invalidTable("todos los valores deben estar en [0,1]")
            }
        }

        let n = table.count
        let error: CGError = table.red.withUnsafeBufferPointer { redBuffer in
            table.green.withUnsafeBufferPointer { greenBuffer in
                table.blue.withUnsafeBufferPointer { blueBuffer in
                    CGSetDisplayTransferByTable(
                        displayID,
                        UInt32(n),
                        redBuffer.baseAddress,
                        greenBuffer.baseAddress,
                        blueBuffer.baseAddress
                    )
                }
            }
        }

        guard error == .success else {
            throw GammaError.cgError(error, "CGSetDisplayTransferByTable")
        }
    }

    /// Restores every system display to the gamma values of the user's
    /// ColorSync profile. This is broader than one display, so the engine uses
    /// it only for an explicit reset.
    public func restoreColorSyncDefaults() {
        CGDisplayRestoreColorSyncSettings()
    }
}
