// SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause
//
// Installs, updates and removes the camera extension (a system extension
// embedded in this app, Contents/Library/SystemExtensions). macOS activates
// system extensions only from an app in /Applications, and asks the user to
// allow a new one in System Settings > General > Login Items & Extensions.
import Foundation
import SystemExtensions

final class ExtensionManager: NSObject, ObservableObject, OSSystemExtensionRequestDelegate {
    @Published var state = "checking…"
    @Published var message = ""
    @Published var busy = false

    let identifier = (Bundle.main.bundleIdentifier ?? "io.github.harrypm.gvusb2") + ".camera"

    var inApplications: Bool {
        Bundle.main.bundleURL.path.hasPrefix("/Applications/")
    }

    func refresh() {
        if #available(macOS 12.0, *) {
            submit(.propertiesRequest(forExtensionWithIdentifier: identifier, queue: .main), quiet: true)
        }
    }

    func install() {
        message = "Installing…"
        submit(.activationRequest(forExtensionWithIdentifier: identifier, queue: .main))
    }

    func uninstall() {
        message = "Removing…"
        submit(.deactivationRequest(forExtensionWithIdentifier: identifier, queue: .main))
    }

    private func submit(_ request: OSSystemExtensionRequest, quiet: Bool = false) {
        request.delegate = self
        if !quiet { busy = true }
        OSSystemExtensionManager.shared.submitRequest(request)
    }

    // MARK: OSSystemExtensionRequestDelegate

    func request(_ request: OSSystemExtensionRequest,
                 actionForReplacingExtension existing: OSSystemExtensionProperties,
                 withExtension ext: OSSystemExtensionProperties) -> OSSystemExtensionRequest.ReplacementAction {
        message = "Replacing version \(existing.bundleShortVersion) (\(existing.bundleVersion)) "
            + "with \(ext.bundleShortVersion) (\(ext.bundleVersion))…"
        return .replace
    }

    func requestNeedsUserApproval(_ request: OSSystemExtensionRequest) {
        message = "Allow \"GV-USB2 Camera\" in System Settings > General > "
            + "Login Items & Extensions > Camera Extensions."
    }

    func request(_ request: OSSystemExtensionRequest,
                 didFinishWithResult result: OSSystemExtensionRequest.Result) {
        busy = false
        switch result {
        case .completed: message = "Done."
        case .willCompleteAfterReboot: message = "Done; restart the Mac to finish."
        @unknown default: message = "Finished (\(result.rawValue))."
        }
        refresh()
    }

    func request(_ request: OSSystemExtensionRequest, didFailWithError error: Error) {
        busy = false
        let e = error as NSError
        if e.domain == OSSystemExtensionErrorDomain,
           e.code == OSSystemExtensionError.extensionNotFound.rawValue,
           message.isEmpty || message == "Removing…" {
            state = "not installed"
            if message == "Removing…" { message = "Not installed." }
            return
        }
        message = "Failed: \(error.localizedDescription) (\(e.domain) \(e.code))"
    }

    @available(macOS 12.0, *)
    func request(_ request: OSSystemExtensionRequest, foundProperties properties: [OSSystemExtensionProperties]) {
        guard let p = properties.first(where: { !$0.isUninstalling }) ?? properties.first else {
            state = "not installed"
            return
        }
        var s = "version \(p.bundleShortVersion) (\(p.bundleVersion))"
        if p.isUninstalling {
            s += ", being removed (restart to finish)"
        } else if p.isAwaitingUserApproval {
            s += ", waiting for approval in System Settings"
        } else if p.isEnabled {
            s += ", enabled"
        } else {
            s += ", installed but not enabled"
        }
        state = s
    }
}
