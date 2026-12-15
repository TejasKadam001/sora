import Foundation
import CoreAudio
import AudioToolbox
import AVFoundation

/// Mirror mode, Airfoil-style, with NO virtual driver: a Core Audio process tap grabs every app's audio
/// AND mutes it on this Mac's speakers. SyncCast then plays that audio here through the same delayed
/// path as the friend's Mac — so both Macs are heard at the same instant (no echo).
@available(macOS 14.2, *)
final class SystemTap {
    private var tapID = AudioObjectID(kAudioObjectUnknown)
    private var aggID = AudioObjectID(kAudioObjectUnknown)
    private var procID: AudioDeviceIOProcID?
    private let queue = DispatchQueue(label: "synccast.tap", qos: .userInteractive)
    private let onAudio: ([Float], [Float], UInt64) -> Void      // 48 kHz stereo + capture time (ns)
    private var inFormat: AVAudioFormat!
    private var converter: AVAudioConverter?
    private let outFormat = AVAudioFormat(commonFormat: .pcmFormatFloat32, sampleRate: 48000, channels: 2, interleaved: false)!
    private(set) var peak: Float = 0                               // to show whether we're hearing anything
    var onlyPids: [pid_t] = []                                     // empty = every app; otherwise only these apps

    init(onAudio: @escaping ([Float], [Float], UInt64) -> Void) { self.onAudio = onAudio }

    private func check(_ s: OSStatus, _ what: String) throws {
        guard s == noErr else { throw NSError(domain: "synccast", code: Int(s), userInfo: [NSLocalizedDescriptionKey: "System audio capture failed (\(what), \(s))."]) }
    }

    func start() throws {
        // Exclude SyncCast itself: we must not capture (or mute) our own delayed playback.
        var pid = getpid(); var own = AudioObjectID(kAudioObjectUnknown)
        var size = UInt32(MemoryLayout<AudioObjectID>.size)
        var a = AudioObjectPropertyAddress(mSelector: kAudioHardwarePropertyTranslatePIDToProcessObject, mScope: kAudioObjectPropertyScopeGlobal, mElement: kAudioObjectPropertyElementMain)
        AudioObjectGetPropertyData(AudioObjectID(kAudioObjectSystemObject), &a, UInt32(MemoryLayout<pid_t>.size), &pid, &size, &own)

        let desc: CATapDescription
        if onlyPids.isEmpty {
            desc = CATapDescription(stereoGlobalTapButExcludeProcesses: own == kAudioObjectUnknown ? [] : [own])
        } else {
            let objs = onlyPids.compactMap { SystemTap.processObject($0) }
            guard !objs.isEmpty else {
                throw NSError(domain: "synccast", code: 12, userInfo: [NSLocalizedDescriptionKey: "That app is not playing audio yet. Start playing in it, then try again."])
            }
            desc = CATapDescription(stereoMixdownOfProcesses: objs)
        }
        desc.uuid = UUID()
        desc.name = "SyncCast"
        desc.isPrivate = true
        desc.muteBehavior = .mutedWhenTapped          // original sound returns automatically if SyncCast stops/crashes
        try check(AudioHardwareCreateProcessTap(desc, &tapID), "tap")

        var asbd = AudioStreamBasicDescription(); var asz = UInt32(MemoryLayout<AudioStreamBasicDescription>.size)
        var fa = AudioObjectPropertyAddress(mSelector: kAudioTapPropertyFormat, mScope: kAudioObjectPropertyScopeGlobal, mElement: kAudioObjectPropertyElementMain)
        try check(AudioObjectGetPropertyData(tapID, &fa, 0, nil, &asz, &asbd), "format")
        guard let f = AVAudioFormat(streamDescription: &asbd), f.commonFormat == .pcmFormatFloat32 else { throw NSError(domain: "synccast", code: 9, userInfo: [NSLocalizedDescriptionKey: "Unexpected system audio format."]) }
        inFormat = f
        if f.sampleRate != 48000 {
            let mid = AVAudioFormat(commonFormat: .pcmFormatFloat32, sampleRate: f.sampleRate, channels: 2, interleaved: false)!
            converter = AVAudioConverter(from: mid, to: outFormat)
        }

        let outUID = try SystemTap.defaultOutputUID()
        let dict: [String: Any] = [
            kAudioAggregateDeviceNameKey: "SyncCast Tap",
            kAudioAggregateDeviceUIDKey: UUID().uuidString,
            kAudioAggregateDeviceMainSubDeviceKey: outUID,
            kAudioAggregateDeviceIsPrivateKey: true,
            kAudioAggregateDeviceIsStackedKey: false,
            kAudioAggregateDeviceTapAutoStartKey: true,
            kAudioAggregateDeviceSubDeviceListKey: [[kAudioSubDeviceUIDKey: outUID]],
            kAudioAggregateDeviceTapListKey: [[kAudioSubTapDriftCompensationKey: true, kAudioSubTapUIDKey: desc.uuid.uuidString]],
        ]
        try check(AudioHardwareCreateAggregateDevice(dict as CFDictionary, &aggID), "aggregate")
        try check(AudioDeviceCreateIOProcIDWithBlock(&procID, aggID, queue) { [weak self] _, inData, inTime, _, _ in
            self?.handle(inData, inTime)
        }, "ioproc")
        try check(AudioDeviceStart(aggID, procID), "start")
    }

    func stop() {
        if let p = procID { AudioDeviceStop(aggID, p); AudioDeviceDestroyIOProcID(aggID, p); procID = nil }
        if aggID != kAudioObjectUnknown { AudioHardwareDestroyAggregateDevice(aggID); aggID = kAudioObjectUnknown }
        if tapID != kAudioObjectUnknown { AudioHardwareDestroyProcessTap(tapID); tapID = kAudioObjectUnknown }
    }

    private func handle(_ inData: UnsafePointer<AudioBufferList>, _ inTime: UnsafePointer<AudioTimeStamp>) {
        let abl = UnsafeMutableAudioBufferListPointer(UnsafeMutablePointer(mutating: inData))
        let ch = Int(inFormat.channelCount), inter = inFormat.isInterleaved
        let need = inter ? 1 : ch
        guard abl.count >= need, ch > 0 else { return }
        let bufs = Array(abl.suffix(need))                           // the tap's buffers come last
        guard let d0 = bufs[0].mData else { return }
        let frames = Int(bufs[0].mDataByteSize) / (inter ? 4 * ch : 4)
        guard frames > 0 else { return }
        let t = inTime.pointee.mFlags.contains(.hostTimeValid) ? Clock.ticksToNs(inTime.pointee.mHostTime) : Clock.nowNs()

        var L = [Float](repeating: 0, count: frames), R = L
        if inter {
            let p = d0.assumingMemoryBound(to: Float.self)
            for i in 0..<frames { L[i] = p[i * ch]; R[i] = p[i * ch + (ch > 1 ? 1 : 0)] }
        } else {
            let p = d0.assumingMemoryBound(to: Float.self)
            let q = (ch > 1 ? bufs[1].mData : bufs[0].mData)?.assumingMemoryBound(to: Float.self) ?? p
            for i in 0..<frames { L[i] = p[i]; R[i] = q[i] }
        }
        var pk: Float = 0; for i in stride(from: 0, to: frames, by: 16) { pk = max(pk, abs(L[i])) }; peak = pk

        guard let conv = converter else { onAudio(L, R, t); return }
        let mid = conv.inputFormat
        let ib = AVAudioPCMBuffer(pcmFormat: mid, frameCapacity: AVAudioFrameCount(frames))!
        ib.frameLength = AVAudioFrameCount(frames)
        L.withUnsafeBufferPointer { ib.floatChannelData![0].update(from: $0.baseAddress!, count: frames) }
        R.withUnsafeBufferPointer { ib.floatChannelData![1].update(from: $0.baseAddress!, count: frames) }
        let ob = AVAudioPCMBuffer(pcmFormat: outFormat, frameCapacity: AVAudioFrameCount(Double(frames) * 48000 / mid.sampleRate) + 64)!
        var fed = false
        conv.convert(to: ob, error: nil) { _, st in
            if fed { st.pointee = .noDataNow; return nil }
            fed = true; st.pointee = .haveData; return ib
        }
        let n = Int(ob.frameLength)
        if n > 0 { onAudio(Array(UnsafeBufferPointer(start: ob.floatChannelData![0], count: n)), Array(UnsafeBufferPointer(start: ob.floatChannelData![1], count: n)), t) }
    }

    static func processObject(_ pid: pid_t) -> AudioObjectID? {
        var p = pid; var obj = AudioObjectID(kAudioObjectUnknown); var size = UInt32(MemoryLayout<AudioObjectID>.size)
        var a = AudioObjectPropertyAddress(mSelector: kAudioHardwarePropertyTranslatePIDToProcessObject, mScope: kAudioObjectPropertyScopeGlobal, mElement: kAudioObjectPropertyElementMain)
        let st = AudioObjectGetPropertyData(AudioObjectID(kAudioObjectSystemObject), &a, UInt32(MemoryLayout<pid_t>.size), &p, &size, &obj)
        return st == noErr && obj != kAudioObjectUnknown ? obj : nil
    }

    static func defaultOutputUID() throws -> String {
        var dev = AudioObjectID(0); var size = UInt32(MemoryLayout<AudioObjectID>.size)
        var a = AudioObjectPropertyAddress(mSelector: kAudioHardwarePropertyDefaultOutputDevice, mScope: kAudioObjectPropertyScopeGlobal, mElement: kAudioObjectPropertyElementMain)
        guard AudioObjectGetPropertyData(AudioObjectID(kAudioObjectSystemObject), &a, 0, nil, &size, &dev) == noErr else { throw NSError(domain: "synccast", code: 10, userInfo: [NSLocalizedDescriptionKey: "No output device."]) }
        var uid: Unmanaged<CFString>?; var usz = UInt32(MemoryLayout<Unmanaged<CFString>?>.size)
        var ua = AudioObjectPropertyAddress(mSelector: kAudioDevicePropertyDeviceUID, mScope: kAudioObjectPropertyScopeGlobal, mElement: kAudioObjectPropertyElementMain)
        guard AudioObjectGetPropertyData(dev, &ua, 0, nil, &usz, &uid) == noErr, let u = uid else { throw NSError(domain: "synccast", code: 11, userInfo: [NSLocalizedDescriptionKey: "No output device ID."]) }
        return u.takeRetainedValue() as String
    }
}
