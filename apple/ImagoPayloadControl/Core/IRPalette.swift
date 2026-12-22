import Foundation
import ImagoCore

/// The IR camera's palettes (C_T_PALETTE), named by the core for the sensor the payload has.
enum IRPalette {
    static let count = Int(IMAGO_IR_PALETTE_COUNT)

    static func name(_ index: Int, cameraType: Int32 = -1) -> String {
        guard index >= 0, index < count else { return "Palette \(index + 1)" }
        return String(cString: imago_ir_palette_name(cameraType, UInt32(index)))
    }

    /// Approximate colours from cold to hot, 0xRRGGBB.
    static func colors(_ index: Int, cameraType: Int32 = -1) -> [UInt32] {
        guard index >= 0, index < count else { return [0x000000, 0xFFFFFF] }
        var colors = [UInt32](repeating: 0, count: 8)
        let n = colors.withUnsafeMutableBufferPointer {
            imago_ir_palette_colors(cameraType, UInt32(index), $0.baseAddress, $0.count)
        }
        return Array(colors.prefix(min(n, colors.count)))
    }
}
