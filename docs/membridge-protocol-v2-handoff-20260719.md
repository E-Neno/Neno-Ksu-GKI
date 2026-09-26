# MemBridge Protocol v2 使用交接

**状态：** product `20260719-015813` 已完成 loopback 与真实 USB NCM 验收
**日期：** 2026-07-19
**设备：** `479dd1a7` / `miro` / slot `_a`
**事实源：** `D:\Neno-Ksu-GKI\docs\work-progress.md`

> **运维入口：** 本文记录 protocol v2 的产品和接口验收。当前 NCM 生命周期、ADB 不可用时的
> direct-proof 恢复、重启与重插处置以 [MemBridge USB NCM 运维手册](membridge-ncm-operations.md)
> 为准；本文中的产品目录和 ADB-first 恢复步骤均为 2026-07-19 历史快照。

这份文档是新的 Protocol v2 使用交接，不覆盖旧 NCM 运维文档
`docs/membridge-ncm-hwbp-handoff.md`。旧文档仍可作为 NCM lifecycle（生命周期）
历史参考，但它绑定旧产品 `20260718-004104`，不能再作为 v2/HWBP 使用入口。

## 1. 当前产品基线

- Product directory: `D:\Neno-Ksu-GKI\build\products\membridge-hwbp-product-20260719-015813`
- Product ZIP SHA-256: `31A41247F320A34324F318DD24608058EFD1F7EE352E4F8A6875A356E6FDBC59`
- Stage17 boot first 64 MiB: `3702881A69B09F4D7D620B7F440978484AD326533582C02526BE9DB1A815EC82`
- Active policy: `CD6596F8F12C21CBA791F58BDE97D55E340CF733C91886353734AF1E4472869C`
- Worker: `F2C72B7A0D2165F60A5914D66CFF879113F7FB7FF5B214D2C2307BAB5E962BFE`
- Gateway: `56DD4C5966B86B01F8AA1B61B2A8EA10BB8E1841CD7F0595F33265C7A36EE570`
- TLS proxy: `673A828E675905245A3BEF09AC828EF0814B0C1740A6ED46EB721692B83DAD91`
- HWBP client: `7883D964D8C622C46FC34D844B4CD3B9366CE46F9C685E88BFA511077BDC4505`
- Protocol v2 endpoint over NCM: `192.168.42.1:27443`
- Host NCM address: `192.168.42.2/30`, ActiveStore only

Resting state after final acceptance was intentionally online: USB `ncm,adb`, SELinux
`Enforcing`, no ADB forward, NCM peer firewall active, IPv4/IPv6 forwarding disabled,
and battery low but USB-powered.

## 2. NCM lifecycle

### Connect

Use the lifecycle controller, not direct proxy invocation:

```powershell
D:\Neno-Ksu-GKI\tools\membridge\lifecycle\membridge-lifecycle.ps1 `
  -Command connect -DeviceSerial 479dd1a7
```

Successful connect criteria:

- device status contains `usb=ncm,adb selinux=Enforcing`
- device status contains `ncm.state=ready`
- `vendor.membridge_worker=running`
- `vendor.membridge_tls_proxy_ncm0=running` or `vendor.membridge_tls_proxy_usb0=running`
- Host has exactly one `192.168.42.2/30` address in `ActiveStore`
- Host has no persistent `192.168.42.2` address in `PersistentStore`
- `adb forward --list` has no `27443` or `27444` MemBridge forward
- direct v2 `info` against `192.168.42.1:27443` returns daemon `3`, protocol `2`,
  capability `0x3ff`

The first connect and explicit disconnect can prompt Windows UAC. The elevated helper
only configures the USB NCM adapter; it does not receive DPAPI payloads, PEM keys,
tokens, certificates, or pairing material.

### Disconnect

```powershell
D:\Neno-Ksu-GKI\tools\membridge\lifecycle\membridge-lifecycle.ps1 `
  -Command disconnect -DeviceSerial 479dd1a7
```

Successful disconnect criteria:

- Host `ncm\active.json` is removed by the helper after DHCP rollback
- temporary `192.168.42.2/30` is gone
- device status contains `usb=adb selinux=Enforcing`
- device status contains `ncm.state=stopped`
- loopback proxy `vendor.membridge_tls_proxy=running`
- no ADB forward remains on `27443` or `27444`

Do not manually delete `%LOCALAPPDATA%\Neno\MemBridge\ncm\active.json`; it stores the
DHCP rollback baseline. If cleanup fails because the recorded adapter is missing,
keep the file and reconnect the same USB path so the helper can restore DHCP.

### Reboot recovery

If Windows reboots while NCM is connected:

1. Wait until ADB sees the exact serial.
2. Run `connect` again.
3. Approve UAC when requested.

The controller detects stale Host state or device `ncm.state=ready`, performs a full
teardown, restores DHCP, then creates a fresh NCM session. This can require two UAC
approvals: one for stale cleanup and one for the new adapter apply.

If the phone reboots while NCM is connected, wait for boot completion and run the same
`connect` command. Do not reboot, flash, or regenerate credentials just because NCM
is stale.

### ADB diagnostic fallback

Only use ADB transport for diagnosis:

```powershell
D:\Neno-Ksu-GKI\tools\membridge\lifecycle\membridge-lifecycle.ps1 `
  -Command connect -Transport adb -DeviceSerial 479dd1a7
```

This creates a temporary loopback forward to `127.0.0.1:27444`, verifies credentials,
and removes the forward. It is not the default data plane（数据面）.

## 3. mTLS and DPAPI credentials

Long-lived Host credentials live in the Windows CurrentUser DPAPI store:

```text
%LOCALAPPDATA%\Neno\MemBridge\devices\479dd1a7\
  state.json
  generations\<generation>\host.mbcred
  generations\<generation>\metadata.json
```

`host.mbcred` starts with magic `MBCRD001`; the rest is DPAPI-protected JSON using
entropy string `Neno MemBridge credential store v1`. The decrypted payload contains
the CA certificate, client certificate, client private key, and 32-byte token, but
callers must not print, archive, or copy those plaintext values.

Use `load_credential_store()` and `create_tls_context_pem()` from
`tools\membridge\membridge_client.py`. That path decrypts with DPAPI, loads TLS 1.3
client credentials, writes temporary PEM files only inside a private temp directory,
and removes them immediately after OpenSSL loads the chain.

Operational rules:

- Use `membridge-lifecycle.ps1 -Command status -DeviceSerial 479dd1a7` to discover the
  active `credential_store` path.
- Do not read or pass plaintext `membridge.token` from the product `pairing\` tree.
- After first pair/rotation is accepted, the product `pairing\` directory is bootstrap
  material only and should not be delivered as runtime credentials.
- Rotation/rollback/revoke are lifecycle operations; they must keep Host and device
  generations synchronized and leave no transaction journal.
- The device proxy accepts only client certificate SHA-256 fingerprints in the
  root-owned allowlist, not merely any certificate signed by the CA.

## 4. Protocol v2 wire contract

All integers are network byte order. The public TCP/TLS frame header is 20 bytes:

```text
magic[4] = "MBR1"
version  u16  = 2
command  u16
request  u32
length   u32
status   i32
payload  byte[length]
```

Top-level success has `status=0`. Top-level failure returns a negative Linux errno
and closes the client connection in the Python client. Batch item success stores the
positive byte count in each item status.

Command map:

| Command | Hex | Payload | Response |
| --- | ---: | --- | --- |
| `AUTH` | `0x01` | 32-byte token | empty |
| `PING` | `0x02` | caller bytes | same bytes |
| `INFO` | `0x03` | empty | 32-byte v2 info |
| `TARGET_OPEN` | `0x10` | `pid:u32, reserved:u32, expected_starttime:u64` | `handle:u64, starttime:u64` |
| `TARGET_CLOSE` | `0x11` | `handle:u64` | empty |
| `TARGET_BATCH_READ` | `0x12` | `handle:u64, count:u16, reserved:u16, reserved:u32`, then up to 128 items of `addr:u64, size:u16, reserved:u16` | count plus per-item status/data |
| `PROCESS_FIND` | `0x13` | exact NUL-terminated `comm[16]` | `count:u16, reserved:u16`, then up to 16 `pid:u32, reserved:u32, starttime:u64, comm[16]` records |
| `TARGET_MAPS` | `0x14` | `handle:u64, after_start:u64, capacity:u16, reserved:u16, reserved:u32` | `next_after_start:u64, count:u16, record_size:u16=96, flags:u32`, then up to 128 map records |
| `HWBP_ADD` | `0x20` | `target:u64, tid:u32, type:u32, addr:u64, len:u32, reserved:u32` | `breakpoint:u64` |
| `HWBP_ENABLE` | `0x21` | `breakpoint:u64` | empty |
| `HWBP_DISABLE` | `0x22` | `breakpoint:u64` | empty |
| `HWBP_CLEAR` | `0x23` | `breakpoint:u64`, or `0` for all | empty |
| `HWBP_GET_HITS` | `0x24` | `breakpoint:u64, after_sequence:u64, capacity:u16, wait_ms:u16, reserved:u32` | 40-byte header plus 352-byte records |
| `SESSION_RESET` | `0x25` | empty | empty |

`INFO` must decode to:

```text
daemon_version=3
protocol_version=2
capabilities includes 0x3ff
max_batch=128
max_read_size=256
port=0
max_targets=16
max_breakpoints=16
max_hits=64
hit_record_size=352
session_lease_ms=5000
max_wait_ms=1000
reserved fields=0
```

Capability `0x3ff` means:

- `0x001` batch ioctl
- `0x002` local only
- `0x004` privilege split
- `0x008` session gate
- `0x010` Unix upstream
- `0x020` protocol v2
- `0x040` unified device
- `0x080` target handles
- `0x100` HWBP control
- `0x200` HWBP hits

Optional capability `0x400` is `READ_DISCOVERY`. It is present only when the kernel
exports both kernel-backed read-only discovery ioctls. A live `0x3ff` endpoint remains
valid v2 but must return `-EOPNOTSUPP` for `PROCESS_FIND` and `TARGET_MAPS`; callers
must inspect `INFO` before using discovery. `TARGET_MAPS` map records are
`start:u64, end:u64, file_offset:u64, flags:u32, name_length:u16, reserved:u16,
basename[64]`. `flags & 1` in the response header means another page exists and
`next_after_start` equals the last returned mapping start.

## 5. Session, target, and mixed batch read

Client flow:

1. TLS 1.3 connect with ALPN `membridge/2`.
2. Send `AUTH` with the DPAPI-loaded token.
3. Send `INFO` and require the full v2 contract above.
4. If `INFO` includes `0x400`, use `PROCESS_FIND(name)` for exact leader `comm` lookup
   and retain its returned `(pid, starttime)` as the target identity.
5. `TARGET_OPEN(pid, expected_starttime)` asks the unified kernel driver to pin the live leader task,
   return a proc-compatible starttime, and map that kernel identity to an opaque handle.
6. Use `TARGET_MAPS(handle, after_start, capacity)` to enumerate bounded mapping pages.
7. Use `TARGET_BATCH_READ(handle, [(addr, size), ...])`.
8. `TARGET_CLOSE(handle)` when done, or `SESSION_RESET` for bulk cleanup.

Limits:

- maximum target handles per session: 16
- maximum batch items: 128
- maximum bytes per read item: 256
- zero address, zero size, oversized batch, address overflow, and stale target are errors
- target identity and TID membership are rechecked in kernel before read/HWBP operations

The final acceptance used mixed sizes `1/4/256` in one v2 target batch. A successful
batch item returns status equal to the requested byte count and data of that length.

## 6. HWBP flow

Use HWBP only through Protocol v2 unless running the offline packaged selftest.

Flow:

1. `TARGET_OPEN(pid)` for the process.
2. `HWBP_ADD(target, tid, addr, type, len)` where type is `r`, `w`, `rw`, or `x`.
3. Poll with `HWBP_GET_HITS(breakpoint, after_sequence=0, wait_ms=0)` before enabling;
   expected hit count is 0.
4. `HWBP_ENABLE(breakpoint)`.
5. Exercise the target thread.
6. `HWBP_GET_HITS(..., wait_ms<=1000)` until a hit arrives or timeout expires.
7. Validate hit fields: sequence increases, TGID/TID are positive, record size is 352,
   flags contain only known bits, and address/length/type match the breakpoint contract.
8. `HWBP_CLEAR(breakpoint)` or `HWBP_CLEAR(0)` for all breakpoints.
9. `TARGET_CLOSE(target)` or `SESSION_RESET`.

Breakpoint validation:

- read/write/read-write breakpoints require length `1`, `2`, `4`, or `8`
- data breakpoints must not cross an aligned 8-byte block
- execute breakpoints require 4-byte alignment and length `4`
- target TID must belong to the target TGID, otherwise `-EXDEV`

The final loopback and NCM acceptance both proved disabled-zero, enabled-one hit,
hit-field validation, clear, close, and reset.

## 7. Error codes and close rules

Protocol status uses negative Linux errno. These are the current source-level error
codes that may surface through v2 gateway/worker/common paths:

| Status | Meaning in this product |
| --- | --- |
| `-EACCES` | AUTH/token/certificate/session credential rejected, unauthorized peer, or session access denied |
| `-EAFNOSUPPORT` | Unix socket address family is not accepted |
| `-EALREADY` | AUTH sent after the connection is already authenticated |
| `-EBUSY` | session gate already active or resource busy |
| `-ECHILD` | gateway/worker child readiness or lifecycle failure |
| `-ECONNRESET` | control connection closed by peer |
| `-EEXIST` | target already open in this session |
| `-EFBIG` | trusted identity/status field exceeded parser limit |
| `-EINTR` | signal/interrupted wait |
| `-EINVAL` | malformed frame, invalid command shape, invalid PID/TID/address/length/reserved field |
| `-EIO` | backend read/ioctl/poll/control I/O failure |
| `-EMSGSIZE` | frame or payload exceeds the allowed size |
| `-ENAMETOOLONG` | constructed trusted path exceeds safe length |
| `-ENODATA` | required security/capability metadata missing |
| `-ENOMEM` | allocation failure |
| `-ENOENT` | target handle, breakpoint handle, or trusted path not found |
| `-ENOSPC` | target or breakpoint table full |
| `-ENOTSOCK` | expected Unix socket FD is not a socket |
| `-EOPNOTSUPP` | command unsupported for protocol/backend, including HWBP on non-unified backend |
| `-EOVERFLOW` | packet size conversion overflow |
| `-EPERM` | privilege/domain/capability/FD/path invariant failed |
| `-EPIPE` | control send failed because peer is gone |
| `-EPROTO` | protocol invariant violation or unexpected kernel/backend response |
| `-ESRCH` | kernel could not resolve a live target PID/TID |
| `-ESTALE` | PID starttime changed or target identity became stale |
| `-ETIMEDOUT` | startup/control/hit wait timeout |
| `-EXDEV` | TID does not belong to target TGID |

Close and reconnect rules:

- Python `MemBridgeRemoteError`, socket EOF, bad header, bad ALPN, mismatched request ID,
  oversized payload, or parser error closes the connection.
- Treat `-EACCES`, `-EPROTO`, bad ALPN, and response mismatch as fatal; create a fresh
  process/client and re-run `INFO` before retrying.
- Treat `-ESTALE` as target lifecycle churn: close/reset session, reopen the PID, and only
  continue if the new starttime is expected.
- Treat `-ENOENT` as a missing protocol handle/path. Treat `-ESRCH` as a missing live
  PID/TID; verify the process and focused SELinux ptrace AVC before retrying.
- Treat `-ETIMEDOUT` from hit polling as no hit within `wait_ms`; the connection can remain
  usable if the response was valid.
- After any worker/gateway restart, do not reuse target or breakpoint handles.

## 8. State machines

Connection state:

```text
closed -> tcp_connected -> tls_alpn_membridge_2 -> authenticated
authenticated -> info_verified -> v2_ready
v2_ready -> target_open -> hwbp_configured -> hwbp_enabled -> hit_polled
hit_polled -> hwbp_cleared -> target_closed -> v2_ready
any state -> session_reset -> v2_ready
any transport/protocol fatal -> closed
```

NCM state:

```text
adb/stopped
  -> ncm-up requested on device
  -> Host snapshot/apply via elevated helper
  -> direct mTLS readiness
  -> ready
ready
  -> disconnect/remove Host address/DHCP restore
  -> ncm-down --restore-adb
  -> adb/stopped
```

Credential state:

```text
unpaired -> pair -> active(current, optional previous)
active -> rotate -> active(new current, old current as previous)
active -> rollback -> active(previous as current)
active -> revoke -> revoked
pending/interrupted -> automatic reconciliation or device rollback before connect
```

## 9. Minimal Python example

This example uses the DPAPI credential store and real NCM endpoint. It does not print
or persist secrets.

```python
from pathlib import Path
import os
import sys

repo = Path(r"D:\Neno-Ksu-GKI")
sys.path.insert(0, str(repo / "tools" / "membridge"))

from membridge_client import (
    BreakpointType,
    MemBridgeClient,
    PROTOCOL_VERSION_V2,
    create_tls_context_pem,
    load_credential_store,
)

store = Path(
    os.path.expandvars(
        r"%LOCALAPPDATA%\Neno\MemBridge\devices\479dd1a7\generations\<generation>\host.mbcred"
    )
)
pid = 1234
tid = pid
base = 0x7000000000

credentials = load_credential_store(store)
context = create_tls_context_pem(credentials, protocol_version=PROTOCOL_VERSION_V2)

with MemBridgeClient(
    "192.168.42.1",
    credentials.token,
    port=27443,
    timeout=5.0,
    tls_context=context,
    server_name=credentials.server_name,
    protocol_version=PROTOCOL_VERSION_V2,
) as client:
    info = client.info()
    print(hex(info.capabilities), info.max_batch, info.max_read_size)
    target = client.open_target(pid)
    try:
        reads = client.batch_read_handle(target, [(base, 1), (base, 4), (base, 256)])
        print([result.status for result in reads])

        bp = client.add_breakpoint(target, tid, base, BreakpointType.READ, 4)
        try:
            print("disabled hits", len(client.get_hits(bp, wait_ms=0).hits))
            client.enable_breakpoint(bp)
            _ = client.batch_read_handle(target, [(base, 4)])
            hits = client.get_hits(bp, wait_ms=1000)
            print("enabled hits", len(hits.hits), "next", hits.next_sequence)
        finally:
            client.clear_breakpoints(bp)
    finally:
        client.close_target(target)
        client.reset_session()
```

Replace `<generation>`, `pid`, `tid`, and `base` with live values. When `INFO` carries
`0x400`, select `base` from a readable `TARGET_MAPS` record; the worker must not fall
back to cross-UID `/proc/<pid>/maps`.

## 10. Minimal command-line examples

Discover active credential path:

```powershell
D:\Neno-Ksu-GKI\tools\membridge\lifecycle\membridge-lifecycle.ps1 `
  -Command status -DeviceSerial 479dd1a7
```

Protocol v2 `INFO` over NCM:

```powershell
python D:\Neno-Ksu-GKI\tools\membridge\membridge_client.py `
  --host 192.168.42.1 --port 27443 --timeout 5 `
  --protocol-version 2 `
  --credential-store "$env:LOCALAPPDATA\Neno\MemBridge\devices\479dd1a7\generations\<generation>\host.mbcred" `
  info
```

Expected output shape:

```text
daemon=3 protocol=2 capabilities=0x3ff max_batch=128 max_read=256 port=0
```

Mixed read input file:

```text
0x<base> 1
0x<base> 4
0x<base> 256
```

Run:

```powershell
python D:\Neno-Ksu-GKI\tools\membridge\membridge_client.py `
  --host 192.168.42.1 --port 27443 --timeout 5 `
  --protocol-version 2 `
  --credential-store "$env:LOCALAPPDATA\Neno\MemBridge\devices\479dd1a7\generations\<generation>\host.mbcred" `
  read <PID> D:\Neno-Ksu-GKI\build\diagnostics\v2-read-requests.txt
```

The CLI exposes `info`, `ping`, `read`, exact-name `process-find`, and paged `maps`.
For discovery-capable deployments, use `process-find <comm>` first, then `maps <PID>`;
the latter opens one target handle and follows bounded pages until completion. HWBP
control remains available through the Python API above; do not add ad hoc raw socket
scripts for production use.

```powershell
python D:\Neno-Ksu-GKI\tools\membridge\membridge_client.py <same TLS arguments> `
  process-find <comm>
python D:\Neno-Ksu-GKI\tools\membridge\membridge_client.py <same TLS arguments> `
  maps <PID>
```

## 11. Unicorn integration

Recommended adapter boundary:

```python
class MemBridgeRegion:
    pid: int
    target_handle: int
    remote_base: int
    size: int
    perms: int
    local_cache: bytearray
    starttime: int

class MemBridgeFault:
    pc: int
    address: int
    size: int
    access: str
    errno: int | None
```

Recommended flow:

1. Connect once with Protocol v2 and verify `INFO`.
2. Open one target handle for the emulated process PID.
3. Build Unicorn memory regions from `TARGET_MAPS` snapshots returned for the same
   opened target handle; reject the integration when `INFO` lacks `0x400` rather than
   reading target `/proc` from the worker.
4. On first map or page fault, call `TARGET_BATCH_READ` in chunks up to 128 items and
   256 bytes per item; fill `local_cache`.
5. Keep Unicorn writes local unless a future write contract is explicitly introduced.
6. For watchpoint-assisted replay, install HWBP only around the exact region being
   observed, poll hits with bounded `wait_ms`, then clear immediately.
7. On `-ESTALE`, close/reset the session and rebuild the target mapping from a fresh PID
   starttime.
8. On any fatal protocol error, discard all remote handles and reconnect.

Do not expose raw kernel node names, tokens, private keys, or worker file descriptors to
Unicorn integrations. The integration boundary is target handle plus read/HWBP commands.

## 12. LKM-MCP boundary

Future LKM-MCP should sit above Protocol v2, not beside the worker:

- MCP may expose `status`, `connect`, `disconnect`, `info`, `open_target`,
  `batch_read`, `add_hwbp`, `enable_hwbp`, `poll_hwbp`, `clear_hwbp`, `close_target`,
  and `reset_session`.
- MCP must load credentials only through the DPAPI store and must never return token,
  PEM, private key, CA key, allowlist private material, or decrypted credential JSON.
- MCP must not expose memory write, raw ioctl, raw `/dev/zx*`, old `/dev/mem_rw`,
  boot flashing, module install, credential rotation, revoke, or firewall edits unless a
  separate signed administrative workflow is designed and accepted.
- MCP should own request correlation, bounded timeouts, session cleanup, redacted logs,
  and reconnect policy.
- MCP should model target and breakpoint handles as scoped resources tied to one live
  connection. Handles are invalid after reconnect, worker restart, `SESSION_RESET`, or
  target close.
- MCP output should include status numbers and errno names, but not secret-bearing
  command lines.

## 13. True-device acceptance commands

Read-only identity and state:

```powershell
adb -s 479dd1a7 get-state
adb -s 479dd1a7 shell getprop ro.product.device
adb -s 479dd1a7 shell getprop ro.boot.slot_suffix
adb -s 479dd1a7 shell getenforce
adb -s 479dd1a7 shell su -c '/data/vendor/membridge/bin/membridge-productctl status'
```

Expected:

```text
device
miro
_a
Enforcing
usb=ncm,adb selinux=Enforcing
ncm.state=ready
vendor.membridge_worker=running
vendor.membridge_gateway=running
vendor.membridge_tls_proxy_ncm0=running
```

Host NCM state:

```powershell
Get-NetIPAddress -IPAddress 192.168.42.2 -AddressFamily IPv4 |
  Format-Table InterfaceAlias,InterfaceIndex,IPAddress,PrefixLength,PolicyStore

adb forward --list
```

Expected:

```text
192.168.42.2 appears exactly once with PrefixLength 30 and PolicyStore ActiveStore
no tcp:27443 or tcp:27444 MemBridge forward
```

Protocol v2 NCM `INFO`:

```powershell
python D:\Neno-Ksu-GKI\tools\membridge\membridge_client.py `
  --host 192.168.42.1 --port 27443 --timeout 5 `
  --protocol-version 2 `
  --credential-store "$env:LOCALAPPDATA\Neno\MemBridge\devices\479dd1a7\generations\<generation>\host.mbcred" `
  info
```

Expected:

```text
daemon=3 protocol=2 capabilities=0x3ff max_batch=128 max_read=256 port=0
```

Latency smoke:

```powershell
python D:\Neno-Ksu-GKI\tools\membridge\membridge_client.py `
  --host 192.168.42.1 --port 27443 --timeout 5 `
  --protocol-version 2 `
  --credential-store "$env:LOCALAPPDATA\Neno\MemBridge\devices\479dd1a7\generations\<generation>\host.mbcred" `
  ping
```

Accepted final observation was `0.630 ms`; any small positive millisecond value with a
valid response is a smoke pass. Use `measure-ncm.py` for a real baseline.

AVC and boundaries:

```powershell
adb -s 479dd1a7 shell su -c 'logcat -b kernel -d | grep -E "membridge|hwbp|zxyqca|avc: denied"'
adb -s 479dd1a7 shell su -c 'cat /proc/$(pidof membridge_worker)/status | grep -E "CapEff|NoNewPrivs"'
adb -s 479dd1a7 shell su -c 'cat /proc/$(pidof membridge_gateway)/status | grep -E "CapEff|NoNewPrivs"'
```

Expected:

```text
no relevant MemBridge/HWBP AVC denials
worker CapEff contains only CAP_KILL|CAP_SYS_PTRACE; NoNewPrivs=1
gateway CapEff=0; NoNewPrivs=1
```

## 14. What is stale from old products

Old product `20260718-004104` is obsolete for Protocol v2 operations:

- It validated credential lifecycle and earlier NCM plumbing, but not the final
  protocol-v2 unified HWBP broker over real NCM.
- Its documented capability `0x1f` is protocol v1 and is stale. Protocol v2 requires
  daemon `3`, protocol `2`, capability `0x3ff`.
- Its ZIP hash `A8BAE189...8ABF4`, candidate boot `CF1AB0E6...9A178`, and old policy
  hash are not the active accepted baseline.
- Its old gateway had the v2 `SESSION_OPEN` receive-capacity bug. Product `011659`
  fixed the gateway; product `015813` temporarily added target-domain proc metadata
  rules before target identity moved into the kernel boundary.
- Old loopback or ADB-forward readiness probes that look only for `daemon=2` are v1
  compatibility checks, not v2 acceptance.
- Old protocol v1 `BATCH_READ(pid, items)` without target handles is retained only as
  a transition fallback. New code should open a target handle and use
  `TARGET_BATCH_READ`.
- Old direct NCM shell scripts under `tools\membridge\android\membridge-ncm.sh` remain
  disabled historical material; use `membridge-lifecycle.ps1`.
- Gateway/proxy receive no target permissions. The worker retains only
  target-domain `process ptrace`, which the unified kernel driver enforces through
  `ptrace_may_access`; it has no target-domain proc directory/file access.

## 15. Read-only discovery extension (2026-07-20)

The source tree now contains the bounded `PROCESS_FIND`/`TARGET_MAPS` extension and the
platform xperm entries for `0x4828` and `0x4829`. It passed Python wire tests, NDK
warnings-as-errors compilation, kernel-source invariants, and platform static policy
validation. It is not deployed: the current direct NCM endpoint still advertises
`0x3ff`, so do not issue these commands against it until a rebuilt kernel/product and
`INFO` capability `0x400` have been accepted under SELinux Enforcing.

Still valid from older docs:

- Do not flash boot unless doing a separately gated kernel phase.
- Do not print or archive plaintext secrets.
- Preserve ADB as recovery/control path.
- Keep NCM online at closeout unless a state transition is explicitly requested.
- Platform policy still needs compilation in the matching Android ROM/device tree and
  `neverallow` checking; KernelSU parse success is not a platform-policy substitute.
