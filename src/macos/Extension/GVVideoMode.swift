// SPDX-License-Identifier: GPL-3.0-or-later
//
// The camera's video formats, as on Windows (src/windows/dshow/formats.h):
// 720x576 @ 25 (PAL, 50i) and 720x480 @ 29.97 (NTSC, 59.94i), then the VBI
// frames 720x608 (PAL) and 720x512 (NTSC): the same picture with 32 rows of raw
// VBI on top, the D-10 / IMX rasters (gvusb2_set_vbi in libgvusb2/gvusb2.h).
// Packed UYVY 4:2:2, which is the stick's wire format and Core Video's '2vuy'
// (kCVPixelFormatType_422YpCbCr8), so frames are copied, never converted.
//
// Every pixel buffer carries the picture's description, and so does the format
// description made from it: two interleaved fields, top field first; BT.601
// matrix, video (limited) range; EBU 3213 (PAL) / SMPTE C (NTSC) primaries;
// BT.709 transfer; pixel aspect 16:15 PAL, 8:9 NTSC (a 4:3 picture; the VBI
// frames are taller, 24:19 / 5:4).
import CoreMedia
import CoreVideo
import Foundation

enum GVStandard: Int {
    case ntsc = 0   // GVUSB2_NTSC
    case pal = 1    // GVUSB2_PAL

    var name: String { self == .pal ? "PAL" : "NTSC" }
}

struct GVVideoMode: Hashable {
    let standard: GVStandard
    /// The VBI frame: 32 rows of raw VBI on top of the picture.
    let vbi: Bool

    init(standard: GVStandard, vbi: Bool = false) {
        self.standard = standard
        self.vbi = vbi
    }

    /// Rows of VBI on top of a VBI frame (GVUSB2_VBI_ROWS).
    static let vbiRows = 32

    static let pal = GVVideoMode(standard: .pal)
    static let ntsc = GVVideoMode(standard: .ntsc)
    static let palVBI = GVVideoMode(standard: .pal, vbi: true)
    static let ntscVBI = GVVideoMode(standard: .ntsc, vbi: true)
    /// The stream's formats, in this order (format index = position): the
    /// pictures first, so a client that takes the first format gets one.
    static let all: [GVVideoMode] = [.pal, .ntsc, .palVBI, .ntscVBI]

    var width: Int { 720 }
    var height: Int { (standard == .pal ? 576 : 480) + (vbi ? Self.vbiRows : 0) }
    var bytesPerRow: Int { width * 2 }
    var frameBytes: Int { bytesPerRow * height }

    /// Exact frame period: 1/25 s, 1001/30000 s.
    var frameDuration: CMTime {
        standard == .pal ? CMTime(value: 1, timescale: 25)
                         : CMTime(value: 1001, timescale: 30000)
    }

    var name: String {
        let rate = standard == .pal ? "25 (50i)" : "29.97 (59.94i)"
        return "\(shortName) \(width)x\(height) @ \(rate)"
    }

    /// "PAL", "NTSC VBI": for status lines.
    var shortName: String { standard.name + (vbi ? " VBI" : "") }

    /// The description attached to every pixel buffer.
    var attachments: [CFString: Any] {
        let pal = standard == .pal
        return [
            kCVImageBufferFieldCountKey: 2,
            kCVImageBufferFieldDetailKey: kCVImageBufferFieldDetailTemporalTopFirst,
            kCVImageBufferYCbCrMatrixKey: kCVImageBufferYCbCrMatrix_ITU_R_601_4,
            kCVImageBufferColorPrimariesKey: pal ? kCVImageBufferColorPrimaries_EBU_3213
                                                 : kCVImageBufferColorPrimaries_SMPTE_C,
            kCVImageBufferTransferFunctionKey: kCVImageBufferTransferFunction_ITU_R_709_2,
            kCVImageBufferPixelAspectRatioKey: [
                kCVImageBufferPixelAspectRatioHorizontalSpacingKey: pal ? 16 : 8,
                kCVImageBufferPixelAspectRatioVerticalSpacingKey: pal ? 15 : 9,
            ] as CFDictionary,
        ]
    }

    /// IOSurface-backed buffers (they cross to the client process).
    func makePool() throws -> CVPixelBufferPool {
        let attrs: [CFString: Any] = [
            kCVPixelBufferPixelFormatTypeKey: kCVPixelFormatType_422YpCbCr8,
            kCVPixelBufferWidthKey: width,
            kCVPixelBufferHeightKey: height,
            kCVPixelBufferIOSurfacePropertiesKey: [:] as CFDictionary,
        ]
        let poolAttrs: [CFString: Any] = [kCVPixelBufferPoolMinimumBufferCountKey: 4]
        var pool: CVPixelBufferPool?
        let r = CVPixelBufferPoolCreate(kCFAllocatorDefault, poolAttrs as CFDictionary,
                                        attrs as CFDictionary, &pool)
        guard r == kCVReturnSuccess, let pool else {
            throw GVError(message: "CVPixelBufferPoolCreate failed (\(r))")
        }
        return pool
    }

    /// A buffer from the pool with this mode's attachments set.
    func makeBuffer(from pool: CVPixelBufferPool) throws -> CVPixelBuffer {
        var pb: CVPixelBuffer?
        let r = CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, pool, &pb)
        guard r == kCVReturnSuccess, let pb else {
            throw GVError(message: "no pixel buffer from the pool (\(r))")
        }
        CVBufferSetAttachments(pb, attachments as CFDictionary, .shouldPropagate)
        return pb
    }

    /// The format description the camera advertises for this mode and every
    /// sample buffer of it carries (one instance per mode, so they compare equal).
    var formatDescription: CMVideoFormatDescription {
        GVVideoMode.formatDescriptions[self]!
    }

    private static let formatDescriptions: [GVVideoMode: CMVideoFormatDescription] = {
        var out = [GVVideoMode: CMVideoFormatDescription]()
        for m in all {
            do {
                out[m] = try m.makeFormatDescription(pool: m.makePool())
            } catch {
                fatalError("GV-USB2: no format description for \(m.name): \(error)")
            }
        }
        return out
    }()

    private func makeFormatDescription(pool: CVPixelBufferPool) throws -> CMVideoFormatDescription {
        let pb = try makeBuffer(from: pool)
        var fd: CMVideoFormatDescription?
        let r = CMVideoFormatDescriptionCreateForImageBuffer(
            allocator: kCFAllocatorDefault, imageBuffer: pb, formatDescriptionOut: &fd)
        guard r == noErr, let fd else {
            throw GVError(message: "CMVideoFormatDescriptionCreateForImageBuffer failed (\(r))")
        }
        return fd
    }
}

struct GVError: Error, CustomStringConvertible {
    var code: Int32 = -1
    let message: String
    var description: String { message }
}
