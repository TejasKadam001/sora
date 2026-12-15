import Foundation

struct ListenerStats: Equatable {
    var connected = false          // audio is arriving right now
    var reachable = false          // the host has answered at least once
    var denied = false             // the host rejected our code
    var link = ""                  // "Thunderbolt cable", "Wi-Fi"…
    var offsetMs = 0.0, rttMs = 0.0, latencyMs = 0.0
    var packets = 0, slips = 0, relocks = 0, late = 0, lost = 0
    var health = 100               // 0...100 sync health (loss, late packets, re-locks in the last 10 s)
    var switches = 0               // automatic Wi-Fi <-> cable switches
    var volume = 100, mute = false, channel = 0, extraMs = 0   // what the host set for this speaker
    var repaired = 0               // packets rebuilt from repair data
    var nowPlaying = ""            // what the host says is playing
    var bits = 0                   // 16 or 24: the sample size of the audio arriving (0 = none yet)
}

/// The receiving Mac: finds the host's clock, then plays packets exactly when the host says.
/// The host may have several addresses (Wi-Fi + cable, IPv4 + IPv6). We probe all of them and keep the
/// fastest — and keep probing the others, so if the cable is pulled we move to Wi-Fi (and back) by ourselves.
final class Listener {
    let sock: UDPSocket
    let rx: Receiver
    var onTrim: ((Double) -> Void)?
    private(set) var running = false
    private let state = Lock()
    private var host: Endpoint
    private let candidates: [Endpoint]
    private var locked: Bool
    private var link = ""
    private var pending = [Endpoint: [(delay: Int64, offset: Int64)]]()
    private var firstReply: UInt64 = 0
    private var samples = [(delay: Int64, offset: Int64)]()
    private var syncCount = 0
    private var lastPacket: UInt64 = 0
    private var lastBits = 0
    private var lastHostSync: UInt64 = 0
    private var haveOffset = false
    private var gotReply = false, denied = false
    private var alt = [Endpoint: (delays: [Int64], last: UInt64, offsets: [Int64])]()
    private var betterStreak = 0, switches = 0
    private var history = [Int]()          // lost+late+relocks totals, once a second
    private var health = 100
    private var nowPlaying = ""
    private var ctl = (volume: 100, mute: false, channel: 0, extraMs: 0)
    private let myName = Profile.name
    let pin: String, deviceId: String

    init(candidates: [Endpoint], trimMs: Double, pin: String = "", deviceId: String = Listener.myDeviceId) throws {
        var seen = Set<Endpoint>()
        let c = candidates.filter { seen.insert($0).inserted }
        guard let first = c.first else { throw NSError(domain: "synccast", code: 5, userInfo: [NSLocalizedDescriptionKey: "Can't find that Mac. Check the address."]) }
        self.candidates = c; host = first; locked = c.count == 1
        self.pin = pin; self.deviceId = deviceId
        sock = try UDPSocket(bindPort: nil); rx = Receiver(trimMs: trimMs)
        if locked { link = UDPSocket.link(to: first) }
    }

    /// Stable id of this Mac, so a host can remember its volume / offset.
    static var myDeviceId: String {
        if let v = UserDefaults.standard.string(forKey: "deviceId") { return v }
        let v = String(UUID().uuidString.prefix(8)).lowercased()
        UserDefaults.standard.set(v, forKey: "deviceId"); return v
    }

    var triedAddresses: [String] { candidates.map { $0.ip } }

    func start() throws {
        try rx.start()
        running = true
        Thread.detachNewThread { [self] in recvLoop() }
        Thread.detachNewThread { [self] in tickLoop() }
    }
    func stop() { running = false; rx.stop() }

    var stats: ListenerStats {
        state.lock(); defer { state.unlock() }
        let best = samples.map { $0.delay }.min() ?? 0
        let conn = lastPacket != 0 && Clock.nowNs() - lastPacket < 1_000_000_000
        return ListenerStats(connected: conn, reachable: gotReply, denied: denied, link: locked ? link : "",
                             offsetMs: Double(rx.offsetNow()) / 1e6, rttMs: Double(best) / 1e6, latencyMs: rx.outputLatencyMs,
                             packets: rx.packets, slips: rx.slips, relocks: rx.jumps, late: rx.late, lost: rx.lost,
                             health: conn ? health : 0, switches: switches,
                             volume: ctl.volume, mute: ctl.mute, channel: ctl.channel, extraMs: ctl.extraMs,
                             repaired: rx.repaired, nowPlaying: nowPlaying, bits: lastBits)
    }

    private func tickLoop() {
        var tick = 0
        while running {
            state.lock(); let targets = locked ? [host] : candidates; let isLocked = locked
            let d = samples.map { $0.delay }; let curHost = host; let others = candidates.filter { $0 != host }; state.unlock()
            for t in targets {
                if tick % 5 == 0 { sock.send(Packet.hello(pin: pin, deviceId: deviceId, name: myName), to: t) }
                // Clock sync: 10/s for the first 6 s, then 2/s.
                if tick < 60 || tick % 5 == 0 { sock.send(Packet.syncReq(t1: Clock.nowNs()), to: t) }
            }
            if isLocked && tick % 20 == 3 { for o in others { sock.send(Packet.syncReq(t1: Clock.nowNs()), to: o) } }   // keep probing the other link
            if isLocked && tick % 20 == 13 { considerSwitch() }
            if isLocked && tick % 10 == 5 {        // report our timing back to the host once a second
                if tick % 20 == 5 { rx.refreshLatency() }
                updateHealth()
                let st = FriendStatus(name: myName, link: link, deviceId: deviceId,
                                      rttMinMs: Double(d.min() ?? 0) / 1e6, rttMaxMs: Double(d.max() ?? 0) / 1e6,
                                      latencyMs: rx.outputLatencyMs, trimMs: rx.trimMs, leadMs: rx.leadMs, lost: rx.lost, late: rx.late, health: health)
                sock.send(Packet.status(st), to: curHost)
            }
            tick += 1
            usleep(100_000)
        }
    }

    private func updateHealth() {
        state.lock(); defer { state.unlock() }
        let total = rx.lost + rx.late + rx.jumps * 3
        history.append(total); if history.count > 10 { history.removeFirst() }
        let delta = total - (history.first ?? total)
        health = max(0, 100 - delta * 4)
    }

    /// Move to the other link if this one went silent, or the other is clearly faster (cable plugged in).
    private func considerSwitch() {
        state.lock(); defer { state.unlock() }
        let now = Clock.nowNs()
        let curBest = samples.map { $0.delay }.min() ?? Int64.max
        let hostSilent = lastHostSync != 0 && now - lastHostSync > 2_000_000_000
        var best: (Endpoint, Int64)?
        for (e, v) in alt where now - v.last < 2_500_000_000 {
            if let m = v.delays.min(), best == nil || m < best!.1 { best = (e, m) }
        }
        guard let (e, m) = best else { betterStreak = 0; return }
        let clearlyBetter = m < curBest * 6 / 10 && curBest - m > 300_000
        betterStreak = clearlyBetter ? betterStreak + 1 : 0
        guard hostSilent || betterStreak >= 3 else { return }
        let old = host
        let a = alt[e]!
        host = e; link = UDPSocket.link(to: e)
        samples = zip(a.delays, a.offsets).map { (delay: $0, offset: $1) }
        alt[old] = (delays: [], last: 0, offsets: []); alt[e] = nil
        lastHostSync = now; betterStreak = 0; switches += 1
        sock.send(Packet.hello(pin: pin, deviceId: deviceId, name: myName), to: e)
    }

    /// Clock filter: keep the 16 most recent ping results and trust the fastest one (least disturbed by jitter).
    private func add(_ s: (delay: Int64, offset: Int64)) {
        samples.append(s); if samples.count > 16 { samples.removeFirst() }
        syncCount += 1
        let best = samples.min { $0.delay < $1.delay }!
        if !haveOffset || syncCount < 40 { rx.setOffset(best.offset); haveOffset = true }
        else {   // after warm-up, glide (max 50 µs per update) so audio never jumps
            let cur = rx.offsetNow()
            rx.setOffset(cur + max(-50_000, min(50_000, best.offset - cur)))
        }
    }

    private func recvLoop() {
        defer { sock.close() }
        var buf = [UInt8](repeating: 0, count: 4096)
        while running {
            guard let (n, from) = sock.recv(&buf) else { continue }
            let t4 = Clock.nowNs()
            var r = Reader(Array(buf[0..<n]))
            guard r.u32() == Wire.magic else { continue }
            let type = r.u8()
            state.lock(); let fromHost = locked && from == host; state.unlock()
            switch type {
            case Wire.audio where fromHost:
                let flags = r.u8(); let frames = Int(r.u16()); let s = r.u32(); let t = r.u64()
                state.lock(); lastPacket = t4; denied = false; lastBits = flags & 1 != 0 ? 24 : 16; state.unlock()
                rx.ingest(session: s, playTime: t, frames: frames, bytes: Array(buf[0..<n]), is24: flags & 1 != 0)
            case Wire.parity where fromHost:
                let flags = r.u8(); let frames = Int(r.u16()); let s = r.u32(); let t = r.u64(); let k = Int(r.u8())
                if n > Wire.audioHeader + 1 { rx.ingestParity(session: s, firstPlay: t, frames: frames, count: k, is24: flags & 1 != 0, payload: Array(buf[(Wire.audioHeader + 1)..<n])) }
            case Wire.meta where fromHost:
                let len = Int(r.u16()); let e = min(n, r.i + len)
                let text = r.i < e ? String(decoding: buf[r.i..<e], as: UTF8.self) : ""
                state.lock(); nowPlaying = text; state.unlock()
            case Wire.trim where fromHost:
                let d = Int32(bitPattern: r.u32())
                onTrim?(rx.addTrim(Double(d) / 1000))
            case Wire.control where fromHost:
                let vol = Int(r.u8()), mute = r.u8() != 0, ch = Int(r.u8()), setTrim = r.u8() != 0
                let trimUs = Int32(bitPattern: r.u32()); let extra = Int(r.u16())
                rx.setControl(volume: vol, mute: mute, channel: ch, extraMs: extra)
                state.lock(); ctl = (vol, mute, ch, extra); state.unlock()
                if setTrim { let ms = Double(trimUs) / 1000; rx.setTrim(ms); onTrim?(ms) }
            case Wire.denied:
                state.lock(); denied = true; state.unlock()
            case Wire.syncResp:
                let t1 = Int64(r.u64()), t2 = Int64(r.u64()), t3 = Int64(r.u64()), t4i = Int64(t4)
                let sample = (delay: (t4i - t1) - (t3 - t2), offset: ((t2 - t1) + (t3 - t4i)) / 2)   // host = local + offset
                state.lock()
                gotReply = true
                if !locked {
                    pending[from, default: []].append(sample)
                    if firstReply == 0 { firstReply = t4 }
                    if t4 - firstReply > 500_000_000,
                       let best = pending.min(by: { ($0.value.map { $0.delay }.min() ?? .max) < ($1.value.map { $0.delay }.min() ?? .max) }) {
                        host = best.key; locked = true; lastHostSync = t4
                        link = UDPSocket.link(to: best.key)
                        for (e, v) in pending where e != best.key { alt[e] = (v.map { $0.delay }, t4, v.map { $0.offset }) }
                        pending = [:]
                        for s in best.value { add(s) }
                    }
                } else if from == host { lastHostSync = t4; add(sample) }
                else {
                    var a = alt[from] ?? (delays: [], last: 0, offsets: [])
                    a.delays.append(sample.delay); a.offsets.append(sample.offset); a.last = t4
                    if a.delays.count > 6 { a.delays.removeFirst(); a.offsets.removeFirst() }
                    alt[from] = a
                }
                state.unlock()
            default: break
            }
        }
    }
}
