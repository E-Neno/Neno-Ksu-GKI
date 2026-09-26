# MemBridge + HWBP NCM 交接

**状态：** 已验收，可长期使用（single Host，单主机）
**日期：** 2026-07-18
**设备：** `479dd1a7` / `miro` / slot `_a`
**技术事实源：** `D:\Neno-Ksu-GKI\docs\work-progress.md`

> **历史快照：** 本文记录 2026-07-18 的产品和验收状态，文中的 ifIndex、产品号与
> ADB 操作前提不是当前实时事实。日常连接、重启、重插和故障处置请使用
> [MemBridge USB NCM 运维手册](membridge-ncm-operations.md)。

## 1. 结论

USB NCM 已成为默认数据面（data plane）。ADB 只保留首次配对、生命周期控制、诊断后备和故障恢复。当前手机和 Windows 均已通过直接 mTLS（双向 TLS）连接验收，HWBP（硬件断点）在 NCM 切换后仍通过 packaged selftest。

当前不需要重新刷 boot，也不需要重新生成或替换凭据。

## 2. 当前在线状态

- Device USB：`ncm,adb`
- Device endpoint：`192.168.42.1:27443`，监听在 `usb0`
- Host adapter：`UsbNcm Host Device`，Windows alias `以太网 3`，当前 ifIndex `5`
- Host address：`192.168.42.2/30`，仅 ActiveStore；PersistentStore 中无该地址
- DHCP rollback baseline：`Enabled`
- SELinux：`Enforcing`
- NCM state：`ready`
- Credentials：`active`；current/previous generation 保持已验收值
- ADB forward：空
- Worker/gateway/proxy：专用 SELinux domain；gateway/proxy UID/GID `2918/2919`，capabilities 为 0，`NoNewPrivs=1`
- HWBP node：随机 `zx*` 节点，当前标签为 `vendor_hwbp_device`

不要把上面的 ifIndex 当成永久值；Windows 重枚举后可能变化，helper 按 InterfaceGuid/PNP identity（设备身份）选择网卡。

## 3. 交付物和改动

- [lifecycle controller](D:/Neno-Ksu-GKI/tools/membridge/lifecycle/membridge-lifecycle.ps1)：默认 `-Transport ncm`，显式 `-Transport adb` 诊断后备，`connect`/`disconnect`、UAC、stale-state reconcile（陈旧状态对账）和 direct mTLS readiness。
- [Windows NCM helper](D:/Neno-Ksu-GKI/tools/membridge/lifecycle/membridge-ncm-host.ps1)：唯一 USB 网卡选择、ActiveStore IP、DHCP baseline、失败回滚和残留清理；不接触凭据。
- [低内存 benchmark](D:/Neno-Ksu-GKI/tools/membridge/lifecycle/measure-ncm.py)：一个 Python 进程复用一个 mTLS 连接，避免启动数百个短进程。
- [NCM lifecycle tests](D:/Neno-Ksu-GKI/tools/membridge/lifecycle/test-ncm-lifecycle.ps1)：PowerShell AST、网卡选择、readiness、回滚/清理顺序和 snapshot 覆盖测试。
- [产品说明](D:/Neno-Ksu-GKI/tools/membridge/product/README.md)
- 最终产品目录：`D:\Neno-Ksu-GKI\build\products\membridge-hwbp-product-20260718-004104`
- ZIP SHA-256：`A8BAE189E8099861EACA1BC32CE28A633A74EF4E2D711E92202BDA0CBC28ABF4`
- Candidate boot 前 64 MiB：`CF1AB0E6...9A178`
- Rollback boot：`A12F554B...B4771B4`

交接文档不保存 token、私钥、CA key、DPAPI 明文或 pairing 临时目录。

## 4. 日常操作

### 4.1 连接 NCM

手机保持解锁并开启 USB 调试，ADB 能看到准确 serial 后运行：

```powershell
D:\Neno-Ksu-GKI\tools\membridge\lifecycle\membridge-lifecycle.ps1 `
  -Command connect -DeviceSerial 479dd1a7
```

首次连接或 teardown 可能弹 Windows UAC。批准后 helper 会识别唯一新 USB 网卡，配置临时 `192.168.42.2/30`，然后 lifecycle 用 DPAPI credential store 直连 `192.168.42.1:27443`。

### 4.2 断开并恢复 ADB

```powershell
D:\Neno-Ksu-GKI\tools\membridge\lifecycle\membridge-lifecycle.ps1 `
  -Command disconnect -DeviceSerial 479dd1a7
```

成功条件：Host active state 删除、临时地址删除、DHCP 恢复、设备变为 USB `adb`、NCM `stopped`、loopback proxy running。

### 4.3 状态检查

```powershell
D:\Neno-Ksu-GKI\tools\membridge\lifecycle\membridge-lifecycle.ps1 `
  -Command status -DeviceSerial 479dd1a7

adb -s 479dd1a7 shell su -c '/data/vendor/membridge/bin/membridge-productctl status'
```

### 4.4 明确的 ADB 诊断后备

仅在 NCM 不可用时使用：

```powershell
D:\Neno-Ksu-GKI\tools\membridge\lifecycle\membridge-lifecycle.ps1 `
  -Command connect -Transport adb -DeviceSerial 479dd1a7
```

这条路径只建立临时 loopback forward，完成验证后移除；它不是默认数据面。

## 5. 低内存性能采样

先通过 ADB 找一个已确认可读的 offset-zero 映射，例如 `surfaceflinger`：

```powershell
adb -s 479dd1a7 shell pidof surfaceflinger
adb -s 479dd1a7 shell su -c 'head -n 1 /proc/<PID>/maps'
```

然后把映射起始地址作为 `--base`，使用当前 DPAPI store：

```powershell
python D:\Neno-Ksu-GKI\tools\membridge\lifecycle\measure-ncm.py `
  --credential-store "$env:LOCALAPPDATA\Neno\MemBridge\devices\479dd1a7\generations\<CURRENT>\host.mbcred" `
  --pid <PID> --base <BASE> --ping-samples 200 --batch-samples 100 --batch-count 128
```

已完成的一组 loaded-system（有负载系统）结果：

- PING 200 次：p50 `2.936 ms`，p95 `6.619 ms`
- 128-item batch 100 次：p50 `3.601 ms`，p95 `7.218 ms`
- 12,800 个读取项全部成功，首项为 ELF magic `7f454c46`

这不是硬件极限；当 Windows 内存压力较低时再做 unloaded baseline（空载基线）。不要循环启动 one-shot client。

## 6. HWBP 验收和恢复

运行 packaged selftest：

```powershell
adb -s 479dd1a7 shell su -c '/data/vendor/membridge/bin/membridge-productctl hwbp-selftest system_worker'
```

预期输出包含 `selftest: PASS`。selftest 会短暂安装并清除一个 watchpoint（观察点），不是永久配置。

若 ADB 消失：先恢复物理连接、解锁和 USB 调试；不要刷 boot。若 Windows 重启时 NCM 曾在线，重新执行 `connect`，controller 会发现 retained `active.json` 或 device `ncm.state=ready`，先 teardown 再新建连接，可能需要两次 UAC。

**不要手动删除** `%LOCALAPPDATA%\Neno\MemBridge\ncm\active.json`，它保存 DHCP rollback baseline。只有 `disconnect` 成功后才应由 helper 删除。

## 7. 安全和边界

- NCM firewall 只允许 peer `192.168.42.2` 访问 device `192.168.42.1:27443`；IPv4/IPv6 forwarding 被丢弃。
- TLS、token、session gate 和证书 fingerprint allowlist 仍在 Android 用户态边界内；内核只提供最小读取授权。
- 单 Host enrollment 已完成；multi-Host、无 ADB bootstrap、跨重装 DPAPI 灾备未实现。
- 当前客户端证书应在 2028-07-17 前轮换。
- 完整 ROM/device tree 平台编译集成仍未完成；当前交付是设备专用 KernelSU product。

## 8. 验证证据索引

- 主进度与所有 checkpoint：[work-progress.md](D:/Neno-Ksu-GKI/docs/work-progress.md)
- HWBP 矩阵日志：`D:\Neno-Ksu-GKI\build\diagnostics\hwbp-matrix-20260717-011238.log`
- 产品 README：[tools/membridge/product/README.md](D:/Neno-Ksu-GKI/tools/membridge/product/README.md)
- Notion 项目：`K80 Pro 内核与 membridge`
- Notion NCM 任务：`启用 USB NCM 并完成 Windows 端延迟验收`

本地仓库和 `work-progress.md` 是技术事实源；Notion 只维护项目状态、任务、决策和交接索引。
