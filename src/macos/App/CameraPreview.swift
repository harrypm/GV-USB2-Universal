// SPDX-License-Identifier: GPL-3.0-or-later
//
// A live preview of the GV-USB2 camera through AVFoundation, the way every
// camera application sees it, with its format (PAL / NTSC, the picture or the
// VBI frame with 32 VBI rows on top) choosable.
import AVFoundation
import SwiftUI

final class CameraPreview: ObservableObject {
    let session = AVCaptureSession()
    @Published private(set) var running = false
    @Published private(set) var note = ""
    @Published private(set) var formats: [String] = []
    @Published var formatIndex = 0

    private var device: AVCaptureDevice?
    private let queue = DispatchQueue(label: "gvusb2.preview")

    static func findDevice() -> AVCaptureDevice? {
        let types: [AVCaptureDevice.DeviceType]
        if #available(macOS 14.0, *) {
            types = [.external]
        } else {
            types = [.externalUnknown]
        }
        return AVCaptureDevice.DiscoverySession(deviceTypes: types, mediaType: .video, position: .unspecified)
            .devices.first { $0.localizedName == "GV-USB2" }
    }

    func start() {
        AVCaptureDevice.requestAccess(for: .video) { ok in
            DispatchQueue.main.async {
                if ok {
                    self.configure()
                } else {
                    self.note = "Camera access is off for this app: System Settings > Privacy & Security > Camera."
                }
            }
        }
    }

    func stop() {
        running = false
        queue.async { self.session.stopRunning() }
    }

    func chooseFormat(_ index: Int) {
        guard let device, device.formats.indices.contains(index) else { return }
        do {
            try device.lockForConfiguration()
            device.activeFormat = device.formats[index]
            device.unlockForConfiguration()
            formatIndex = index
        } catch {
            note = "format: \(error.localizedDescription)"
        }
    }

    private func configure() {
        guard let dev = Self.findDevice() else {
            note = "No GV-USB2 camera found."
            return
        }
        device = dev
        formats = dev.formats.map { f in
            let d = CMVideoFormatDescriptionGetDimensions(f.formatDescription)
            let fps = f.videoSupportedFrameRateRanges.first.map { String(format: "%.2f", $0.maxFrameRate) } ?? "?"
            // 720x608 / 720x512: the VBI frame (GVVideoMode)
            let vbi = d.height == 608 || d.height == 512 ? " with VBI lines" : ""
            return "\(d.width)x\(d.height) @ \(fps)\(vbi)"
        }
        formatIndex = dev.formats.firstIndex(of: dev.activeFormat) ?? 0
        session.beginConfiguration()
        session.inputs.forEach { session.removeInput($0) }
        do {
            let input = try AVCaptureDeviceInput(device: dev)
            if session.canAddInput(input) { session.addInput(input) }
        } catch {
            note = "open: \(error.localizedDescription)"
        }
        session.commitConfiguration()
        note = ""
        running = true
        queue.async { self.session.startRunning() }
    }
}

struct PreviewLayerView: NSViewRepresentable {
    let session: AVCaptureSession

    func makeNSView(context: Context) -> NSView {
        let view = NSView()
        let layer = AVCaptureVideoPreviewLayer(session: session)
        layer.videoGravity = .resizeAspect
        layer.backgroundColor = NSColor.black.cgColor
        view.layer = layer
        view.wantsLayer = true
        return view
    }

    func updateNSView(_ nsView: NSView, context: Context) {}
}
