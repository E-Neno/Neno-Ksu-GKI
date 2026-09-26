# MemBridge USB NCM 运维手册

**状态：** NCM 与物理 ADB 使用同一个 USB composite（组合设备）；NCM 仅承载 MemBridge 数据面。
**适用设备：** `479dd1a7` / `miro`
**技术事实源：** [work-progress.md](work-progress.md)
**历史交接：** [NCM + HWBP handoff](membridge-ncm-hwbp-handoff.md)、[Protocol v2 handoff](membridge-protocol-v2-handoff-20260719.md)

本手册是日常运维入口。历史交接中的产品号、ifIndex、性能数据和 ADB 前提都是当时的
快照，不能代替本手册的实时判定。

当 `adb devices` 显示 mDNS transport serial（例如
`adb-479dd1a7-..._adb-tls-connect._tcp`）时，`-DeviceSerial` 仍传该 transport
serial，另加 `-CredentialDeviceId 479dd1a7` 指向稳定的本地凭据目录。普通 USB serial
与凭据设备 ID 相同时不需要该参数。

## 1. 运行边界

- 数据面使用 USB CDC-NCM：设备 `192.168.42.1:27443`，Host `192.168.42.2/30`。
- 并行 ADB 使用同一 USB composite 的 MI_00 物理接口；NCM 是 MI_01，仅承载
  MemBridge `192.168.42.1:27443`，不启用 TCP 5555。
- 生命周期以物理 UsbNcm PNP identity（设备身份）、Host Preferred IPv4 地址和源地址绑定的
  protocol-v2 INFO 作为 live proof（实时证明）。不按历史 ifIndex 判定。
- ADB 是诊断和设备控制通道，不是 NCM 可用性的前提。当前 `adb devices` 为空时，状态会显示
  `ncm_device_state=unknown`，但直连 INFO 成功仍可使 `ncm_data_plane=ready`。
- 当前设备配置仍是 `ncm,adb`，不是 NCM-only。不要在当前会话手工关闭 USB 调试、修改
  `sys.usb.*`、删除 NCM 状态文件或手动配 IP。
- NCM ready 后，`adb devices -l` 应继续显示 MI_00 的物理 USB transport（传输）。首次
  物理 ADB 连接仍可能要求接受 Android RSA 调试密钥确认；不要执行 `adb connect` 到 NCM IP。
- MemBridge 网络协议没有 shell、任意文件写入、重启或 USB 配置接口。它不能替代设备救援路径；
  bootloader、fastboot 和恢复环境仍是最后恢复手段。

## 2. 正常状态

运行：

```powershell
D:\Neno-Ksu-GKI\tools\membridge\lifecycle\membridge-lifecycle.ps1 `
  -Command status -DeviceSerial 479dd1a7
```

当前可用 NCM 的最低条件：

```text
ncm_record_state=retained
ncm_host_l3=ready
ncm_direct_info=ready
ncm_data_plane=ready
ncm_adb_forward=clear
ncm_recovery_required=clear
```

`ncm_device_state=ready` 是额外设备侧证据；`unknown` 表示 ADB 检查不可用，不能单独视为
NCM 失败。此时只有在 `ncm_direct_info=ready` 且 Host L3 为 `ready` 时，数据面才可判定为
可用。

并行 ADB 的检查使用物理 USB transport：

```powershell
adb devices -l
adb -s 479dd1a7 shell getprop sys.usb.config
```

预期 `sys.usb.config=ncm,adb`，且 Windows 同时存在 MI_00 ADB 与 MI_01 UsbNcm。
NCM 生命周期不会修改 `service.adb.tcp.port` 或重启 `adbd`。

## 3. 日常连接

### 已有 NCM 会话

正常执行同一入口：

```powershell
D:\Neno-Ksu-GKI\tools\membridge\lifecycle\membridge-lifecycle.ps1 `
  -Command connect -DeviceSerial 479dd1a7 -Transport ncm
```

若已经满足直连证明，预期输出为：

```text
transport=ncm state=already-connected endpoint=192.168.42.1:27443
```

没有 ADB 时出现 `ADB device inspection is unavailable` 警告是诊断提示，不会回滚一个已经
通过源地址绑定 INFO 的会话。

### USB NCM 已枚举但 Host 未配置

这通常发生在 Windows 重启或电缆重插之后。优先仍运行 `connect`；它会识别精确的 UsbNcm
PNP 函数，清理旧 Host 回滚记录后重新接管地址。首次配置会请求 Windows UAC。

若需要只执行该恢复路径：

```powershell
D:\Neno-Ksu-GKI\tools\membridge\lifecycle\membridge-lifecycle.ps1 `
  -Command recover-ncm -DeviceSerial 479dd1a7
```

`recover-ncm` 只接受一个已连接的 `UsbNcm Host Device`，且 PNP identity 必须匹配
`VID_05C6:PID_908C, MI_01`。它会记录 DHCP 原状态、等待 `192.168.42.2/30` 变为
Preferred、验证 direct mTLS；验证失败会移除临时地址并恢复 DHCP。

### 从 ADB 基线建立 NCM

没有现存 NCM 网卡时，`connect` 会使用 ADB 请求设备侧 init-owned（init 托管）NCM setup。
它需要设备已解锁、ADB 可见且 serial 正确。成功后由 Host helper 配置唯一的新 USB NCM 网卡，
不使用固定 ifIndex。

新建连接只有在 Host `192.168.42.2/30` 配置完成，并且来源绑定、mTLS、证书 allowlist、
protocol AUTH 与设备 gateway 身份全部通过后，设备才把 `ncm.state` 从 `awaiting-host`
提交为 `ready`。在 120 秒内没有收到这条 Host 证明时，init-owned setup 会自行停止 NCM
proxy、地址和防火墙并恢复 ADB，不依赖 Host 在 ADB 已断开后再发回切命令。

若 `connect` 失败，Host 会先等待并确认设备已经回到 `usb=adb`、`ncm.state=stopped`，随后
才撤销 Host `/30`。如果设备恢复无法确认，Host 保留 `active.json` 和现有 `/30`，写入
`recovery-required.json` 并返回明确的 `NCM recovery-required` 错误；它不会把事务伪装成
普通 stopped/clean。下一次 `connect` 或 `disconnect` 必须先确认 ADB 恢复并完成该恢复记录，
之后才能开始新事务。

当前 `miro` ROM 的 vendor-init 用 `configs/b.1/f1`/`f2` 链接 NCM 与 ADB function；控制器
同时识别这些 `fN` 链接和 gadget-HAL 的 `function*` 链接。看到
`failure=state-or-function-not-observed` 时，先看同一诊断快照中的 `usb.state` 与
`usb.udc_state`。init-owned service 不可靠地拥有 configfs 遍历权限，因此主确认条件是
`sys.usb.state=ncm,adb` 与 UDC `configured`；ROM 只会在链接完 function 后写入该 state。
`fN`/`function*` 是附加诊断回退，不能单独据旧的 `ncm.0-not-linked` 文字判断 ROM 未配置 NCM。

## 4. 并行 ADB 与断开

`ncm,adb` 是一个 USB composite（组合设备）：Windows 会同时枚举 MI_00 的物理 ADB
接口和 MI_01 的 UsbNcm 网卡。ADB 始终使用物理 USB transport；NCM 只承载
MemBridge `192.168.42.1:27443`，不启用 TCP 5555，也不会修改 `adbd` 配置。

首次看到 `VID_05C6:PID_908C&MI_00` 时，Windows 可使用通用 WinUSB 驱动。该驱动必须
带 Android ADB 的 DeviceInterface GUID（设备接口标识）`{F72FE0D4-CBCB-407D-8814-9ED673D0DD6B}`，
否则设备管理器会显示 `ADB Interface`，但 `adb devices` 为空。Host 同时应在
`%USERPROFILE%\.android\adb_usb.ini` 中包含 `0x05c6`。完成一次 GUID 注册并重启该
MI_00 function 后，后续同一 USB 端口的枚举会保留设置；不需要启用 TCP 5555。

```powershell
adb devices -l
adb -s 479dd1a7 shell getprop sys.usb.config
```

只有 ADB 可用时执行：

```powershell
D:\Neno-Ksu-GKI\tools\membridge\lifecycle\membridge-lifecycle.ps1 `
  -Command disconnect -DeviceSerial 479dd1a7
```

预期结果：Host 临时地址移除、DHCP 恢复、设备回到 `usb=adb`、NCM 状态为 `stopped`，回环
proxy 运行，且没有 MemBridge ADB forward。

通过物理 ADB transport 运行 `disconnect`。该操作需要设备端
`productctl ncm-down --restore-adb`；若 ADB 未附着，优先让手机正常重启回 ROM USB
基线，而不是手工删除 Host 状态文件。

已实测的异常路径：若 `disconnect` 已经清理 Host `/30`，随后因 ADB 子接口未枚举而超时，
设备可能仍保持 NCM 数据面。此时不要重复 `disconnect`，也不要手工删除状态文件；先执行
`recover-ncm` 恢复 Host 数据面，再让手机正常重启以回到可管理的 ADB 基线。

## 5. 重启和重插

| 事件 | 预期 | 运维动作 |
| --- | --- | --- |
| 仅重启 Windows | Host ActiveStore 地址会消失；设备 NCM 可能仍在。 | 登录后执行 `connect`，批准 UAC；必要时用 `recover-ncm`。 |
| 仅重插 USB | watchdog 会等待链路；若已配置 gadget 漂回 ADB VID/PID，则由 ROM init 重组 `05C6:908C` 后恢复数据面。Host 网卡仍可能换 ifIndex。 | 等待 NCM 重新枚举后执行 `connect`；以 PNP/GUID 和 direct proof 为准。 |
| 仅重启手机 | 现有 NCM 会断开，ROM 通常回到 ADB/configfs 基线。 | 等待 ADB 可见后执行 `connect`。 |
| 手机和 Windows 都重启 | 两侧都失去当前会话。 | 等待 ADB 基线，再执行 `connect`。 |

2026-07-25 已完成最终包的一次实机电缆重插：NCM PNP 于 `05:50:03.674` 消失，
`05:50:06.346` 以同一 `05C6:908C` composite 和 NCM/ADB 子接口返回；随后普通 `connect`
报告 `already-connected`，独立源绑定 INFO 返回 `daemon=3 protocol=2 capabilities=0x7ff`。
重插后仍应先运行 `status`，确认 `ncm_host_l3=ready`，再开始调试工作。

## 6. 故障处置

| 状态或现象 | 含义 | 动作 |
| --- | --- | --- |
| `ncm_data_plane=ready` | Host 和 mTLS 端点已证明可用。 | 保持连接；不要因 ADB `unknown` 进行 teardown。 |
| `host-address-missing` 或 `ncm_host_l3=stale` | 回滚记录存在但 Host `/30` 已丢失。 | 若 UsbNcm 已存在，执行 `connect` 或 `recover-ncm`。 |
| `ncm_direct_info=stale` | Host 有地址但 mTLS 端点不可用。 | 不要手工改 IP；等待后重试 `connect`。若仍失败且 ADB 可用，执行 `disconnect` 后重新 `connect`。 |
| ADB PNP 正常但 `adb devices` 为空 | 物理 ADB 控制面未附着。 | 检查设备是否解锁、USB 调试授权及 Windows MI_00 状态；不要启用 TCP 5555 或修改 NCM 地址。 |
| MI_00 显示 `ADB Interface`，但 class 是 `USBDevice`/`winusb.inf` 且 `adb devices` 为空 | 通用 WinUSB 缺少 Android ADB 接口 GUID。 | 注册 `{F72FE0D4-CBCB-407D-8814-9ED673D0DD6B}` 到该 MI_00 的 `DeviceInterfaceGUIDs`，重启该 Host function，再重启本机 ADB server。 |
| `recover-ncm` 自动回滚 | 设备端端点没有通过 direct mTLS。 | Host DHCP 已恢复；检查电缆/供电并在 ADB 基线可用后走正常 `connect`。 |
| `disconnect` 等待 ADB 超时 | 设备恢复未经确认，Host 现场保持不变。 | 保持 USB 连接并等待设备自动回切；再次运行 `disconnect` 完成确认和 Host 清理。 |
| `ncm_recovery_required=present` | 上次失败后没有确认设备恢复 ADB，Host 现场被故意保留。 | 设备自动回切后再次运行 `connect` 或 `disconnect`。工具会先核验 `usb=adb`、`stopped`，再清理 Host 状态。 |
| `sys.usb.state=ncm,adb` 但 Host 只出现 `18D1:4E11` | function 链接与实际 USB descriptor 分裂。 | 新 watchdog 会在 UDC=`configured` 时重组；等待约 30 秒后再查 PNP。仍未恢复时，重启手机回 ADB 基线并读取 `ncm.diagnostics`。 |

禁止操作：

- 不要手工删除 `%LOCALAPPDATA%\Neno\MemBridge\ncm\active.json`。
- 不要把 `192.168.42.2/30` 写入 PersistentStore，也不要手工修改 Windows DHCP。
- 不要把流量路由到 Meta/WLAN 后仍宣称 NCM 直连；客户端必须保持源地址绑定。
- 不要在没有新的 init-owned NCM-only 控制器和已验证回滚路径前关闭 USB 调试。

## 7. NCM-only 后续条件

NCM 可以承载受限的管理 RPC（控制接口），但当前产品只暴露 MemBridge 调试协议，故不能通过
NCM 修改自身 USB 配置。切换到纯 `ncm` 前必须在可用 ADB 管理窗口中完成以下工作：

1. 部署只允许固定状态、日志和恢复动作的 control broker（控制代理），不开放任意 root shell。
2. 为控制 RPC 使用独立 mTLS 权限、nonce（一次性随机数）和审计日志。
3. 验证 `ncm` gadget、`usb0` 地址、NCM proxy、Host 接管和设备侧回滚。
4. 通过物理重插、Windows 重启和手机重启复验后，才关闭 USB 调试。

## 8. 关联实现

- [Host lifecycle](../tools/membridge/lifecycle/membridge-lifecycle.ps1)
- [Host NCM helper](../tools/membridge/lifecycle/membridge-ncm-host.ps1)
- [Device product controller](../tools/membridge/android/ksu-module/system/vendor/bin/membridge-productctl)
- [init service definitions](../tools/membridge/android/ksu-module/initrc/membridge.rc)
- [Protocol v2 handoff](membridge-protocol-v2-handoff-20260719.md)

本手册不包含 token、私钥、证书内容、DPAPI 明文、配对目录或设备写入命令。
