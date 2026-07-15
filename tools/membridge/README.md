# membridge

`membridge` 是独立于 Neno 的 USB 有线进程内存读取桥。当前目录是第一阶段
MVP（最小可用版本），用于验证二进制协议、持久连接和批量 ioctl 的延迟。

## 当前安全边界

- daemon 的直连 TCP 默认仍监听 `127.0.0.1`；NCM 对外路径只经过 TLS proxy，
  且必须显式指定接口、对端 IP 和 NCM 开关。
- 首包必须携带 32 字节 token；正式 NCM 配对由 PKI 工具同时生成 device/host
  两份相同 token，设备 token 必须 root-owned 且 `0600`。daemon 仅在回环 bring-up
  时允许创建缺失 token。
- 网络 gateway（网关进程）启动后降到 Android UID 9999，并启用
  `NO_NEW_PRIVS` 与 core dump 禁止。
- gateway 使用 parent-death signal（父进程死亡信号）；root worker 异常退出时，
  gateway 会收到 `SIGTERM`，不会留下仍在监听的孤儿进程。
- root worker（特权工作进程）没有 TCP socket，只持有 `/dev/mem_rw` 和一端
  `SOCK_SEQPACKET` 本地 socket。
- MemBridge 网络协议当前仅支持 `AUTH`、`PING`、`INFO`、`BATCH_READ`，没有
  shell、文件操作、写内存、重启或分区接口。底层旧 `/dev/mem_rw` 驱动仍保留
  写 ioctl；端到端只读需要由独立 AID、SELinux 和最终驱动策略共同约束。

这仍然不是可对外发布的安全版本。TLS 1.3 双向认证、离线 PKI、Unix socket
和 kernel-gate 候选代码已经实现；gate 驱动目标对象和关闭 LTO 的 native
Kbuild `Image` 已完成诊断构建，但该 Image 明确不可刷。正式 Kleaf/Bazel、
KMI/ABI、modules、boot/AVB 和真机启动验证仍未完成。V2 已提供独立 AID/init/
ueventd/SELinux integration inputs，但尚未在目标 Android tree 编译或部署，因此
仍禁止把 NCM 监听当作正式发布功能。

阶段二的 TLS proxy、离线 PKI、Unix socket 与 session-gate 候选实现见
[`tlsproxy/README.md`](tlsproxy/README.md)。TLS proxy 默认仍是回环；实验性 NCM
模式需要显式 `--allow-ncm-listen`、网卡、对端 IP 和 session-gate 能力检查。

独立 `exec`、双 SELinux domain 和严格 FD/bootstrap 边界的 v2 用户态源码见
[`v2/README.md`](v2/README.md)。V2 已通过 Android NDK r27b/API 35 dynamic PIE
编译，common/process tests 已在 Android 16/API 36 实机通过；测试文件随后已清理。
生产二进制现在固定使用 `/vendor/bin`、`/data/vendor/membridge` 和 init-owned
`/dev/socket/membridge_v2`，对应集成输入见
[`android/system/README.md`](android/system/README.md)。这些输入未经过目标平台
policy 编译；生产二进制仍未部署，也未接入 NCM 脚本，旧 daemon 路径保持不变。

最新 NCM hardening（加固）和 Go proxy 尚未重新编译；v2 C 二进制已经编译并完成
host 侧 ELF/静态分析与 Android 测试，但没有切换 USB。下面的回环数据属于先前
已验证的旧 daemon 路径，不覆盖 NCM hardening 或生产 SELinux 隔离。

## 协议

所有整数使用 network byte order（网络字节序）。每帧有 20 字节 header：

```text
magic[4] = MBR1
version  u16
command  u16
request  u32
length   u32
status   i32
payload  byte[length]
```

同一 TCP 连接可以连续发送多个请求。`BATCH_READ` 最多 128 项，每项最多
256 字节，并在 root worker 中只调用一次 `IOCTL_BATCH_READ`。

## 编译

```powershell
D:\Neno-Ksu-GKI\tools\membridge\build.ps1
Set-Location D:\Neno-Ksu-GKI\tools\membridge
python -m unittest -v test_membridge_client.py
```

## 本机回环测试

测试阶段通过 ADB forward（ADB 端口转发）访问手机的 `127.0.0.1`。这只是
启动和验证手段，最终 USB NCM 版本不会依赖 ADB。

上传文件可以暂存到 `/data/local/tmp`，但不得从那里直接执行。必须由 root 安装到
受信目录、删除上传副本，再从 `/data/adb/membridge` 启动：

```powershell
adb -s 479dd1a7 push build\tools\membridge_daemon /data/local/tmp/membridge_daemon.upload
adb -s 479dd1a7 shell su -c 'mkdir -p /data/adb/membridge/pki && chown -R 0:0 /data/adb/membridge && chmod 0700 /data/adb/membridge /data/adb/membridge/pki && cp /data/local/tmp/membridge_daemon.upload /data/adb/membridge/membridge_daemon && chown 0:0 /data/adb/membridge/membridge_daemon && chmod 0700 /data/adb/membridge/membridge_daemon && rm -f /data/local/tmp/membridge_daemon.upload'
adb -s 479dd1a7 shell su -c '/data/adb/membridge/membridge_daemon --token-file /data/adb/membridge/pki/loopback.token'
adb -s 479dd1a7 forward tcp:27183 tcp:27183
```

不要把本阶段 daemon 改为 `0.0.0.0`。USB 监听必须等 TLS 和内核授权门完成。
新版客户端默认要求 TLS；仅重放本节的旧回环测试时，必须显式增加
`--allow-plaintext-loopback`。

## 2026-07-14 阶段一验证

- NDK API 35 静态编译通过，启用了 `-Wall -Wextra -Werror`。
- Clang static analyzer（静态分析器）零警告。
- Python 持久连接协议测试通过。
- Android gateway 实际 UID/GID 为 9999、`CapEff=0`、`NoNewPrivs=1`。
- 错误 token 返回 `-EACCES`，正确 token 随后仍可建立新连接。
- 对 `cnd` 一次批量读取 128 个地址全部成功，首地址返回 ELF magic
  `7f454c46`。
- 通过 ADB forward 的 200 次 `PING`：p50 `0.514 ms`，p95
  `0.887 ms`。
- 通过 ADB forward 的 100 次 128 项批量读取：p50 `1.279 ms`，p95
  `4.343 ms`。这不是最终 USB NCM 数据，仍需在真实 USB 网卡上重测。

设备的只读盘点还确认：

- 当时内核内置 `CONFIG_USB_CONFIGFS_NCM=y` 和 `CONFIG_USB_F_NCM=y`。
- ROM 已创建 `ncm.0` 与 `gsi.rndis` function（USB 功能实例）。
- `/vendor/etc/init/hw/init.qcom.usb.rc` 明确定义了 `ncm,adb` 组合，使用
  USB VID:PID `05c6:908c`。
- 当时 Gadget HAL 报告 `V2_0`，连接速度命令报告 `480`。

## 2026-07-15 生命周期验证

- gateway 降权成功后先通过本地 socket 向父进程发送启动状态；父进程只在收到
  成功状态后打印 `root worker ready`。
- 使用非法 UID 强制 gateway 初始化失败：daemon 返回 `1`，且没有输出虚假的
  ready 消息。
- 有客户端连接并阻塞在接收状态时，向 root worker 发送 `SIGHUP`，两个进程在
  `70.2 ms` 内退出。
- 向 root worker 发送不可捕获的 `SIGKILL`，gateway 通过 parent-death signal
  在 `60.8 ms` 内退出，没有变成孤儿进程。
- 仅向 gateway 发送 `SIGHUP` 时，root worker 会把意外退出报告为失败并返回
  `1`；不会把子进程的正常退出码误当成 daemon 正常结束。
- 将 gateway 暂停在 `SIGSTOP` 状态后终止 root worker，父进程在约 `2.08 s`
  后升级到 `SIGKILL` 并完成回收，没有无限阻塞在 `waitpid`。
- 新二进制再次完成 `INFO`、`PING` 和一次真实 `BATCH_READ`；从
  `surfaceflinger` 映射首地址读取到 ELF magic `7f454c46`。
- 测试结束后已移除设备端 daemon、token、日志、ADB forward（端口转发）和
  本地 token；未切换 USB function（USB 功能模式）。

## 下一阶段

1. 在可控内存环境完成 session-gate 的正式 Kleaf/Bazel 内核构建。不可刷的
   LTO-none native Kbuild `Image` 已链接，只能作为诊断证据；仍没有通过
   KMI/ABI、modules、boot/AVB 和真机启动验证的可刷产物。
2. 决定最终驱动是否禁用 `MEM_RW_WRITE`，并完成 link、KMI/ABI、boot、刷机、
   gate 正负向测试和可验证的回滚路径。
3. V2 common/process 负向测试和系统集成静态检查已通过；下一步是在匹配的 Android
   tree 编译 AID/init/ueventd/SELinux fragments，收敛 neverallow/AVC，并验证真实
   worker->gateway domain transition。TLS proxy 仍需独立 domain 和 vendor 构建。
4. 用最终 USB IP 重新签发正式配对证书并安全保存 host/offline 材料。
5. 上述项目完成后，再把 `tools/membridge/android/membridge-ncm.sh` 中的手动
   bring-up（启动流程）迁移为受 SELinux 控制的 init 服务，并进行真实 USB 延迟测试。
