import Foundation

/// Test clicks for checking sync by ear (no microphone).
enum Clicks {
    static func burst(rate: Double) -> [Float] {          // 10 ms Hann-windowed 2.5 kHz tone
        let n = Int(rate * 0.010)
        return (0..<n).map { i in
            let w = 0.5 - 0.5 * cos(2 * Double.pi * Double(i) / Double(n - 1))
            return Float(0.9 * w * sin(2 * Double.pi * 2500 * Double(i) / rate))
        }
    }
    /// One click, sent as 5 ms packets, heard on every Mac at host-time `t`.
    static func send(_ host: Host, at t: UInt64) {
        let click = burst(rate: 48000)
        let n = Wire.packetFrames
        var i = 0
        while i < click.count {
            let end = min(i + n, click.count)
            var piece = Array(click[i..<end]); if piece.count < n { piece += [Float](repeating: 0, count: n - piece.count) }
            host.send(left: piece[...], right: piece[...], playTime: t + UInt64(i) * 1_000_000_000 / 48000)
            i += n
        }
    }
}
