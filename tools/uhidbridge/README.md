# UHID bridge

This is an explicit, visible virtual touchscreen for the `miro` Android device.
The Android daemon opens `/dev/uhid`, registers `Neno UHID Touchscreen`, and
therefore creates a normal HID/input device under `/sys` and `/dev/input/eventX`.
It does not hide the device, alter the physical `focaltech_ts` device, or write
to an existing input node.

## Components

```text
Windows uhid_client.py
    -> NCM TCP + TLS 1.3/mTLS (`uhid/1`)
    -> uhid-tls-bridge (UID 2919)
    -> /dev/socket/uhidbridge (root daemon)
    -> /dev/uhid
    -> hid-multitouch -> /dev/input/eventX
```

The C daemon accepts only `INFO`, `CREATE`, `TOUCH`, and `DESTROY`. It accepts
one local proxy peer at a time and destroys the virtual device when the peer
disconnects. The current descriptor exposes ten contacts with a 0..4095
logical range; Android scales this to the associated display (1440x3200 on the
current phone).

The NCM TLS bridge intentionally uses a separate `uhid/1` ALPN and a separate
port. It must be configured with the existing device mTLS materials and the
fixed NCM peer address. It never accepts a generic upstream path.

## Build the Android daemon

```powershell
powershell -ExecutionPolicy Bypass -File tools\uhidbridge\build.ps1
```

The build pins the UHID UAPI from `common-test/include/uapi/linux/uhid.h` and
produces `build/tools/uhidbridge/uhid_daemon` for arm64 Android.

## Device-side prototype

For a first root/KSU bring-up, install the binary into a trusted directory and
start it with a socket path that the TLS bridge can reach. The MemBridge KSU
product now packages both binaries under `/data/vendor/membridge/bin`, creates
`/dev/socket/uhidbridge` through init as mode `0660` with group UID 2919, and
uses dedicated daemon/proxy SELinux domains. Do not execute an uploaded binary
directly from `/data/local/tmp` outside a bounded prototype test.

The production-shaped processes are started separately:

```text
/vendor/bin/uhid_daemon
/vendor/bin/uhid_tls_bridge \
  --listen 192.168.42.1:27444 \
  --interface <NCM_IFACE> \
  --peer-ip 192.168.42.2 \
  --client-ca /data/vendor/uhidbridge/tls/ca-cert.pem \
  --cert /data/vendor/uhidbridge/tls/server-cert.pem \
  --key /data/vendor/uhidbridge/tls/server-key.pem \
  --client-allowlist /data/vendor/uhidbridge/tls/client-allowlist.txt
```

The bridge has no upstream/path override and always connects to
`/dev/socket/uhidbridge`. The daemon adopts and validates the init-provided
`ANDROID_SOCKET_uhidbridge` descriptor in product mode; its owner, group, mode,
type, and bound path must match before use. The product passes
`--require-init-socket`, so a missing init descriptor cannot fall back to an
ad-hoc bind. The default peer UID is the bridge
UID `2919`; a different peer UID is only available as an explicit local test
option. Platform-ROM integration still requires equivalent init, file contexts,
and SELinux policy compiled into the target Android tree.

## Host controls

The Python client accepts display pixels, fetches the UHID logical maxima from
`INFO`, and maps pixels to that range before sending touch reports. By default
it assumes the device's native portrait display is `1440x3200` and binds the
outbound socket to the NCM Host address `192.168.42.2`.

Use the same CurrentUser DPAPI credential store as the MemBridge lifecycle
tool. This decrypts the client material only for the current process and uses a
private temporary directory for Python's TLS certificate loader:

```powershell
python tools\uhidbridge\host\uhid_client.py `
  --credential-store "$env:LOCALAPPDATA\Neno\MemBridge\devices\<device-id>\generations\<generation>\host.mbcred"
```

The client keeps one authenticated connection open and accepts these commands:

```text
info
down 0 720 1600
move 0 740 1600
up 0 740 1600
destroy
quit
```

`CREATE` is issued automatically after the initial `INFO`. The pixel commands
are `down|move|up ID PIXEL_X PIXEL_Y`; the client prints both pixel and mapped
logical coordinates. For a clockwise-rotated display, add `--rotation 90`,
`180`, or `270`. A displayed-orientation crop can be supplied with
`--crop-left`, `--crop-top`, `--crop-right`, and `--crop-bottom`; right and
bottom are exclusive. Override `--device-width`/`--device-height` only when the
native panel dimensions differ.

For a standalone pairing instead of the DPAPI store, provide all four of
`--ca`, `--cert`, `--key`, and `--server-name`. Do not archive plaintext client
private keys.

After `create`, verify the normal registration path with `getevent -lp`,
`cat /proc/bus/input/devices`, and `dumpsys input`. The event number is dynamic.
