// SPDX-License-Identifier: GPL-3.0-or-later
//
// gvusb2-cmio-harness: the camera extension's own provider, device and stream
// code (all of Extension/ but the service start in main.swift) driven the way
// Core Media I/O drives it, against a plugged-in GV-USB2, without installing
// the extension. Frames go to the stream's send() with no client attached, and
// to a test observer that counts them and measures their luma.
//
// Checks: the camera appears for a plugged-in stick; the standard probe picks
// the source's format; properties read back; streaming at the format's rate;
// a live brightness change shows in the picture; a PAL -> NTSC format change
// while streaming restarts at 720x480 (with the mismatch warning on a PAL
// source); the VBI frame format restarts at 720x608 / 720x512 and back; an
// input switch reaches the decoder; stop releases the stick.
//
// Best with a PAL source on composite and nothing on S-Video (the checks that
// need a signal say so when there is none). Exit status 0 when all passed.
import CoreMedia
import CoreMediaIO
import Foundation

GVLog.echoToStderr = true

// the harness's own defaults domain: start and end clean
let settingKeys = ["input", "lastStandard"] + GVProperty.allCases.map(\.rawValue)
func clearSettings() {
    settingKeys.forEach { UserDefaults.standard.removeObject(forKey: $0) }
}
clearSettings()

var failures = 0
func check(_ ok: Bool, _ what: String) {
    print((ok ? "PASS  " : "FAIL  ") + what)
    if !ok { failures += 1 }
}

func run(_ seconds: Double) {
    RunLoop.main.run(until: Date().addingTimeInterval(seconds))
}

func wait(_ timeout: Double, _ cond: () -> Bool) -> Bool {
    let end = Date().addingTimeInterval(timeout)
    while Date() < end {
        if cond() { return true }
        run(0.1)
    }
    return cond()
}

/// What the observer saw since the last reset.
final class Seen {
    private let lock = NSLock()
    private var frames = 0
    private var lumaSum = 0.0
    private var size = CMVideoDimensions(width: 0, height: 0)

    func add(_ sample: CMSampleBuffer) {
        guard let pb = CMSampleBufferGetImageBuffer(sample) else { return }
        CVPixelBufferLockBaseAddress(pb, .readOnly)
        let base = CVPixelBufferGetBaseAddress(pb)!.assumingMemoryBound(to: UInt8.self)
        let rowBytes = CVPixelBufferGetBytesPerRow(pb)
        let w = CVPixelBufferGetWidth(pb), h = CVPixelBufferGetHeight(pb)
        var sum = 0, n = 0
        for y in stride(from: h / 8, to: h * 7 / 8, by: 4) {
            for x in stride(from: 1, to: w * 2, by: 16) {   // UYVY: luma at odd bytes
                sum += Int(base[y * rowBytes + x])
                n += 1
            }
        }
        CVPixelBufferUnlockBaseAddress(pb, .readOnly)
        lock.withLock {
            frames += 1
            lumaSum += Double(sum) / Double(max(n, 1))
            size = CMVideoDimensions(width: Int32(w), height: Int32(h))
        }
    }

    func take() -> (frames: Int, luma: Double, size: CMVideoDimensions) {
        lock.withLock {
            defer { frames = 0; lumaSum = 0 }
            return (frames, frames > 0 ? lumaSum / Double(frames) : 0, size)
        }
    }
}

let provider = GVProviderSource(clientQueue: nil)
let device = provider.deviceSource!
let streamSource = device.streamSource!
let seen = Seen()
device.sampleObserver = { seen.add($0) }

func status() -> String { device.propertyValue(.status) }

func setCustom(_ p: GVProperty, _ value: String) throws {
    let sp = CMIOExtensionStreamProperties(dictionary: [
        CMIOExtensionProperty(rawValue: p.extensionKey): CMIOExtensionPropertyState<AnyObject>(value: value as NSString),
    ])
    try streamSource.setStreamProperties(sp)
}

func setFormat(_ index: Int) throws {
    let sp = CMIOExtensionStreamProperties(dictionary: [:])
    sp.activeFormatIndex = index
    try streamSource.setStreamProperties(sp)
}

// 1. presence
check(wait(5) { provider.provider.devices.count == 1 }, "camera added for the plugged-in stick")

// 2. standard probe
check(wait(6) { status().hasPrefix("idle,") }, "standard probe ran: \(status())")
let sourceIsPAL = status().contains("PAL source")
let sourceIsNTSC = status().contains("NTSC source")
if sourceIsPAL || sourceIsNTSC {
    check(streamSource.activeMode.standard == (sourceIsPAL ? .pal : .ntsc),
          "active format follows the source: \(streamSource.activeMode.name)")
} else {
    print("info  no signal at probe: format checks against the source skipped")
}

// 3. properties
do {
    let all = streamSource.availableProperties
    let props = try streamSource.streamProperties(forProperties: all)
    check(streamSource.formats.count == 4, "four formats offered (PAL, NTSC, their VBI frames)")
    check(props.activeFormatIndex != nil && props.frameDuration == streamSource.activeMode.frameDuration,
          "active format index and frame duration readable")
    let input = props.propertiesDictionary[CMIOExtensionProperty(rawValue: GVProperty.input.extensionKey)]?.value as? String
    let bright = props.propertiesDictionary[CMIOExtensionProperty(rawValue: GVProperty.brightness.extensionKey)]?.value as? String
    let stat = props.propertiesDictionary[CMIOExtensionProperty(rawValue: GVProperty.status.extensionKey)]
    check(input == "composite" && bright == "128", "custom properties read: input \(input ?? "nil"), brightness \(bright ?? "nil")")
    check(stat?.attributes?.isReadOnly == true, "status property is read-only")
} catch {
    check(false, "stream properties: \(error)")
}

// 4. stream
do {
    try streamSource.startStream()
    check(true, "stream started: \(status())")
} catch {
    check(false, "start: \(error)")
    print("RESULT FAIL")
    exit(1)
}
run(1.0)
_ = seen.take()
run(3.0)
var s = seen.take()
let fps = 1 / streamSource.activeMode.frameDuration.seconds
check(Double(s.frames) >= 0.9 * 3 * fps, "frames at the format's rate: \(s.frames) in 3 s (\(String(format: "%.2f", fps)) fps)")
check(Int(s.size.height) == streamSource.activeMode.height, "frame size \(s.size.width)x\(s.size.height)")
let lumaBefore = s.luma
let hasSignal = status().contains("signal locked")

// 5. live control
try? setCustom(.brightness, "200")
run(1.0)
_ = seen.take()
run(1.0)
s = seen.take()
if hasSignal {
    check(s.luma > lumaBefore + 10, String(format: "brightness 200 brightens the picture: luma %.1f -> %.1f", lumaBefore, s.luma))
} else {
    print(String(format: "info  no signal: brightness luma %.1f -> %.1f (not checked)", lumaBefore, s.luma))
}
check(device.propertyValue(.brightness) == "200", "brightness kept: \(device.propertyValue(.brightness))")
try? setCustom(.brightness, "128")
run(1.0)

// 6. format change while streaming
let otherIndex = streamSource.activeMode.standard == .pal ? 1 : 0
let other = GVVideoMode.all[otherIndex]
try? setFormat(otherIndex)
check(wait(6) { seen.take().size.height == Int32(other.height) }, "restarted as \(other.name)")
run(1.0)
_ = seen.take()
run(2.0)
s = seen.take()
// a locked source sets the stick's frame rate whatever format was asked for:
// a PAL source in the NTSC format still gives 25 frames a second
let lockedSource: GVStandard? = sourceIsPAL ? .pal : sourceIsNTSC ? .ntsc : nil
let rateMode = lockedSource.map { GVVideoMode(standard: $0) } ?? other
let expectFps = 1 / rateMode.frameDuration.seconds
check(Double(s.frames) >= 0.9 * 2 * expectFps,
      "\(s.frames) frames in 2 s at \(other.name) (\(String(format: "%.2f", expectFps)) fps expected from the "
      + (lockedSource == nil ? "format)" : "\(rateMode.standard.name) source)"))
if sourceIsPAL || sourceIsNTSC {
    check(status().contains("WARNING"), "mismatch reported: \(status())")
}
try? setFormat(otherIndex == 1 ? 0 : 1)
check(wait(6) { seen.take().size.height == Int32(GVVideoMode.all[otherIndex == 1 ? 0 : 1].height) }, "back to the first format")

// 6b. the VBI frame of the same standard while streaming, and back
let pictureIndex = otherIndex == 1 ? 0 : 1
let vbiMode = GVVideoMode(standard: GVVideoMode.all[pictureIndex].standard, vbi: true)
if let vbiIndex = GVVideoMode.all.firstIndex(of: vbiMode) {
    try? setFormat(vbiIndex)
    check(wait(6) { seen.take().size.height == Int32(vbiMode.height) }, "restarted as \(vbiMode.name)")
    run(1.0)
    _ = seen.take()
    run(2.0)
    s = seen.take()
    let vbiFps = 1 / (lockedSource.map { GVVideoMode(standard: $0) } ?? vbiMode).frameDuration.seconds
    check(Double(s.frames) >= 0.9 * 2 * vbiFps,
          "\(s.frames) frames in 2 s as \(vbiMode.name) (\(String(format: "%.2f", vbiFps)) fps expected)")
    try? setFormat(pictureIndex)
    check(wait(6) { seen.take().size.height == Int32(GVVideoMode.all[pictureIndex].height) },
          "back to \(GVVideoMode.all[pictureIndex].name)")
} else {
    check(false, "no VBI format for \(vbiMode.standard.name)")
}

// 7. input switch while streaming
try? setCustom(.input, "svideo")
run(2.5)
let svideoStatus = status()
print("info  S-Video: \(svideoStatus)")
check(device.propertyValue(.input) == "svideo", "input kept: svideo")
try? setCustom(.input, "composite")
run(2.5)
print("info  Composite: \(status())")
if hasSignal {
    check(!svideoStatus.contains("locked") && status().contains("locked"),
          "the decoder follows the input (lost on S-Video, locked again on composite)")
}

// 8. stop releases the stick
try? streamSource.stopStream()
check(status() == "idle", "idle after stop")
do {
    _ = try GVDevice.open()
    check(true, "stick free again after stop")
} catch {
    check(false, "reopen after stop: \(error)")
}

clearSettings()
print(failures == 0 ? "RESULT PASS" : "RESULT FAIL (\(failures))")
exit(failures == 0 ? 0 : 1)
