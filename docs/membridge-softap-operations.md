# MemBridge SoftAP 运维手册（离线实验数据面）

本手册描述第二条离线实验数据面：

```text
手机移动数据 -> Redmi K80 Pro 5 GHz SoftAP -> Windows PC
```

应用层协议不变：MemBridge mTLS/TCP `27443`、SurfaceFlinger Overlay framed TCP
`27078`。UHID 和 USB NCM 已从当前产品与 active lifecycle 移除；不引入 WireGuard
或其他 VPN。L3 Session/selector/writer oracle/resolver 契约不变。当前处于
source/build 完成、live acceptance 未执行状态；profile 已切换为 SoftAP-first。

## 1. 版本化传输 profile

唯一稳定配置契约（CLI、Feed、WinUI 共用）：

```text
D:\Neno-Ksu-GKI\tools\membridge\lifecycle\membridge-transport-profile.json
```

```json
{
  "schema": "dfm.transport/1",
  "mode": "softap",
  "softap": { "ssid": "REDMI K80 Pro" },
  "ports": { "membridge": 27443, "overlay": 27078 }
}
```

profile 中禁止出现动态 IP、接口索引、生成地址、寄存器或 Session 数据；这些只在
运行时发现并显式传递。

## 2. Windows SoftAP 发现（只读、fail-closed）

```powershell
D:\Neno-Ksu-GKI\tools\membridge\lifecycle\softap-discovery.ps1 -Command resolve
D:\Neno-Ksu-GKI\tools\membridge\lifecycle\softap-discovery.ps1 -Command active -ActivePath <active.json>
D:\Neno-Ksu-GKI\tools\membridge\lifecycle\softap-discovery.ps1 -Command selftest
```

`active` 命令消费 lifecycle connect 写入的**唯一一次**结构化发现结果
（`%LOCALAPPDATA%\Neno\MemBridge\softap\active.json`）：校验 schema/字段/
私网单播约束/记录新鲜度，并在连接后用只读 `Get-NetIPAddress` 复核
endpoint/source/ifindex 仍然一致。launcher 与 WinUI 都复用它，不做第二次
独立发现，避免两次解析之间 DHCP/接口变化造成 peer mismatch；任何缺失、
过期或不一致都 fail-closed。

发现器从当前 Windows 网络状态读取：

1. 已连接的原生 Wi-Fi 适配器（`Get-NetAdapter`，Native 802.11、Up、Connected）。
2. `netsh wlan show interfaces` 报告中的 SSID（按 GUID 关联，区分大小写精确匹配）。
3. 要求恰好一个候选适配器。
4. 该适配器当前的 IPv4 默认网关 = 手机端点。
5. 该适配器上恰好一个 Preferred、非 APIPA 的私有 IPv4 源地址。
6. `Find-NetRoute` 证明到网关的路由使用同一接口与同一源地址（允许 on-link 连接路由）。
7. 拒绝 loopback、multicast、unspecified、公网、APIPA、过期、歧义与重叠路由。
8. 不硬编码接口索引、适配器名、PnP `MI_XX`、子网、网关或任一端 IP。

成功输出（exit 0）：

```json
{"schema":1,"ok":true,"transport":"softap","ssid":"...","adapter":"...","ifindex":13,"gateway":"<device-ap-ip>","source":"<pc-ip>","prefix_length":24}
```

失败输出（exit 1）携带被破坏的不变量：

```json
{"schema":1,"ok":false,"transport":"softap","reason":"<failed invariant>"}
```

## 3. 启动 / 状态 / 停止

### 启动（Host）

```powershell
D:\Neno-Ksu-GKI\tools\membridge\lifecycle\membridge-lifecycle.ps1 `
    -Command connect -DeviceSerial <serial> -Transport softap
```

流程：只读发现 -> 设备 `membridge-productctl softap-up --confirm-softap` ->
设备运行时发现 AP 接口/地址/PC peer（`iw dev` + `ip addr` + `ip neigh`，均 fail-closed，
绝不 `ip addr add/replace/flush`）-> 写 root 0600 运行时文件
（`softap.runtime`、`softap.peer`、`softap.host-commit`，
并原子发布 `overlay.transport` 供 DFM overlay watchdog 消费）->
启动 `vendor.membridge_tls_proxy_softap` ->
安装 `MBRIDGE_SAP_IN/OUT` 防火墙 -> Host 从发现的源地址做 mTLS `INFO` 验证 ->
写 `softap\active.json`（launcher/WinUI 复用该唯一结构化结果）。Host 端全程不配置 Windows IP/路由。

### 状态

```powershell
membridge-lifecycle.ps1 -Command status -DeviceSerial <serial>
adb -s <serial> shell su -c '/data/vendor/membridge/bin/membridge-productctl status'
adb -s <serial> shell su -c '/data/vendor/membridge/bin/membridge-productctl softap-diagnostics'
```

关注：`softap_host_record=`、`softap.state=`、`softap.interface=`、`softap.address=`、
`vendor.membridge_tls_proxy_softap=`、
`softap.diagnostic.*`。

### 停止

```powershell
membridge-lifecycle.ps1 -Command disconnect -DeviceSerial <serial> -Transport softap
```

只停止项目自有的 SoftAP 服务与防火墙状态；**不关闭 Android 热点、不改热点地址、
不动 tethering/NAT、不改 USB 配置**。

### Watchdog / 开机对账

`vendor.membridge_softap_watchdog` 只 reconcile 项目自有的 SoftAP listener、运行时
文件与 `MBRIDGE_SAP_*` 规则；热点消失时清理项目状态，绝不启用热点；未 commit 的
setup 会被 teardown 回收。开机 `softap-boot-reconcile` 在热点缺席时清理陈旧项目状态。

### Overlay 运行时传输状态（DFM overlay watchdog 消费）

productctl 在 SoftAP 数据面配置成功时把发现契约**原子发布**为
`/data/vendor/membridge/overlay.transport`（root:root 0600、SELinux
`vendor_membridge_data_file`、私有临时文件 + rename，拒绝符号链接）：

```text
schema=1
transport=softap
interface=<发现的 AP 接口>
device=<发现的 AP IPv4>
peer=<发现的 PC peer IPv4>
port=27078
```

DFM overlay watchdog（当前设备脚本仍保留历史 `ncm-` 文件名）**每轮循环**重新加载该文件：
文件有效且接口/地址仍然存活时使用 SoftAP/LAN 参数；文件缺失、格式错误、权限/属主
不符、符号链接、非私网单播、`peer==device`、端口非法、或接口/地址已不存活（stale）
时一律 fail-closed 停止/回收 overlay，不再回退到 USB NCM 默认值。

删除时机（watchdog 因此永远不会沿用旧 SoftAP/LAN 地址）：

- `softap-down` / setup 回滚 / `softap-boot-reconcile`（热点或 LAN peer 缺席）。
- SoftAP/LAN watchdog 判定 stale 并重新 setup 之前。
- Gateway 执行 transport 切换或 `overlay_stop` 之前。

`membridge-productctl status` 以 `overlay.transport.*` 行暴露当前状态；stop 脚本使用
同一 `overlay-state.sh` 解析器决定清理路径，只停项目自有 overlay、只删本项目状态。

## 4. LAN optional transport

USB NCM 和 UHID 已从当前产品、module 和 active lifecycle 移除。正常路径由 Gateway
按 SoftAP-first 选择；LAN 仅从 `ZCR521_LAN_HOSTS` 显式候选中选择，网络切换时先调用
`gateway_probe`，失败后调用 `gateway_recover`。ADB 只用于明确的开发/救援操作，不进入
正常数据面。

```powershell
# SoftAP/LAN 端点由 Gateway 动态解析；不要把漂移的手机 IP 写进 Codex 配置
Invoke-WebRequest http://127.0.0.1:5323/healthz -UseBasicParsing
```

Feed/launcher/WinUI 不再保留 `192.168.42.1/192.168.42.2` 的 NCM 默认值。

## 5. 失败状态

| 现象 | 原因/不变量 | 处置 |
| --- | --- | --- |
| `SoftAP discovery failed closed: ...` | SSID 未连接/多适配器/无 Preferred 私网源/路由证明失败 | 修复热点连接后重试；不修改任何状态 |
| `SoftAP AP interface discovery failed` | 设备 `iw dev` 无恰好一个 UP 的 AP 接口 | 确认热点已开启 |
| `SoftAP AP address discovery failed` | AP 接口非恰好一个私网 IPv4 | 等待 Android DHCP 稳定 |
| `SoftAP peer discovery failed` | 邻居表无唯一活跃 PC peer | 确认 PC 已关联并完成 DHCP |
| `SoftAP Host commit was not observed` | 120s 内无认证成功的 mTLS 会话 | 查看 Host 侧 INFO 验证日志；设备自动回滚到 stopped |
| watchdog `uncommitted-host` | setup 退出但未 commit | teardown 自动回收项目状态 |
| launcher `SoftAP active record failed closed: ...` | active.json 缺失/过期/字段非法/endpoint 复核不一致 | 重新执行 `-Transport softap` connect；不做第二次独立发现 |
| overlay watchdog `transport=stale` | `overlay.transport` 被删除或校验失败 | watchdog fail-closed 回收 overlay；由 Gateway 重新 probe/reconcile |

## 6. 防火墙与证书说明

`MBRIDGE_SAP_IN/OUT` 与 LAN/SoftAP transport 独立，幂等、可独立删除；仅约束
`27443/27078` 两个项目端口：精确放行发现的 PC peer，其余来源 DROP；无关 INPUT/OUTPUT 流量 RETURN，
不触碰 FORWARD/NAT/tethering。Overlay（27078）服务端口由产品链与 overlay watchdog
协同约束，服务端在 `accept()` 后立即做精确 peer 校验。

证书身份维持既有固定 DNS SAN（`membridge.local`）：客户端用 credential store 的
`server_name` 做 hostname 校验，动态数字连接地址安全可用，因此本轮未改 PKI。
mTLS（TLS 1.3、客户端 allowlist、ALPN、连接数限制、降权、upstream 校验）不变。
本阶段安全依赖 WPA2/WPA3 + 精确 peer 防火墙 + peer 过滤，不引入 VPN。

## 7. Live acceptance 步骤（尚未执行）

1. 确认手机热点 SSID 与 profile `softap.ssid` 一致（5 GHz）。
2. `softap-discovery.ps1 -Command resolve` 只读确认 `ok=true`。
3. `membridge-lifecycle.ps1 -Command connect -DeviceSerial 479dd1a7 -Transport softap`，
   确认 `transport=softap state=connected` 与 INFO 输出。
4. `membridge-productctl status` 确认 `softap.state=ready`、两个 SoftAP listener 与
   `MBRIDGE_SAP_*` 规则。
5. `start_l3_auto.work.ps1 -Transport softap -RealBones -MonitorStatus`（或 WinUI
   传输选择 SoftAP）验证首帧与 posts。
6. 停止后调用 Gateway `gateway_probe`；若切换到配置的 LAN candidate，再确认
   `lan.state=ready`、`27443` listener；若需要无 Feed 验证，调用一次性 Gateway `overlay_test(hold_ms)`，并确认返回结果中的 `released` 已完成，不要求 Overlay 常驻。
7. 全部通过后记录 SoftAP-first/LAN-optional 验收结果，不再执行 NCM 回退测试。
