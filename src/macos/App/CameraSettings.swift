// SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause
//
// The camera's settings as the extension exposes them (GVProperty), read and
// written through the CoreMediaIO C API on the GV-USB2 camera's video stream.
// The extension applies them at once (also while an app is streaming) and
// keeps them for every application.
import CoreMediaIO
import Foundation

final class CameraSettings: ObservableObject {
    @Published private(set) var found = false
    @Published var input: GVInput = .composite
    @Published var values: [GVProperty: Int] = [:]
    @Published private(set) var status = ""

    private var streamID: CMIOObjectID?
    private var timer: Timer?

    func start() {
        refresh()
        timer = Timer.scheduledTimer(withTimeInterval: 1, repeats: true) { [weak self] _ in
            self?.refresh()
        }
    }

    func refresh() {
        let id = Self.findStream()
        if id != streamID {
            streamID = id
            found = id != nil
            if let id { load(id) }
        }
        if let id {
            status = Self.string(id, GVProperty.status.selector) ?? "(no status)"
        } else {
            status = "No GV-USB2 camera: is the stick plugged in and the extension enabled?"
        }
    }

    func setInput(_ i: GVInput) {
        input = i
        write(.input, i.rawValue)
    }

    func setValue(_ v: Int, for p: GVProperty) {
        values[p] = v
        write(p, String(v))
    }

    func resetControls() {
        for p in GVProperty.controls {
            setValue(p.defaultValue, for: p)
        }
    }

    private func load(_ id: CMIOObjectID) {
        input = GVInput(rawValue: Self.string(id, GVProperty.input.selector) ?? "") ?? .composite
        for p in GVProperty.controls {
            values[p] = Int(Self.string(id, p.selector) ?? "") ?? p.defaultValue
        }
    }

    private func write(_ p: GVProperty, _ value: String) {
        guard let id = streamID else { return }
        if !Self.setString(id, p.selector, value) {
            status = "could not set \(p.label.lowercased())"
        }
    }

    // MARK: CoreMediaIO

    /// The video stream of the GV-USB2 camera (the device the extension adds).
    static func findStream() -> CMIOObjectID? {
        let system = CMIOObjectID(kCMIOObjectSystemObject)
        for dev in objects(system, CMIOObjectPropertySelector(kCMIOHardwarePropertyDevices)) {
            guard string(dev, CMIOObjectPropertySelector(kCMIOObjectPropertyName)) == "GV-USB2" else { continue }
            if let s = objects(dev, CMIOObjectPropertySelector(kCMIODevicePropertyStreams)).first {
                return s
            }
        }
        return nil
    }

    private static func address(_ selector: UInt32) -> CMIOObjectPropertyAddress {
        CMIOObjectPropertyAddress(mSelector: CMIOObjectPropertySelector(selector),
                                  mScope: CMIOObjectPropertyScope(kCMIOObjectPropertyScopeGlobal),
                                  mElement: CMIOObjectPropertyElement(kCMIOObjectPropertyElementMain))
    }

    private static func objects(_ obj: CMIOObjectID, _ selector: UInt32) -> [CMIOObjectID] {
        var a = address(selector)
        var size: UInt32 = 0
        guard CMIOObjectGetPropertyDataSize(obj, &a, 0, nil, &size) == noErr, size > 0 else { return [] }
        var ids = [CMIOObjectID](repeating: 0, count: Int(size) / MemoryLayout<CMIOObjectID>.size)
        var used: UInt32 = 0
        guard CMIOObjectGetPropertyData(obj, &a, 0, nil, size, &used, &ids) == noErr else { return [] }
        return Array(ids.prefix(Int(used) / MemoryLayout<CMIOObjectID>.size))
    }

    static func string(_ obj: CMIOObjectID, _ selector: UInt32) -> String? {
        var a = address(selector)
        guard CMIOObjectHasProperty(obj, &a) else { return nil }
        var value: Unmanaged<CFString>?
        var used: UInt32 = 0
        let r = withUnsafeMutablePointer(to: &value) { p in
            CMIOObjectGetPropertyData(obj, &a, 0, nil, UInt32(MemoryLayout<CFString>.size), &used, p)
        }
        guard r == noErr, let value else { return nil }
        return value.takeRetainedValue() as String
    }

    private static func setString(_ obj: CMIOObjectID, _ selector: UInt32, _ value: String) -> Bool {
        var a = address(selector)
        var settable: DarwinBoolean = false
        guard CMIOObjectHasProperty(obj, &a),
              CMIOObjectIsPropertySettable(obj, &a, &settable) == noErr, settable.boolValue else {
            return false
        }
        // the property's data is the CFStringRef itself
        let cf = value as CFString
        return withExtendedLifetime(cf) {
            var ref = Unmanaged.passUnretained(cf)
            return withUnsafePointer(to: &ref) { p in
                CMIOObjectSetPropertyData(obj, &a, 0, nil, UInt32(MemoryLayout<CFString>.size), p)
            } == noErr
        }
    }
}
