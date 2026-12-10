// SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause
//
// The extension's provider: offers the "GV-USB2" camera while a stick is
// plugged in (GVPresence) and withdraws it when the stick is pulled.
import CoreMediaIO
import Foundation

final class GVProviderSource: NSObject, CMIOExtensionProviderSource {
    private(set) var provider: CMIOExtensionProvider!
    private(set) var deviceSource: GVDeviceSource!
    private var presence: GVPresence!
    private var deviceAdded = false

    init(clientQueue: DispatchQueue?) {
        super.init()
        provider = CMIOExtensionProvider(source: self, clientQueue: clientQueue)
        deviceSource = GVDeviceSource(settings: GVSettings())
        presence = GVPresence { [weak self] present in self?.setPresent(present) }
        presence.start()
    }

    private func setPresent(_ present: Bool) {
        do {
            if present && !deviceAdded {
                try provider.addDevice(deviceSource.device)
                deviceAdded = true
                deviceSource.arrived()
            } else if !present && deviceAdded {
                deviceSource.departed()
                try provider.removeDevice(deviceSource.device)
                deviceAdded = false
            }
        } catch {
            GVLog.error("\(present ? "addDevice" : "removeDevice"): \(error)")
        }
    }

    // MARK: CMIOExtensionProviderSource

    func connect(to client: CMIOExtensionClient) throws {
        GVLog.info("client connected: pid \(client.pid) \(client.signingID ?? "")")
    }

    func disconnect(from client: CMIOExtensionClient) {
        GVLog.info("client disconnected: pid \(client.pid)")
    }

    var availableProperties: Set<CMIOExtensionProperty> {
        [.providerName, .providerManufacturer]
    }

    func providerProperties(forProperties properties: Set<CMIOExtensionProperty>) throws -> CMIOExtensionProviderProperties {
        let p = CMIOExtensionProviderProperties(dictionary: [:])
        if properties.contains(.providerName) {
            p.name = "GV-USB2"
        }
        if properties.contains(.providerManufacturer) {
            p.manufacturer = "GV-USB2-Universal"
        }
        return p
    }

    func setProviderProperties(_ providerProperties: CMIOExtensionProviderProperties) throws {}
}
