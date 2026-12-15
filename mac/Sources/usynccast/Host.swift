import Foundation

enum ZoneSource: String, Codable, CaseIterable { case auto, songs, mirror }
struct Zone: Codable, Equatable { var name: String; var source: ZoneSource = .auto }

private struct Peer {
    var seen: UInt64 = 0
    var status: FriendStatus?
    var authed = false
    var caps: UInt8 = 0          // what the speaker said it can play (older ones say nothing)
    var deviceId = ""
    var pushedAt: UInt64 = 0
}

/// The sending side: keeps the list of listeners, answers clock-sync pings, checks the code, remembers
/// each speaker's settings, collects timing reports, and turns audio into timed packets.
final class Host {
    let sock: UDPSocket
    let session = UInt32.random(in: 1...UInt32.max)
    var bufferNs: UInt64
    private var listeners = [Endpoint: Peer]()
    private var settings = [String: DeviceSettings]()
    private(set) var zones = [Zone(name: "Main"), Zone(name: "Second"), Zone(name: "Third")]
    private let lock = Lock()
    private(set) var running = true
    let port: UInt16
    let name = Profile.name
    var pin = ""                    // "" = anyone on the network may join
    private(set) var master = 100, muteAll = false
    var songsActive = false, mirrorActive = false
    private(set) var dirty = false
    var local: Receiver? { didSet { applyLocal() } }     // this Mac plays through the same code path, so it is in sync with listeners
    static let localId = "local"
    // Audio quality options (set by the app; the speaker side needs nothing but the repair/24-bit support it already has)
    var bit24 = false, repair = false
    /// 24-bit really in use: asked for, and every connected speaker can play it (one that cannot pulls everyone to 16-bit).
    var active24: Bool {
        guard bit24 else { return false }
        lock.lock(); defer { lock.unlock() }
        let now = Clock.nowNs()
        return !listeners.values.contains { $0.authed && now - $0.seen < 5_000_000_000 && $0.caps & 1 == 0 }
    }
    /// Repair packets are only worth sending when some speaker can use them.
    private var activeRepair: Bool {
        guard repair else { return false }
        lock.lock(); defer { lock.unlock() }
        let now = Clock.nowNs()
        return listeners.values.contains { $0.authed && now - $0.seen < 5_000_000_000 && $0.caps & 2 != 0 }
    }
    var packetFrames: Int { active24 ? 192 : 240 }          // 16-bit: 5 ms, 24-bit: 4 ms (both under the network packet limit)
    private(set) var nowPlaying = ""
    private let parLock = Lock()
    private var parBuf = [UInt8](), parCount = 0, parFrames = 0, parSource = -9, parB24 = false
    private var parFirst: UInt64 = 0, parNext: UInt64 = 0

    init(port: UInt16, bufferMs: Double) throws {
        self.port = port
        sock = try UDPSocket(bindPort: port)
        bufferNs = UInt64(bufferMs * 1e6)
        Thread.detachNewThread { [self] in recvLoop() }
    }

    func stop() { running = false; local?.stop() }

    // MARK: settings
    func allSettings() -> [String: DeviceSettings] { lock.lock(); defer { lock.unlock() }; return settings }
    func load(settings s: [String: DeviceSettings], zones z: [Zone]) {
        lock.lock(); settings = s; if z.count == 3 { zones = z }; lock.unlock(); applyLocal()
    }
    func settings(for id: String) -> DeviceSettings { lock.lock(); defer { lock.unlock() }; return settings[id] ?? DeviceSettings() }
    func takeDirty() -> Bool { lock.lock(); defer { lock.unlock() }; let d = dirty; dirty = false; return d }

    func update(_ id: String, _ f: (inout DeviceSettings) -> Void) {
        lock.lock()
        var s = settings[id] ?? DeviceSettings(); f(&s); settings[id] = s; dirty = true
        let eps = listeners.filter { $0.value.deviceId == id && $0.value.authed }.map { $0.key }
        lock.unlock()
        let pkt = Packet.control(s, master: master, muteAll: muteAll)
        for e in eps { sock.send(pkt, to: e) }
        if id == Host.localId { applyLocal() }
    }
    func setZone(_ i: Int, _ f: (inout Zone) -> Void) { lock.lock(); if i < zones.count { f(&zones[i]); dirty = true }; lock.unlock() }
    func setMaster(_ v: Int, mute: Bool) { master = max(0, min(100, v)); muteAll = mute; pushAll() }

    private func pushAll() {
        lock.lock()
        let items = listeners.filter { $0.value.authed }.map { ($0.key, settings[$0.value.deviceId] ?? DeviceSettings()) }
        lock.unlock()
        for (e, s) in items { sock.send(Packet.control(s, master: master, muteAll: muteAll), to: e) }
        applyLocal()
    }
    private func applyLocal() {
        guard let rx = local else { return }
        let s = settings(for: Host.localId)
        rx.setControl(volume: s.volume * master / 100, mute: s.mute || muteAll, channel: s.channel, extraMs: s.extraMs)
        rx.setTrim(s.trimMs)
    }

    // MARK: listeners
    private func fresh(_ now: UInt64) -> [(Endpoint, Peer)] {
        listeners.filter { now - $0.value.seen < 1_500_000_000 && $0.value.authed }.map { ($0.key, $0.value) }
    }
    var listenerCount: Int { lock.lock(); defer { lock.unlock() }; return fresh(Clock.nowNs()).count }
    var friends: [FriendStatus] {
        lock.lock(); defer { lock.unlock() }
        return fresh(Clock.nowNs()).compactMap { $0.1.status }.sorted { $0.name < $1.name }
    }

    private func recvLoop() {
        defer { sock.close() }
        var buf = [UInt8](repeating: 0, count: 2048)
        while running {
            guard let (n, from) = sock.recv(&buf) else { continue }
            let t2 = Clock.nowNs()
            var r = Reader(Array(buf[0..<n]))
            guard r.u32() == Wire.magic else { continue }
            switch r.u8() {
            case Wire.discover: sock.send(Packet.announce(name: name, port: port, needsPin: !pin.isEmpty), to: from)
            case Wire.syncReq:
                let t1 = r.u64()
                guard isAuthed(from) else { continue }
                sock.send(Packet.syncResp(t1: t1, t2: t2, t3: Clock.nowNs()), to: from)
                touch(from)
            case Wire.hello:
                let given = r.str(), id = r.str(), nm = r.str(), caps = r.u8()
                if !pin.isEmpty && given != pin { sock.send(Packet.denied(), to: from); continue }
                hello(from, deviceId: id, name: nm, caps: caps)
            case Wire.status: status(from, Packet.readStatus(&r))
            default: break
            }
        }
    }

    private func isAuthed(_ e: Endpoint) -> Bool {
        if pin.isEmpty { return true }
        lock.lock(); defer { lock.unlock() }
        return listeners[e]?.authed ?? false
    }

    private func touch(_ e: Endpoint) {
        lock.lock(); var p = listeners[e] ?? Peer(); p.seen = Clock.nowNs(); if pin.isEmpty { p.authed = true }; listeners[e] = p; lock.unlock()
    }

    private func hello(_ e: Endpoint, deviceId: String, name: String, caps: UInt8) {
        lock.lock()
        var p = listeners[e] ?? Peer()
        let isNew = !p.authed || p.deviceId != deviceId
        p.seen = Clock.nowNs(); p.authed = true; p.deviceId = deviceId; p.caps = caps
        var push: DeviceSettings?
        if isNew {
            p.pushedAt = p.seen
            var s = settings[deviceId] ?? DeviceSettings()
            if !deviceId.isEmpty && (s.name != name && !name.isEmpty) { s.name = name }
            if !deviceId.isEmpty { settings[deviceId] = s; dirty = true }
            push = s
        }
        listeners[e] = p
        lock.unlock()
        if let s = push { sock.send(Packet.control(s, master: master, muteAll: muteAll), to: e) }
        if push != nil && !nowPlaying.isEmpty { sock.send(Packet.meta(nowPlaying), to: e) }
    }

    private func status(_ e: Endpoint, _ st: FriendStatus) {
        lock.lock()
        defer { lock.unlock() }
        guard var p = listeners[e], p.authed || pin.isEmpty else { return }
        p.authed = true; p.seen = Clock.nowNs(); p.status = st
        if p.deviceId.isEmpty { p.deviceId = st.deviceId }
        listeners[e] = p
        // A nudge made on the speaker itself is remembered too (after the settings we pushed have settled).
        if !p.deviceId.isEmpty, p.seen - p.pushedAt > 2_500_000_000 {
            var s = settings[p.deviceId] ?? DeviceSettings()
            if abs(s.trimMs - st.trimMs) > 0.05 { s.trimMs = st.trimMs; settings[p.deviceId] = s; dirty = true }
        }
    }

    private func zoneAccepts(_ zone: Int, source: Int) -> Bool {      // lock held
        if source < 0 || zone >= zones.count { return true }
        switch zones[zone].source {
        case .songs: return source == 0
        case .mirror: return source == 1
        case .auto: return source == (songsActive ? 0 : 1)
        }
    }

    private func targets(source: Int) -> [Endpoint] {
        lock.lock(); defer { lock.unlock() }
        let now = Clock.nowNs()
        return listeners.filter {
            now - $0.value.seen < 5_000_000_000 && $0.value.authed
                && zoneAccepts(settings[$0.value.deviceId]?.zone ?? 0, source: source)
        }.map { $0.key }
    }

    /// What the speakers show as "now playing". Sent when it changes, to new speakers when they join, and every two seconds.
    func setNowPlaying(_ t: String) { guard t != nowPlaying else { return }; nowPlaying = t; sendMeta() }
    func sendMeta() {
        guard !nowPlaying.isEmpty else { return }
        lock.lock(); let eps = fresh(Clock.nowNs()).map { $0.0 }; lock.unlock()
        let pkt = Packet.meta(nowPlaying)
        for e in eps { sock.send(pkt, to: e) }
    }

    /// Send audio due to be heard at `playTime` (host clock), cut into packets of at most `packetFrames`.
    /// source: 0 songs, 1 mirror / line-in, -1 = every zone (test clicks).
    func send(left: ArraySlice<Float>, right: ArraySlice<Float>, playTime: UInt64, source: Int = -1, local doLocal: Bool = true, remote: Bool = true) {
        guard running else { return }
        let maxN = packetFrames
        var off = 0
        while off < left.count {
            let n = min(maxN, left.count - off)
            let ls = left.startIndex + off, rs = right.startIndex + off
            sendOne(left[ls..<ls + n], right[rs..<rs + n], playTime: playTime + UInt64(off) * 1_000_000_000 / UInt64(Wire.sampleRate), source: source, local: doLocal, remote: remote)
            off += n
        }
    }

    private func sendOne(_ left: ArraySlice<Float>, _ right: ArraySlice<Float>, playTime: UInt64, source: Int, local doLocal: Bool, remote: Bool) {
        let b24 = active24, rep = activeRepair
        let pkt = Packet.audio(session: session, playTime: playTime, left: left, right: right, bit24: b24)
        if remote {
            let t = targets(source: source)
            for a in t { sock.send(pkt, to: a) }
            if rep { addParity(pkt, frames: left.count, playTime: playTime, source: source, b24: b24, targets: t) }
        }
        if doLocal {
            lock.lock(); let ok = zoneAccepts(settings[Host.localId]?.zone ?? 0, source: source); lock.unlock()
            if ok { local?.ingest(session: session, playTime: playTime, frames: left.count, bytes: pkt, is24: b24) }
        }
    }

    /// Every fourth packet is followed by a repair packet: the XOR of the four. A speaker that lost one can rebuild it.
    private func addParity(_ pkt: [UInt8], frames: Int, playTime: UInt64, source: Int, b24: Bool, targets: [Endpoint]) {
        parLock.lock(); defer { parLock.unlock() }
        let plen = pkt.count - Wire.audioHeader
        if parCount > 0 && (playTime != parNext || frames != parFrames || source != parSource || b24 != parB24) { parCount = 0 }
        if parCount == 0 { parBuf = [UInt8](repeating: 0, count: plen); parFirst = playTime; parFrames = frames; parSource = source; parB24 = b24 }
        for i in 0..<plen { parBuf[i] ^= pkt[Wire.audioHeader + i] }
        parCount += 1
        parNext = playTime + UInt64(frames) * 1_000_000_000 / UInt64(Wire.sampleRate)
        if parCount == 4 {
            let p = Packet.parity(session: session, firstPlay: parFirst, frames: frames, bit24: b24, count: 4, payload: parBuf)
            for a in targets { sock.send(p, to: a) }
            parCount = 0
        }
    }
}

/// Cuts any live stream of audio into 5 ms packets with exact play times (used for mirroring).
final class Packetizer {
    private let host: Host
    var source = 1
    private var l = [Float](), r = [Float]()
    private var startTime: UInt64 = 0
    private var expectedNext: UInt64 = 0
    init(host: Host) { self.host = host }

    /// `playTime` = when the first sample of this chunk should be heard.
    func push(left: [Float], right: [Float], playTime: UInt64) {
        if l.isEmpty {
            // Stay sample-contiguous (no clicks); only re-anchor if the capture clock wandered > 10 ms.
            let drift = Int64(playTime) - Int64(expectedNext)
            startTime = (expectedNext != 0 && abs(drift) < 10_000_000) ? expectedNext : playTime
        }
        l += left; r += right
        let n = host.packetFrames
        var off = 0
        while l.count - off >= n {
            host.send(left: l[off..<off + n], right: r[off..<off + n], playTime: startTime, source: source)
            startTime += UInt64(n) * 1_000_000_000 / UInt64(Wire.sampleRate)
            off += n
        }
        if off > 0 { l.removeFirst(off); r.removeFirst(off) }
        expectedNext = startTime + UInt64(l.count) * 1_000_000_000 / UInt64(Wire.sampleRate)
    }
}
