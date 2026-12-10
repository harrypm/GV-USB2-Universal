// SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause
//
// Logging: the unified log, subsystem "gvusb2" (read it with
//   log stream --predicate 'subsystem == "gvusb2"' --level info
// ). The self-test also echoes every line to stderr.
import Foundation
import os

enum GVLog {
    private static let logger = Logger(subsystem: "gvusb2", category: "camera")
    static var echoToStderr = false

    static func info(_ message: String) {
        logger.info("\(message, privacy: .public)")
        echo(message)
    }

    static func error(_ message: String) {
        logger.error("\(message, privacy: .public)")
        echo("ERROR: " + message)
    }

    private static func echo(_ message: String) {
        guard echoToStderr else { return }
        FileHandle.standardError.write(Data(("gvusb2: " + message + "\n").utf8))
    }
}
