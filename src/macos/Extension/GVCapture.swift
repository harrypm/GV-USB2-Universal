// SPDX-License-Identifier: GPL-3.0-or-later
//
// The camera extension's capture path: an open GV-USB2 (libgvusb2) and the
// stream of its frames as CMSampleBuffers. Kept free of Core Media I/O so the
// self-test (gvusb2-cmio-selftest) runs exactly this code outside the sandbox.
import CoreMedia
import CoreVideo
import Foundation

/// Host time now, in nanoseconds (the clock the camera stream is stamped in).
func gvHostTimeNs() -> UInt64 {
    let t = CMClockGetTime(CMClockGetHostTimeClock())
    return UInt64(CMTimeConvertScale(t, timescale: 1_000_000_000, method: .default).value)
}

/// One open GV-USB2. Not thread-safe: the owner serialises the calls (the
/// extension on its device queue), except where libgvusb2 itself allows calls
/// while streaming (controls, input, signal, health).
final class GVDevice {
    let ctx: OpaquePointer

    private init(ctx: OpaquePointer) {
        self.ctx = ctx
    }

    deinit {
        gvusb2_close(ctx)   // stops anything still running
    }

    /// Opens the first GV-USB2 found and claims its video interface.
    static func open() throws -> GVDevice {
        var c: OpaquePointer?
        let r = gvusb2_open(&c)
        guard r == GVUSB2_OK, let c else {
            throw GVError(code: r, message: "open: " + text(r))
        }
        return GVDevice(ctx: c)
    }

    static func text(_ code: Int32) -> String {
        String(cString: gvusb2_strerror(code))
    }

    var lastError: String {
        String(cString: gvusb2_last_error(ctx))
    }

    func fail(_ what: String, _ code: Int32) -> GVError {
        GVError(code: code, message: "\(what): \(GVDevice.text(code)) (\(lastError))")
    }

    func setup(standard: GVStandard, input: GVInput) throws {
        let r = gvusb2_setup(ctx, Self.cStandard(standard), Self.cInput(input))
        if r != GVUSB2_OK { throw fail("setup", r) }
    }

    func setStandard(_ standard: GVStandard) throws {
        let r = gvusb2_set_standard(ctx, Self.cStandard(standard))
        if r != GVUSB2_OK { throw fail("set standard", r) }
    }

    /// The VBI frame mode (gvusb2_set_vbi): 720x608 / 720x512 frames with the
    /// raw VBI lines in the top 32 rows. Before setup, setup applies it.
    func setVBI(_ on: Bool) throws {
        let r = gvusb2_set_vbi(ctx, on ? 1 : 0)
        if r != GVUSB2_OK { throw fail("VBI frame mode", r) }
    }

    func setInput(_ input: GVInput) throws {
        let r = gvusb2_set_input(ctx, Self.cInput(input))
        if r != GVUSB2_OK { throw fail("set input", r) }
    }

    func setControl(_ property: GVProperty, _ value: Int) throws {
        let v = Int32(value)
        let r: Int32
        switch property {
        case .brightness: r = gvusb2_set_brightness(ctx, v)
        case .contrast: r = gvusb2_set_contrast(ctx, v)
        case .saturation: r = gvusb2_set_saturation(ctx, v)
        case .hue: r = gvusb2_set_hue(ctx, v)
        case .sharpness: r = gvusb2_set_sharpness(ctx, v)
        case .input, .status: return
        }
        if r != GVUSB2_OK { throw fail(property.label.lowercased(), r) }
    }

    /// The source's standard (waits up to timeoutMs for lock); nil = no signal.
    func detectStandard(timeoutMs: Int32) -> GVStandard? {
        var s = GVUSB2_PAL
        guard gvusb2_detect_standard(ctx, timeoutMs, &s) == GVUSB2_OK else { return nil }
        return s == GVUSB2_PAL ? .pal : .ntsc
    }

    func signal() -> gvusb2_signal? {
        var s = gvusb2_signal()
        return gvusb2_get_signal(ctx, &s) == GVUSB2_OK ? s : nil
    }

    func stats() -> gvusb2_stats {
        var s = gvusb2_stats()
        gvusb2_get_stats(ctx, &s)
        return s
    }

    /// GVUSB2_OK while a stream is healthy; GVUSB2_ERR_DISCONNECTED or
    /// GVUSB2_ERR_USB once no more frames will come.
    func health() -> Int32 {
        gvusb2_check_stream(ctx)
    }

    private static func cStandard(_ s: GVStandard) -> gvusb2_standard {
        s == .pal ? GVUSB2_PAL : GVUSB2_NTSC
    }

    private static func cInput(_ i: GVInput) -> gvusb2_input {
        i == .svideo ? GVUSB2_SVIDEO : GVUSB2_COMPOSITE
    }
}

extension gvusb2_signal {
    var summary: String {
        if present == 0 { return "no signal" }
        if locked == 0 { return "signal not locked" }
        return is_50hz != 0 ? "signal locked, 50 Hz" : "signal locked, 60 Hz"
    }
}

/// Frames of an open device as CMSampleBuffers, delivered on libgvusb2's
/// delivery thread. libgvusb2 keeps only the newest frame while the output is
/// still busy, so a slow output costs frames, never latency.
final class GVFrameStream {
    typealias Output = (_ sample: CMSampleBuffer, _ stamp: GVFrameClock.Stamp) -> Void

    let device: GVDevice
    let mode: GVVideoMode
    let formatDescription: CMVideoFormatDescription
    private let pool: CVPixelBufferPool
    private let output: Output
    private var clock: GVFrameClock
    private var retained: Unmanaged<GVFrameStream>?

    /// Self-test: compare every copied buffer with its source frame.
    var verifyCopies = false

    // Counters, written on the delivery thread; exact once stop() returned.
    private(set) var delivered: UInt64 = 0
    private(set) var badLength: UInt64 = 0
    private(set) var bufferFailures: UInt64 = 0
    private(set) var copyMismatches: UInt64 = 0

    init(device: GVDevice, mode: GVVideoMode, output: @escaping Output) throws {
        self.device = device
        self.mode = mode
        self.output = output
        pool = try mode.makePool()
        formatDescription = mode.formatDescription
        clock = GVFrameClock(periodNs: mode.frameDuration.seconds * 1e9)
    }

    func start() throws {
        let me = Unmanaged.passRetained(self)
        let r = gvusb2_start_streaming_ex(device.ctx, { frame, user in
            guard let frame, let user else { return }
            Unmanaged<GVFrameStream>.fromOpaque(user).takeUnretainedValue().deliver(frame.pointee)
        }, me.toOpaque())
        if r != GVUSB2_OK {
            me.release()
            throw device.fail("start streaming", r)
        }
        retained = me
    }

    /// Returns once the last callback has finished.
    func stop() {
        guard let me = retained else { return }
        gvusb2_stop_streaming(device.ctx)
        retained = nil
        me.release()
    }

    private func deliver(_ f: gvusb2_frame) {
        let arrival = gvHostTimeNs()
        guard let src = f.data, f.len == mode.frameBytes else {
            badLength += 1
            return
        }
        let pb: CVPixelBuffer
        do {
            pb = try mode.makeBuffer(from: pool)
        } catch {
            bufferFailures += 1
            return
        }

        CVPixelBufferLockBaseAddress(pb, [])
        let dst = CVPixelBufferGetBaseAddress(pb)!.assumingMemoryBound(to: UInt8.self)
        let stride = CVPixelBufferGetBytesPerRow(pb)
        let row = mode.bytesPerRow
        if stride == row {
            memcpy(dst, src, mode.frameBytes)
        } else {
            for y in 0..<mode.height {
                memcpy(dst + y * stride, src + y * row, row)
            }
        }
        if verifyCopies {
            for y in 0..<mode.height where memcmp(dst + y * stride, src + y * row, row) != 0 {
                copyMismatches += 1
                break
            }
        }
        CVPixelBufferUnlockBaseAddress(pb, [])

        let stamp = clock.stamp(seq: f.seq, arrivalNs: arrival)
        var timing = CMSampleTimingInfo(
            duration: mode.frameDuration,
            presentationTimeStamp: CMTime(value: CMTimeValue(stamp.ptsNs), timescale: 1_000_000_000),
            decodeTimeStamp: .invalid)
        var sb: CMSampleBuffer?
        let r = CMSampleBufferCreateReadyWithImageBuffer(
            allocator: kCFAllocatorDefault, imageBuffer: pb,
            formatDescription: formatDescription, sampleTiming: &timing, sampleBufferOut: &sb)
        guard r == noErr, let sb else {
            bufferFailures += 1
            return
        }
        delivered += 1
        output(sb, stamp)
    }
}
