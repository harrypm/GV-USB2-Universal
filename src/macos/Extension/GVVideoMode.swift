// SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause
//
// The camera's two video formats, as on Windows (src/windows/dshow/formats.h):
// 720x576 @ 25 (PAL, 50i) and 720x480 @ 29.97 (NTSC, 59.94i), packed UYVY 4:2:2,
// which is the stick's wire format and Core Video's '2vuy'
// (kCVPixelFormatType_422YpCbCr8), so frames are copied, never converted.
//
// Every pixel buffer carries the picture's description, and so does the format
// description made from it: two interleaved fields, top field first; BT.601
// matrix, video (limited) range; EBU 3213 (PAL) / SMPTE C (NTSC) primaries;
// BT.709 transfer; 4:3 picture (pixel aspect 16:15 PAL, 8:9 NTSC).
import CoreMedia
import CoreVideo
import Foundation

enum GVStandard: Int {
    case ntsc = 0   // GVUSB2_NTSC
    case pal = 1    // GVUSB2_PAL

    var name: String { self == .pal ? "PAL" : "NTSC" }
}

struct GVVideoMode: Equatable {
    let standard: GVStandard

    static let pal = GVVideoMode(standard: .pal)
    static let ntsc = GVVideoMode(standard: .ntsc)
    /// The stream's formats, in this order (format index = position).
    static let all: [GVVideoMode] = [.pal, .ntsc]

    var width: Int { 720 }
    var height: Int { standard == .pal ? 576 : 480 }
    var bytesPerRow: Int { width * 2 }
    var frameBytes: Int { bytesPerRow * height }

    /// Exact frame period: 1/25 s, 1001/30000 s.
    var frameDuration: CMTime {
        standard == .pal ? CMTime(value: 1, timescale: 25)
                         : CMTime(value: 1001, timescale: 30000)
    }

    var name: String {
        standard == .pal ? "PAL 720x576 @ 25 (50i)" : "NTSC 720x480 @ 29.97 (59.94i)"
    }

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
        GVVideoMode.formatDescriptions[standard]!
    }

    private static let formatDescriptions: [GVStandard: CMVideoFormatDescription] = {
        var out = [GVStandard: CMVideoFormatDescription]()
        for m in all {
            do {
                out[m.standard] = try m.makeFormatDescription(pool: m.makePool())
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
