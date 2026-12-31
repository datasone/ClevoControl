# Debug notes — porting a 2017-era Clevo kext to macOS 15

Everything below was hit for real on a Thunderobot G150T (Clevo N15XSD,
i7-6700HQ) running macOS 15.7.7 through OpenCore. Recorded here so the next
person does not burn five reboots on the same traps.

## 1. `ld -r` is not enough — the binary must be `MH_KEXT_BUNDLE`

`ld -r` produces `MH_OBJECT` (filetype 1). Modern kernel collection loaders
require `MH_KEXT_BUNDLE` (filetype 11) — otherwise the kext is silently
skipped. Link with:

```bash
ld -arch x86_64 -kext -macos_version_min 10.15 -o Binary input.o
```

## 2. `_kmod_info` must be a real struct with `info_version = 1`

Xcode emits a `kmod_info_t` automatically; hand-linking does not. Symptoms:

* No `_kmod_info` symbol at all → `kexts must have a _kmod_info symbol`
* Zero-size placeholder (`.globl _kmod_info; _kmod_info:`) →
  `unsupported kmod_info version of 0`

Fix — use the SDK macro (`<mach/kmod.h>`):

```c
extern "C" {
static kern_return_t mod_start(struct kmod_info *, void *) { return KERN_SUCCESS; }
static kern_return_t mod_stop (struct kmod_info *, void *)  { return KERN_SUCCESS; }
KMOD_EXPLICIT_DECL(local.g150t.ClevoFanBridge, "1.0.0", mod_start, mod_stop)
}
```

Byte pattern to verify against Lilu: `00 00 00 00 00 00 00 00 01 00 00 00 ff ff ff ff`
followed by the bundle identifier in `__DATA,__data`.

## 3. `IONameMatch` matches `_HID`/`name`, not `_CID`/`compatible`

The `SMCD` device uses `_HID = PNP0C02` and `_CID = "MON00000"`. On macOS 15
`IONameMatch: MON00000` never matches — the device exposes
`name = PNP0C02` and `compatible = MON00000`. Declare all three names and
verify `compatible` inside `start()`:

```objc
OSObject *compat = provider->getProperty("compatible");
// accept OSData/OSString equal to "MON00000"/"MON0000", else return false
```

## 4. Never mix a global lock with multiple IOKit personalities

With `IONameMatch: PNP0C02` every other `PNP0C02` ACPI device also drives
`init()` → `start()` (fails on the `compatible` check) → `free()`. A **global**
`IOLock` freed in `free()` therefore destroys the lock the live instance is
using → `IOLockLock(NULL)` → page-fault panic (`RDI=0, CR2=0`).

Fix: per-instance `IOLock`, hand the instance to callbacks through
`ctl_connect`'s `unitinfo`, and keep only one atomic global pointer that is
cleared **before** `ctl_deregister()`.

## 5. `CTL_FLAG_REG_ID_UNIT` must not be set with a dynamic `ctl_id`

`sys/kern_control.h` is explicit: the flag is only for DTS-assigned fixed IDs.
Setting it while leaving `ctl_id = 0` is undefined behavior in the registration
path. Use `ctl_flags = CTL_FLAG_PRIVILEGED` for a dynamically assigned ID.

## 6. OpenCore refuses silently when `OSBundleLibraries` is incomplete

`kmutil load` resolves dependencies leniently and works; OpenCore's injector
does not. Missing `com.apple.kpi.mach` (needed by `IOLock*`) made OpenCore
skip the kext with **no error anywhere**. Align `Info.plist` with a known-good
kext (`OSBundleRequired`, `CFBundleSupportedPlatforms`, all five KPIs).

## 7. Loading from a FAT32 EFI partition is blocked by `kmutil`

`kmutil load -p /Volumes/EFI/...` fails with
`Invalid ownership (99:99) should be (0:0)` — FAT32 has no Unix owners. Copy
the kext to APFS, `sudo chown -R root:wheel`, then load from there. OpenCore
injection does not care about ownership.

## 8. Verify transport before ACPI

Add an echo command that returns without touching ACPI/EC (`ping` here). It
separates "kern_ctl transport broken" from "firmware WMBB broken" — the two
failure modes look identical from user space otherwise (`send()` hangs or
panics).

## 9. Panic forensics without symbols

When a kext frame is missing from a panic backtrace, the reporter attributes
the caller to the nearest kernel symbol. Cross-check with
`nm -n /System/Library/Kernels/kernel` and disassemble the reported offset —
in this case `callq *0xb0(%r12)` (the `kctl->send` indirect call) sat exactly
at the reported return address, proving the fault came from the kext callback
even though the backtrace printed `_kctl_getstat`.
