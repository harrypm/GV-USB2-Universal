// SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause
//
// The camera's settings, kept by the extension between runs (its sandbox's
// user defaults): the input, the decoder controls and the last standard seen,
// which is the format the camera offers first.
import Foundation

final class GVSettings {
    private let defaults = UserDefaults.standard
    private let lock = NSLock()

    var input: GVInput {
        get { lock.withLock { GVInput(rawValue: defaults.string(forKey: "input") ?? "") ?? .composite } }
        set { lock.withLock { defaults.set(newValue.rawValue, forKey: "input") } }
    }

    var lastStandard: GVStandard {
        get {
            lock.withLock {
                defaults.object(forKey: "lastStandard") == nil
                    ? .pal : GVStandard(rawValue: defaults.integer(forKey: "lastStandard")) ?? .pal
            }
        }
        set { lock.withLock { defaults.set(newValue.rawValue, forKey: "lastStandard") } }
    }

    func value(_ p: GVProperty) -> Int {
        lock.withLock {
            guard defaults.object(forKey: p.rawValue) != nil else { return p.defaultValue }
            return min(max(defaults.integer(forKey: p.rawValue), p.range.lowerBound), p.range.upperBound)
        }
    }

    func setValue(_ v: Int, for p: GVProperty) {
        lock.withLock {
            defaults.set(min(max(v, p.range.lowerBound), p.range.upperBound), forKey: p.rawValue)
        }
    }
}
