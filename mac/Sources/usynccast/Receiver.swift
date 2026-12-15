import Foundation
import AVFoundation

/// Plays packets at the exact host-clock time written in them.
/// Samples live in a ring buffer addressed by *time* (sample index = (playTime - tRef) * 48k).
/// The audio callback asks "what sample belongs at the moment my buffer reaches the speaker?"
/// so every Mac reading the same timeline outputs the same sample at the same instant.
final class Receiver {
    private let cap = 1 << 18, mask = (1 << 18) - 1
    private let ringL: UnsafeMutablePointer<Float>, ringR: UnsafeMutablePointer<Float>
    private let lock = Lock()

    private var hasSession = false, session: UInt32 = 0
    private var tRef: Int64 = 0
    private var writeEnd: Int64 = 0
    private var readPos: Int64 = 0, readF: Double = 0, locked = false
    private var offsetNs: Int64 = 0, offsetValid = false     // hostTime = localTime + offsetNs
    private var trimNs: Int64
    private var latencyNs: Int64 = 0
    private var extraNs: Int64 = 0                            // known output delay of a Bluetooth speaker
    private var gainTarget: Float = 1, gainCur: Float = 1, channelMode = 0
    private var peakNow: Float = 0
    private var conceal = true
    private(set) var repaired = 0
    private var recent = [Int64]()
    private var ramp: (pos: Int64, l: [Float], r: [Float])?
    func setConceal(_ on: Bool) { lock.lock(); conceal = on; lock.unlock() }
    var peak: Float { lock.lock(); defer { lock.unlock() }; return peakNow }

    // Measured lead: how far ahead of "heard" time the output asks for audio. Packets must arrive before this.
    private var leadCur: Int64 = 0, leadPrev: Int64 = 0, leadRoll: UInt64 = 0
    var leadMs: Double { lock.lock(); defer { lock.unlock() }; return Double(max(leadCur, leadPrev)) / 1e6 }
    private(set) var slips = 0, jumps = 0, packets = 0, late = 0, lost = 0
    private let engine = AVAudioEngine()
    private var node: AVAudioSourceNode!

    init(trimMs: Double) {
        trimNs = Int64(trimMs * 1e6)
        ringL = .allocate(capacity: 1 << 18); ringR = .allocate(capacity: 1 << 18)
        ringL.initialize(repeating: 0, count: 1 << 18); ringR.initialize(repeating: 0, count: 1 << 18)
    }

    func start() throws {
        let fmt = AVAudioFormat(commonFormat: .pcmFormatFloat32, sampleRate: 48000, channels: 2, interleaved: false)!
        node = AVAudioSourceNode(format: fmt) { [unowned self] _, ts, frames, abl in
            self.render(ts, Int(frames), abl)
        }
        engine.attach(node)
        engine.connect(node, to: engine.mainMixerNode, format: fmt)
        try engine.start()
        refreshLatency()
        // Output device changed (AirPods connected, cable unplugged…): restart and re-read its latency.
        NotificationCenter.default.addObserver(forName: .AVAudioEngineConfigurationChange, object: engine, queue: .main) { [weak self] _ in
            try? self?.engine.start(); self?.refreshLatency()
        }
    }

    /// How long after we hand over a buffer it is actually heard, as reported by the output device itself
    /// (device latency + safety offset + stream latency). Includes Bluetooth latency when macOS knows it.
    func refreshLatency() {
        var ns = Int64(engine.outputNode.presentationLatency * 1e9)
        if let d = Receiver.deviceLatencyNs(), d > 0 { ns = d }
        lock.lock(); latencyNs = ns; lock.unlock()
    }

    static func deviceLatencyNs() -> Int64? {
        var dev = AudioObjectID(0); var size = UInt32(MemoryLayout<AudioObjectID>.size)
        var a = AudioObjectPropertyAddress(mSelector: kAudioHardwarePropertyDefaultOutputDevice, mScope: kAudioObjectPropertyScopeGlobal, mElement: kAudioObjectPropertyElementMain)
        guard AudioObjectGetPropertyData(AudioObjectID(kAudioObjectSystemObject), &a, 0, nil, &size, &dev) == 0, dev != 0 else { return nil }
        func u32(_ obj: AudioObjectID, _ sel: AudioObjectPropertySelector, _ scope: AudioObjectPropertyScope) -> UInt32 {
            var v = UInt32(0); var s = UInt32(4)
            var ad = AudioObjectPropertyAddress(mSelector: sel, mScope: scope, mElement: kAudioObjectPropertyElementMain)
            return AudioObjectGetPropertyData(obj, &ad, 0, nil, &s, &v) == 0 ? v : 0
        }
        var rate = Float64(0); var rs = UInt32(8)
        var ra = AudioObjectPropertyAddress(mSelector: kAudioDevicePropertyNominalSampleRate, mScope: kAudioObjectPropertyScopeGlobal, mElement: kAudioObjectPropertyElementMain)
        guard AudioObjectGetPropertyData(dev, &ra, 0, nil, &rs, &rate) == 0, rate > 0 else { return nil }
        var frames = u32(dev, kAudioDevicePropertyLatency, kAudioObjectPropertyScopeOutput) + u32(dev, kAudioDevicePropertySafetyOffset, kAudioObjectPropertyScopeOutput)
        var streams = [AudioObjectID](repeating: 0, count: 8); var ss = UInt32(8 * MemoryLayout<AudioObjectID>.size)
        var sa = AudioObjectPropertyAddress(mSelector: kAudioDevicePropertyStreams, mScope: kAudioObjectPropertyScopeOutput, mElement: kAudioObjectPropertyElementMain)
        if AudioObjectGetPropertyData(dev, &sa, 0, nil, &ss, &streams) == 0, ss >= 4 {
            frames += u32(streams[0], kAudioStreamPropertyLatency, kAudioObjectPropertyScopeGlobal)
        }
        return Int64(Double(frames) / rate * 1e9)
    }

    func stop() { engine.stop() }
    var trimMs: Double { lock.lock(); defer { lock.unlock() }; return Double(trimNs) / 1e6 }
    func setTrim(_ ms: Double) { lock.lock(); trimNs = Int64(ms * 1e6); lock.unlock() }
    func addTrim(_ ms: Double) -> Double { lock.lock(); trimNs += Int64(ms * 1e6); let v = Double(trimNs) / 1e6; lock.unlock(); return v }

    var outputLatencyMs: Double { lock.lock(); defer { lock.unlock() }; return Double(latencyNs) / 1e6 }

    /// Volume / mute / channel / Bluetooth delay, sent by the host (or set locally for this Mac).
    func setControl(volume: Int, mute: Bool, channel: Int, extraMs: Int) {
        lock.lock()
        gainTarget = mute ? 0 : Float(max(0, min(100, volume))) / 100
        channelMode = channel; extraNs = Int64(extraMs) * 1_000_000
        lock.unlock()
    }

    func setOffset(_ ns: Int64) { lock.lock(); offsetNs = ns; offsetValid = true; lock.unlock() }
    func offsetNow() -> Int64 { lock.lock(); defer { lock.unlock() }; return offsetNs }

    // MARK: network side
    private func remember(_ pos: Int64) { recent.append(pos); if recent.count > 64 { recent.removeFirst() } }
    private func findRecent(_ pos: Int64) -> Int64? { recent.first { abs($0 - pos) <= 2 } }

    /// Writes `frames` samples (16- or 24-bit little endian) into the ring at `pos`. Lock held.
    private func place(_ pos: Int64, _ frames: Int, _ p: UnsafeRawBufferPointer, _ base: Int, _ is24: Bool) {
        let bpf = is24 ? 6 : 4
        for i in 0..<frames {
            let o = base + i * bpf
            guard o + bpf <= p.count else { break }
            let l: Float, rr: Float
            if is24 {
                let a = Int32(p[o]) | Int32(p[o + 1]) << 8 | Int32(Int8(bitPattern: p[o + 2])) << 16
                let b = Int32(p[o + 3]) | Int32(p[o + 4]) << 8 | Int32(Int8(bitPattern: p[o + 5])) << 16
                l = Float(a) / 8388608; rr = Float(b) / 8388608
            } else {
                l = Float(Int16(littleEndian: p.loadUnaligned(fromByteOffset: o, as: Int16.self))) / 32768
                rr = Float(Int16(littleEndian: p.loadUnaligned(fromByteOffset: o + 2, as: Int16.self))) / 32768
            }
            let idx = Int(pos + Int64(i)) & mask
            ringL[idx] = l; ringR[idx] = rr
        }
    }

    func ingest(session s: UInt32, playTime: UInt64, frames: Int, bytes: [UInt8], is24: Bool = false) {
        lock.lock(); defer { lock.unlock() }
        if !hasSession || s != session {      // new stream: start a fresh timeline
            hasSession = true; session = s; tRef = Int64(playTime); writeEnd = 0; readPos = 0; readF = 0; locked = false
            recent.removeAll(); ramp = nil
            ringL.update(repeating: 0, count: cap); ringR.update(repeating: 0, count: cap)
        }
        packets += 1
        var pos = Int64((Double(Int64(playTime) - tRef) * 48000.0 / 1e9).rounded())
        if abs(pos - writeEnd) <= 2 { pos = writeEnd }          // keep contiguous audio gapless
        if pos < 0 || pos < writeEnd - Int64(cap / 2) { return }
        if locked && pos + Int64(frames) < readPos { late += 1; return }   // too late to play
        var concealed = false
        if pos > writeEnd {                                     // a packet (or more) never came
            let gapStart = writeEnd, gap = pos - writeEnd
            if writeEnd > 0 { lost += max(1, Int(gap / Int64(frames))) }
            if conceal && gapStart > 0 && gap <= 2400 && gapStart - gap >= 0 {
                // Play the sound just before the hole backwards, fading to silence, instead of a hard cut (which clicks).
                for i in 0..<Int(gap) {
                    let gain = 1 - Float(i + 1) / Float(gap)
                    let src = Int(gapStart - 1 - Int64(i)) & mask, dst = Int(gapStart + Int64(i)) & mask
                    ringL[dst] = ringL[src] * gain; ringR[dst] = ringR[src] * gain
                }
                concealed = true
            } else {
                var g = max(writeEnd, pos - Int64(cap))          // never leave stale audio in the gap
                while g < pos { ringL[Int(g) & mask] = 0; ringR[Int(g) & mask] = 0; g += 1 }
            }
        }
        bytes.withUnsafeBytes { place(pos, frames, $0, Wire.audioHeader, is24) }
        if concealed {                                          // fade the new sound in so the join does not click
            let n = min(32, frames)
            var bl = [Float](), br = [Float]()
            for i in 0..<n {
                let idx = Int(pos + Int64(i)) & mask
                bl.append(ringL[idx]); br.append(ringR[idx])
                let f = Float(i + 1) / Float(n)
                ringL[idx] *= f; ringR[idx] *= f
            }
            ramp = (pos, bl, br)
        }
        remember(pos)
        writeEnd = max(writeEnd, pos + Int64(frames))
    }

    /// One repair packet per group of four: if exactly one of the four is missing, rebuild it from the repair and the other three.
    func ingestParity(session s: UInt32, firstPlay: UInt64, frames: Int, count K: Int, is24: Bool, payload: [UInt8]) {
        let bpf = is24 ? 6 : 4, plen = frames * bpf
        guard frames > 0, K >= 2, K <= 8, payload.count >= plen else { return }
        lock.lock(); defer { lock.unlock() }
        guard hasSession, s == session else { return }
        var pos = [Int64](repeating: 0, count: K)
        var missing = -1, nMissing = 0
        for k in 0..<K {
            let t = Double(Int64(firstPlay) - tRef) + Double(k * frames) * 1e9 / 48000.0
            let want = Int64((t * 48000.0 / 1e9).rounded())
            if let have = findRecent(want) { pos[k] = have } else { nMissing += 1; missing = k; pos[k] = want }
        }
        guard nMissing == 1 else { return }
        let mp = pos[missing]
        if mp < 0 || mp < writeEnd - Int64(cap / 2) { return }
        if locked && mp + Int64(frames) < readPos { return }     // too late to be worth rebuilding
        var rec = Array(payload[0..<plen])
        for k in 0..<K where k != missing {
            for i in 0..<frames {
                let p = pos[k] + Int64(i), idx = Int(p) & mask
                var vl = ringL[idx], vr = ringR[idx]
                if let rp = ramp, p >= rp.pos, p < rp.pos + Int64(rp.l.count) { vl = rp.l[Int(p - rp.pos)]; vr = rp.r[Int(p - rp.pos)] }   // undo the fade-in
                if is24 {
                    let a = Int32((vl * 8388608).rounded()), b = Int32((vr * 8388608).rounded())
                    rec[i * 6] ^= UInt8(truncatingIfNeeded: a); rec[i * 6 + 1] ^= UInt8(truncatingIfNeeded: a >> 8); rec[i * 6 + 2] ^= UInt8(truncatingIfNeeded: a >> 16)
                    rec[i * 6 + 3] ^= UInt8(truncatingIfNeeded: b); rec[i * 6 + 4] ^= UInt8(truncatingIfNeeded: b >> 8); rec[i * 6 + 5] ^= UInt8(truncatingIfNeeded: b >> 16)
                } else {
                    let a = Int16(max(-32768, min(32767, (vl * 32768).rounded()))), b = Int16(max(-32768, min(32767, (vr * 32768).rounded())))
                    let ua = UInt16(bitPattern: a), ub = UInt16(bitPattern: b)
                    rec[i * 4] ^= UInt8(ua & 0xFF); rec[i * 4 + 1] ^= UInt8(ua >> 8); rec[i * 4 + 2] ^= UInt8(ub & 0xFF); rec[i * 4 + 3] ^= UInt8(ub >> 8)
                }
            }
        }
        let counted = mp + Int64(frames) <= writeEnd
        rec.withUnsafeBytes { place(mp, frames, $0, 0, is24) }
        if let rp = ramp, rp.pos == mp + Int64(frames) {         // the sound after it had been faded in; put it back
            for i in 0..<rp.l.count { let idx = Int(rp.pos + Int64(i)) & mask; ringL[idx] = rp.l[i]; ringR[idx] = rp.r[i] }
            ramp = nil
        }
        remember(mp)
        writeEnd = max(writeEnd, mp + Int64(frames))
        if counted && lost > 0 { lost -= 1 }
        repaired += 1
    }

    // MARK: audio thread
    private func render(_ ts: UnsafePointer<AudioTimeStamp>, _ n: Int, _ abl: UnsafeMutablePointer<AudioBufferList>) -> OSStatus {
        let list = UnsafeMutableAudioBufferListPointer(abl)
        guard list.count >= 2, let l = list[0].mData?.assumingMemoryBound(to: Float.self),
              let r = list[1].mData?.assumingMemoryBound(to: Float.self) else { return noErr }
        let hostValid = ts.pointee.mFlags.contains(.hostTimeValid)
        let localOut = Int64(hostValid ? Clock.ticksToNs(ts.pointee.mHostTime) : Clock.nowNs())

        lock.lock()
        let nowNs = Clock.nowNs()
        let lead = localOut + latencyNs + extraNs - trimNs - Int64(nowNs)
        leadCur = max(leadCur, lead)
        if nowNs - leadRoll > 3_000_000_000 { leadPrev = leadCur; leadCur = 0; leadRoll = nowNs }
        guard hasSession, offsetValid else { lock.unlock(); l.update(repeating: 0, count: n); r.update(repeating: 0, count: n); return noErr }
        // Time the first frame of this buffer is actually heard, expressed in the host's clock.
        let heardHost = localOut + latencyNs + extraNs - trimNs + offsetNs   // + trim = this speaker plays later
        let desired = (Double(heardHost - tRef) * 48000.0 / 1e9)
        if !locked { readF = desired.rounded(); locked = true }
        let err = desired - readF
        var rate = 1.0
        if abs(err) > 960 { readF = desired.rounded(); jumps += 1 }          // >20 ms off: re-lock
        else if abs(err) >= 8 {                                              // drift: play a hair faster or slower (max 0.2%), never skip samples
            rate = 1 + max(-0.002, min(0.002, err / 48000)); slips += 1
        }
        let lo = writeEnd - Int64(cap)
        @inline(__always) func at(_ p: Int64) -> (Float, Float) {
            (p >= 0 && p < writeEnd && p >= lo) ? (ringL[Int(p) & mask], ringR[Int(p) & mask]) : (0, 0)
        }
        for i in 0..<n {
            let pf = readF + Double(i) * rate
            let p0 = Int64(pf.rounded(.down)); let f = Float(pf - Double(p0))
            let a = at(p0)
            if f == 0 { l[i] = a.0; r[i] = a.1 } else { let b = at(p0 + 1); l[i] = a.0 + (b.0 - a.0) * f; r[i] = a.1 + (b.1 - a.1) * f }
        }
        readF += Double(n) * rate
        readPos = Int64(readF)
        // Per-speaker channel choice + volume (ramped across the buffer so changes never click).
        if channelMode != 0 {
            for i in 0..<n {
                let a = l[i], b = r[i]
                let v: Float = channelMode == 1 ? a : channelMode == 2 ? b : (a + b) * 0.5
                l[i] = v; r[i] = v
            }
        }
        let g0 = gainCur, g1 = gainTarget
        var pk: Float = 0
        for i in 0..<n {
            let g = g0 + (g1 - g0) * Float(i + 1) / Float(n)
            l[i] *= g; r[i] *= g
            pk = max(pk, abs(l[i]), abs(r[i]))
        }
        gainCur = g1; peakNow = max(pk, peakNow * 0.9)
        lock.unlock()
        return noErr
    }
}
