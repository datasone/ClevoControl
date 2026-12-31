# ClevoFanBridge

A modern macOS kernel extension that brings **fan control and fan speed
telemetry** back to older Clevo-based laptops (Thunderobot G150T / Clevo
N15XSD and similar `WMBB`-era machines) running macOS 10.15 – 15.x through
OpenCore.

Based on [datasone/ClevoControl](https://github.com/datasone/ClevoControl)
(MIT), rebuilt and hardened for modern XNU kernel collections.

> **中文说明见文末 / Chinese documentation at the bottom.**

## Why

* `SMCSuperIO` only reads ITE/NCT Super I/O chips — Clevo ECs are invisible,
  so neither fan RPM nor fan policy is available on these machines.
* Calling the firmware's `\_SB.WMI.WMBB` ACPI method directly from a kernel
  driver panics Clevo firmware. The established workaround routes every call
  through an injected `SMCD` ACPI device (`_CID = "MON00000"`) whose `WMIB`
  method forwards to `WMBB`.

## What this repo provides

| Component | Purpose |
|---|---|
| `src/ClevoFanBridge.cpp/.hpp` | Kernel extension: registers a root-only `kern_ctl`, forwards requests to `SMCD.WMIB`, returns the WMBB reply to user space. |
| `src/SSDT-SMCD.dsl/.aml` | OpenCore/Clover ACPI payload that creates the `SMCD` device. |
| `src/g150t_fan.c` → `build/g150t-fan` | User-space CLI: `ping`, `probe`, `status`, `auto`, `max`, `curve`, `raw`. |
| `build/ClevoKBFanControl` | Upstream-compatible CLI (keyboard backlight + legacy fan curve). |
| `scripts/` | `enable.sh` / `disable.sh` / `emergency-disable.sh` / `diagnose.sh`. |

### Notable kernel-safety features

* **Zero global lock state** — per-instance `IOLock`; a failed `start()` on
  another `PNP0C02` device can never free a lock that the live instance uses
  (this exact use-after-free caused a kernel panic during development).
* `ctl_flags = CTL_FLAG_PRIVILEGED` only — `CTL_FLAG_REG_ID_UNIT` must never
  be combined with a dynamically assigned `ctl_id` (kernel page fault).
* `ctl_enqueuedata()` is always called **after** releasing the instance lock,
  respecting `socket before ctl_mtx` lock ordering; `ctl_deregister()` runs
  without holding the lock so in-flight callbacks can drain.
* `ping` echo command exercises the whole kern_ctl round-trip **without
  touching ACPI**, letting you validate transport and WMBB independently.
* Correct `kmod_info` (`KMOD_EXPLICIT_DECL`, `info_version = 1`) — required by
  modern kernel collection loaders.

## Building

Requirements: Xcode Command Line Tools on the target Mac.

```bash
./build.sh          # produces build/ClevoFanBridge.kext, build/SSDT-SMCD.aml,
                    # build/g150t-fan, build/ClevoKBFanControl
```

`iasl` is fetched from the [MaciASL](https://github.com/acidanthera/MaciASL)
release if not present in `tools/`.

## Installing

1. Stage `ClevoFanBridge.kext` + `SSDT-SMCD.aml` into your EFI
   (`EFI/OC/Kexts`, `EFI/OC/ACPI`) and enable both in `config.plist`
   (`scripts/enable.sh` automates this, backing up `config.plist` first).
2. Reboot.
3. Approve the kernel extension if macOS asks
   (System Settings → Privacy & Security, bottom of the page), or load it once
   via `sudo kmutil load -p <path>` which stages it into the auxiliary
   collection.
4. Probe (read-only):

```bash
sudo g150t-fan ping      # transport self-test, never touches ACPI
sudo g150t-fan probe     # discover which WMBB commands this EC firmware answers
sudo g150t-fan status    # fan RPM / duty if PK0C (0x0C) or FANINFO is supported
```

5. Control (only after a successful read-only probe):

```bash
sudo g150t-fan curve 45 65 75   # legacy Clevo curve: start/stop temp, max %
sudo g150t-fan auto             # hand control back to the EC
```

## Safety

Writing EC fan policy can stop fans or overheat the machine if parameters are
wrong. Always `probe` first, keep `curve` parameters conservative, and keep
the `emergency-disable.sh` rollback ready. The complete pre-change EFI is
assumed to be backed up by the user.

## Known issues / roadmap

* `start()` failure path calls `IOService::stop(provider)` before returning
  `false` — harmless in practice but not idiomatic; will be cleaned up in
  1.0.1.
* Firmware fan-status command set (`PK0C`/`FANINFO`) varies by EC; `probe`
  exists to discover support.
* VirtualSMC-based RPM display for Clevo ECs is out of scope; this kext
  deliberately avoids conflicting with VirtualSMC/SMCSuperIO.

## Credits

* [datasone/ClevoControl](https://github.com/datasone/ClevoControl) — original
  WMBB reverse engineering (MIT).
* [FreeJHack/ClevoService](https://github.com/FreeJHack/ClevoService) — SSDT
  ideas and WMBB forwarding pattern.
* [acidanthera](https://github.com/acidanthera) — OpenCore ecosystem, MaciASL
  (`iasl`).

## License

MIT — see [LICENSE](LICENSE). Original ClevoControl code © datasone.

---

# 中文说明

面向雷神 G150T / 蓝天 N15XSD（神舟 Z6 同模具）等老款蓝天机器的 macOS 风扇控制方案。

* 原理：OpenCore 注入 `SSDT-SMCD.aml` 创建 `_CID = MON00000` 的 `SMCD` 设备，
  其 `WMIB` 方法转调固件 `\_SB.WMI.WMBB`（直接调用会内核崩溃）；本 kext 注册
  仅 root 可用的 `kern_ctl`，把用户态请求转发给 `WMIB` 并把返回值回传。
* `g150t-fan` 工具链：`ping`（通道自测）→ `probe`（探测固件支持的命令）→
  `status`（读转速）→ `curve`/`auto`（调策略）。
* 已在雷神 G150T（i7-6700HQ）+ macOS 15.7.7 + OpenCore 上完成排错验证，
  详细踩坑记录见 [docs/DEBUG-NOTES.md](docs/DEBUG-NOTES.md)。
* 风险提示：EC 写入有硬件风险，先只读探测、小步调参；`emergency-disable.sh`
  可免 sudo 一键回滚 EFI。
