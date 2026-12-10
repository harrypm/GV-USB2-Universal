// SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause
//
// Presentation times for the camera's frames, in host time (the stream's
// clock, CMIOExtensionStream.ClockType.hostTime).
//
// libgvusb2 numbers every frame period the stick completed (gvusb2_frame.seq,
// counting frames the consumer never got), so a frame's time is
// anchor + seq x period: evenly spaced whatever the USB and thread latency of
// its delivery, and a lost frame leaves its gap. The anchor is the host time of
// frame 0's start, taken from the first arrival (a frame arrives once complete,
// one period after it started) and then steered by 1 % of each frame's error,
// so the stick's crystal drifting against the host clock never accumulates.
// An error beyond 4 periods (a stall) re-anchors and is reported as a time
// discontinuity; a jump in seq is reported as dropped frames.
import Foundation

struct GVFrameClock {
    struct Stamp {
        let ptsNs: UInt64
        let timeJump: Bool
        let dropped: UInt64   // frames missing before this one
    }

    let periodNs: Double
    private var anchorNs = 0.0
    private var lastSeq: UInt64?
    private var lastPtsNs = 0.0

    init(periodNs: Double) {
        self.periodNs = periodNs
    }

    mutating func stamp(seq: UInt64, arrivalNs: UInt64) -> Stamp {
        let observed = Double(arrivalNs) - Double(seq + 1) * periodNs
        var timeJump = false
        var dropped: UInt64 = 0

        if let last = lastSeq {
            if seq > last + 1 { dropped = seq - last - 1 }
            let error = observed - anchorNs
            if abs(error) > 4 * periodNs {
                anchorNs = observed
                timeJump = true
            } else {
                anchorNs += error * 0.01
            }
        } else {
            anchorNs = observed
        }

        var pts = anchorNs + Double(seq) * periodNs
        if lastSeq != nil && pts <= lastPtsNs {
            // never backwards (only possible across a re-anchor)
            pts = lastPtsNs + periodNs / 2
        }
        lastSeq = seq
        lastPtsNs = pts
        return Stamp(ptsNs: UInt64(max(pts, 0)), timeJump: timeJump, dropped: dropped)
    }
}
