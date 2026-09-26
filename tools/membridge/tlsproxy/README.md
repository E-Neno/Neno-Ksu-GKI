# MemBridge TLS proxy

The Go proxy terminates TLS 1.3 mutual authentication and forwards the v2
framed protocol to the protected Unix socket `/dev/socket/membridge_v2`. It
loads credentials as root, verifies the certificate allowlist and peer policy,
then drops to the dedicated proxy UID. The active product exposes only the
loopback listener and the dynamically configured SoftAP listener on port
27443.

The project-owned USB NCM and UHID transports were removed from the active
product. The old NCM/UHID sources and build helpers are retained only under
`archive/removal-legacy-20260831` as provenance; they are not included by
`go build ./...`, the module builder, or the active init configuration.

## Build and test

Use the pinned Go toolchain when available:

```powershell
$go = 'D:\Neno-Ksu-GKI\build\toolchains\go1.26.5\go\bin\go.exe'
$env:CGO_ENABLED = '0'
$env:GOMAXPROCS = '1'
& $go test -p=1 -count=1 ./...
& $go vet -p=1 ./...
Remove-Item Env:CGO_ENABLED,Env:GOMAXPROCS -ErrorAction SilentlyContinue
```

The proxy accepts the root-owned `listen-runtime`, `peer-ip-file`, and
`softap-commit-file` inputs produced by `productctl`. It rejects wildcard or
public interface addresses, unverified client certificates, and invalid
commit markers. No NCM commit file or NCM USB function is part of the active
contract.
