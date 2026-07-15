# 过时英文草稿：Redmi K80 Pro Kernel Runbook

> 状态：此英文草稿已被中文正式版替代，仅保留历史参考。当前权威文档请看：
>
> `D:\Neno-Ksu-GKI\docs\K80P-内核开发手册.md`

Last updated: 2026-06-30

This document is the working guide for local Redmi K80 Pro (miro, SM8750) GKI kernel development. It records the known-good baseline, build commands, debug strategy, and how to add SUSFS features, drivers, or performance changes without turning the project into an untraceable patch pile.

## 1. Current Baseline

Device:
- Redmi K80 Pro, codename `miro`
- SoC: Snapdragon 8 Elite / SM8750
- Arch: `aarch64`
- Kernel base: `6.6.77-android15-8`
- Source workspace: `/home/hxie7/code/miro-sukisu/android15-6.6-2025-03-workspace`
- Windows project path: `D:\K80P`

Known-good boot image:
- `D:\K80P\boot-sukisu-gki-susfs-minimal-rfkill-ksu40819.img`
- SukiSU driver version: `40819`
- SUSFS state: minimal core only
- WiFi/BT fix: `CONFIG_RFKILL=y`
- Verified after flashing:
  - `qca_cld3_peach_v2` loaded
  - `cfg80211` loaded from vendor module
  - `btpower` loaded
  - `wlan0` online
  - audio card `sun-mtp-snd-card` present

Do not overwrite this file. Treat it as the stable fallback.

Stage 1 candidate image:
- `D:\K80P\boot-sukisu-gki-susfs-stage1-suspath-debug-ksu40819.img`
- Adds `CONFIG_KSU_SUSFS_SUS_PATH=y`
- Adds `CONFIG_KSU_SUSFS_ENABLE_LOG=y`
- Keeps `SUS_MOUNT`, `SUS_KSTAT`, `SUS_MAP`, `OPEN_REDIRECT`, and spoof features disabled
- Adds extra low-cost debug options

## 2. Important Lessons Already Learned

### KernelSU version mismatch

SukiSU's `KernelSU/kernel/Kbuild` can fall back to `13000` if its online/git version calculation fails inside Bazel sandbox. That makes Manager 40819 report driver mismatch.

Current fix:

```make
KSU_VERSION     := 40819
```

Keep this fixed unless intentionally updating Manager and kernel together.

### WiFi/BT failure root cause

The WiFi/BT breakage was not caused by SUSFS VFS changes directly. The actual failure was:

- vendor `cfg80211.ko` needed `rfkill_*` symbols
- current kernel had `CONFIG_RFKILL=m`
- no `rfkill.ko` existed in vendor modules
- `qca_cld3_peach_v2.ko` failed before `wlan0` could exist

Fix:

```text
CONFIG_RFKILL=y
```

When `RFKILL=y`, remove `net/rfkill/rfkill.ko` from `common/modules.bzl`, otherwise Kleaf packaging expects a `.ko` that no longer exists.

### Do not enable all SUSFS options at once

Some SUSFS options touch very sensitive paths:

- `SUS_MOUNT`: `fs/namespace.c`, `fs/proc_namespace.c`, `fdinfo`, `statfs`
- `SUS_PATH`: `fs/namei.c`, `fs/readdir.c`
- `SUS_MAP`: `/proc/*/maps`, `smaps`, `map_files`, `mem`, `pagemap`
- `OPEN_REDIRECT`: `namei`, `open`, `proc/fd`, `task_mmu`

If random reboot returns, one-at-a-time testing is the only sane way to identify cause.

## 3. Build Commands

Use WSL distro:

```powershell
wsl -d Ubuntu-D
```

Workspace:

```bash
cd /home/hxie7/code/miro-sukisu/android15-6.6-2025-03-workspace
```

Preferred local build command:

```bash
tools/bazel build //common:kernel_aarch64_dist \
  --defconfig_fragment=//common:susfs_minimal_defconfig \
  --jobs=2 \
  --verbose_failures
```

Use `--jobs=2` by default. `--jobs=4` is faster, but it can push Windows memory and disk usage to 99%.

Stage 1 build:

```bash
tools/bazel build //common:kernel_aarch64_dist \
  --defconfig_fragment=//common:susfs_stage1_path_debug_defconfig \
  --jobs=2 \
  --verbose_failures
```

Expected successful build log should include:

```text
-- SukiSU-Ultra version: 40819
-- KERNEL_VERSION: 6.6
-- KERNEL_TYPE: GKI 2.0
```

Output boot path:

```text
out/bazel/output_user_root/f4b2c56e6a4361659821ca74c5de7f31/execroot/_main/bazel-out/k8-fastbuild/bin/common/kernel_aarch64_gki_artifacts/boot.img
```

Copy to Windows:

```bash
cp -f out/bazel/output_user_root/f4b2c56e6a4361659821ca74c5de7f31/execroot/_main/bazel-out/k8-fastbuild/bin/common/kernel_aarch64_gki_artifacts/boot.img \
  /mnt/d/K80P/boot-new-test.img
sha256sum /mnt/d/K80P/boot-new-test.img
```

## 4. Flashing

From Windows PowerShell:

```powershell
D:\K80P\tools\platform-tools\adb.exe devices -l
D:\K80P\tools\platform-tools\adb.exe reboot bootloader
D:\K80P\tools\platform-tools\fastboot.exe getvar product
D:\K80P\tools\platform-tools\fastboot.exe flash boot D:\K80P\boot-new-test.img
D:\K80P\tools\platform-tools\fastboot.exe reboot
```

Only flash if:

```text
product: miro
```

Rollback:

```powershell
D:\K80P\tools\platform-tools\fastboot.exe flash boot D:\K80P\boot-sukisu-gki-susfs-minimal-rfkill-ksu40819.img
D:\K80P\tools\platform-tools\fastboot.exe reboot
```

## 5. Post-Flash Smoke Test

Run after every boot image:

```powershell
D:\K80P\tools\platform-tools\adb.exe shell su -c "uname -a; zcat /proc/config.gz | grep -E 'CONFIG_RFKILL|CONFIG_KSU_SUSFS|CONFIG_CFG80211'"
D:\K80P\tools\platform-tools\adb.exe shell su -c "lsmod | grep -Ei 'qca_cld|cfg80211|btpower|cnss|wlan'"
D:\K80P\tools\platform-tools\adb.exe shell su -c "cmd wifi status | head -35"
D:\K80P\tools\platform-tools\adb.exe shell su -c "cat /proc/asound/cards; dumpsys audio | grep -iE 'STREAM_MUSIC|Current device|Devices: speaker' | head -80"
```

Expected:

```text
CONFIG_RFKILL=y
CONFIG_KSU_SUSFS=y
qca_cld3_peach_v2
cfg80211
btpower
wlan0
sun-mtp-snd-card
Current device: speaker
```

## 6. Logs And Debug

Continuous log capture:

```powershell
D:\K80P\tools\platform-tools\adb.exe logcat -b kernel -b system -b crash -v time > D:\K80P\logs\kernel-test.log
```

One-shot useful checks:

```powershell
D:\K80P\tools\platform-tools\adb.exe shell su -c "dmesg | grep -iE 'panic|oops|rcu|stall|watchdog|hung|soft lockup|hard lockup|susfs|ksu|qca|wlan|btpower|audio|unknown symbol|vermagic' | tail -300"
D:\K80P\tools\platform-tools\adb.exe shell su -c "ls -la /sys/fs/pstore /proc/fs/pstore 2>/dev/null"
D:\K80P\tools\platform-tools\adb.exe shell su -c "cat /proc/sys/kernel/panic; cat /proc/sys/kernel/panic_on_oops"
```

Current debug strategy:

- Keep `CONFIG_PANIC_ON_OOPS=y`
- Keep `CONFIG_PANIC_TIMEOUT=5`
- Keep `CONFIG_KPROBES=y`
- Keep `CONFIG_FTRACE=y`
- Keep `CONFIG_SOFTLOCKUP_DETECTOR=y`
- Keep `CONFIG_WQ_WATCHDOG=y`
- For debug candidate builds, also enable:
  - `CONFIG_HARDLOCKUP_DETECTOR=y`
  - `CONFIG_DETECT_HUNG_TASK=y`
  - `CONFIG_PSTORE=y`
  - `CONFIG_PSTORE_CONSOLE=y`
  - `CONFIG_PSTORE_PMSG=y`
  - `CONFIG_PSTORE_RAM=y`

Avoid adding `DEBUG_INFO` manually. GKI/Kleaf already tends to enable BTF/debug info, which is one reason compilation is heavy.

## 7. SUSFS Feature Rollout Plan

Always test one stage for several hours before moving on.

### Stage 0: current stable

```text
CONFIG_KSU_SUSFS=y
# CONFIG_KSU_SUSFS_SUS_PATH is not set
# CONFIG_KSU_SUSFS_SUS_MOUNT is not set
# CONFIG_KSU_SUSFS_SUS_KSTAT is not set
# CONFIG_KSU_SUSFS_OPEN_REDIRECT is not set
# CONFIG_KSU_SUSFS_SUS_MAP is not set
```

### Stage 1: path hiding only

```text
CONFIG_KSU_SUSFS_SUS_PATH=y
CONFIG_KSU_SUSFS_ENABLE_LOG=y
```

Use candidate:

```text
D:\K80P\boot-sukisu-gki-susfs-stage1-suspath-debug-ksu40819.img
```

### Stage 2: kstat only or path+kstat

If Stage 1 is stable:

```text
CONFIG_KSU_SUSFS_SUS_KSTAT=y
```

Do not enable `SUS_MOUNT` in the same test.

### Stage 3: mount hiding

Enable:

```text
CONFIG_KSU_SUSFS_SUS_MOUNT=y
```

This is high risk. Test the game lobby/exit scenario carefully because earlier random reboots happened after leaving a game.

### Stage 4: maps and redirect

Enable only after prior stages are stable:

```text
CONFIG_KSU_SUSFS_SUS_MAP=y
CONFIG_KSU_SUSFS_OPEN_REDIRECT=y
```

These touch proc maps and open path behavior. Treat as high-risk.

### Stage 5: spoof features

Only enable if there is a specific need:

```text
CONFIG_KSU_SUSFS_SPOOF_UNAME=y
CONFIG_KSU_SUSFS_SPOOF_CMDLINE_OR_BOOTCONFIG=y
CONFIG_KSU_SUSFS_HIDE_KSU_SUSFS_SYMBOLS=y
```

These make debugging harder. Do not enable during stability testing.

## 8. Adding Drivers

Prefer `.ko` module builds when possible.

Decision rule:

- If the feature is device/vendor-specific, try to make it a module first.
- If the feature exports symbols needed by built-in kernel code, it may need to be built-in.
- If a vendor module fails, inspect the first error before changing configs.

Typical module failure checks:

```powershell
D:\K80P\tools\platform-tools\adb.exe shell su -c "dmesg | grep -iE 'unknown symbol|vermagic|exec format|module verification|signature|failed to load' | tail -200"
D:\K80P\tools\platform-tools\adb.exe shell su -c "modinfo /vendor_dlkm/lib/modules/MODULE.ko | grep -E 'name:|depends:|vermagic:'"
D:\K80P\tools\platform-tools\adb.exe shell su -c "lsmod | grep -i MODULE"
```

Driver integration checklist:

1. Add source under a clear directory.
2. Add `Kconfig` option.
3. Add `Makefile` or Bazel module hook.
4. Decide built-in `=y` or module `=m`.
5. Build once with only that driver change.
6. Flash and verify `dmesg`, `lsmod`, and user-visible behavior.
7. If it is an input/touch driver, verify it does not block suspend, IRQ, or input event paths.

For touch injection:

- Prefer a module.
- Use a character device or procfs node for userspace control.
- Emit standard `ABS_MT_*` events.
- Avoid hooking real touchscreen IRQ paths unless there is no alternative.
- Add a kill switch so it can be disabled without reflashing.

## 9. Performance Optimization

Do not mix performance tuning with SUSFS/driver bring-up. Performance changes should start after the current kernel is stable for several hours.

Safe order:

1. Establish baseline:
   - no random reboot
   - WiFi/BT/audio/cellular normal
   - game enter/exit stable
2. Record stock values:
   - CPU governor and cpufreq policy
   - GPU devfreq
   - scheduler tunables
   - thermal zones
3. Change one category at a time.
4. Keep a rollback script or reboot-only change.

Useful read-only commands:

```powershell
D:\K80P\tools\platform-tools\adb.exe shell su -c "for p in /sys/devices/system/cpu/cpufreq/policy*; do echo ---$p; cat $p/scaling_governor $p/scaling_available_frequencies 2>/dev/null; done"
D:\K80P\tools\platform-tools\adb.exe shell su -c "find /sys/class/kgsl/kgsl-3d0/devfreq -maxdepth 1 -type f -print -exec cat {} \\; 2>/dev/null"
D:\K80P\tools\platform-tools\adb.exe shell su -c "cat /proc/schedstat | head -40"
D:\K80P\tools\platform-tools\adb.exe shell su -c "for z in /sys/class/thermal/thermal_zone*; do echo ---$z; cat $z/type $z/temp 2>/dev/null; done | head -200"
```

Do not start with undervolt/overclock in kernel source. First learn which sysfs nodes are writable and which are blocked by firmware, SELinux, or vendor drivers.

## 10. Build Resource Management

Use:

```bash
--jobs=2
```

After build:

```bash
tools/bazel shutdown || true
sync
```

From Windows, release WSL memory:

```powershell
wsl --terminate Ubuntu-D
```

Current `.wslconfig` target:

```ini
[wsl2]
memory=5GB
processors=4
swap=8GB

[experimental]
autoMemoryReclaim=gradual
sparseVhd=true
```

Do not run `bazel clean` unless required. It forces a heavy rebuild and increases disk churn.

## 11. Change Discipline

Before any build, write down:

- What changed
- Which config fragment was used
- Output image path
- SHA256
- Whether it was flashed
- What passed after boot

Suggested filename style:

```text
boot-sukisu-gki-susfs-stageN-feature-debug-ksu40819.img
```

Never reuse a filename for different contents.

## 12. Quick Recovery

If a new kernel bootloops or breaks radios:

1. Enter fastboot.
2. Flash stable fallback:

```powershell
D:\K80P\tools\platform-tools\fastboot.exe flash boot D:\K80P\boot-sukisu-gki-susfs-minimal-rfkill-ksu40819.img
D:\K80P\tools\platform-tools\fastboot.exe reboot
```

3. After boot:

```powershell
D:\K80P\tools\platform-tools\adb.exe shell su -c "cmd wifi status | head -35"
D:\K80P\tools\platform-tools\adb.exe shell su -c "cat /proc/asound/cards"
```

Keep the stable fallback on `D:\K80P` and do not delete it.
