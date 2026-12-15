import Foundation
import AVFoundation

/// Mode A (perfect sync): the app itself plays the songs, so BOTH Macs delay by the same amount.
/// The next song is decoded in the background while the current one plays, so tracks are gapless.
final class Player {
    private let host: Host
    private let files: [URL]
    private var stopFlag = false, skipFlag = false
    var onTrack: ((Int) -> Void)?
    var onFinish: (() -> Void)?
    var onError: ((String) -> Void)?

    init(host: Host, files: [URL]) { self.host = host; self.files = files }

    func start(at index: Int) { Thread.detachNewThread { [self] in run(from: index) } }
    func stop() { stopFlag = true }
    func next() { skipFlag = true }

    final class Job { var result: (l: [Float], r: [Float])?; let group = DispatchGroup() }

    private func prefetch(_ url: URL) -> Job {
        let j = Job(); j.group.enter()
        DispatchQueue.global(qos: .userInitiated).async { j.result = try? Player.decode(url); j.group.leave() }
        return j
    }

    private func run(from start: Int) {
        let n = host.packetFrames
        let step = UInt64(n) * 1_000_000_000 / UInt64(Wire.sampleRate)
        var cursor: UInt64 = 0                 // play time of the next packet (keeps tracks gapless)
        var job: Job? = start < files.count ? prefetch(files[start]) : nil
        var i = start
        while i < files.count && !stopFlag {
            let current = job!
            current.group.wait()
            job = i + 1 < files.count ? prefetch(files[i + 1]) : nil
            guard let (L, R) = current.result else { onError?("Can't read \(files[i].lastPathComponent)"); i += 1; continue }
            let now = Clock.nowNs()
            if cursor < now + 100_000_000 { cursor = now + host.bufferNs + 100_000_000 }
            skipFlag = false
            onTrack?(i)
            var k = 0
            while k < L.count && !stopFlag && !skipFlag {
                let end = min(k + n, L.count)
                var l = Array(L[k..<end]), r = Array(R[k..<end])
                if l.count < n { l += [Float](repeating: 0, count: n - l.count); r += [Float](repeating: 0, count: n - r.count) }
                Clock.sleep(until: cursor - host.bufferNs)      // send exactly bufferMs ahead of play time
                host.send(left: l[...], right: r[...], playTime: cursor, source: 0)
                cursor += step; k += n
            }
            i += 1
        }
        if !stopFlag { Clock.sleep(until: cursor); onFinish?() }
    }

    static func decode(_ url: URL) throws -> (l: [Float], r: [Float]) {
        let file = try AVAudioFile(forReading: url)
        let out = AVAudioFormat(commonFormat: .pcmFormatFloat32, sampleRate: 48000, channels: 2, interleaved: false)!
        guard let conv = AVAudioConverter(from: file.processingFormat, to: out) else {
            throw NSError(domain: "synccast", code: 3, userInfo: [NSLocalizedDescriptionKey: "unsupported format: \(url.lastPathComponent)"])
        }
        var L = [Float](), R = [Float]()
        let ob = AVAudioPCMBuffer(pcmFormat: out, frameCapacity: 16384)!
        var done = false
        while true {
            var err: NSError?
            let st = conv.convert(to: ob, error: &err) { n, status in
                if done { status.pointee = .endOfStream; return nil }
                let b = AVAudioPCMBuffer(pcmFormat: file.processingFormat, frameCapacity: n)!
                do { try file.read(into: b, frameCount: n) } catch { done = true; status.pointee = .endOfStream; return nil }
                if b.frameLength == 0 { done = true; status.pointee = .endOfStream; return nil }
                status.pointee = .haveData; return b
            }
            if let c = ob.floatChannelData, ob.frameLength > 0 {
                L += UnsafeBufferPointer(start: c[0], count: Int(ob.frameLength))
                R += UnsafeBufferPointer(start: c[1], count: Int(ob.frameLength))
            }
            if st == .endOfStream || st == .error || ob.frameLength == 0 { break }
        }
        return (L, R)
    }
}
