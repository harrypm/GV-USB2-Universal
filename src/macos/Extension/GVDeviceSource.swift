// SPDX-License-Identifier: GPL-3.0-or-later
//
// The "GV-USB2" camera: one device with one video stream (GVStreamSource).
//
// The stick is opened only while a client streams, as on Windows, so capture
// tools can use it the rest of the time: start = open, set up (the client's
// standard and frame mode, the saved input and controls), stream; stop =
// close. All libgvusb2
// calls run on one serial queue. While streaming, a monitor checks the stream's
// health and the input signal once a second, and if every transfer has died
// with the stick still plugged in, reopens it every 2 s until frames flow.
//
// When the stick is plugged in, and nothing streams, the device is opened for
// a moment to detect the source's standard: the camera then offers that
// format first, so applications that take the active format get the right one.
import CoreMediaIO
import Foundation

final class GVDeviceSource: NSObject, CMIOExtensionDeviceSource {
    // stable, so applications remember the camera across runs and replugs
    static let deviceID = UUID(uuidString: "6A1B7F2E-3C59-4C8E-9B0D-5E2F4A7C1D93")!
    static let streamID = UUID(uuidString: "C1E0A9D4-58B2-4F6A-8E37-0B9D2C4F6E15")!
    private static let transportTypeUSB = 0x7573_6220   // kIOAudioDeviceTransportTypeUSB, 'usb '

    private(set) var device: CMIOExtensionDevice!
    private(set) var streamSource: GVStreamSource!
    let settings: GVSettings

    private let queue = DispatchQueue(label: "gvusb2.device")
    // on queue only:
    private var open: GVDevice?
    private var frames: GVFrameStream?
    private var wanted: GVVideoMode?      // a client is streaming this mode
    private var monitor: DispatchSourceTimer?
    private var retryAfter = DispatchTime.now()
    private var lastSignal = ""

    /// Test harness only: sees every sample sent (set before streaming starts).
    var sampleObserver: ((CMSampleBuffer) -> Void)?

    private let statusLock = NSLock()
    private var status = "idle"

    init(settings: GVSettings) {
        self.settings = settings
        super.init()
        device = CMIOExtensionDevice(localizedName: "GV-USB2", deviceID: Self.deviceID,
                                     legacyDeviceID: "GV-USB2-04bb-0532", source: self)
        streamSource = GVStreamSource(localizedName: "GV-USB2 Video", streamID: Self.streamID,
                                      owner: self, initial: settings.lastStandard)
        do {
            try device.addStream(streamSource.stream)
        } catch {
            GVLog.error("addStream: \(error)")
        }
    }

    // MARK: CMIOExtensionDeviceSource

    var availableProperties: Set<CMIOExtensionProperty> {
        [.deviceTransportType, .deviceModel]
    }

    func deviceProperties(forProperties properties: Set<CMIOExtensionProperty>) throws -> CMIOExtensionDeviceProperties {
        let p = CMIOExtensionDeviceProperties(dictionary: [:])
        if properties.contains(.deviceTransportType) {
            p.transportType = Self.transportTypeUSB
        }
        if properties.contains(.deviceModel) {
            p.model = "I-O DATA GV-USB2"
        }
        return p
    }

    func setDeviceProperties(_ deviceProperties: CMIOExtensionDeviceProperties) throws {}

    // MARK: presence

    func arrived() {
        queue.async { self.probeStandard() }
    }

    func departed() {
        queue.sync {
            wanted = nil
            stopMonitor()
            closeDevice(why: "unplugged")
            setStatus("unplugged")
        }
    }

    // MARK: streaming (from GVStreamSource)

    func startStreaming(mode: GVVideoMode) throws {
        try queue.sync {
            wanted = mode
            do {
                try openAndStart(mode)
            } catch {
                wanted = nil
                setStatus("could not start: \(error)")
                GVLog.error("start \(mode.name): \(error)")
                throw NSError(domain: "GV-USB2", code: Int((error as? GVError)?.code ?? -1),
                              userInfo: [NSLocalizedDescriptionKey: "GV-USB2: \(error)"])
            }
            startMonitor()
        }
    }

    func stopStreaming() {
        queue.sync {
            wanted = nil
            stopMonitor()
            closeDevice(why: "stream stopped")
            setStatus("idle")
        }
    }

    func formatChanged(to mode: GVVideoMode) {
        queue.async {
            guard self.wanted != nil, self.wanted != mode else { return }
            self.wanted = mode
            self.closeDevice(why: "format change")
            do {
                try self.openAndStart(mode)
            } catch {
                self.setStatus("could not restart: \(error)")
                GVLog.error("restart as \(mode.name): \(error)")
                self.retryAfter = .now() + .seconds(2)
            }
        }
    }

    // MARK: settings (from GVStreamSource)

    func propertyValue(_ p: GVProperty) -> String {
        switch p {
        case .input: return settings.input.rawValue
        case .status: return statusLock.withLock { status }
        default: return String(settings.value(p))
        }
    }

    func setProperty(_ p: GVProperty, _ value: String) {
        switch p {
        case .status:
            return
        case .input:
            guard let input = GVInput(rawValue: value) else { return }
            settings.input = input
            queue.async {
                guard let dev = self.open else { return }
                do {
                    try dev.setInput(input)
                    GVLog.info("input switched to \(input.label) while streaming")
                } catch {
                    GVLog.error("input \(input.label): \(error)")
                }
            }
        default:
            guard let v = Int(value) else { return }
            settings.setValue(v, for: p)
            let applied = settings.value(p)
            queue.async {
                try? self.open?.setControl(p, applied)
            }
        }
    }

    // MARK: on queue

    private func openAndStart(_ mode: GVVideoMode) throws {
        let t0 = DispatchTime.now()
        let dev = try GVDevice.open()
        let input = settings.input
        try dev.setVBI(mode.vbi)   // before setup: one pass of register writes
        try dev.setup(standard: mode.standard, input: input)
        for p in GVProperty.controls {
            try dev.setControl(p, settings.value(p))
        }
        let stream = streamSource.stream!
        let observer = sampleObserver
        let fs = try GVFrameStream(device: dev, mode: mode) { sample, stamp in
            var flags: CMIOExtensionStream.DiscontinuityFlags = []
            if stamp.timeJump { flags.insert(.time) }
            if stamp.dropped > 0 { flags.insert(.sampleDropped) }
            stream.send(sample, discontinuity: flags, hostTimeInNanoseconds: stamp.ptsNs)
            observer?(sample)
        }
        try fs.start()
        open = dev
        frames = fs
        let ms = (DispatchTime.now().uptimeNanoseconds - t0.uptimeNanoseconds) / 1_000_000

        var note = ""
        if let s = dev.signal() {
            lastSignal = s.summary
            if s.present != 0 && s.locked != 0 {
                let source: GVStandard = s.is_50hz != 0 ? .pal : .ntsc
                settings.lastStandard = source
                if source != mode.standard {
                    note = " — WARNING: the source is \(source.name), choose \(GVVideoMode(standard: source, vbi: mode.vbi).name)"
                }
            }
        }
        GVLog.info("streaming \(mode.name), \(input.label), \(lastSignal) (start \(ms) ms)\(note)")
        setStatus("streaming \(mode.shortName), \(input.label), \(lastSignal)\(note)")
    }

    private func closeDevice(why: String) {
        guard let dev = open else { return }
        frames?.stop()
        let st = dev.stats()
        GVLog.info("closed (\(why)): frames=\(st.frames) dropped=\(st.cb_dropped) partial=\(st.partial) "
                   + "desyncs=\(st.desyncs) overflows=\(st.overflows) iso_err=\(st.iso_errors) "
                   + "urb_err=\(st.urb_errors)")
        frames = nil
        open = nil   // closes the stick
    }

    private func probeStandard() {
        guard wanted == nil, open == nil else { return }
        do {
            let dev = try GVDevice.open()
            try dev.setup(standard: settings.lastStandard, input: settings.input)
            if let s = dev.detectStandard(timeoutMs: 1500) {
                settings.lastStandard = s
                streamSource.preferStandard(s)
                GVLog.info("source on \(settings.input.label): \(s.name)")
                setStatus("idle, \(s.name) source on \(settings.input.label)")
            } else {
                GVLog.info("no signal on \(settings.input.label)")
                setStatus("idle, no signal on \(settings.input.label)")
            }
        } catch {
            // e.g. a capture tool has the stick: fine, keep the last standard
            GVLog.info("standard probe skipped: \(error)")
        }
    }

    private func startMonitor() {
        stopMonitor()
        let t = DispatchSource.makeTimerSource(queue: queue)
        t.schedule(deadline: .now() + .seconds(1), repeating: .seconds(1), leeway: .milliseconds(100))
        t.setEventHandler { [weak self] in self?.tick() }
        t.resume()
        monitor = t
    }

    private func stopMonitor() {
        monitor?.cancel()
        monitor = nil
    }

    private func tick() {
        guard let mode = wanted else { return }
        if let dev = open {
            let h = dev.health()
            if h != GVUSB2_OK {
                GVLog.error("stream ended: \(GVDevice.text(h)); reopening")
                closeDevice(why: GVDevice.text(h))
                setStatus("stream lost (\(GVDevice.text(h))), reopening")
                retryAfter = .now() + .seconds(2)
                return
            }
            if let s = dev.signal(), s.summary != lastSignal {
                GVLog.info("input: \(s.summary) (was: \(lastSignal))")
                lastSignal = s.summary
                setStatus("streaming \(mode.shortName), \(settings.input.label), \(s.summary)")
            }
        } else if DispatchTime.now() >= retryAfter {
            do {
                try openAndStart(mode)
            } catch {
                setStatus("waiting for the stick: \(error)")
                retryAfter = .now() + .seconds(2)
            }
        }
    }

    private func setStatus(_ s: String) {
        statusLock.withLock { status = s }
        let key = CMIOExtensionProperty(rawValue: GVProperty.status.extensionKey)
        streamSource.stream.notifyPropertiesChanged(
            [key: CMIOExtensionPropertyState<AnyObject>(value: s as NSString, attributes: CMIOExtensionPropertyAttributes<AnyObject>.readOnlyPropertyAttribute)])
    }
}
