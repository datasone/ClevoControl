#!/bin/bash
# Roll back ClevoFanBridge.kext + SSDT-SMCD.aml from OpenCore EFI.
# Run with: sudo ./disable.sh
set -euo pipefail

EFI="/Volumes/EFI/EFI/OC"
CFG="$EFI/config.plist"
WORK="$(cd "$(dirname "$0")" && pwd)"

if [[ $EUID -ne 0 ]]; then echo "Please run as root: sudo $0"; exit 1; fi
if [[ ! -f "$CFG" ]]; then echo "Cannot find $CFG"; exit 1; fi

TS="$(date +%Y%m%d-%H%M%S)"
cp -p "$CFG" "$WORK/backups/config.plist.pre-disable-$TS.plist"

python3 - "$CFG" <<'PY'
import plistlib, sys
p = sys.argv[1]
with open(p, 'rb') as f:
    d = plistlib.load(f)
d['ACPI']['Add'] = [e for e in d['ACPI']['Add'] if e.get('Path') != 'SSDT-SMCD.aml']
d['Kernel']['Add'] = [e for e in d['Kernel']['Add'] if e.get('BundlePath') != 'ClevoFanBridge.kext']
with open(p, 'wb') as f:
    plistlib.dump(d, f)
PY

rm -rf "$EFI/Kexts/ClevoFanBridge.kext" "$EFI/ACPI/SSDT-SMCD.aml"
plutil -lint "$CFG"
echo "Disabled and removed. Reboot to take effect."
