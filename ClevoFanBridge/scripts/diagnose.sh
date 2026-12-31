#!/bin/bash
# Read-only diagnostics for G150T fan control. Safe to run anytime.
echo "=== macOS / Hardware ==="
sw_vers | tr '\t' ' '
sysctl -n machdep.cpu.brand_string
echo
echo "=== Loaded SMC / fan-related kexts ==="
kmutil showloaded 2>/dev/null | grep -iE 'VirtualSMC|SMC|Fan|Clevo|Lilu' | awk '{print $6, $7}' || true
echo
echo "=== ACPI WMI / SMCD devices ==="
ioreg -p IOACPIPlane -l -w0 2>/dev/null | grep -E 'PNP0C14|MON00000|SMCD|WMI' | head -20
echo
echo "=== ClevoFanBridge kern_ctl (via g150t-fan) ==="
if [[ -x ./build/g150t-fan ]]; then
  ./build/g150t-fan status 2>&1 | head -6 || true
fi
echo
echo "=== Fan tool ==="
if [[ -x ./build/g150t-fan ]]; then
  ./build/g150t-fan help | head -3
  if [[ $EUID -eq 0 ]]; then
    ./build/g150t-fan probe
    ./build/g150t-fan status
  else
    echo "Run 'sudo ./build/g150t-fan probe' to query the EC (read-only)."
  fi
fi
