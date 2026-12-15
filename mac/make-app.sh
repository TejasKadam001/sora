#!/bin/bash
# Builds "Sora.app" (double-clickable). Run on each Mac:  ./make-app.sh
set -e
cd "$(dirname "$0")"
swift build -c release --arch arm64 --arch x86_64
APP="Sora.app"
rm -rf "$APP" "Universal SyncCast.app" SynQ.app; mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
cp Resources/logo.png Resources/AppIcon.icns "$APP/Contents/Resources/"
cp .build/apple/Products/Release/usynccast "$APP/Contents/MacOS/UniversalSyncCast"
cat > "$APP/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
 <key>CFBundleName</key><string>Sora</string>
 <key>CFBundleIconFile</key><string>AppIcon</string>
 <key>CFBundleDisplayName</key><string>Sora</string>
 <key>CFBundleIdentifier</key><string>org.synccast.universal</string>
 <key>CFBundleExecutable</key><string>UniversalSyncCast</string>
 <key>CFBundlePackageType</key><string>APPL</string>
 <key>CFBundleShortVersionString</key><string>4.1</string>
 <key>LSMinimumSystemVersion</key><string>13.0</string>
 <key>NSHighResolutionCapable</key><true/>
 <key>NSLocalNetworkUsageDescription</key><string>Sora finds and talks to the other Mac on your network to play audio in sync.</string>
 <key>NSAudioCaptureUsageDescription</key><string>Sora mirrors the sound this Mac is playing to your friend’s Mac, in sync. Nothing is recorded or saved.</string>
 <key>NSMicrophoneUsageDescription</key><string>Only used if you choose Line-in, to send a cable input (turntable, mixer) to your speakers. Nothing is recorded or saved.</string>
 <key>NSBonjourServices</key><array><string>_synccast._udp</string></array>
</dict></plist>
PLIST
# Same designated requirement for every build => macOS keeps your Screen/Mic permission across updates.
codesign --force --deep -s - -r='designated => identifier "org.synccast.universal"' "$APP"
echo "Built $APP — double-click it, or: open $APP"
