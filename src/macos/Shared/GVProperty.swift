// SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause
//
// The GV-USB2 camera's own settings, shared by the extension and the app.
//
// They are custom Core Media I/O properties of the camera's video stream. The
// extension declares them as "4cc_<selector>_glob_0000" (global scope, main
// element) with string values; the app reads and writes them through the
// CoreMediaIO C API (CMIOObjectGetPropertyData / CMIOObjectSetPropertyData) with
// the same four-character selector. The extension keeps the values between
// runs, so every application gets them, as on Windows.
import Foundation

enum GVProperty: String, CaseIterable {
    case input = "inpt"        // "composite" | "svideo"
    case brightness = "brgt"   // 0...255, 128 = calibrated (Rec. 601 levels)
    case contrast = "cntr"     // 0...255, 100 = calibrated gain
    case saturation = "satu"   // 0...255, 128 = calibrated
    case hue = "hue_"          // 0...255, 128 = none
    case sharpness = "shrp"    // 0...15, 0
    case status = "stat"       // read-only, one line: what the stick is doing

    /// The CMIOExtensionProperty raw value.
    var extensionKey: String { "4cc_\(rawValue)_glob_0000" }

    /// The CMIO property selector the app uses.
    var selector: UInt32 {
        rawValue.utf8.reduce(0) { ($0 << 8) | UInt32($1) }
    }

    var isControl: Bool {
        switch self {
        case .brightness, .contrast, .saturation, .hue, .sharpness: return true
        case .input, .status: return false
        }
    }

    /// Range and default of a numeric control (libgvusb2's procamp setters).
    var range: ClosedRange<Int> {
        self == .sharpness ? 0...15 : 0...255
    }

    var defaultValue: Int {
        switch self {
        case .brightness, .saturation, .hue: return 128
        case .contrast: return 100
        case .sharpness, .input, .status: return 0
        }
    }

    var label: String {
        switch self {
        case .input: return "Input"
        case .brightness: return "Brightness"
        case .contrast: return "Contrast"
        case .saturation: return "Saturation"
        case .hue: return "Hue"
        case .sharpness: return "Sharpness"
        case .status: return "Status"
        }
    }

    static let controls: [GVProperty] = allCases.filter(\.isControl)
}

enum GVInput: String, CaseIterable {
    case composite
    case svideo

    var label: String { self == .composite ? "Composite" : "S-Video" }
}
