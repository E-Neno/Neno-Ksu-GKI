# MemBridge Android system integration v1

This directory contains vendor-tree integration inputs for the v2 worker and
gateway. They are not a flashable package and have not been compiled by an
Android platform policy compiler in this repository.

## Fixed production contract

| Resource | Required value |
|---|---|
| Worker domain | `u:r:vendor_membridge_worker:s0` |
| Gateway domain | `u:r:vendor_membridge_gateway:s0` |
| Gateway executable | `/vendor/bin/membridge_gateway` |
| Token | `/data/vendor/membridge/membridge.token` |
| Init socket name/path | `membridge_v2` / `/dev/socket/membridge_v2` |
| Gateway AID | `AID_VENDOR_MEMBRIDGE_GATEWAY=2918` |
| Proxy AID | `AID_VENDOR_MEMBRIDGE_PROXY=2919` |
| Device node | `/dev/mem_rw`, mode `0600`, root-owned |

The production worker and gateway do not accept path or UID overrides. Only
`MEMBRIDGE_V2_TESTING` binaries retain the `/data/adb/membridge` fixture CLI.

## Files

- `../../v2/Android.bp`: 64-bit vendor `cc_binary` modules.
- `../../v2/init.membridge.rc`: disabled, oneshot worker service and init-owned
  stream socket.
- `config.fs`: vendor AID allocation and immutable binary metadata.
- `BoardConfigVendor.mk.fragment`: filesystem-config and policy directory hooks.
- `device-product.mk.fragment`: product package list.
- `ueventd.membridge.rc.fragment`: device-node DAC rule to merge into the
  target's active vendor or ODM `ueventd.rc`.
- `sepolicy/vendor/`: domains, device/socket/data types, file contexts, and the
  read-only ioctl allowlist.
- `validate-system-integration.ps1`: cross-file consistency and optional AID
  collision checks.

## Integration sequence

1. Place the MemBridge source under the Android source tree without changing
   the relative `v2/../membridge_protocol.h` relationship.
2. Add the two `BoardConfigVendor.mk.fragment` lines using the real device-tree
   path, and add `device-product.mk.fragment` to the product makefile.
3. Merge the ueventd rule into the file actually imported by the target.
   Installing the fragment under an arbitrary filename is not sufficient.
4. Recheck AID 2918/2919 against every platform, system_ext, product, vendor,
   and ODM filesystem-config source. The 2026-07-15 device image used 2901-2917
   in `/vendor/etc/passwd`, but that observation is not a substitute for a
   target-tree collision check.
5. Compile Soong modules and vendor policy in the matching Android tree. Resolve
   compile-time neverallow or public-policy differences there; do not copy a
   permissive allow rule from an AVC log without tracing the accessed object.
6. Provision exactly 32 nonzero token bytes at the fixed token path, owned by
   root with mode `0600`, then run `restorecon` and verify the token label.
7. Use a kernel that contains the session-gate ioctls and the dedicated
   `/dev/mem_rw` label. Start `vendor.membridge_worker` manually only after all
   preconditions pass. The service is deliberately `disabled` and `oneshot`.

## Required platform verification

Before enabling a proxy or NCM, verify at minimum:

```sh
ps -AZ | grep vendor_membridge
cat /proc/$(pidof membridge_worker)/status
cat /proc/$(pidof membridge_gateway)/status
ls -lZ /vendor/bin/membridge_* /data/vendor/membridge/membridge.token
ls -lZ /dev/mem_rw /dev/socket/membridge_v2
lsof -p $(pidof membridge_gateway)
```

The gateway must have zero capabilities and exactly descriptors 0, 1, 2 plus
its worker control channel before bootstrap. The worker must retain only
`CAP_KILL` and `CAP_SYS_PTRACE` after the gateway transition; SELinux restricts
its signal target to the gateway domain. The policy allows ioctl numbers
`0x4d03` through `0x4d06`; it intentionally excludes legacy single-read
`0x4d01` and write `0x4d02`.

The TLS proxy domain is intentionally not defined here because the current Go
proxy has not been rebuilt or integrated into the vendor tree. Its future policy
must receive only socket-path write permission and `connectto` permission to the
gateway domain. This v1 package must not be used to start USB NCM.

## Static validation

Run from Windows without compiling Android policy:

```powershell
D:\Neno-Ksu-GKI\tools\membridge\android\system\validate-system-integration.ps1
```

An optional pulled vendor passwd file can be checked with
`-InstalledVendorPasswdPath`. Static validation proves only internal agreement;
Soong, init, ueventd, SELinux policy, domain transition, and ioctl xperm behavior
still require the matching Android build and device test.
