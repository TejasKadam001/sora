import Foundation
import Carbon.HIToolbox

/// Global volume keys that work while another app is in front: Control+Option+Up / Down / M (mute).
/// Uses the documented Carbon hot-key API (no accessibility permission needed).
final class Hotkeys {
    static var onUp: (() -> Void)?, onDown: (() -> Void)?, onMute: (() -> Void)?
    private static var refs = [EventHotKeyRef?]()

    static func install() {
        var spec = EventTypeSpec(eventClass: OSType(kEventClassKeyboard), eventKind: UInt32(kEventHotKeyPressed))
        InstallEventHandler(GetApplicationEventTarget(), { _, ev, _ in
            var id = EventHotKeyID()
            GetEventParameter(ev, EventParamName(kEventParamDirectObject), EventParamType(typeEventHotKeyID), nil, MemoryLayout<EventHotKeyID>.size, nil, &id)
            DispatchQueue.main.async { switch id.id { case 1: Hotkeys.onUp?(); case 2: Hotkeys.onDown?(); default: Hotkeys.onMute?() } }
            return noErr
        }, 1, &spec, nil, nil)
        let mods = UInt32(controlKey | optionKey)
        for (i, key) in [kVK_UpArrow, kVK_DownArrow, kVK_ANSI_M].enumerated() {
            var ref: EventHotKeyRef?
            RegisterEventHotKey(UInt32(key), mods, EventHotKeyID(signature: OSType(0x55534331), id: UInt32(i + 1)), GetApplicationEventTarget(), 0, &ref)
            refs.append(ref)
        }
    }
}
