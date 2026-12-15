import Foundation

// Wire format (little endian). Everything is plain UDP.
//   audio    : magic u32 | type u8=1 | flags u8 | frames u16 | session u32 | playTimeNs u64 | int16 stereo interleaved
//   syncReq  : magic u32 | type u8=2 | t1 u64                       (listener -> host)
//   syncResp : magic u32 | type u8=3 | t1 u64 | t2 u64 | t3 u64      (host -> listener)
//   hello    : magic u32 | type u8=4 | pin str | deviceId str | name str | caps u8 (optional)   (listener -> host, keep-alive + code)
//   trim     : magic u32 | type u8=5 | deltaMicros i32               (host -> listener, old style nudge)
//   status   : magic u32 | type u8=6 | rttMinUs rttMaxUs latencyUs lost late | trimUs i32 | link str | name str | leadUs u32 | deviceId str | health u8
//   discover : magic u32 | type u8=7                                 (broadcast by Windows/Android listeners)
//   announce : magic u32 | type u8=8 | name str | port u16 | needsPin u8
//   control  : magic u32 | type u8=9 | volume u8 | mute u8 | channel u8 | setTrim u8 | trimUs i32 | extraMs u16   (host -> one listener)
//   denied   : magic u32 | type u8=10                                (host -> listener: wrong code)
//   parity   : magic u32 | type u8=11 | flags u8 | frames u16 | session u32 | firstPlayNs u64 | count u8 | xor of `count` payloads
//   meta     : magic u32 | type u8=12 | len u16 | utf8 "now playing" text   (host -> listener)
// audio flags: bit0 = 24-bit samples (3 bytes per channel) instead of 16-bit.
// playTimeNs is when the FIRST frame of the packet must be HEARD, in the host's clock.

enum Wire {
    static let magic: UInt32 = 0x434E5953   // "SYNC"
    static let audio: UInt8 = 1, syncReq: UInt8 = 2, syncResp: UInt8 = 3, hello: UInt8 = 4, trim: UInt8 = 5, status: UInt8 = 6
    static let discover: UInt8 = 7, announce: UInt8 = 8, control: UInt8 = 9, denied: UInt8 = 10, parity: UInt8 = 11, meta: UInt8 = 12
    static let sampleRate = 48000
    /// What this build can receive: bit0 24-bit audio, bit1 repair packets, bit2 now-playing. Sent in the hello.
    static let caps: UInt8 = 7
    static let packetFrames = 240           // 5 ms = 980 bytes, under the 1500-byte network limit (no fragmentation)
    static let audioHeader = 20
}

struct Writer {
    var b = [UInt8]()
    mutating func u8(_ v: UInt8) { b.append(v) }
    mutating func u16(_ v: UInt16) { for i in 0..<2 { b.append(UInt8((v >> (8 * UInt16(i))) & 0xFF)) } }
    mutating func u32(_ v: UInt32) { for i in 0..<4 { b.append(UInt8((v >> (8 * UInt32(i))) & 0xFF)) } }
    mutating func u64(_ v: UInt64) { for i in 0..<8 { b.append(UInt8((v >> (8 * UInt64(i))) & 0xFF)) } }
    mutating func str(_ s: String) { let u = Array(s.utf8.prefix(60)); u8(UInt8(u.count)); b += u }
}

struct Reader {
    let b: [UInt8]
    var i = 0
    init(_ b: [UInt8]) { self.b = b }
    mutating func u8() -> UInt8 { defer { i += 1 }; return i < b.count ? b[i] : 0 }
    mutating func u16() -> UInt16 { var v: UInt16 = 0; for k in 0..<2 { v |= UInt16(u8()) << (8 * UInt16(k)) }; return v }
    mutating func u32() -> UInt32 { var v: UInt32 = 0; for k in 0..<4 { v |= UInt32(u8()) << (8 * UInt32(k)) }; return v }
    mutating func u64() -> UInt64 { var v: UInt64 = 0; for k in 0..<8 { v |= UInt64(u8()) << (8 * UInt64(k)) }; return v }
    mutating func str() -> String { let n = Int(u8()); let e = min(b.count, i + n); defer { i = e }; return i < e ? String(decoding: b[i..<e], as: UTF8.self) : "" }
}

/// Everything the host remembers about one speaker (keyed by the speaker's own device id), so a nudge
/// made once is still there tomorrow.
struct DeviceSettings: Codable, Equatable {
    var name = ""
    var zone = 0
    var volume = 100          // 0...100
    var mute = false
    var channel = 0           // 0 stereo, 1 left, 2 right, 3 mono
    var trimMs = 0.0          // fine offset (negative = earlier)
    var extraMs = 0           // known output delay of this speaker (Bluetooth), entered once
}

struct FriendStatus: Hashable {
    var name = "", link = "", deviceId = ""
    var rttMinMs = 0.0, rttMaxMs = 0.0, latencyMs = 0.0, trimMs = 0.0, leadMs = 0.0
    var lost = 0, late = 0, health = 100
}

enum Packet {
    static func audio(session: UInt32, playTime: UInt64, left: ArraySlice<Float>, right: ArraySlice<Float>, bit24: Bool = false) -> [UInt8] {
        var w = Writer()
        w.b.reserveCapacity(Wire.audioHeader + left.count * (bit24 ? 6 : 4))
        w.u32(Wire.magic); w.u8(Wire.audio); w.u8(bit24 ? 1 : 0); w.u16(UInt16(left.count)); w.u32(session); w.u64(playTime)
        var l = left.startIndex, r = right.startIndex
        while l < left.endIndex {
            for s in [left[l], right[r]] {
                let c = max(-1, min(1, s))
                if bit24 {
                    let v = UInt32(bitPattern: Int32((c * 8388607).rounded()))
                    w.b.append(UInt8(v & 0xFF)); w.b.append(UInt8((v >> 8) & 0xFF)); w.b.append(UInt8((v >> 16) & 0xFF))
                } else {
                    let u = UInt16(bitPattern: Int16(c * 32767))
                    w.b.append(UInt8(u & 0xFF)); w.b.append(UInt8(u >> 8))
                }
            }
            l += 1; r += 1
        }
        return w.b
    }
    /// One repair packet for a group of equal-size audio packets: the XOR of their payloads.
    static func parity(session: UInt32, firstPlay: UInt64, frames: Int, bit24: Bool, count: Int, payload: [UInt8]) -> [UInt8] {
        var w = Writer()
        w.u32(Wire.magic); w.u8(Wire.parity); w.u8(bit24 ? 1 : 0); w.u16(UInt16(frames)); w.u32(session); w.u64(firstPlay); w.u8(UInt8(count))
        w.b += payload
        return w.b
    }
    static func meta(_ text: String) -> [UInt8] {
        var w = Writer(); w.u32(Wire.magic); w.u8(Wire.meta)
        let u = Array(text.utf8.prefix(200)); w.u16(UInt16(u.count)); w.b += u
        return w.b
    }
    static func syncReq(t1: UInt64) -> [UInt8] { var w = Writer(); w.u32(Wire.magic); w.u8(Wire.syncReq); w.u64(t1); return w.b }
    static func syncResp(t1: UInt64, t2: UInt64, t3: UInt64) -> [UInt8] {
        var w = Writer(); w.u32(Wire.magic); w.u8(Wire.syncResp); w.u64(t1); w.u64(t2); w.u64(t3); return w.b
    }
    static func trim(deltaMicros: Int32) -> [UInt8] {
        var w = Writer(); w.u32(Wire.magic); w.u8(Wire.trim); w.u32(UInt32(bitPattern: deltaMicros)); return w.b
    }
    static func announce(name: String, port: UInt16, needsPin: Bool) -> [UInt8] {
        var w = Writer(); w.u32(Wire.magic); w.u8(Wire.announce); w.str(name); w.u16(port); w.u8(needsPin ? 1 : 0); return w.b
    }
    static func hello(pin: String, deviceId: String, name: String) -> [UInt8] {
        var w = Writer(); w.u32(Wire.magic); w.u8(Wire.hello); w.str(pin); w.str(deviceId); w.str(name); w.u8(Wire.caps); return w.b
    }
    static func denied() -> [UInt8] { var w = Writer(); w.u32(Wire.magic); w.u8(Wire.denied); return w.b }
    static func control(_ s: DeviceSettings, master: Int, muteAll: Bool) -> [UInt8] {
        var w = Writer(); w.u32(Wire.magic); w.u8(Wire.control)
        w.u8(UInt8(max(0, min(100, s.volume * master / 100)))); w.u8((s.mute || muteAll) ? 1 : 0); w.u8(UInt8(s.channel)); w.u8(1)
        w.u32(UInt32(bitPattern: Int32(s.trimMs * 1000))); w.u16(UInt16(max(0, min(2000, s.extraMs))))
        return w.b
    }
    static func status(_ s: FriendStatus) -> [UInt8] {
        var w = Writer(); w.u32(Wire.magic); w.u8(Wire.status)
        w.u32(UInt32(max(0, s.rttMinMs * 1000))); w.u32(UInt32(max(0, s.rttMaxMs * 1000))); w.u32(UInt32(max(0, s.latencyMs * 1000)))
        w.u32(UInt32(s.lost)); w.u32(UInt32(s.late)); w.u32(UInt32(bitPattern: Int32(s.trimMs * 1000)))
        w.str(s.link); w.str(s.name); w.u32(UInt32(max(0, s.leadMs * 1000))); w.str(s.deviceId); w.u8(UInt8(max(0, min(100, s.health))))
        return w.b
    }
    static func readStatus(_ r: inout Reader) -> FriendStatus {
        var s = FriendStatus()
        s.rttMinMs = Double(r.u32()) / 1000; s.rttMaxMs = Double(r.u32()) / 1000; s.latencyMs = Double(r.u32()) / 1000
        s.lost = Int(r.u32()); s.late = Int(r.u32()); s.trimMs = Double(Int32(bitPattern: r.u32())) / 1000
        s.link = r.str(); s.name = r.str(); s.leadMs = Double(r.u32()) / 1000
        s.deviceId = r.str(); s.health = Int(r.u8()); if s.health == 0 && s.deviceId.isEmpty { s.health = 100 }
        return s
    }
}


/// The name this person chose; shown to everyone they connect with. Falls back to the Mac's own name.
enum Profile {
    static var deviceName: String { ProcessInfo.processInfo.hostName.replacingOccurrences(of: ".local", with: "") }
    static var name: String {
        let n = (UserDefaults.standard.string(forKey: "profileName") ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
        return n.isEmpty ? deviceName : n
    }
}
