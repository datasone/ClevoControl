#!/bin/bash
# Enable ClevoFanBridge.kext + SSDT-SMCD.aml in the active OpenCore EFI.
# Run with: sudo ./enable.sh
set -euo pipefail

EFI="/Volumes/EFI/EFI/OC"
WORK="$(cd "$(dirname "$0")" && pwd)"
CFG="$EFI/config.plist"

if [[ $EUID -ne 0 ]]; then echo "Please run as root: sudo $0"; exit 1; fi
if [[ ! -f "$CFG" ]]; then echo "Cannot find $CFG (mount the EFI partition first)"; exit 1; fi

TS="$(date +%Y%m%d-%H%M%S)"
mkdir -p "$WORK/backups"
cp -p "$CFG" "$WORK/backups/config.plist.pre-fan-$TS.plist"
cp -p "$CFG" "$EFI/config.plist.pre-fan-$TS.plist"
echo "[1/4] Backed up config.plist to $WORK/backups/config.plist.pre-fan-$TS.plist"

mkdir -p "$EFI/Kexts" "$EFI/ACPI"
rm -rf "$EFI/Kexts/ClevoFanBridge.kext"
cp -R "$WORK/build/ClevoFanBridge.kext" "$EFI/Kexts/"
cp "$WORK/build/SSDT-SMCD.aml" "$EFI/ACPI/SSDT-SMCD.aml"
echo "[2/4] Staged ClevoFanBridge.kext and SSDT-SMCD.aml into EFI"

python3 - "$CFG" <<'PY'
import plistlib, sys
p = sys.argv[1]
with open(p, 'rb') as f:
    d = plistlib.load(f)

acpi = d['ACPI']['Add']
if not any(e.get('Path') == 'SSDT-SMCD.aml' for e in acpi):
    acpi.append({'Comment': 'Clevo G150T WMBB bridge (SMCD)', 'Enabled': True, 'Path': 'SSDT-SMCD.aml'})

kern = d['Kernel']['Add']
if not any(e.get('BundlePath') == 'ClevoFanBridge.kext' for e in kern):
    kern.append({
        'Arch': 'x86_64',
        'BundlePath': 'ClevoFanBridge.kext',
        'Comment': 'Clevo G150T WMBB fan bridge',
        'Enabled': True,
        'ExecutablePath': 'Contents/MacOS/ClevoFanBridge',
        'MaxKernel': '',
        'MinKernel': '',
        'PlistPath': 'Contents/Info.plist'
    })

with open(p, 'wb') as f:
    plistlib.dump(d, f)
PY
echo "[3/4] Enabled entries in config.plist"
plutil -lint "$CFG"

cp "$WORK/build/g150t-fan" /usr/local/bin/g150t-fan 2>/dev/null || cp "$WORK/build/g150t-fan" /tmp/g150t-fan
echo "[4/4] Installed CLI: $(command -v g150t-fan || echo /tmp/g150t-fan)"
echo
echo "Done. Reboot now, then run:"
echo "  sudo g150t-fan probe"
echo "  sudo g150t-fan status"
echo
echo "To roll back, run: sudo $WORK/disable.sh"
