// SPDX-License-Identifier: GPL-3.0-or-later
//
// gvusb2-cmio-selftest: the camera extension's capture path (GVDevice +
// GVFrameStream: libgvusb2 -> CVPixelBuffer -> CMSampleBuffer) run outside the
// sandbox against a plugged-in GV-USB2, checking what a camera client would get:
//
//   - frames arrive at the standard's rate (>= 90 % of the expected count)
//   - every sample buffer is '2vuy' at the mode's size, carries the format
//     description the camera advertises, and that description matches the
//     image buffer (what CMIO clients check)
//   - every pixel buffer holds exactly the frame libgvusb2 delivered
//   - presentation times only increase, spaced one frame period on average
//   - the buffers carry the interlace / colour / aspect description
//
//   gvusb2-cmio-selftest [--seconds N] [--standard auto|pal|ntsc]
//                        [--input composite|svideo] [--vbi] [--dump FILE.yuv]
//
// --vbi runs the VBI frame format (720x608 PAL / 720x512 NTSC: 32 rows of raw
// VBI on top of the picture). --dump writes the pixel buffers' pictures (packed
// UYVY, no row padding), to view with:
// ffplay -f rawvideo -pixel_format uyvy422 -video_size 720x576 FILE (the size
// the run printed).
// Exit status 0 when every check passed.
import CoreMedia
import CoreVideo
import Foundation

GVLog.echoToStderr = true

var seconds = 5.0
var standardArg = "auto"
var input = GVInput.composite
var dumpPath: String?
var vbi = false

var args = CommandLine.arguments.dropFirst().makeIterator()
while let a = args.next() {
    switch a {
    case "--seconds", "-t": seconds = Double(args.next() ?? "") ?? seconds
    case "--standard", "-s": standardArg = args.next() ?? standardArg
    case "--input", "-i": input = GVInput(rawValue: args.next() ?? "") ?? input
    case "--dump": dumpPath = args.next()
    case "--vbi": vbi = true
    case "-h", "--help":
        print("usage: gvusb2-cmio-selftest [--seconds N] [--standard auto|pal|ntsc] "
              + "[--input composite|svideo] [--vbi] [--dump FILE.yuv]")
        exit(0)
    default:
        FileHandle.standardError.write(Data("unknown option \(a)\n".utf8))
        exit(2)
    }
}

var failures = 0
func check(_ ok: Bool, _ what: String) {
    print((ok ? "PASS  " : "FAIL  ") + what)
    if !ok { failures += 1 }
}

let device: GVDevice
do {
    device = try GVDevice.open()
} catch {
    print("FAIL  open: \(error)")
    exit(1)
}

var standard: GVStandard = standardArg == "ntsc" ? .ntsc : .pal
do {
    try device.setVBI(vbi)   // before setup, as the camera does
    try device.setup(standard: standard, input: input)
    if standardArg == "auto" {
        if let detected = device.detectStandard(timeoutMs: 1500) {
            standard = detected
            if detected != .pal { try device.setStandard(detected) }
            print("info  detected a \(detected.name) source")
        } else {
            print("info  no signal on \(input.label): streaming PAL (free-running)")
        }
    }
} catch {
    print("FAIL  \(error)")
    exit(1)
}
let mode = GVVideoMode(standard: standard, vbi: vbi)
print("info  \(mode.name), \(input.label)")

// what the delivery thread records (touched only there until stop())
final class Record {
    var count = 0
    var ptsNs: [UInt64] = []
    var wrongFormat = 0
    var fdMismatch = 0
    var wrongPixel = 0
    var missingAttachments = 0
    var timeJumps = 0
    var dropped: UInt64 = 0
    var dump: FileHandle?
}
let rec = Record()
if let dumpPath {
    FileManager.default.createFile(atPath: dumpPath, contents: nil)
    rec.dump = FileHandle(forWritingAtPath: dumpPath)
}

var advertised: CMVideoFormatDescription?
let stream: GVFrameStream
do {
    stream = try GVFrameStream(device: device, mode: mode) { sample, stamp in
        rec.count += 1
        rec.ptsNs.append(stamp.ptsNs)
        if stamp.timeJump { rec.timeJumps += 1 }
        rec.dropped += stamp.dropped

        guard let fd = CMSampleBufferGetFormatDescription(sample),
              let pb = CMSampleBufferGetImageBuffer(sample) else {
            rec.wrongFormat += 1
            return
        }
        if let advertised, !CMFormatDescriptionEqual(fd, otherFormatDescription: advertised) {
            rec.wrongFormat += 1
        }
        if !CMVideoFormatDescriptionMatchesImageBuffer(fd, imageBuffer: pb) { rec.fdMismatch += 1 }
        if CVPixelBufferGetPixelFormatType(pb) != kCVPixelFormatType_422YpCbCr8
            || CVPixelBufferGetWidth(pb) != mode.width || CVPixelBufferGetHeight(pb) != mode.height {
            rec.wrongPixel += 1
        }
        if CVBufferCopyAttachment(pb, kCVImageBufferFieldCountKey, nil) == nil
            || CVBufferCopyAttachment(pb, kCVImageBufferYCbCrMatrixKey, nil) == nil {
            rec.missingAttachments += 1
        }
        if let dump = rec.dump {
            CVPixelBufferLockBaseAddress(pb, .readOnly)
            let base = CVPixelBufferGetBaseAddress(pb)!
            let stride = CVPixelBufferGetBytesPerRow(pb)
            var data = Data(capacity: mode.frameBytes)
            for y in 0..<mode.height {
                data.append(Data(bytes: base + y * stride, count: mode.bytesPerRow))
            }
            CVPixelBufferUnlockBaseAddress(pb, .readOnly)
            dump.write(data)
        }
    }
    advertised = stream.formatDescription
    stream.verifyCopies = true
    try stream.start()
} catch {
    print("FAIL  \(error)")
    exit(1)
}

if let s = device.signal() { print("info  \(s.summary) (STATUS1=0x\(String(s.raw, radix: 16)))") }
Thread.sleep(forTimeInterval: seconds)
let health = device.health()
stream.stop()
try? rec.dump?.close()

let st = device.stats()
let fps = 1 / mode.frameDuration.seconds
let expected = Int(seconds * fps)
print("info  \(rec.count) frames in \(seconds) s (expected ~\(expected)); libgvusb2: "
      + "frames=\(st.frames) cb_dropped=\(st.cb_dropped) partial=\(st.partial) "
      + "desyncs=\(st.desyncs) iso_err=\(st.iso_errors) urb_err=\(st.urb_errors)")

check(health == GVUSB2_OK, "stream healthy at the end (\(GVDevice.text(health)))")
// the first frame comes after the decoder lock wait: allow ~1 s of start
check(Double(rec.count) >= 0.9 * (seconds - 1) * fps, "frame rate: \(rec.count) frames")
check(stream.badLength == 0 && stream.bufferFailures == 0,
      "every frame became a sample buffer (bad length \(stream.badLength), "
      + "buffer failures \(stream.bufferFailures))")
check(rec.wrongPixel == 0, "pixel buffers are '2vuy' \(mode.width)x\(mode.height)")
check(rec.wrongFormat == 0, "sample buffers carry the advertised format description")
check(rec.fdMismatch == 0, "format description matches the image buffers")
check(rec.missingAttachments == 0, "interlace / colour attachments on every buffer")
check(stream.copyMismatches == 0, "pixel buffers hold the delivered frames byte for byte")

let deltas = zip(rec.ptsNs.dropFirst(), rec.ptsNs).map { Double($0) - Double($1) }
let increasing = deltas.allSatisfy { $0 > 0 }
let periodNs = mode.frameDuration.seconds * 1e9
let meanDelta = deltas.isEmpty ? 0 : deltas.reduce(0, +) / Double(deltas.count)
check(increasing, "presentation times increase")
check(!deltas.isEmpty && abs(meanDelta - periodNs) / periodNs < 0.01,
      String(format: "mean frame spacing %.3f ms (period %.3f ms)", meanDelta / 1e6, periodNs / 1e6))
print("info  time jumps \(rec.timeJumps), frames missing \(rec.dropped), "
      + String(format: "spacing min %.3f / max %.3f ms",
               (deltas.min() ?? 0) / 1e6, (deltas.max() ?? 0) / 1e6))
if let dumpPath { print("info  pictures written to \(dumpPath)") }

print(failures == 0 ? "RESULT PASS" : "RESULT FAIL (\(failures))")
exit(failures == 0 ? 0 : 1)
