# MemBridge process isolation v2

本目录是新的双可执行文件接入层，不替换已经完成回环验证的
`../membridge_daemon.c`，也没有接入 `../android/membridge-ncm.sh`。

当前状态是源码实现、dynamic PIE（动态位置无关可执行文件）编译和 Android
common/process tests 均已完成，production not deployed（生产文件未部署）。
2026-07-15 使用 Android NDK r27b/API 35 构建；2026-07-16 的系统接入 v1 回归在
Android 16/API 36 实机退出 `0`，测试文件随后已清理。仓库已新增 AID、Soong、
init、ueventd 和 SELinux
vendor integration inputs（厂商集成输入），但没有对应 Android device tree，尚未
经过 Soong/policy 编译、刷机或真实 domain transition（域切换）验证。因此生产
二进制仍会在现有手机上因固定路径、安全域或 session gate 不满足而拒绝启动。

## 进程边界

```text
init creates a bound, non-listening /dev/socket/membridge_v2
    -> membridge_worker (root, vendor_membridge_worker domain)
    -> adopts and validates the init FD; does not listen yet
    fork
      -> child maps 0/1/2 to verified /dev/null
      -> child keeps exactly {0,1,2,control SOCK_SEQPACKET}; closes every other FD
      -> opens verified gateway executable
      -> execveat(AT_EMPTY_PATH), empty environment
      -> vendor_membridge_gateway domain
      -> verifies stdio device 1:3, O_RDWR and exact FD set; marks stdio CLOEXEC
      -> clears groups and ambient/inheritable/bounding capabilities
      -> drops to dedicated gateway UID/GID, clearing permitted/effective
      -> re-verifies capabilities, NNP, dumpable, PDEATHSIG and exact FD set
      -> EXEC_READY

worker verifies EXEC_READY PID/UID/GID and /proc security state
    -> drops bounding/permitted/effective caps to KILL | SYS_PTRACE
    -> opens /dev/mem_rw read-only
    -> requires session-gate BEGIN/REVOKE support
    -> reads the existing root-only 32-byte token
    -> activates and re-validates the init-owned Unix listener
    -> sends one fixed bootstrap plus exactly one SCM_RIGHTS listener FD
    -> gateway validates and returns FINAL_READY
    -> only now does worker print ready
```

Gateway child 在 `EXEC_READY` 前不会继承 token、listener 或 `/dev/mem_rw`；init
listener 此时仍未监听。Token 只在
固定 bootstrap（启动握手包）里传递，不进入 argv、environment（环境变量）或
临时文件。Worker 发送后立即擦除自己的 token 和 bootstrap 缓冲区。

## 源码

- `membridge_v2_common.[ch]`：固定 wire format（线上格式）、SCM credentials、
  `/dev/null` stdio/精确 FD 准备、init FD 接管、FD 传递/清理、SELinux 与权限
  状态校验。
- `membridge_worker.c`：gateway 生命周期、session gate、唯一的批量读 ioctl。
- `membridge_gateway.c`：Unix peer 检查、token AUTH 和只读 `MBR1` 协议。
- `membridge_v2_tests.c`：协议、错误 UID/capability、异常 SCM_RIGHTS，以及环境
  `RLIMIT_NOFILE` 允许时的高号 FD、init socket 和 worker capability 单元/负向测试。
- `membridge_v2_process_tests.c`：exec 失败、额外继承 FD、poisoned stdio
  （污染标准流）、live gateway 凭据不匹配、advertised capability（声明能力）
  缺失、socket 清理和 direct-gateway 双阶段 ready 的进程测试。
- `build.ps1`：独立生产/测试二进制构建入口。
- `Android.bp` / `init.membridge.rc`：vendor Soong 模块和默认禁用的 init service。
- `run-process-tests-android.sh`：只用于 Android process tests 的临时祖先权限与
  trap 恢复 wrapper，不得用于生产启动。
- `../android/system/`：AID、ueventd、SELinux、make fragments 和静态验证器。

## 内部协议

所有整数使用 network byte order（网络字节序）。控制 socket 必须是启用
`SO_PASSCRED` 的 connected Unix `SOCK_SEQPACKET`；双方逐包验证内核提供的
PID/UID/GID。

`EXEC_READY` 和 `FINAL_READY` 固定 32 字节。前者使用全零 nonce，后者必须回显
worker 生成的 16 字节随机 nonce。

Bootstrap 固定 80 字节：

```text
0..3    magic "MBV2"
4..5    version = 2
6..7    type = BOOTSTRAP
8..11   worker pid
12..15  gateway uid
16..19  proxy uid
20..23  flags
24..27  capabilities
28..29  advertised port = 0
30..31  reserved = 0
32..47  startup nonce
48..79  authentication token
```

生产 flags 必须只有 `UNIX_LISTENER`。Capabilities 必须精确为
`BATCH_IOCTL | LOCAL_ONLY | PRIVILEGE_SPLIT | SESSION_GATE | UNIX_UPSTREAM`。

运行期 `BATCH_REQUEST/BATCH_RESPONSE` 使用固定 24 字节内部 header：magic、
version、type、request ID、payload length、status、reserved。Gateway 不会把
外部 raw frame（原始帧）直接交给 root。`AUTH/PING/INFO` 全部在 gateway 内
完成；只有已经严格校验的 `BATCH_READ` payload 能进入 worker，worker 仍会
二次校验。等待 in-flight BATCH response（在途批量响应）超时、错凭据、错
request ID 或畸形响应都视为 fatal（致命）通道错误，整个进程对会退出，避免
响应队列错位；worker 空闲等待 control request 超时只会继续等待。

## 构建与测试入口

2026-07-15 已执行：

```powershell
D:\Neno-Ksu-GKI\tools\membridge\v2\build.ps1 -BuildTests
```

构建命令本身只编译、不执行测试，并以 `-Wall -Wextra -Werror` 退出 `0`。输出
位于 `build/tools/membridge-v2/`：

```text
membridge_worker
membridge_gateway
membridge_worker_test
membridge_gateway_test
membridge_v2_tests
membridge_v2_process_tests
SHA256SUMS.txt
```

Host 侧验证确认六个二进制均为 AArch64 `ET_DYN/PIE`，使用
`/system/bin/linker64` 和 Android `libc.so`；LOAD 段至少按 16 KiB 对齐，带
RELRO/BIND_NOW、不可执行栈且没有 W+E LOAD。构建脚本会拒绝无 loader 但带动态
relocation（重定位）的不受支持 static PIE；该错误形态曾在 bionic 进入 `main`
前触发空地址崩溃。生产/测试宏分支的 8 个 Clang static analyzer（静态分析器）
case 均为零告警，连续两次完整构建的 SHA-256 清单一致。当前产物保留调试节，
便于测试定位。

最终 SHA-256：

```text
f2fdbfc0db2dfe8c699fe6f116cbe50d255f45c847c9c891702f9f183a0e6f56  membridge_worker
2d456bb559ec17481b85f1ba5a358e3250bdff8ad260ea33bd596fd323f5f7d7  membridge_gateway
8a7796ce89666909245b5973df2a16be365c6c987f94213e4e78842f15d24a26  membridge_worker_test
a5d3cd2bd3365df3c1fd63cee93592bcfef6c7c2d4c16df9fadf5c25d1c90dd8  membridge_gateway_test
8f3443884b3c6e2c3d8c49bb4417f5c162abcce6b869c30c2d9a4a765ff77975  membridge_v2_tests
befb1ed2675cad8688837903452d3097d08ec22b12ac325fad30b16238efead5  membridge_v2_process_tests
```

生产输出不含任何 SELinux bypass（绕过）。只有带
`MEMBRIDGE_V2_TESTING` 的独立 `_test` 二进制识别
`--test-allow-unconfined` 和 mutable path/UID fixtures（可变路径/身份夹具）。生产
worker 不接受任何参数，gateway 只接受 worker 生成的 control FD/PID 参数；固定
路径、AID 和安全域必须与 [`../android/system/`](../android/system/README.md)
一致。允许部署的生产文件名只能是 `membridge_worker` 和 `membridge_gateway`。
测试二进制不得用于 NCM、不得作为 init service。

编译后，纯 common 测试可在 Android arm64 上直接运行：

```sh
/data/adb/membridge/tests/membridge_v2_tests
```

2026-07-16 系统接入 v1 实机结果：

- common suite 退出 `0`；init FD 缺失/畸形、错 mode/path、提前 listen、正确延迟
  activation，以及真实 `CAP_KILL | CAP_SYS_PTRACE` 收缩均通过。仅 high-FD cleanup
  因设备 `RLIMIT_NOFILE` 太低按设计 `SKIP`。
- process suite 从 `0700/0700` 祖先权限基线退出 `0`，覆盖 extra FD、错误 stdio、
  错 UID、缺 capability、有效 bootstrap/INFO 和 worker exec failure；runtime 为空。
- 测试期间 USB 始终为 `adb`，未打开 `/dev/mem_rw`，未上传生产文件；最终测试
  目录、wrapper、socket、token 和进程全部清理。

进程边界测试必须由 root 在 root-owned、group/other 不可写的专用目录中运行，并
使用两个不同的临时 UID。低权限 gateway/proxy 需要搜索 Unix socket 的全部祖先
目录；只把 `test-runtime` 改为 `0711` 不够，永久放宽 `/data/adb` 也不允许。
安装四个测试二进制和 wrapper，并保持 `/data/adb`、`/data/adb/membridge` 为
`0700` 后，只用 test-only wrapper：

```sh
mkdir -p /data/adb/membridge/test-runtime /data/adb/membridge/tests
chown 0:0 /data/adb/membridge/test-runtime /data/adb/membridge/tests
chmod 0711 /data/adb/membridge/test-runtime
chmod 0700 /data/adb/membridge/tests
sh /data/adb/membridge/tests/run-process-tests-android.sh
stat -c %a /data/adb /data/adb/membridge
```

最后一行必须重新得到两行 `700`。Wrapper 会拒绝其他初始 mode，临时把两个祖先
改为 `0711`，并在正常退出或 signal（信号）时恢复、打印
`restored_modes=700,700`。仍需由调用者独立读回；测试结束后删除全部测试文件和
空目录。生产源码现在只接受 init 创建、SELinux 标注的
`/dev/socket/membridge_v2`，不能复用这个临时权限办法。

测试部署也只能从 `/data/adb/membridge` 下执行。允许先把文件上传到临时位置，
但必须由 root 校验并安装到受信目录后删除上传副本，不能直接执行
`/data/local/tmp` 中的文件。

## 尚未完成

1. 编译和 common/process tests 已通过；process tests 共用生产 FD-prep helper，
   但仍未覆盖 production worker 成功打开真实 `/dev/mem_rw`、完成 session gate、
   读取 token 并走完整 `fork + execveat` 的路径，也未让真实 child 以错误 UID/GID
   启动。
2. AID、Soong、init、ueventd、file contexts 和 SELinux policy fragments 已提供，
   但尚未在目标 Android tree 通过 policy/neverallow 编译，也没有刷机。
3. 尚未证明 init socket SID、gateway executable label 和策略能在真实系统触发
   预期 domain transition；AVC（访问向量缓存）权限也未进行目标机收敛。
4. 尚未把 v2 接入 TLS/NCM 启停路径；旧脚本继续使用旧 daemon。
5. `/dev/mem_rw` 底层写 ioctl 仍存在，session gate 也不是同步 hard cutoff
   （硬截止）。V2 只收紧用户态进程边界，不能据此称为正式 USB 成品。
6. 集成策略为最小权限起点，不是已编译结论；尤其是 init 创建 socket 的 FD/SID
   继承规则和 `/proc/self/fd` 访问必须在匹配的 vendor policy 中验证。
