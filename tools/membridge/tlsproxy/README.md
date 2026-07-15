# MemBridge TLS proxy

这一层在 Android 用户态终止 TLS，不进入内核，也不直接持有
`/dev/mem_rw`。目标候选数据路径是：

```text
Windows mTLS client
    -> TLS 1.3 proxy (UID 9999, no capabilities)
    -> protected Unix socket + SO_PEERCRED
    -> membridge gateway (UID 9999)
    -> SOCK_SEQPACKET
    -> root worker
    -> /dev/mem_rw
```

TLS proxy 在 TLS 通道内部执行 token `AUTH`，随后按帧校验并只转发
`PING`、`INFO`、`BATCH_READ`，形成证书、token 和只读命令白名单三层边界。

## 当前强制边界

- TLS 固定为 1.3，要求已验证的客户端证书链和 ALPN `membridge/1`。
- 默认 TLS listener（监听器）只接受数值回环地址。实验性 NCM 模式只有在同时
  指定 `--allow-ncm-listen`、`--interface IFACE`、`--peer-ip IP` 和私有/链路本地
  地址时才开启；Linux/Android socket 会用 `SO_BINDTODEVICE` 绑定指定接口。
- 仅允许一个 TLS 客户端，超额连接立即关闭。
- 上游只允许回环 TCP 或绝对 Unix socket 路径；正式路径使用 Unix socket。
- proxy 启动时必须是 root；加载受保护私钥后降到 UID/GID 9999，清空附加组和
  capabilities（能力），并验证 `NO_NEW_PRIVS=1`、core dump 禁止。
- PEM 文件通过 `openat + O_NOFOLLOW + fstat` 从同一个已验证 fd 读取；父目录
  必须属于 root 且 group/other 不可写。
- Windows PKI 工具在写私钥前移除目录继承 ACL，仅授权当前用户和 SYSTEM。
- Python 客户端不读取 `SSLKEYLOGFILE`，明文连接仅允许数值回环地址。

UID 9999 是 Android 共享的 `nobody`，不构成最终身份边界。启用 USB NCM 前
必须换成独立 AID，并为 proxy、gateway、socket 和 `/dev/mem_rw` 建立独立
SELinux domain/type enforcement（域与类型强制）。

当前回环和 NCM 脚本接入的旧 C daemon 仍由一个可执行文件 `fork + setuid` 出
gateway；这不会触发独立 SELinux domain transition（域切换）。新的
[`../v2/README.md`](../v2/README.md) 已实现独立 worker/gateway 源码和
`execveat` 安全检查，并已通过 Android NDK r27b/API 35 dynamic PIE 编译和实机
common/process tests。V2 还提供固定 vendor/data/vendor/dev/socket 契约及
[`../android/system/`](../android/system/README.md) 集成输入，但尚未在目标 Android
tree 编译、刷机或接入这些脚本，不能据此视为已完成隔离。

## 构建

首次准备固定版本 Go 工具链：

```powershell
D:\Neno-Ksu-GKI\tools\membridge\tlsproxy\bootstrap-go.ps1
```

构建并运行 Go 测试与 vet（静态检查）：

```powershell
D:\Neno-Ksu-GKI\tools\membridge\tlsproxy\build.ps1
```

输出：

```text
build/tools/membridge_tls_proxy   Android/Linux arm64, CGO disabled
build/tools/membridge_pki.exe     Windows amd64
```

## 生成配对材料

`--output` 必须是全新目录，工具拒绝覆盖或复用已有目录。Windows 上应把它
直接放在当前用户 profile（用户配置目录）下；其父目录不能向其他普通用户
授予 `Modify/Delete child`：

```powershell
build\tools\membridge_pki.exe `
  --output "$env:USERPROFILE\membridge-pairing-01" `
  --server-name membridge.local `
  --server-ip 127.0.0.1
```

输出严格拆成三组：

```text
pairing-01/
  device/   ca-cert.pem, membridge.token, server-cert.pem, server-key.pem
  host/     ca-cert.pem, client-cert.pem, client-key.pem, membridge.token
  offline/  ca-cert.pem, ca-key.pem
```

部署时只能逐个复制 `device/` 中的四个白名单文件（包括 `membridge.token`）；不要对 pairing 根目录执行
`adb push --sync`。`host/` 留在 Windows，`offline/` 应再备份到离线介质后从日常
工作目录移走。不要把 CA 私钥或客户端私钥推到手机。正式 USB 地址确定后，
必须把该地址作为新的 `--server-ip` 重新签发；回环测试证书不能直接当正式
配对材料。把 device token 安装为 `/data/adb/membridge/pki/membridge.token`，host token
留在 Windows 客户端目录，禁止重新生成其中一份。

## Android runtime socket 阻塞

旧回环/NCM 设计把 socket 放在
`/data/adb/membridge/runtime/control.sock`，但 TLS proxy 加载密钥后会降权，再按
pathname（路径名）连接上游。2026-07-15 实机基线为 `/data/adb=0700`、
`/data/adb/membridge=0700`；只把 `runtime` 改为 `0711` 不能让低权限 UID 穿越
两个祖先目录。永久把 `/data/adb` 改为 `0711` 也不是可接受的生产修复。

因此旧的 Android Unix-socket 启动命令不再作为可复制的现行流程。正式接入必须
把私有 code/token storage（代码/令牌存储）与 runtime socket 分开：由 init 在
`/dev/socket` 体系创建固定、带 SELinux label（标签）的 socket 或窄目录，worker
只接收/验证该 listener FD，再通过 `SCM_RIGHTS` 交给 gateway。Proxy/gateway 不应
获得 `/data/adb` 的遍历权限。

V2 production source 现已固定接管 `/dev/socket/membridge_v2`，并在 gateway 域、
session gate 和 token 检查完成前保持 non-listening（不监听）。这解决了用户态接口
设计缺口，但 integration fragments 尚未通过平台 policy 编译，旧 daemon/NCM 脚本
也未切换到该接口。

一次性 process test 使用 [`../v2/run-process-tests-android.sh`](../v2/run-process-tests-android.sh)
临时放开并用 trap（退出恢复）还原祖先权限；该 wrapper 只用于无 token、无
`/dev/mem_rw` 的测试，不能用于 daemon、TLS 或 NCM 部署。

## 手动 USB NCM bring-up（当前阻塞）

仓库现在包含 V2 vendor init/SELinux integration fragments，但没有匹配的完整
Android device/vendor tree，尚不能产出已编译 policy 或可刷系统服务。因此这里的
NCM 文件仍只是可回滚的手动实验脚本。脚本默认使用 `ncm,adb`，保留 ADB 作为恢复
通道；执行 `up` 必须显式带 `--confirm-usb-switch`，并要求设备 token 已经存在且为
32 字节 root-only 文件。

当前脚本明确启动旧 `membridge_daemon`，没有接入 v2 worker/gateway；源码仍使用
上述 `/data/adb/membridge/runtime` 路径，也没有安全处理两个 `0700` 祖先目录。
因此当前版本不得执行 `up`，本轮也没有切换 USB 或确认真实 NCM 接口名。

恢复可测试状态前至少要完成：在目标 tree 编译并验证现有 gateway/worker AID、init、
socket、device type 和 ueventd fragments；为 TLS proxy 增加独立 domain/vendor
构建；验证真实 executable domain transition；并提供可刷且实测的 session-gate
内核。完成后再重新审查脚本的防火墙、固定 peer、失败回滚和 `ncm,adb` 恢复流程。

## Windows 客户端

```powershell
python tools\membridge\membridge_client.py `
  --host 127.0.0.1 --port 27443 `
  --token-file "$env:USERPROFILE\membridge-pairing-01\host\membridge.token" `
  --tls-ca "$env:USERPROFILE\membridge-pairing-01\host\ca-cert.pem" `
  --tls-cert "$env:USERPROFILE\membridge-pairing-01\host\client-cert.pem" `
  --tls-key "$env:USERPROFILE\membridge-pairing-01\host\client-key.pem" `
  --server-name membridge.local info
```

## Session gate

内核候选补丁位于：

```text
patches/memrw-session-gate-20260715.patch
```

该文件是基于 `patches/memrw-batch-read-20260711.patch` 应用结果生成的增量补丁，
不是独立补丁。从原始 `mem_rw` 基线恢复时，先在内核工作区根目录应用 batch-read
补丁，再从 `common/` 目录应用 session-gate 补丁；诊断脚本也按这个 `common/`
源码根检查 reverse-apply（反向应用）。

它保持原 ioctl 1/2/3 不变，包括原有的写内存 ioctl，并增加
`BEGIN/RENEW/REVOKE` 4/5/6。设备采用全局 exclusive open（独占打开）；
session 状态属于 open file description（打开文件描述），所以 `dup` 或 `fork`
后的 fd 共享同一状态。daemon 每次批量读前开启 2 秒租约，完成后立即撤销。

gate 会在 ioctl 开始以及每个读写 chunk（分块）或批量条目前检查 1-30 秒租约，
但检查完成后不会在整个内存访问期间持锁。因此到期或 `REVOKE` 不是同步的
hard cutoff（硬截止），已经通过检查的一次访问仍可能在途。任何持有有效
`CAP_SYS_PTRACE` 的任务仍可独占打开设备、创建自己的 session，并直接调用
原有读写 ioctl；它也可只持有 fd 而阻止 daemon 打开设备。open 和每次 ioctl
都会复查 capability（能力），但该 gate 只缩短误暴露窗口，不能替代独立 AID
与 SELinux 强制隔离。

## 2026-07-15 用户态回环结果

- mTLS、ALPN、token AUTH、`INFO` 和真实 `BATCH_READ` 全部通过。
- 无客户端证书的 TLS 连接被拒绝。
- Unix socket 模式 capability 为 `0x17`，端口字段为 `0`。
- 对 `surfaceflinger` 首映射读取到 ELF magic `7f454c46`。
- 只发送 1 字节 AUTH 的连接在 5 秒绝对期限后关闭，正常客户端随后可连接。
- 200 次持久 TLS `PING`：p50 `0.659 ms`，p95 `1.077 ms`。
- proxy 实测 RSS 约 5.5 MiB、`CapEff=0`、`NoNewPrivs=1`、core limit 0。

这些是 ADB forward + 手机回环数据，不是 USB NCM 最终数据。
手机当时运行的是未包含 session gate 的稳定内核；这些结果验证了用户态
mTLS、旧 daemon 进程隔离和只读协议链路，没有验证 gate 的运行时行为，也不
覆盖此后新增的 NCM hardening 或 v2 源码。

## 内核构建状态与内存限制

session-gate 补丁已应用到真实 WSL 源码并通过 strict checkpatch。完整 Bazel
构建曾推进到 `745/755`；构建期间主机内存/交换压力很高，用户为恢复系统手动
重启。日志在 kernel action（内核动作）中截断，没有 `OOM`、`Killed` 或失败行，
因此不能仅凭日志断言链接器 OOM，也不能把该内核标记为编译通过或刷机。

已使用独立输出目录、`-j1` 和每进程 1.5 GiB virtual-memory limit
（虚拟内存上限）完成 `drivers/mem_rw/mem_rw.o` 的定向编译验证：

- 计时的目标对象构建阶段退出状态 `0`，耗时 `31.49 s`。
- 该阶段最大 RSS（常驻内存）`109844 KiB`，约 107 MiB；swap 为 `0`。
- 产物是 ARM64 relocatable ELF（可重定位目标文件）。
- 本次产物的 SHA-256 为
  `aee0a8d6054d890cd55ff491e14f5f65ef51827146c23749abab28bdb9d59b18`。

复现脚本为 `tools/membridge/compile-session-gate-object.sh`，日志为
`build/logs/compile-memrw-session-gate-object-20260715.log`。这只证明 gate 驱动
能在 `gki_defconfig + fragment + olddefconfig` 的 native 合并配置下编译，
不证明完整 Kleaf/Bazel 内核能够链接、通过
KMI/ABI 检查、启动或刷写。脚本会重建固定的 WSL 输出目录
`out/membridge-lowmem`；哈希只标识本次产物，不是跨环境固定值。

不可刷诊断 Image 使用以下包装器生成：

```powershell
D:\Neno-Ksu-GKI\tools\membridge\compile-session-gate-image-diagnostic.ps1 `
  -ConfirmExclusiveDistro
```

它绕过 Bazel，以 `-j1`、`CONFIG_LTO_NONE=y` 和严格配置检查构建 native Kbuild
`Image`。包装器带主机资源门槛、独占发行版确认和并发互斥；资源不足的预检或
中止记录保留在 `build/logs/`，不再作为当前状态写进本 README。

2026-07-15 的最终诊断构建完成了 native Kbuild `Image`：

- `make Image` 退出状态 `0`，wall time `30:17.14`，最大 RSS `1726100 KiB`
  （约 1.65 GiB），`Swaps: 0`。
- 生成 ARM64 4K-page `Image`（约 30 MiB）、带调试信息的 `vmlinux`
  （约 166 MiB）和 `System.map`；`mem_rw_init` 与 `mem_rw_ioctl` 均存在于
  最终符号表。
- `mem_rw.o` 的实际命令包含 `-fsanitize=kcfi`，且不含 `-flto` 或
  `-fno-sanitize=kcfi`；构建前后输入哈希、最终配置哈希和补丁 reverse-check
  全部一致。
- 原脚本要求最终符号表必须出现内部名称 `__cfi_mem_rw_ioctl`，但固定 Clang
  没有保留该内部符号，导致链接成功后的 false negative（假阴性）。该不稳定
  检查已移除，保留最终配置与实际编译命令两项稳定 KCFI 证据。
- 产物保存在
  `build/diagnostics/membridge-session-gate-ltonone-20260715-052710/`，其中
  `README.txt` 明确标记为不可刷，`SHA256SUMS` 记录全部哈希。

这仍不是正式或可刷 GKI：构建关闭了 LTO，并绕过 Kleaf/Bazel、KMI/ABI、
modules、boot/AVB 打包和真机启动验证。

完整构建脚本默认拒绝运行；只有资源条件允许时才显式执行：

```bash
ALLOW_FULL_KERNEL_BUILD=1 \
  /mnt/d/Neno-Ksu-GKI/tools/membridge/build-session-gate-kernel.sh
```

Go 构建脚本固定单进程、`-p=1`，降低主机内存压力。
