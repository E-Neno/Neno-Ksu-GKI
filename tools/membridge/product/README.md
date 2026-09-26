# MemBridge SoftAP + LAN product

当前产品线只保留：

- MemBridge worker/gateway/HWBP
- loopback TLS proxy
- 动态 SoftAP transport
- 可选 LAN transport
- DFM Overlay 的 `overlay.transport` contract

UHID、USB NCM 以及对应的 init service、binary、firewall、credential
transaction 已从 active product path 移除。KernelSU `post-fs-data.sh` 和
`uninstall.sh` 不再尝试启动或清理这些旧 transport。

## 构建

使用模块构建器：

```powershell
pwsh.exe -NoLogo -NoProfile -NonInteractive -File `
  D:\Neno-Ksu-GKI\tools\membridge\product\build-lan-product.ps1 `
  -Worker D:\path\to\membridge_worker `
  -Gateway D:\path\to\membridge_gateway `
  -Proxy D:\path\to\membridge_tls_proxy `
  -Hwbp D:\path\to\hwbp_client `
  -PairingDevice D:\path\to\device
```

`PairingDevice` 必须包含：

```text
membridge.token
ca-cert.pem
server-cert.pem
server-key.pem
client-allowlist.txt
```

构建器会检查 active module 文件是否含有 UHID/NCM token，检查 LAN init
services 和 productctl dispatch，并生成带 SHA-256 清单的 KernelSU module ZIP。

产物不会自动部署到设备。当前设备运行态验证仍通过 Gateway MCP：

```text
zcr521_gateway -> stack_status
zcr521_gateway -> membridge_reconcile
zcr521_gateway -> overlay_test()
```

旧的 `build-product.ps1` 已停用，避免重新生成含已退休 transport 的旧产品。
