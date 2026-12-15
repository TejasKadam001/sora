<p align="center"><img src="docs/logo.png" width="96" alt="Sora"></p>
<h1 align="center">Sora</h1>
<p align="center"><b>One sound, every speaker.</b><br>Play the same audio in sync on your Mac, Windows PC and Android phones. Free to listen on every device.</p>

<p align="center">
<a href="https://github.com/TejasKadam001/sora/releases/latest/download/Sora-Mac.zip">Download for Mac</a> ·
<a href="https://github.com/TejasKadam001/sora/releases/latest/download/Sora-Windows.exe">Download for Windows</a> ·
<a href="https://github.com/TejasKadam001/sora/releases/latest/download/Sora-Android.apk">Download for Android</a>
</p>

---

## Downloads

| Platform | File | Size | Role | Link |
|---|---|---|---|---|
| macOS | `Sora-Mac.zip` | 1.4 MB | Host and listener | [Latest](https://github.com/TejasKadam001/sora/releases/latest/download/Sora-Mac.zip) |
| Windows 10 / 11 | `Sora-Windows.exe` | 3.8 MB | Listener and host, no installer | [Latest](https://github.com/TejasKadam001/sora/releases/latest/download/Sora-Windows.exe) |
| Android | `Sora-Android.apk` | 1.8 MB | Listener and host | [Latest](https://github.com/TejasKadam001/sora/releases/latest/download/Sora-Android.apk) |

All versions are listed on the [Releases page](https://github.com/TejasKadam001/sora/releases). The same files are also kept in [`dist/`](dist).

> **Status:** the Mac app and the shared core are tested. The Windows `.exe` and Android `.apk` build and package, but have **not yet been run on real devices**. Please open an issue if something does not work.

## Screenshots

The Mac app (narrow window). Windows and Android use the same design.

| Play | Speakers | Listen | Settings |
|---|---|---|---|
| <img src="docs/screenshots/sora-play.png" width="200"> | <img src="docs/screenshots/sora-speakers.png" width="200"> | <img src="docs/screenshots/sora-listen.png" width="200"> | <img src="docs/screenshots/sora-settings.png" width="200"> |

## Why it stays in sync

- **Time is stamped at the source.** Every packet carries the exact host-clock instant it must be heard. Each device waits for that instant, so all of them play together.
- **No microphone, no calibration.** Timing comes from timestamps only.
- **Clocks are compared continuously.** Each listener measures the round trip to the host and corrects for its own clock offset.
- **Adaptive buffer.** It grows on a rough network and shrinks when the network calms. You can also choose Lowest, Safe or Extra safe.
- **Lost packets are rebuilt.** One repair packet follows every four. If a packet cannot be rebuilt, a short fade covers the gap.
- **One room, one quality.** If a speaker only supports 16-bit, the whole room steps down together and steps back up when it leaves.
- **Wi-Fi and cable.** Both links are probed all the time and it moves to the better one by itself.

### Packet header

Every audio packet starts with a 20-byte header, then the samples.

| Field | Size | Meaning |
|---|---|---|
| magic | 4 bytes | Marks the bytes as a Sora packet |
| type | 1 byte | Audio, clock sync, repair, status or hello |
| flags | 1 byte | Bit 0 is set for 24-bit samples |
| frames | 2 bytes | Sample frames in this packet |
| session | 4 bytes | Which stream this belongs to |
| play time | 8 bytes | The nanosecond the audio must be heard |

## Features

- Host from a Mac (play files, mirror system sound, mirror one app, line-in, web-link songs). Windows and Android can host too.
- Listen on Mac, Windows 10/11 and Android.
- Private by code: a 4-digit join code, with a QR / `usc://` link. Turn the code off for an open room.
- Zones: up to three rooms, each playing songs or live audio (Mac host).
- Per-speaker volume, mute, left / right / mono channel, offset and Bluetooth delay, saved per speaker.
- Sync health score (0-100) per speaker.
- 16-bit or 24-bit audio, chosen automatically from what every speaker supports.
- Auto-reconnect, auto-start at login (Mac, Windows), Mac menu-bar mini player and hotkeys, Windows tray icon.
- Windows full-screen dashboard (F11).

## Install

**Mac.** Unzip, drag Sora to Applications and open it. The app is not signed, so if macOS warns, right-click it and choose Open. Allow audio capture when asked.

**Windows.** Run `Sora-Windows.exe`. There is no installer. If SmartScreen warns, choose More info, then Run anyway. Allow Private networks when Windows asks about network access.

**Android.** Open `Sora-Android.apk` on the phone and allow installs from your browser when asked.

## Use it

1. On the host, open Sora and press **Start sharing**.
2. On every other device, open Sora and tap the host in the list (found automatically). If it is not found, type the host's address and the 4-digit code.
3. If one speaker (for example Bluetooth) is slightly off, adjust its offset.

Uninstall: Mac, run `mac/uninstall-universal-synccast.sh`. Windows, delete the exe. Android, uninstall normally.

## Build from source

| Folder | What | Build |
|---|---|---|
| [`mac/`](mac) | Swift app, host and listener | `cd mac && ./make-app.sh` |
| [`core/`](core) | Shared C++ (clock sync, receiver) used by Windows and Android | `core/test_selftest.cpp` is the loopback self-test |
| [`windows/`](windows) | Win32 + WASAPI | `cd windows && ./build.sh` (needs `brew install mingw-w64` on a Mac) |
| [`android/`](android) | Java + AAudio through JNI | `cd android && ./gradlew assembleRelease` |
| [`dist/`](dist) | Ready-made builds | |

Only documented operating-system APIs are used and nothing system-level is touched:

- **Windows:** WASAPI IAudioClient3 low-latency shared mode, MMCSS "Pro Audio" thread priority, optional exclusive mode that is released on Leave or close.
- **Android:** AAudio low-latency and exclusive, Wi-Fi low-latency lock, foreground service.
- **Mac:** device latency from Core Audio, process-tap mirroring.

## Known limits

- A Windows or Android host plays on its own speaker instantly, because there is no driver to delay it. Keep its volume low, or listen on the other speakers.
- Zones, line-in and link songs exist only on the Mac host.
- There is no QR picture on Windows.
- Bluetooth speakers add their own delay. A wired or built-in speaker lines up more tightly.

## Contributing

Issues and pull requests are welcome. If you test on Windows or Android hardware, please say which device and OS version you used.
