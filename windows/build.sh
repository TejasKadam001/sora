#!/bin/bash
# Builds Sora.exe (64-bit Windows 10/11) from a Mac or Linux with mingw-w64:  brew install mingw-w64
set -e
cd "$(dirname "$0")"
CXX=x86_64-w64-mingw32-g++
x86_64-w64-mingw32-windres app.rc -O coff -o ${TMPDIR:-/tmp}/usc_app.res.o
$CXX -std=c++17 -O2 -Wall -mwindows -static -static-libgcc -static-libstdc++ \
  main.cpp wasapi_out.cpp loopback_in.cpp songs.cpp ../core/usc.cpp ${TMPDIR:-/tmp}/usc_app.res.o \
  -lgdiplus -lgdi32 -lshell32 -lshlwapi -lcomdlg32 -lole32 -loleaut32 -lavrt -lws2_32 -liphlpapi -lcomctl32 -luuid -lwinmm -lmfplat -lmfreadwrite -lmfuuid -o Sora.exe
echo "Built $(pwd)/Sora.exe"
