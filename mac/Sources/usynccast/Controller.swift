import Foundation
import SwiftUI
import AppKit
import ServiceManagement
import UniformTypeIdentifiers

enum Mode: String { case host, join }
enum AppTab: String, CaseIterable, Identifiable { case play = "Play", speakers = "Speakers", listen = "Listen", settings = "Settings"; var id: String { rawValue } }
enum LiveKind: String, CaseIterable, Identifiable { case system = "This Mac", app = "One app", lineIn = "Line-in"; var id: String { rawValue } }

/// All choices are MEASURED (never a fixed guess); they only differ in the safety margin added on top.
enum NetChoice: String, CaseIterable, Identifiable {
    case lowest, safe, extra
    var id: String { rawValue }
    var title: String { ["Lowest", "Safe", "Extra safe"][NetChoice.allCases.firstIndex(of: self)!] }
    var marginMs: Double { [12, 25, 80][NetChoice.allCases.firstIndex(of: self)!] }
}

struct RunningApp: Identifiable, Hashable { let id: pid_t; let name: String }
struct DeviceRow: Identifiable, Equatable {
    let id: String
    var name: String
    var status: FriendStatus?
    var s: DeviceSettings
    var isLocal: Bool
}

/// Glue between the UI and the audio engine. The UI only reads state 4x/s; audio runs on its own threads.
@MainActor
final class Controller: ObservableObject {
    static let shared = Controller()
    static let port: UInt16 = 5810
    private let ud = UserDefaults.standard

    @Published var tab: AppTab = .play {
        didSet {
            // Pages are only pages. While connected to a host, or while this Mac is sharing, looking at another
            // page never stops the sound. Sharing ends only when a join is actually pressed.
            guard joinedName == nil else { return }
            if tab == .listen && mode == .host && active {
                if !hostBrowsing { hostBrowsing = true; discovery.startBrowsing() }     // fill the list of hosts, keep sharing
                return
            }
            if tab != .listen && hostBrowsing { hostBrowsing = false; discovery.stopBrowsing() }
            if tab != .listen && mode == .join && active { return }
            let m: Mode = tab == .listen ? .join : .host; if m != mode { mode = m }
        }
    }
    @Published var mode: Mode = .host {
        didSet {
            guard oldValue != mode else { return }
            ud.set(mode.rawValue, forKey: "mode")
            if mode == .host { leave(userInitiated: false); hostBrowsing = false; discovery.stopBrowsing(); startHosting() }
            else { stopAll(); stopHosting(); if hostBrowsing { hostBrowsing = false } else { discovery.startBrowsing() } }
        }
    }
    // host: songs
    @Published var queue: [URL] = []
    @Published var current: Int? = nil
    @Published var isPlaying = false
    // host: live audio
    @Published var liveKind: LiveKind = .system
    @Published var apps: [RunningApp] = []
    @Published var appPid: pid_t = 0
    @Published var isMirroring = false
    @Published var mirrorHearing = false
    // host: speakers
    @Published var listeners = 0
    @Published var devices: [DeviceRow] = []
    @Published var zones: [Zone] = [Zone(name: "Main"), Zone(name: "Second"), Zone(name: "Third")]
    @Published var master = 100 { didSet { host?.setMaster(master, mute: muteAll) } }
    @Published var muteAll = false { didSet { host?.setMaster(master, mute: muteAll) } }
    @Published var requirePin: Bool = UserDefaults.standard.object(forKey: "requirePin") as? Bool ?? true {
        didSet { ud.set(requirePin, forKey: "requirePin"); host?.pin = requirePin ? pin : "" }
    }
    @Published var pin: String = UserDefaults.standard.string(forKey: "hostPin") ?? String(format: "%04d", Int.random(in: 0...9999)) {
        didSet { ud.set(pin, forKey: "hostPin"); host?.pin = requirePin ? pin : "" }
    }
    @Published var net: NetChoice = NetChoice(rawValue: UserDefaults.standard.string(forKey: "net") ?? "") ?? .safe {
        didSet { ud.set(net.rawValue, forKey: "net"); applyBuffer() }
    }
    @Published var bufferMs: Double = 120
    // audio quality options (each can be turned off)
    @Published var qConceal: Bool = UserDefaults.standard.object(forKey: "qConceal") as? Bool ?? true {
        didSet { ud.set(qConceal, forKey: "qConceal"); listener?.rx.setConceal(qConceal); host?.local?.setConceal(qConceal) }
    }
    @Published var qRepair: Bool = UserDefaults.standard.object(forKey: "qRepair") as? Bool ?? true {
        didSet { ud.set(qRepair, forKey: "qRepair"); host?.repair = qRepair }
    }
    @Published var q24: Bool = UserDefaults.standard.object(forKey: "q24") as? Bool ?? false {
        didSet { ud.set(q24, forKey: "q24"); host?.bit24 = q24 }
    }
    @Published var qAdaptive: Bool = UserDefaults.standard.object(forKey: "qAdaptive") as? Bool ?? true { didSet { ud.set(qAdaptive, forKey: "qAdaptive") } }
    @Published var speakTitles: Bool = UserDefaults.standard.object(forKey: "speakTitles") as? Bool ?? false { didSet { ud.set(speakTitles, forKey: "speakTitles") } }
    @Published var active24 = true      // false while 24-bit is on but a speaker forces 16-bit
    private var joinPersisted = true
    private var hostBrowsing = false      // looking for hosts on the Listen page while still sharing
    @Published var toast: String? = nil  // short pop-up, e.g. which bit depth is playing
    private var lastBits = 0
    @Published var nowTitle = ""
    private var cleanSecs = 0
    private let speech = NSSpeechSynthesizer()
    /// Output level 0...1 of what this Mac is playing (host) or receiving (speaker), for the meter.
    func level() -> Float { mode == .join ? (listener?.rx.peak ?? 0) : (host?.local?.peak ?? 0) }
    private func hostTitle() -> String {
        if isPlaying, let i = current, queue.indices.contains(i) { return queue[i].deletingPathExtension().lastPathComponent }
        if isMirroring {
            switch liveKind {
            case .system: return "This Mac's sound"
            case .app: return apps.first(where: { $0.id == appPid })?.name ?? "One app"
            case .lineIn: return "Line-in"
            }
        }
        return ""
    }
    @Published var links: [NetInterface] = []
    @Published var testing = false
    // settings
    @Published var launchAtLogin = false
    @Published var autoJoin: Bool = UserDefaults.standard.object(forKey: "autoJoin") as? Bool ?? true { didSet { ud.set(autoJoin, forKey: "autoJoin") } }
    // join
    @Published var found: [Found] = []
    @Published var manualHost = UserDefaults.standard.string(forKey: "lastHost") ?? ""
    @Published var joinPin = ""
    @Published var joinedName: String? = nil
    @Published var stats = ListenerStats()
    @Published var profileName = UserDefaults.standard.string(forKey: "profileName") ?? ""
    @Published var onboarded = UserDefaults.standard.bool(forKey: "onboarded")
    func setName(_ n: String) {
        let t = n.trimmingCharacters(in: .whitespacesAndNewlines)
        profileName = String(t.prefix(24))
        UserDefaults.standard.set(profileName, forKey: "profileName")
        if mode == .host, host != nil { stopHosting(); startHosting() }   // so everyone sees the new name
    }
    func finishOnboarding(_ n: String) {
        setName(n)
        UserDefaults.standard.set(true, forKey: "onboarded")
        onboarded = true
    }
    @Published var trimMs: Double = 0 { didSet { listener?.rx.setTrim(trimMs) } }
    @Published var tried: [String] = []
    @Published var joinStarted = Date()
    @Published var message: String? = nil

    var active: Bool { isPlaying || isMirroring }
    var cableUp: Bool { links.contains { !$0.isWiFi } }
    var health: Int? {
        let hs = devices.compactMap { $0.status?.health }
        return hs.isEmpty ? nil : hs.min()
    }
    var shareLink: String {
        let ip = links.first(where: { !$0.ip.contains(":") })?.ip ?? links.first?.ip ?? "127.0.0.1"
        let name = Profile.name
        var c = URLComponents(); c.scheme = "usc"; c.host = ip; c.port = Int(Controller.port)
        c.queryItems = (requirePin ? [URLQueryItem(name: "pin", value: pin)] : []) + [URLQueryItem(name: "name", value: name)]
        return c.string ?? "usc://\(ip):\(Controller.port)"
    }

    private var host: Host?
    private var player: Player?
    private var tap: AnyObject?
    private var lineIn: LineIn?
    private var listener: Listener?
    private let discovery = Discovery()
    private var timer: Timer?
    private var pollTick = 0, lastLate = 0
    private var lastGood = Date(), autoJoinName: String? = UserDefaults.standard.string(forKey: "lastJoinName")
    private var joinAddress = ""

    init() {
        discovery.onChange = { [weak self] f in self?.found = f; self?.maybeAutoJoin() }
        links = UDPSocket.interfaces()
        if let d = ud.data(forKey: "zones"), let z = try? JSONDecoder().decode([Zone].self, from: d), z.count == 3 { zones = z }
        launchAtLogin = SMAppService.mainApp.status == .enabled
        let wasJoin = autoJoin && ud.string(forKey: "mode") == "join" && autoJoinName != nil
        startHosting()
        timer = Timer.scheduledTimer(withTimeInterval: 0.25, repeats: true) { [weak self] _ in MainActor.assumeIsolated { self?.poll() } }
        Hotkeys.onUp = { [weak self] in self?.master = min(100, (self?.master ?? 0) + 5) }
        Hotkeys.onDown = { [weak self] in self?.master = max(0, (self?.master ?? 0) - 5) }
        Hotkeys.onMute = { [weak self] in self?.muteAll.toggle() }
        Hotkeys.install()
        if wasJoin { tab = .listen }
    }

    private func poll() {
        pollTick += 1
        if let h = host {
            let n = h.listenerCount; if n != listeners { listeners = n }
            let a24 = !q24 || h.active24; if a24 != active24 { active24 = a24 }
            if pollTick % 4 == 0 {
                refreshDevices()
                // Adaptive: if a speaker reports packets arriving too late, give the network more room.
                let late = h.friends.reduce(0) { $0 + $1.late + $1.lost }
                if active && qAdaptive {
                    if late > lastLate {
                        if bufferMs < 400 { bufferMs += 10; h.bufferNs = UInt64(bufferMs * 1e6); message = "Some audio arrived late. Added 10 ms of delay (now \(Int(bufferMs)) ms)." }
                        cleanSecs = 0
                    } else {
                        cleanSecs += 1
                        if cleanSecs >= 30 { cleanSecs = 0; let base = autoBufferMs(); if bufferMs > base { bufferMs = max(base, bufferMs - 5); h.bufferNs = UInt64(bufferMs * 1e6) } }
                    }
                }
                lastLate = late
                let ht = hostTitle(); if mode == .host { h.setNowPlaying(ht); if ht != nowTitle { nowTitle = ht } }
                if !active { applyBuffer() }
                if h.takeDirty() { saveSettings() }
            }
        } else if listeners != 0 { listeners = 0 }
        if pollTick % 8 == 0 {
            if mode == .host { host?.sendMeta() }
            host?.local?.refreshLatency()
            let l = UDPSocket.interfaces(); if l != links { links = l }     // cable plugged in / out
        }
        if #available(macOS 14.2, *), isMirroring, let t = tap as? SystemTap {
            let hearing = t.peak > 0.0005; if hearing != mirrorHearing { mirrorHearing = hearing }
        } else if isMirroring, let li = lineIn {
            let hearing = li.peak > 0.0005; if hearing != mirrorHearing { mirrorHearing = hearing }
        }
        // Which bit depth is playing: told on screen when it starts or changes.
        let bitsNow: Int = joinedName != nil ? (stats.connected ? stats.bits : 0) : (host != nil && active ? ((q24 && (host?.active24 ?? false)) ? 24 : 16) : 0)
        if bitsNow != lastBits {
            lastBits = bitsNow
            if bitsNow != 0 {
                let t = bitsNow == 24 ? "Playing in 24-bit" : "Playing in 16-bit"
                withAnimation(.snap) { toast = t }
                DispatchQueue.main.asyncAfter(deadline: .now() + 3.5) { [weak self] in if self?.toast == t { withAnimation(.snap) { self?.toast = nil } } }
            }
        }
        if let l = listener {
            let s = l.stats; if s != stats { stats = s }
            if s.nowPlaying != nowTitle {
                nowTitle = s.nowPlaying
                if speakTitles && !s.nowPlaying.isEmpty { speech.startSpeaking("Now playing \(s.nowPlaying)") }
            }
            if s.connected {
                lastGood = Date(); if !joinPin.isEmpty, let n = joinedName { savePin(joinPin, for: n) }
                if !joinPersisted, let n = joinedName { joinPersisted = true; ud.set(n, forKey: "lastJoinName"); ud.set(joinAddress, forKey: "lastJoinAddr"); autoJoinName = n }
            }
            else if pollTick % 20 == 0, joinedName != nil, !s.denied, Date().timeIntervalSince(lastGood) > 10 { reconnect() }
        }
    }

    // MARK: speakers (devices)
    private func refreshDevices() {
        guard let h = host else { return }
        let all = h.allSettings()
        var rows = [DeviceRow(id: Host.localId, name: "This Mac", status: nil, s: all[Host.localId] ?? DeviceSettings(), isLocal: true)]
        for f in h.friends where !f.deviceId.isEmpty {
            rows.append(DeviceRow(id: f.deviceId, name: all[f.deviceId]?.name.isEmpty == false ? all[f.deviceId]!.name : (f.name.isEmpty ? "Speaker" : f.name),
                                  status: f, s: all[f.deviceId] ?? DeviceSettings(), isLocal: false))
        }
        if rows != devices { devices = rows }
    }
    func edit(_ id: String, _ f: @escaping (inout DeviceSettings) -> Void) {
        host?.update(id, f)
        if let i = devices.firstIndex(where: { $0.id == id }), let h = host { devices[i].s = h.settings(for: id) }
    }
    func nudge(_ id: String, _ ms: Double) { edit(id) { $0.trimMs = max(-300, min(300, $0.trimMs + ms)) } }
    func editZone(_ i: Int, _ f: (inout Zone) -> Void) { host?.setZone(i, f); if let z = host?.zones { zones = z } }

    private func saveSettings() {
        if let h = host, let d = try? JSONEncoder().encode(h.allSettings()) { ud.set(d, forKey: "devSettings") }
        if let d = try? JSONEncoder().encode(zones) { ud.set(d, forKey: "zones") }
    }

    // MARK: buffer (how far ahead audio is sent). Auto = computed from what each speaker reports back.
    func autoBufferMs() -> Double {
        let localLead = host?.local?.leadMs ?? 0
        var need = localLead
        for f in host?.friends ?? [] {
            let lead = f.leadMs > 0 ? f.leadMs : 60          // not measured yet: be generous
            need = max(need, max(lead, localLead) + f.rttMaxMs / 2 + 2 * (f.rttMaxMs - f.rttMinMs))
        }
        if (host?.friends.isEmpty ?? true) && need == 0 { need = 60 }
        return min(500, max(20, (need + net.marginMs).rounded()))
    }
    private func applyBuffer() {
        let ms = autoBufferMs()
        if ms != bufferMs { bufferMs = ms }
        host?.bufferNs = UInt64(bufferMs * 1e6)
    }

    // MARK: host lifetime — online as soon as the app is in Host mode, so friends can join before Play.
    private func startHosting() {
        guard host == nil else { return }
        do {
            let h = try Host(port: Controller.port, bufferMs: bufferMs)
            h.pin = requirePin ? pin : ""
            h.repair = qRepair; h.bit24 = q24
            var saved = [String: DeviceSettings]()
            if let d = ud.data(forKey: "devSettings"), let s = try? JSONDecoder().decode([String: DeviceSettings].self, from: d) { saved = s }
            h.load(settings: saved, zones: zones)
            host = h
            try? ensureLocal()
            h.setMaster(master, mute: muteAll)
            discovery.publish(name: h.name, port: Controller.port)
        } catch { message = error.localizedDescription }
    }
    private func stopHosting() { stopAll(); saveSettings(); host?.stop(); host = nil; discovery.unpublish(); listeners = 0; devices = [] }

    /// This Mac plays through the same delayed path as the speakers.
    private func ensureLocal() throws {
        guard let h = host, h.local == nil else { return }
        let rx = Receiver(trimMs: 0); rx.setConceal(qConceal); try rx.start(); rx.setOffset(0); h.local = rx
    }

    // MARK: songs
    func addSongs() {
        let p = NSOpenPanel()
        p.allowsMultipleSelection = true; p.canChooseDirectories = false; p.allowedContentTypes = [.audio]
        if p.runModal() == .OK { add(p.urls) }
    }
    func add(_ urls: [URL]) { queue += urls.filter { !queue.contains($0) } }
    func remove(at i: IndexSet) { if !isPlaying { queue.remove(atOffsets: i) } }
    func togglePlay() { isPlaying ? stopSongs() : play(from: current ?? 0) }

    /// Plays a song from a web link: it is downloaded first, then played like any file (so timing stays exact).
    func addLink(_ text: String) {
        guard let u = URL(string: text.trimmingCharacters(in: .whitespaces)), ["http", "https"].contains(u.scheme ?? "") else {
            message = "That doesn't look like a web link to an audio file."; return
        }
        message = "Downloading…"
        URLSession.shared.downloadTask(with: u) { tmp, _, err in
            DispatchQueue.main.async {
                guard let tmp else { self.message = "Download failed: \(err?.localizedDescription ?? "unknown error")"; return }
                let dir = FileManager.default.temporaryDirectory.appendingPathComponent("UniversalSyncCast", isDirectory: true)
                try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
                let ext = u.pathExtension.isEmpty ? "mp3" : u.pathExtension
                let dest = dir.appendingPathComponent(u.deletingPathExtension().lastPathComponent + "-" + String(UUID().uuidString.prefix(4)) + "." + ext)
                do { try FileManager.default.moveItem(at: tmp, to: dest); self.add([dest]); self.message = nil }
                catch { self.message = error.localizedDescription }
            }
        }.resume()
    }

    func play(from index: Int) {
        guard !queue.isEmpty, index < queue.count else { message = "Add some songs first."; return }
        stopSongs(); startHosting()
        do {
            try ensureLocal(); applyBuffer(); lastLate = host?.friends.reduce(0) { $0 + $1.late + $1.lost } ?? 0
            guard let h = host else { return }
            let p = Player(host: h, files: queue)
            p.onTrack = { [weak self] i in DispatchQueue.main.async { self?.current = i } }
            p.onFinish = { [weak self] in DispatchQueue.main.async { self?.stopSongs() } }
            p.onError = { [weak self] m in DispatchQueue.main.async { self?.message = m } }
            player = p; isPlaying = true; current = index; h.songsActive = true
            p.start(at: index)
        } catch { message = error.localizedDescription; stopSongs() }
    }
    func next() { player?.next() }
    func stopSongs() { player?.stop(); player = nil; isPlaying = false; current = nil; host?.songsActive = false }

    // MARK: live audio (this Mac / one app / line-in)
    func refreshApps() {
        let me = Bundle.main.bundleIdentifier
        apps = NSWorkspace.shared.runningApplications
            .filter { $0.activationPolicy == .regular && $0.bundleIdentifier != me }
            .compactMap { a in a.localizedName.map { RunningApp(id: a.processIdentifier, name: $0) } }
            .sorted { $0.name.lowercased() < $1.name.lowercased() }
        if !apps.contains(where: { $0.id == appPid }) { appPid = apps.first?.id ?? 0 }
    }

    func toggleLive() {
        if isMirroring { stopLive(); return }
        startHosting()
        guard let h = host else { return }
        do {
            try ensureLocal(); applyBuffer(); lastLate = h.friends.reduce(0) { $0 + $1.late + $1.lost }
            let pk = Packetizer(host: h); pk.source = 1
            if liveKind == .lineIn {
                let li = LineIn { L, R, captured in pk.push(left: L, right: R, playTime: captured + h.bufferNs + 10_000_000) }
                try li.start(); lineIn = li
            } else {
                guard #available(macOS 14.2, *) else { message = "Mirroring needs macOS 14.2 or newer."; return }
                let t = SystemTap { L, R, captured in pk.push(left: L, right: R, playTime: captured + h.bufferNs + 12_000_000) }
                if liveKind == .app {
                    guard appPid != 0 else { message = "Pick an app first."; return }
                    t.onlyPids = [appPid]
                }
                try t.start(); tap = t
            }
            isMirroring = true; h.mirrorActive = true
        } catch {
            message = "\(error.localizedDescription) If asked, allow Sora in System Settings, Privacy & Security."
            stopLive()
        }
    }
    func stopLive() {
        if #available(macOS 14.2, *), let t = tap as? SystemTap { t.stop() }
        tap = nil; lineIn?.stop(); lineIn = nil
        isMirroring = false; mirrorHearing = false; host?.mirrorActive = false
    }

    /// Stops playback / mirroring (the host stays online).
    func stopAll() { testing = false; stopSongs(); stopLive() }

    // MARK: sync check by ear — every speaker clicks together; nudge one until it is a single click.
    func toggleTest() {
        if testing { testing = false; return }
        guard let h = host, listeners > 0, !active else { return }
        do { try ensureLocal() } catch { message = error.localizedDescription; return }
        applyBuffer(); testing = true
        Thread.detachNewThread { [weak self] in
            while DispatchQueue.main.sync(execute: { self?.testing ?? false }) {
                Clicks.send(h, at: Clock.nowNs() + h.bufferNs + 100_000_000)
                usleep(700_000)
            }
        }
    }

    // MARK: join
    func join(_ endpoints: [Endpoint], label: String, address: String = "") {
        if mode != .join { mode = .join }          // pressing join is what ends sharing
        leave(userInitiated: false)
        do {
            let code = joinPin.isEmpty ? (savedPin(for: label) ?? "") : joinPin
            let l = try Listener(candidates: endpoints, trimMs: trimMs, pin: code)
            l.onTrim = { [weak self] ms in DispatchQueue.main.async { if self?.trimMs != ms { self?.trimMs = ms } } }
            try l.start()
            l.rx.setConceal(qConceal); listener = l; joinedName = label; joinAddress = address; stats = ListenerStats(); tried = l.triedAddresses; joinStarted = Date(); lastGood = Date()
            joinPersisted = false            // remembered only after the host has really answered
            if joinPin.isEmpty { joinPin = code }
        } catch { message = error.localizedDescription }
    }
    func join(_ f: Found) {
        let eps = f.endpoints + (f.hostName.isEmpty ? [] : UDPSocket.resolve(f.hostName, port: f.port))
        join(eps, label: f.name)
    }
    func joinManual() {
        var text = manualHost.trimmingCharacters(in: .whitespaces); guard !text.isEmpty else { return }
        var label = text
        if text.lowercased().hasPrefix("usc://"), let c = URLComponents(string: text), let h = c.host {
            if let p = c.queryItems?.first(where: { $0.name == "pin" })?.value { joinPin = p }
            label = c.queryItems?.first(where: { $0.name == "name" })?.value ?? h
            text = h + (c.port.map { ":\($0)" } ?? "")
        }
        ud.set(manualHost, forKey: "lastHost")
        var host = text; var port = Controller.port
        if let c = text.lastIndex(of: ":"), text.firstIndex(of: ":") == c, let p = UInt16(text[text.index(after: c)...]) { host = String(text[..<c]); port = p }
        let eps = UDPSocket.resolve(host, port: port)
        if eps.isEmpty { message = "Can't find \(host). Check the address." } else { join(eps, label: label, address: manualHost) }
    }
    func leave(userInitiated: Bool = true) {
        listener?.stop(); listener = nil; joinedName = nil; stats = ListenerStats()
        if userInitiated { joinPin = ""; autoJoinName = nil; ud.removeObject(forKey: "lastJoinName") }
    }

    private func reconnect() {
        guard let name = joinedName else { return }
        if let f = found.first(where: { $0.name == name }) { join(f) }
        else if !joinAddress.isEmpty { manualHost = joinAddress; joinManual() }
    }
    private func maybeAutoJoin() {
        guard autoJoin, mode == .join, joinedName == nil, let n = autoJoinName, let f = found.first(where: { $0.name == n }) else { return }
        join(f)
    }

    private func savedPin(for name: String) -> String? { (ud.dictionary(forKey: "pins") as? [String: String])?[name] }
    private func savePin(_ p: String, for name: String) {
        var d = (ud.dictionary(forKey: "pins") as? [String: String]) ?? [:]
        if d[name] != p { d[name] = p; ud.set(d, forKey: "pins") }
    }

    // MARK: settings
    func setLaunchAtLogin(_ on: Bool) {
        do { if on { try SMAppService.mainApp.register() } else { try SMAppService.mainApp.unregister() }; launchAtLogin = on }
        catch { message = "Couldn't change start-at-login: \(error.localizedDescription)"; launchAtLogin = SMAppService.mainApp.status == .enabled }
    }
    func newPin() { pin = String(format: "%04d", Int.random(in: 0...9999)) }
}
