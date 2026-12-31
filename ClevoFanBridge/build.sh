#!/bin/bash
# Build ClevoFanBridge.kext, SSDT-SMCD.aml and the CLI tools on the target Mac.
# Requires: Xcode Command Line Tools (clang + MacOSX SDK).
set -euo pipefail
cd "$(dirname "$0")"

SDK="$(xcrun --show-sdk-path)"
KHDR="$SDK/System/Library/Frameworks/Kernel.framework/Headers"
OUT=build

# iasl: use tools/iasl if present, otherwise extract from the MaciASL release
IASL="tools/iasl"
if [[ ! -x "$IASL" ]]; then
  echo "[*] Fetching iasl from MaciASL release..."
  mkdir -p tools
  curl --http1.1 -fsSL \
    "https://github.com/acidanthera/MaciASL/releases/download/1.6.5/MaciASL-1.6.5-RELEASE.dmg" \
    -o /tmp/MaciASL.dmg
  hdiutil attach -nobrowse -quiet /tmp/MaciASL.dmg
  cp "/Volumes/MaciASL/MaciASL.app/Contents/MacOS/iasl-stable" "$IASL"
  hdiutil detach -quiet /Volumes/MaciASL
  chmod +x "$IASL"
fi

echo "[*] Compiling kernel extension..."
clang -arch x86_64 -target x86_64-apple-macos10.15 -std=c++17 \
  -fno-exceptions -fno-rtti -fno-stack-protector \
  -fno-c++-static-destructors -fno-use-cxa-atexit \
  -Wall -Wextra -Wno-unused-parameter \
  -I src -I "$KHDR" \
  -c src/ClevoFanBridge.cpp -o "$OUT/ClevoFanBridge.o"

# NOTE: -kext is mandatory; plain `ld -r` yields MH_OBJECT which modern
# kernel collection loaders reject. This also emits the required _kmod_info.
ld -arch x86_64 -kext -macos_version_min 10.15 \
  -o "$OUT/ClevoFanBridge.kext/Contents/MacOS/ClevoFanBridge" "$OUT/ClevoFanBridge.o"
cp src/ClevoFanBridge-Info.plist "$OUT/ClevoFanBridge.kext/Contents/Info.plist"

echo "[*] Compiling SSDT..."
"$IASL" -tc -p "$OUT/SSDT-SMCD" src/SSDT-SMCD.dsl

echo "[*] Compiling user-space tools..."
clang -arch x86_64 -Wall -Wextra -O2 -o "$OUT/g150t-fan" src/g150t_fan.c
clang++ -arch x86_64 -std=c++17 -O2 \
  -I ../ClevoControl/ClevoKBFanControl -I ../ClevoControl \
  -o "$OUT/ClevoKBFanControl" ../ClevoControl/ClevoKBFanControl/main.cpp 2>/dev/null \
  || echo "[!] ClevoKBFanControl skipped (upstream sources not checked out)"

echo "[*] Build complete:"
file "$OUT/ClevoFanBridge.kext/Contents/MacOS/ClevoFanBridge"
otool -s __DATA __data "$OUT/ClevoFanBridge.kext/Contents/MacOS/ClevoFanBridge" | head -4
