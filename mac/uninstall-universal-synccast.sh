#!/bin/bash
# Removes Universal SyncCast completely: every copy of the app, its saved settings, and its permissions.
pkill -x UniversalSyncCast 2>/dev/null
for d in /Applications "$HOME/Applications" "$HOME/Downloads" "$HOME/Desktop" "$HOME/Documents"; do
  rm -rf "$d"/Universal*SyncCast*.app "$d"/Universal*SyncCast*.zip 2>/dev/null
done
tccutil reset All org.synccast.universal >/dev/null 2>&1      # forget Screen Recording / Microphone / Local Network grants
defaults delete org.synccast.universal 2>/dev/null
echo "Universal SyncCast removed. Now install the new one fresh."
