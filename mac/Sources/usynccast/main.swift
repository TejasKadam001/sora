import Foundation
import SwiftUI

setvbuf(stdout, nil, _IOLBF, 0)

let usage = """
SyncCast — free, open-source synchronized audio for Macs. No BlackHole, no extra software.
Run with no arguments to open the app window.

  synccast host <song.mp3> [more…] [--buffer-ms 60] [--port 5810]   play songs here + on listeners
  synccast host --system [--buffer-ms 60]                            mirror all of this Mac's audio
  synccast join <host[,host2…]> [--port 5810] [--trim-ms 0]          listen (fastest address wins)
"""

var args = Array(CommandLine.arguments.dropFirst())
func opt(_ name: String, _ def: Double) -> Double {
    if let i = args.firstIndex(of: name), i + 1 < args.count, let v = Double(args[i + 1]) { args.removeSubrange(i...i + 1); return v }
    return def
}
let port = UInt16(opt("--port", 5810))
if args.isEmpty || args[0].hasPrefix("-psn") { UniversalSyncCastApp.main() }
let cmd = args.removeFirst()
func fail(_ e: Error) -> Never { print("error: \(e.localizedDescription)"); exit(1) }

switch cmd {
case "host":
    let system = args.contains("--system"); args.removeAll { $0 == "--system" }
    let bufferMs = opt("--buffer-ms", 60)
    do {
        let host = try Host(port: port, bufferMs: bufferMs)
        let rx = Receiver(trimMs: 0); try rx.start(); rx.setOffset(0); host.local = rx
        let env = ProcessInfo.processInfo.environment
        host.repair = env["SORA_REPAIR"] == "1"; host.bit24 = env["SORA_24"] == "1"; if let t = env["SORA_NOWPLAYING"] { host.setNowPlaying(t) }
        print("Hosting on UDP \(port). On the other Mac run one of:")
        for l in UDPSocket.interfaces() { print("    synccast join \(l.ip)      (\(l.label))") }
        Thread.detachNewThread {
            while true {
                sleep(3)
                for f in host.friends { print(String(format: "  %@ via %@ · net %.2f–%.2f ms · speaker lead %.1f ms (host %.1f) · lost %d · late %d", f.name, f.link, f.rttMinMs, f.rttMaxMs, f.leadMs, rx.leadMs, f.lost, f.late)) }
            }
        }
        if system {
            guard #available(macOS 14.2, *) else { print("mirroring needs macOS 14.2+"); exit(1) }
            let pk = Packetizer(host: host)
            let tap = SystemTap { L, R, t in pk.push(left: L, right: R, playTime: t + host.bufferNs + 12_000_000) }
            try tap.start()
            print("● mirroring system audio (delay \(Int(bufferMs)) ms). Play something!")
            dispatchMain()
        } else {
            guard !args.isEmpty else { print(usage); exit(1) }
            let urls = args.map { URL(fileURLWithPath: ($0 as NSString).expandingTildeInPath) }
            host.songsActive = true
            let p = Player(host: host, files: urls)
            let done = DispatchSemaphore(value: 0)
            p.onTrack = { print("▶︎ playing \(urls[$0].lastPathComponent)") }
            p.onError = { print("✗ \($0)") }
            p.onFinish = { print("■ finished"); done.signal() }
            p.start(at: 0); done.wait()
        }
    } catch { fail(error) }
case "join":
    guard let h = args.first else { print(usage); exit(1) }
    let eps = h.split(separator: ",").flatMap { UDPSocket.resolve(String($0), port: port) }
    do {
        let l = try Listener(candidates: eps, trimMs: opt("--trim-ms", 0))
        try l.start()
        print("◀︎ joining \(h)…")
        while true {
            sleep(2); let s = l.stats
            print(String(format: "  %@ via %@ · offset %.3f ms · RTT %.2f ms · speaker %.0f ms · packets %d · lost %d · late %d · slips %d · repaired %d · np '%@'",
                         s.connected ? "playing" : "waiting", s.link, s.offsetMs, s.rttMs, s.latencyMs, s.packets, s.lost, s.late, s.slips, s.repaired, s.nowPlaying))
        }
    } catch { fail(error) }
default:
    print(usage)
}
