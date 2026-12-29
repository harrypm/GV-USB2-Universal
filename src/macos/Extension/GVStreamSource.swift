// SPDX-License-Identifier: GPL-3.0-or-later
//
// The camera's video stream: four formats (PAL, NTSC, then their VBI frames
// 720x608 and 720x512; see GVVideoMode), the active one chosen by the client,
// and the custom properties of GVProperty. The work is the device source's
// (GVDeviceSource).
import CoreMediaIO
import Foundation

final class GVStreamSource: NSObject, CMIOExtensionStreamSource {
    private(set) var stream: CMIOExtensionStream!
    private unowned let owner: GVDeviceSource
    let modes = GVVideoMode.all
    private let streamFormats: [CMIOExtensionStreamFormat]
    private let lock = NSLock()
    private var active: Int

    init(localizedName: String, streamID: UUID, owner: GVDeviceSource, initial: GVStandard) {
        self.owner = owner
        streamFormats = GVVideoMode.all.map { mode in
            CMIOExtensionStreamFormat(formatDescription: mode.formatDescription,
                                      maxFrameDuration: mode.frameDuration,
                                      minFrameDuration: mode.frameDuration,
                                      validFrameDurations: nil)
        }
        active = GVVideoMode.all.firstIndex(of: GVVideoMode(standard: initial)) ?? 0
        super.init()
        stream = CMIOExtensionStream(localizedName: localizedName, streamID: streamID,
                                     direction: .source, clockType: .hostTime, source: self)
    }

    var activeMode: GVVideoMode {
        modes[lock.withLock { active }]
    }

    /// Offer the mode of the source just detected, when no client is streaming
    /// (in the frame mode chosen last: a VBI frame stays a VBI frame).
    func preferStandard(_ standard: GVStandard) {
        let changedTo: Int? = lock.withLock {
            let want = GVVideoMode(standard: standard, vbi: modes[active].vbi)
            guard let idx = modes.firstIndex(of: want), idx != active else { return nil }
            active = idx
            return idx
        }
        if let idx = changedTo {
            stream.notifyPropertiesChanged([.streamActiveFormatIndex: CMIOExtensionPropertyState<AnyObject>(value: idx as NSNumber)])
        }
    }

    // MARK: CMIOExtensionStreamSource

    var formats: [CMIOExtensionStreamFormat] { streamFormats }

    var availableProperties: Set<CMIOExtensionProperty> {
        var s: Set<CMIOExtensionProperty> = [.streamActiveFormatIndex, .streamFrameDuration]
        for p in GVProperty.allCases {
            s.insert(CMIOExtensionProperty(rawValue: p.extensionKey))
        }
        return s
    }

    func streamProperties(forProperties properties: Set<CMIOExtensionProperty>) throws -> CMIOExtensionStreamProperties {
        let sp = CMIOExtensionStreamProperties(dictionary: [:])
        let idx = lock.withLock { active }
        if properties.contains(.streamActiveFormatIndex) {
            sp.activeFormatIndex = idx
        }
        if properties.contains(.streamFrameDuration) {
            sp.frameDuration = modes[idx].frameDuration
        }
        for p in GVProperty.allCases {
            let key = CMIOExtensionProperty(rawValue: p.extensionKey)
            guard properties.contains(key) else { continue }
            let value = owner.propertyValue(p) as NSString
            if p == .status {
                sp.setPropertyState(CMIOExtensionPropertyState<AnyObject>(value: value, attributes: CMIOExtensionPropertyAttributes<AnyObject>.readOnlyPropertyAttribute),
                                    forProperty: key)
            } else {
                sp.setPropertyState(CMIOExtensionPropertyState<AnyObject>(value: value), forProperty: key)
            }
        }
        return sp
    }

    func setStreamProperties(_ sp: CMIOExtensionStreamProperties) throws {
        if let idx = sp.activeFormatIndex {
            guard modes.indices.contains(idx) else {
                throw NSError(domain: NSOSStatusErrorDomain, code: Int(kCMIOHardwareIllegalOperationError))
            }
            let changed: Bool = lock.withLock {
                defer { active = idx }
                return active != idx
            }
            if changed {
                GVLog.info("format \(modes[idx].name) chosen")
                owner.formatChanged(to: modes[idx])
            }
        }
        for p in GVProperty.allCases where p != .status {
            if let state = sp.propertiesDictionary[CMIOExtensionProperty(rawValue: p.extensionKey)],
               let value = state.value as? String {
                owner.setProperty(p, value)
            }
        }
    }

    func authorizedToStartStream(for client: CMIOExtensionClient) -> Bool {
        true
    }

    func startStream() throws {
        try owner.startStreaming(mode: activeMode)
    }

    func stopStream() throws {
        owner.stopStreaming()
    }
}
