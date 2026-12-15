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

## Install, step by step

Pick your device. Every download comes from the [latest release](https://github.com/TejasKadam001/sora/releases/latest).

### Mac

1. [Download Sora-Mac.zip](https://github.com/TejasKadam001/sora/releases/latest/download/Sora-Mac.zip).
2. Double-click the zip to unzip it.
3. Drag **Sora** into your **Applications** folder.
4. Open Sora. The app is not signed, so macOS may warn you. If it does, right-click Sora, choose **Open**, then **Open** again. You only do this once.
5. When macOS asks to allow audio capture, choose **Allow**. Sora needs it to share what your Mac is playing.

### Windows

1. [Download Sora-Windows.exe](https://github.com/TejasKadam001/sora/releases/latest/download/Sora-Windows.exe).
2. Double-click the file. There is no installer, it just opens.
3. If SmartScreen says "Windows protected your PC", choose **More info**, then **Run anyway**.
4. When Windows asks about network access, tick **Private networks** and choose **Allow**.
5. Press **F11** for the full-screen dashboard.

### Android

1. On the phone, [download Sora-Android.apk](https://github.com/TejasKadam001/sora/releases/latest/download/Sora-Android.apk).
2. Open the downloaded file.
3. If Android asks, allow installs from your browser (or file manager) and continue.
4. Tap **Install**, then **Open**.

Older versions are on the [Releases page](https://github.com/TejasKadam001/sora/releases).

## How to use it

You need two or more devices on the **same network** (the same Wi-Fi, or a cable to the same router). One device is the **host** and plays the sound. Every other device is a **speaker**.

### 1. Start a party on the host

The host is usually the Mac, because it has the most options.

1. Open Sora on the host and go to the **Play** page.
2. Choose what to share: **This Mac** (everything the Mac plays), **One app**, or **Line-in**. You can also add songs or a web link and play those.
3. Press **Start sharing**. The party is now open.

### 2. Get the join code

1. On the host, open the **Speakers** page.
2. You will see a 4-digit **join code** and a **QR code**. Tell your friends the code, or let them scan the QR.
3. Prefer an open room? Press **Code off** and anyone on your network can join without one.

### 3. Join from the other devices

On each friend's phone, laptop or PC:

1. Install Sora using the steps above.
2. Open the **Listen** page.
3. Tap the host in the list (it is found automatically), then enter the 4-digit code and press **Join**.
4. If the host is not listed, type its IP address and the code under **Join by code**. Android can also open the `usc://` link from the QR using any camera app.

That device is now a speaker and plays in sync with the others.

### 4. Tune the room

- **Speakers page (host):** a master volume for everyone, and per-speaker volume, mute and left / right / mono channel.
- **Zones:** put speakers into up to three rooms and send each room something different. For example, a film in the lounge and a playlist in the kitchen (Mac host).
- **Offset:** if one speaker (a Bluetooth speaker, for example) sounds slightly early or late, nudge its offset. Sora remembers it for next time.
- **Settings:** pick how tight the delay is (Lowest, Safe or Extra safe), and switch 24-bit audio, packet repair and smoothing on or off.
- **Sync health:** each speaker shows a score from 0 to 100 so you can see who is struggling.

To stop, press **Stop sharing** on the host, or **Leave** on a speaker.

## What it is good for

- **House parties.** Put a speaker in every room and walk around without an echo.
- **Movie or music nights.** Use the lounge laptop, the kitchen phone and a Mac together as one bigger sound.
- **Working from home.** Join your laptop and phone speakers into one wider sound at your desk.
- **Different rooms, different sound.** Use zones to play two things at once in the same house.
- **Old devices.** Turn a spare phone or PC into a speaker.

## Troubleshooting

- **The host is not listed.** Check both devices are on the same Wi-Fi, and that Windows allowed Private networks. Then type the host's IP address.
- **Wrong code.** The code is four digits and is shown on the host's Speakers page. A wrong code gets no sound.
- **Stutters on Wi-Fi.** Use a cable on the host if you can, or choose Safe or Extra safe in Settings.
- **One speaker is out of step.** Adjust that speaker's offset on the host's Speakers page. Bluetooth speakers add their own delay.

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
