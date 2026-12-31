#!/bin/bash
# Emergency rollback: restore original config.plist and remove fan kext/SSDT from EFI.
# No sudo needed (EFI is mounted writable). Reboot afterwards.
set -euo pipefail
EFI="/Volumes/EFI/EFI/OC"
WORK="$(cd "$(dirname "$0")" && pwd)"
ORIG="$WORK/backups/config.plist.pre-fan-20261231-045914.plist"

if [[ ! -f "$EFI/config.plist" ]]; then echo "EFI not mounted at /Volumes/EFI"; exit 1; fi
if [[ ! -f "$ORIG" ]]; then echo "Original backup not found: $ORIG"; exit 1; fi

cp -p "$EFI/config.plist" "$WORK/backups/config.plist.emergency-$(date +%Y%m%d-%H%M%S).plist"
cp -p "$ORIG" "$EFI/config.plist"
rm -rf "$EFI/Kexts/ClevoFanBridge.kext" "$EFI/ACPI/SSDT-SMCD.aml"
plutil -lint "$EFI/config.plist"
echo "Rolled back to original EFI config. Reboot now."
