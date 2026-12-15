import Foundation
import AVFoundation

/// Line-in: sends whatever comes into this Mac's selected audio input (a cable from a turntable, a mixer,
/// a USB interface) to the speakers, delayed together with everything else. This is a plain audio input,
/// not a microphone calibration: nothing is analysed, recorded or saved.
final class LineIn {
    private let engine = AVAudioEngine()
    private let onAudio: ([Float], [Float], UInt64) -> Void
    private(set) var peak: Float = 0
    init(onAudio: @escaping ([Float], [Float], UInt64) -> Void) { self.onAudio = onAudio }

    func start() throws {
        let input = engine.inputNode
        let fmt = input.outputFormat(forBus: 0)
        guard fmt.sampleRate > 0, fmt.channelCount > 0 else {
            throw NSError(domain: "synccast", code: 20, userInfo: [NSLocalizedDescriptionKey: "No audio input found. Plug in a line-in device or allow audio input in Privacy & Security."])
        }
        let out = AVAudioFormat(commonFormat: .pcmFormatFloat32, sampleRate: 48000, channels: 2, interleaved: false)!
        guard let conv = AVAudioConverter(from: fmt, to: out) else {
            throw NSError(domain: "synccast", code: 21, userInfo: [NSLocalizedDescriptionKey: "Unsupported input format."])
        }
        input.installTap(onBus: 0, bufferSize: 480, format: fmt) { [weak self] buf, when in
            guard let self else { return }
            let t = when.isHostTimeValid ? Clock.ticksToNs(when.hostTime) : Clock.nowNs()
            let cap = AVAudioFrameCount(Double(buf.frameLength) * 48000 / fmt.sampleRate) + 64
            guard let ob = AVAudioPCMBuffer(pcmFormat: out, frameCapacity: cap) else { return }
            var fed = false
            conv.convert(to: ob, error: nil) { _, st in
                if fed { st.pointee = .noDataNow; return nil }
                fed = true; st.pointee = .haveData; return buf
            }
            let n = Int(ob.frameLength)
            guard n > 0, let c = ob.floatChannelData else { return }
            let L = Array(UnsafeBufferPointer(start: c[0], count: n)), R = Array(UnsafeBufferPointer(start: c[1], count: n))
            var pk: Float = 0; for i in stride(from: 0, to: n, by: 8) { pk = max(pk, abs(L[i])) }; self.peak = pk
            self.onAudio(L, R, t)
        }
        try engine.start()
    }
    func stop() { engine.inputNode.removeTap(onBus: 0); engine.stop() }
}
