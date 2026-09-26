# Android GKI 6.6 hardware-breakpoint driver

This directory contains a focused ARM64 hardware-breakpoint capture driver for
Android GKI kernels based on Linux 6.6. It is intentionally separate from
`mem_rw`: memory transport and debug-exception handling have different
lifecycle, security, and latency requirements.

## Design

- Root-only misc device, mode `0600`, with a six-lowercase-letter name in the
  narrow `zx[a-z]{4}` namespace. The final four letters are generated during
  driver initialization, reserved names are rejected, and registration-name
  collisions are retried up to 32 times. The prefix prevents unrelated
  six-letter misc devices such as `ashmem`, `gunyah`, and `rfkill` from making
  discovery ambiguous on the target ROM.
- The client scans `/dev` instead of using a fixed path. It opens candidates
  relative to the `/dev` directory with `O_NOFOLLOW`, then accepts exactly one
  character device whose name matches `zx[a-z]{4}`, UID/GID are both zero, the
  major number is Linux `MISC_MAJOR` 10, and opened-device minor plus name
  exactly match an active `/proc/misc` registration. Zero or multiple
  candidates fail closed. Device timestamps are not trusted because an
  early-boot misc node can be created before Android initializes wall-clock
  time.
- One exclusive opener with `CAP_SYS_PTRACE`.
- Every target also passes `ptrace_may_access(...,
  PTRACE_MODE_ATTACH_REALCREDS)` and must have a userspace `mm_struct`.
- The broker-only v2 target API pins up to 16 thread-group leaders per session,
  returns the same starttime units as `/proc/<pid>/stat` field 22, and validates
  liveness without requiring userspace visibility of another UID's proc directory.
- Breakpoints use `register_user_hw_breakpoint()` and the ARM64 perf debug
  register implementation. The driver does not program debug system registers
  directly.
- A breakpoint targets one exact TID. Process-wide coverage requires adding a
  breakpoint for each thread and handling newly created threads in userspace.
- Up to 16 configured entries are accepted by the ABI; the CPU/perf framework
  may return `-ENOSPC` earlier when the hardware slot limit is reached.
- Each entry has a preallocated 128-hit ring. One `GET_HITS` call returns at
  most 64 records and reports overwrite loss through `dropped`.

The exception callback captures X0-X30, SP, PC, PSTATE, `orig_x0`, syscall
number, configured address, ARM64-reported trigger address, PID/TID, CPU,
sequence, and a monotonic timestamp. This is the complete general-purpose
exception frame described by `struct pt_regs`. FPSIMD/SVE state is not captured:
forcing a lazy vector-state save inside the debug exception callback is not a
safe or stable GKI 6.6 interface.

The optional v2 atomic-hit-memory extension adds up to eight absolute or
X0-X30/SP/PC-relative descriptors with a 512-byte aggregate limit. The callback
resolves relative addresses from the same `pt_regs` image and performs bounded
`copy_from_user_nofault()` reads before returning to the target thread. Each
result records the resolved address, requested size, byte count or negative
errno, and a fixed packed data slot. A failed or partial no-fault copy zeros only
that item's slot and does not discard the register hit or other successful items.
Android tagged-address ABI pointers are canonicalized with `untagged_addr()`
only for the no-fault access; the hit result retains the original resolved value
from the exception register so Host code can prove same-event address identity.
Legacy add/get-hits ioctls and the 352-byte v1 record are unchanged; capture
breakpoints use separate v2 ioctls and a 1072-byte version-2 record.

## One-shot behavior

ARM64 only performs its automatic breakpoint single-step sequence for the
default perf overflow handler. This driver uses a custom capture callback, so
every hit synchronously disables its own event before returning. The hit has
`HWBP_HIT_F_AUTO_DISABLED`; userspace must call `HWBP_OP_ENABLE` to re-arm it.
This prevents an execute breakpoint from trapping forever at the same PC and
gives data watchpoints the same predictable lifecycle.

## ABI

The raw operation values retain the hardware-breakpoint subset of the supplied
specification:

| Operation | Value | Request |
|---|---:|---|
| Add disabled breakpoint | `0x804` | `struct hwbp_config` |
| Read hit records | `0x805` | `struct hwbp_get_hits` |
| Enable/re-arm | `0x806` | `struct hwbp_control` |
| Clear all | `0x807` | `struct hwbp_control`, ID must be zero |
| Rename calling task | `0x808` | NUL-terminated process name pointer |
| Disable | `0x809` | `struct hwbp_control` |

All structures use fixed-width fields and ABI version 1. `ADD` supports
`r`, `w`, `rw`, and `x`. Data lengths are 1, 2, 4, or 8 bytes and may not cross
an aligned 8-byte watchpoint block. AArch64 execute breakpoints require a
4-byte aligned address and length 4.

The session-gated v2 broker ABI adds `TARGET_OPEN` (`0x4825`),
`TARGET_VALIDATE` (`0x4826`), and `TARGET_CLOSE` (`0x4827`). Batch reads carry
the kernel target ID, and v2 breakpoint add validates that the requested TID
belongs to the pinned target before registering the event. Session expiry,
revoke, file release, and explicit target close release all pinned task refs.
Atomic hit-memory capture is advertised by
`HWBP_V2_FEATURE_ATOMIC_HIT_MEMORY`. `HWBP_V2_BP_ADD_CAPTURE` accepts the
versioned descriptor array, and `HWBP_V2_BP_GET_CAPTURE_HITS` returns only the
extended records. One-shot behavior is unchanged: callers explicitly re-arm
between hits. `hwbp_client selftest-capture-v2` performs 100 such re-arm/hit
cycles with three register-relative descriptors, including an Android
tagged-address ABI pointer, and verifies cleanup.

Operation `0x808` is intentionally defined only in `hwbp.c` and
`hwbp_client.c`; the versioned UAPI header and breakpoint structures remain
unchanged. It changes only the calling task's `comm`, using the same
`TASK_COMM_LEN - 1` truncation and proc-connector notification as
`prctl(PR_SET_NAME)`. The client exposes it through optional `--name NAME`.

Randomizing the four-letter suffix removes a fixed full path, but it does not
make the device non-enumerable: the `zx` namespace and selected name remain
visible through normal misc/sysfs discovery. Likewise, changing `comm` affects `ps` views that
use that field but does not hide `/proc/PID/cmdline`, executable links, open
file descriptors, or the process itself. Memory read/write, module lookup,
embedded key checks, target-process renaming, target-register modification,
and kernel process hiding are not implemented.

## Kernel integration

Generate the patch:

```bash
wsl -d Ubuntu-D -- bash /mnt/d/Neno-Ksu-GKI/tools/hwbp/kernel/generate-patch.sh
```

Apply it from the Linux 6.6 kernel source root, then merge the included
`hwbp_defconfig` fragment:

```bash
git apply /mnt/d/Neno-Ksu-GKI/patches/hwbp-gki-6.6-20260716.patch
scripts/kconfig/merge_config.sh -m -O "$OUT" "$OUT/.config" hwbp_defconfig
make O="$OUT" ARCH=arm64 LLVM=1 LLVM_IAS=1 olddefconfig
```

The Kconfig option is `bool`, not `tristate`. The implementation needs
`register_user_hw_breakpoint()`, `perf_event_disable_local()`, and related perf
internals that are valid for an in-tree driver but are not a dependable Android
vendor-module KMI surface. Building an out-of-tree object is only a compile
diagnostic; it is not evidence that a `.ko` can pass GKI symbol trimming or load
on a production kernel.

The object-only diagnostic command is:

```bash
wsl -d Ubuntu-D -- bash /mnt/d/Neno-Ksu-GKI/tools/hwbp/kernel/compile-object.sh
```

The full patch-application and in-tree object validation command is:

```bash
wsl -d Ubuntu-D -- bash /mnt/d/Neno-Ksu-GKI/tools/hwbp/kernel/validate-in-tree.sh
```

The guarded serial boot-candidate build command is:

```bash
wsl -d Ubuntu-D -- bash /mnt/d/Neno-Ksu-GKI/tools/hwbp/kernel/build-boot-candidate.sh
```

It temporarily applies the canonical patch and combined product defconfig to
the known integrated kernel workspace, runs Bazel with one job, writes a unique
Stage19 boot/config/log set, and restores the pre-build source files on exit.

It creates a temporary detached worktree under the kernel workspace `out/`,
applies the generated patch, merges `CONFIG_ANDROID_HWBP=y`, compiles only the
driver object with one job, checks the resulting config and diff, and removes
the temporary worktree. Its separate build output remains available for
inspection.

## Userspace client

Build with Android NDK r27b/API 35:

```powershell
D:\Neno-Ksu-GKI\tools\hwbp\build.ps1
```

After installing a kernel and Android policy that expose the randomized misc
device, run the self-test as root:

```sh
/data/adb/hwbp_client selftest
```

To change the client's current `comm` while the workflow remains active:

```sh
/data/adb/hwbp_client --name NAME selftest
```

Or capture an existing exact thread:

```sh
/data/adb/hwbp_client capture TID ADDRESS w 8 1
/data/adb/hwbp_client --name NAME capture TID ADDRESS w 8 1
```

For repeated hits, the client reads each one-shot record and re-arms the event.

## Test-only mode matrix

`hwbp_test_target.c`, `build-test-target.ps1`, and
`run-matrix-tests-android.sh` are test-only artifacts and are not copied into
the MemBridge product. The target is single-threaded and publishes aligned data
and function addresses before waiting for signals that perform an exact read,
write, or execute access. The runner uses the already installed packaged
client, captures two hits per mode, and verifies two successful enable ioctls
plus one successful clear ioctl through raw `strace` output. It also triggers
the target once after each clear and removes its guarded
`/data/local/tmp/hwbp-matrix-*` directory on exit.

Build the target with:

```powershell
D:\Neno-Ksu-GKI\tools\hwbp\build-test-target.ps1
```

The 2026-07-17 device run passed separate `r`, `rw`, and `x` cases with two
valid hits, re-enable, clear, and post-clear target progress in every case. The
captured host log is under `build/diagnostics/hwbp-matrix-20260717-011238.log`.

The old fixed `/dev/hwbp` ueventd fragment is no longer applicable. The misc
device requests mode `0600`; the product module validates exactly one
`zx[a-z]{4}` misc-major-10 node and labels only that opened device. A platform
integration may instead use the same narrow namespace in its file contexts.
The untouched UAPI
header retains its old path macros for source compatibility, but the client no
longer references them. The product kernel and KernelSU policy now provide the
validated device runtime described above.
