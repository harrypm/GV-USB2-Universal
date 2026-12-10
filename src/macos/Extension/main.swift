// SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause
//
// GV-USB2 camera extension: makes the I-O DATA GV-USB2 a camera every macOS
// application can use (Core Media I/O camera extension, macOS 12.3+). Runs
// sandboxed as a system extension, installed by the GV-USB2 app.
import CoreMediaIO
import Foundation

GVLog.info("camera extension starting")
let providerSource = GVProviderSource(clientQueue: nil)
CMIOExtensionProvider.startService(provider: providerSource.provider)
CFRunLoopRun()
