// SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause
//
// Is a GV-USB2 plugged in? Checked once a second from libusb's device list
// (which libusb's macOS backend keeps current from IOKit notifications), so the
// camera appears when the stick is plugged in and goes when it is pulled, as a
// USB webcam does. Listing devices opens none of them: a capture tool may use
// the stick while the extension watches.
import Foundation

final class GVPresence {
    private var usb: OpaquePointer?
    private var timer: DispatchSourceTimer?
    private let onChange: (Bool) -> Void
    private(set) var present = false

    /// onChange runs on the main queue.
    init(onChange: @escaping (Bool) -> Void) {
        self.onChange = onChange
    }

    func start() {
        let r = libusb_init(&usb)
        guard r == 0 else {
            GVLog.error("libusb_init failed (\(r)): the camera will not appear")
            return
        }
        let t = DispatchSource.makeTimerSource(queue: .main)
        t.schedule(deadline: .now(), repeating: .seconds(1), leeway: .milliseconds(200))
        t.setEventHandler { [weak self] in self?.poll() }
        t.resume()
        timer = t
    }

    private func poll() {
        let now = isPluggedIn()
        if now != present {
            present = now
            GVLog.info(now ? "GV-USB2 plugged in" : "GV-USB2 unplugged")
            onChange(now)
        }
    }

    private func isPluggedIn() -> Bool {
        var list: UnsafeMutablePointer<OpaquePointer?>?
        let n = libusb_get_device_list(usb, &list)
        guard n >= 0, let list else { return present }   // keep the last answer
        defer { libusb_free_device_list(list, 1) }
        for i in 0..<Int(n) {
            var d = libusb_device_descriptor()
            if let dev = list[i], libusb_get_device_descriptor(dev, &d) == 0,
               d.idVendor == UInt16(GVUSB2_VID), d.idProduct == UInt16(GVUSB2_PID) {
                return true
            }
        }
        return false
    }
}
