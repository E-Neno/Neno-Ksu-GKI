# HWBP 统一内存 broker 与 NCM v2 实施计划

状态：Host implementation in progress（主机实现进行中）
日期：2026-07-18

## 目标

把生产需要的只读批量进程内存读取并入 HWBP 驱动，由单一 root worker 独占统一
设备，并通过现有 `USB NCM -> mTLS proxy -> gateway -> worker` 链路暴露 target
handle、批读、HWBP 控制与命中读取。网络面不增加写内存、raw HWBP v1、rename、
shell、文件或系统控制接口。

## 固定架构

```text
Windows protocol v1/v2 client
  -> USB NCM + TLS 1.3 mTLS
  -> membridge TLS proxy (UID/GID 2919, no capabilities)
  -> /dev/socket/membridge_v2
  -> gateway (UID/GID 2918, no capabilities)
  -> credential-checked SOCK_SEQPACKET
  -> root worker (CAP_KILL | CAP_SYS_PTRACE)
  -> randomized /dev/zx????
       - session-gated batch read
       - HWBP add/enable/disable/clear/get-hits
```

第一代 candidate 继续编译 `CONFIG_MEM_RW=y`，仅供已验收 protocol v1 回退；
protocol v2 必须获得完整 capability（能力）集合 `0x3ff`，否则 TLS proxy fail
closed（失败即关闭）。第二代移除 `/dev/mem_rw` 需另立迁移和回滚验收。

## 协议契约

- 保留 20-byte `MBR1` framing（帧格式）。
- ALPN：`membridge/1` 对应 protocol v1，`membridge/2` 对应 protocol v2；同一连接
  禁止切换版本。
- v1：`AUTH/PING/INFO/BATCH_READ`。
- v2：`AUTH/PING/INFO`、`TARGET_OPEN/CLOSE/BATCH_READ`、
  `HWBP_ADD/ENABLE/DISABLE/CLEAR/GET_HITS`、`SESSION_RESET`。
- 一个 mTLS 连接对应一个 worker/kernel session；lease 5 秒，每秒检查续租，hit
  wait 最大 1000 ms。
- target handle 映射 session-owned kernel task identity；kernel 返回 proc-compatible
  starttime，并在批读/HWBP 前后复验，拒绝 PID reuse。
- `HWBP_CLEAR(handle=0)` 清全部；非零 handle 只清一个。
- 断连、错误、reset、session expiry 和 worker release 都执行 clear-all + revoke。

## 实施阶段

| 阶段 | 内容 | 当前状态 |
|---|---|---|
| 1 | 冻结 HWBP v2 UAPI、session、只读 packed batch、poll/waitqueue | Host 源码完成 |
| 2 | worker/gateway v1 兼容与 v2 target/HWBP/session broker | Host 源码完成 |
| 3 | TLS proxy ALPN v1/v2 与双向 schema 校验 | Host 测试完成 |
| 4 | Python v2 client、target context、HWBP hit 解码 | 13 项测试通过 |
| 5 | SELinux/ueventd/KernelSU 权限边界 | 静态 validator 通过 |
| 6 | Android importer 携带 canonical UAPI，manifest schema 4 | 完整回归通过 |
| 7 | 重生成 kernel patch、object/in-tree、jobs=1 candidate build | 待执行 |
| 8 | candidate module/boot + rollback module/boot 打包核验 | 待执行 |
| 9 | 真机只读身份/policy/UAPI/HWBP/NCM/rollback 验收 | 等手机连接 |

## Host 验收条件

- C/Go/Python/PowerShell 语法、unit test（单元测试）、vet、warnings-as-errors 编译
  全部通过。
- mixed-size batch 使用 packed offsets；测试至少覆盖 `1, 4, 256` 三种连续大小。
- importer 当前 15-file allowlist 与 schema 4 manifest 通过 apply、idempotence、
  tamper、schema 3/2 rollback 和 interrupted resume 全套测试。
- 最新 `tools/hwbp/kernel/` 重新生成 patch，并对目标 GKI tree `git apply --check`。
- candidate 和 rollback 使用独立时间戳目录；不覆盖已验收 stage16/product。
- package manifest、ZIP allowlist、boot/config/module 配对和 secret hygiene（密钥卫生）
  独立核验。

## 真机门禁

连接手机后仍必须按顺序完成，任何一步失败都停止在刷入前或回滚：

1. 只读确认 serial、`miro`、slot `_a`、boot hash、KernelSU 和 SELinux enforcing。
2. 非应用式完整 policy parse，再核对 worker/gateway/proxy domain 与 ioctl xperm。
3. 先安装匹配 module，再刷匹配 candidate boot；module 与 boot 不允许拆开交付。
4. 验证统一 `QUERY/session/mixed-size batch`、expiry/reset/disconnect clear-all。
5. 验证 HWBP add/enable/hit/get-hits/clear，确认命中寄存器与目标 TID/地址一致。
6. 通过真实 NCM `192.168.42.1:27443` 运行 mTLS v2，不使用 ADB forward。
7. 重跑 reboot/UAC reconciliation、低内存延迟和 module+boot rollback。

## 回滚原则

- 每个 candidate product 必须同时携带已验证 rollback module ZIP 和 rollback boot。
- 回滚先确保两项均可用，再进入任何 reboot/flash 操作。
- Host 凭据、设备凭据和 offline CA 不写入文档、日志或 Git；长期 Host 凭据仅存
  CurrentUser DPAPI store。
- 当前无设备连接时只做 Host 源码、构建、测试和包装，不执行 ADB、USB、凭据、
  安装、重启或刷写操作。
