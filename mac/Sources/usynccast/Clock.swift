import Foundation
import Darwin
import os

/// One monotonic clock for everything (nanoseconds since boot, same base as mach_absolute_time).
enum Clock {
    static let timebase: mach_timebase_info_data_t = {
        var t = mach_timebase_info_data_t(); mach_timebase_info(&t); return t
    }()
    static func nowNs() -> UInt64 { clock_gettime_nsec_np(CLOCK_UPTIME_RAW) }
    static func ticksToNs(_ t: UInt64) -> UInt64 { t &* UInt64(timebase.numer) / UInt64(timebase.denom) }

    /// Sleep until an absolute time: coarse sleep, then a short spin for sub-millisecond accuracy.
    static func sleep(until ns: UInt64) {
        while true {
            let n = nowNs()
            if n >= ns { return }
            let d = ns - n
            if d > 1_500_000 { usleep(UInt32((d - 1_000_000) / 1000)) }
        }
    }
}

final class Lock {
    private let l = UnsafeMutablePointer<os_unfair_lock>.allocate(capacity: 1)
    init() { l.initialize(to: os_unfair_lock()) }
    func lock() { os_unfair_lock_lock(l) }
    func unlock() { os_unfair_lock_unlock(l) }
}
