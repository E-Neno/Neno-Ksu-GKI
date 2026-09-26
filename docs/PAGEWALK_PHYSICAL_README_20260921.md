# R0 Physical Pagewalk 使用、功能与构建记录

- 文档日期：2026-09-21
- 当前状态：**exact stock-effective banner 已刷入 boot_a；QUERY、既有只读 E2E、P1/P2、G1、multitarget、old-target fail-closed、replacement starttime、exact PID reuse、1800 秒 stress 与 100-cycle fd/session churn PASS；VMA gap boundary matrix PASS；PMD/PUD block 与七种特殊页 runtime fixture 在当前设备环境未诱导；4K 几何下 same-distance tie 不可达但分支已静态审计**
- 适用对象：`Neno-Ksu-GKI` / `DeltaForce_Reverse` 的 R0 physical pagewalk 研究线
- 运行边界：pagewalk API 只读，不提供物理写、页表写或进程内存写；设备刷写/重启按独立显式操作记录

## 1. 入口与当前产物

### 1.1 正本文档

- 当前能力与使用正本：D:\Neno-Ksu-GKI\docs\PAGEWALK_CAPABILITIES_AND_USAGE_20260924.md

- 内核构建正本：`D:\Neno-Ksu-GKI\docs\KERNEL_BUILD_RECORD.md`
- 当前交接：`D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\HANDOFF\_PAGEWALK_ONLY_20260920.md`
- 规划文档：`D:\DeltaForce_Reverse\Neno_PUBG\R0_PHYSICAL_PAGEWALK_PLAN_20260920.md`
- 刷入后实机运行证据：`D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-device-flash-evidence-20260924.txt`

### 1.2 当前源码树

```text
WSL:
/home/hxie7/code/miro-sukisu/android15-6.6-2025-03-clean-workspace/source-rebuild/candidate-gki-pagewalk-only-work-20260920

Windows UNC:
\\wsl.localhost\Ubuntu-24.04\home\hxie7\code\miro-sukisu\android15-6.6-2025-03-clean-workspace\source-rebuild\candidate-gki-pagewalk-only-work-20260920
```

源码树识别信息：

```text
git commit: 8d05d8f2439f
git describe: 8d05d8f24-dirty
Makefile: VERSION=6, PATCHLEVEL=6, SUBLEVEL=77
```

当前 active pagewalk 源文件：

```text
drivers/misc/pagewalk/Kconfig
drivers/misc/pagewalk/Makefile
drivers/misc/pagewalk/pagewalk.c
drivers/misc/pagewalk/pagewalk_uapi.h
drivers/misc/Kconfig
drivers/misc/Makefile
```

`drivers/misc/pagewalk/` 中的 `*.pre-*.work` 是历史回滚/证据副本，不是当前编译输入。

### 1.3 历史 full build 输出（2026-09-21）

```text
WSL:
/home/hxie7/code/miro-sukisu/android15-6.6-2025-03-clean-workspace/source-rebuild/candidate-gki-pagewalk-only-work-20260920/out/pagewalk-full-r510928-j1-no-memory-gate-20260921

Windows UNC:
\\wsl.localhost\Ubuntu-24.04\home\hxie7\code\miro-sukisu\android15-6.6-2025-03-clean-workspace\source-rebuild\candidate-gki-pagewalk-only-work-20260920\out\pagewalk-full-r510928-j1-no-memory-gate-20260921
```

主要产物：

```text
arch/arm64/boot/Image
vmlinux
System.map
Module.symvers
include/generated/compile.h
include/generated/utsrelease.h
drivers/misc/pagewalk/pagewalk.o
drivers/misc/pagewalk/built-in.a
```

构建配置：

```text
ARCH=arm64
LLVM=/home/hxie7/code/miro-sukisu/android15-6.6-2025-03-clean-workspace/prebuilts/clang/host/linux-x86/clang-r510928/bin/
LLVM_IAS=1
-j1
CONFIG_ANDROID_PAGEWALK=y
CONFIG_MODULES=y
CONFIG_MODVERSIONS=y
```

工具链：

```text
Android clang based on r510928
clang version 18.0.0
```

当前 `utsrelease.h`：

```text
6.6.77-4k-g8d05d8f2439f-dirty
```

### 1.4 历史 boot package（2026-09-21）

裸 Image 已嵌入保留的 Android boot v4 容器，产物在 Windows 本地磁盘：

```text
D:\Neno-Ksu-GKI\build\boot-images\candidates\boot-pagewalk-full-r510928-j1-20260921.img
```

打包脚本：

```text
D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\package-pagewalk-boot-r510928-j1-20260921.py
```

打包输入：

```text
base boot: D:\Neno-Ksu-GKI\build\boot-images\device-backups\boot-device-current-boot_a-20260906-035856.img
Image:     D:\Neno-Ksu-GKI\build\boot-images\staging\pagewalk-full-r510928-j1-20260921\Image
```

容器参数：

```text
Android boot header: v4
header_size:         1584
kernel payload:      0x1000
kernel_size:         36588032
ramdisk_size:        0
```

hash：

```text
raw Image:
7cde84c96a32543d3d72a420bcb76d3b64549c41d4c16ce5ac40f48fd39bd35a

packaged boot image:
34de5d778290e3fd18b570f78b5bf7b3121bcbed486963cb36592d29988e5b39
```

manifest 和报告：

```text
D:\Neno-Ksu-GKI\build\boot-images\candidates\boot-pagewalk-full-r510928-j1-20260921.manifest.json
D:\Neno-Ksu-GKI\build\boot-images\candidates\boot-pagewalk-full-r510928-j1-20260921.package-report.txt
```

### 1.5 当前刷入后设备状态（2026-09-24）

```text
target: Redmi K80 Pro / miro
fastboot serial: 479dd1a7
boot slot: _a
boot partition: boot_a
boot_id: c2cc93f2-f69f-42be-8c01-a4857db8345d
boot_a SHA-256: 7bb3820d242bba9e367935a79e8f298820b6cfffd405c4904c4bde0f70bf9ccc
uname -r: 6.6.77-android15-8-gca30f3b4bef6-abogki440974771-4k
/dev/pagewalk: character device, mode 0600, root:root
QUERY features: 0x0000000000007fff
max_item_size: 2048
max_batch_data: 524288
legacy E2E: PASS
```

Detailed evidence: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-device-flash-evidence-20260924.txt`, SHA-256 `0886aa53e80274592b0d2cc4407038c1b43f3f722a696f37fb9ca26a102ce414`.

## 2. 功能说明

这是一个 Android AArch64 内核中的只读 misc device：

```text
/dev/pagewalk
```

它的核心能力是：

1. 建立有 lease 的 pagewalk session；
2. 按 `comm` 查找进程并取得 PID/starttime；
3. 绑定并验证 target，防止 PID 复用；
4. 枚举 target 的 VMA/map；
5. 独立搜索 VMA gap；
6. 对 target 的虚拟地址执行批量只读访问；
7. 在内核中通过物理页表路径完成 VA→PA：

   ```text
   PGD → P4D → PUD → PMD → PTE → PA
   ```

8. 对特殊页、IO/PFNMAP/MIXEDMAP、ZONE_DEVICE、reserved/slab 等情况返回独立 status taxonomy；
9. 对物理读取执行 page-boundary 与 cache-line-boundary 限制；
10. 在能力查询中报告 read-only、pagewalk 和 VMA-gap capability。
11. 通过 extended ioctl 提供 VA→PA leaf level、单页 PA read、内核内 VERIFY、最多 8 页 RANGE、snapshot 和 STATS。

### 2.1 明确不提供的能力

当前实现没有：

```text
物理写
页表写
进程内存写
follow_page() 作为 VA→PA primitive
kmap_local_page() 作为读取路径
无限制 physical read
自动 PID/Session 复用
Frida/ptrace hook
设备端自动安装、刷写、重启
```

VMA gap 是独立 capability，不是 VA→PA primitive：

```text
PAGEWALK_TARGET_GAP → pagewalk_target_gap → search_vma_gaps
PAGEWALK_BATCH_READ → pagewalk_read_va_nofault → pagewalk_walk_va_to_pa
```

两条路径不应合并解释。

## 3. UAPI 与使用顺序

UAPI 正本：

```text
drivers/misc/pagewalk/pagewalk_uapi.h
```

ABI version：

```text
PAGEWALK_ABI_VERSION = 1
PAGEWALK_DEVICE_PATH  = /dev/pagewalk
```

结构体大小（AArch64 当前 ABI）：

```text
pagewalk_query          64 bytes
pagewalk_session        48 bytes
pagewalk_target         64 bytes
pagewalk_mem_item       16 bytes
pagewalk_mem_batch      72 bytes
pagewalk_process_record 32 bytes
pagewalk_process_query  64 bytes
pagewalk_map_record     96 bytes
pagewalk_map_query      72 bytes
pagewalk_gap_query      80 bytes
```

标准调用顺序：

```text
open("/dev/pagewalk", O_RDWR | O_CLOEXEC)
  ↓
PAGEWALK_QUERY
  ↓
PAGEWALK_SESSION_BEGIN
  ↓
PAGEWALK_PROCESS_FIND
  ↓
PAGEWALK_TARGET_OPEN
  ↓
PAGEWALK_TARGET_VALIDATE
  ↓
PAGEWALK_TARGET_MAPS / PAGEWALK_TARGET_GAP
  ↓
PAGEWALK_BATCH_READ
  ↓
PAGEWALK_TARGET_CLOSE
  ↓
PAGEWALK_SESSION_REVOKE
  ↓
close()
```

### 3.1 QUERY

QUERY 输入必须包含：

```text
version = 1
size = sizeof(struct pagewalk_query)
features = 0
flags = 0
reserved[] = 0
```

当前设备实测返回：

```text
features = 0x0000000000007fff
max_targets = 16
max_batch_items = 128
max_item_size = 2048
max_batch_data = 524288
lease = 1000 / 10000 / 30000 ms
```

feature bits：

```text
bit 0  SESSION
bit 1  TARGET
bit 2  PROCESS_FIND
bit 3  TARGET_MAPS
bit 4  BATCH_READ
bit 5  READ_ONLY
bit 6  PAGEWALK
bit 7  VMA_GAP
bit 8  TRANSLATE
bit 9  PA_READ
bit 10 VERIFY
bit 11 READ_RANGE
bit 12 STATS
bit 13 SNAPSHOT
bit 14 RATE_LIMIT
```

### 3.2 SESSION_BEGIN

建议显式请求 10 秒 lease：

```text
version = 1
lease_ms = 10000
session_id = 0
flags = 0
reserved[] = 0
```

返回的 `session_id` 必须用于后续所有 session-gated ioctl。lease 到期前使用 `PAGEWALK_SESSION_RENEW`；结束时使用 `PAGEWALK_SESSION_REVOKE`。

### 3.3 PROCESS_FIND

`comm` 是 NUL 终止的 ASCII 进程名，最大长度小于 16。返回记录包含：

```text
pid
starttime
comm
```

不要只保存 PID。后续 target 使用同一条记录中的 PID/starttime，并在 PID/starttime 变化时重新建立 target/session。

### 3.4 TARGET_OPEN / TARGET_VALIDATE

`TARGET_OPEN` 输入：

```text
version = 1
pid > 0
session_id = current session
expected_starttime = 0 或调用方已观测到的 starttime
target_id = 0
starttime = 0
flags = 0
reserved = 0
```

成功后返回 `target_id` 和当前 `starttime`。

`TARGET_VALIDATE` 的关键规则：

```text
target_id != 0
starttime = 0
expected_starttime = 0
flags/reserved = 0
```

不要把 `TARGET_OPEN` 返回的 `starttime` 原样写入 `TARGET_VALIDATE.starttime`；当前实现会将其视为非法输入并返回 `EINVAL`。验证逻辑由内核持有的 target 状态和 task starttime 完成。

### 3.5 TARGET_MAPS

map 查询返回：

```text
start
end
file_offset
flags
name
```

当返回 `PAGEWALK_MAP_RESULT_MORE` 时，使用 `next_after_start` 继续查询。不要假设一次调用覆盖全部 map。

### 3.6 TARGET_GAP

VMA gap 查询是独立路径：

```text
address >= 0
0 <= max_dist <= 1ULL << 32
```

返回半开区间：

```text
[gap_start, gap_end)
best_dist
```

覆盖 leading gap、inter-VMA gap 和 trailing gap；同距离时保持较低地址优先。

### 3.7 BATCH_READ

每个 item：

```text
addr > 0
1 <= size <= 256
data_offset = data buffer 内偏移
```

每次最多 128 个 item，总 data 不超过 524288 bytes。当前单 item 上限为 2048 bytes，且单 item 不得跨虚拟页。结果通过 `status_ptr` 返回，每个 item 的 status 不是 syscall errno：

```text
status == requested_size       完整读取
status >= 0 && status < size   部分读取/短读
status < 0                     该 item 的 taxonomy/error status
```

特殊 status：

```text
-4097 PAGEWALK_STATUS_SPECIAL_PTE
-4098 PAGEWALK_STATUS_VM_PFNMAP
-4099 PAGEWALK_STATUS_VM_IO
-4100 PAGEWALK_STATUS_VM_MIXEDMAP
-4101 PAGEWALK_STATUS_ZONE_DEVICE
-4102 PAGEWALK_STATUS_RESERVED_PAGE
-4103 PAGEWALK_STATUS_SLAB_PAGE
-4104 PAGEWALK_STATUS_STALE
-4105 PAGEWALK_STATUS_VERIFY_MISMATCH
```

`completed`、每个 item 的 status 和 data buffer 必须一起检查，不能只看 ioctl 返回值。

## 4. 实机使用方法

当前 `/dev/pagewalk` 权限为：

```text
root:root 0600
```

因此运行 native harness 时需要 root shell 或等价的受控 SELinux/权限配置。当前设备没有 Python，实机验证使用 AArch64 freestanding syscall harness。

### 4.1 已验证的最小 QUERY harness

源码：

```text
D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-query-smoke-aarch64.c
```

二进制：

```text
D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-query-smoke-aarch64
```

该 harness 只执行：

```text
open /dev/pagewalk
PAGEWALK_QUERY
close
```

### 4.2 已验证的 E2E harness

源码：

```text
D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-e2e-smoke-aarch64.c
```

二进制：

```text
D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-e2e-smoke-aarch64
```

当前验证链：

```text
QUERY
SESSION_BEGIN
PROCESS_FIND(comm=sh)
TARGET_OPEN
TARGET_VALIDATE
TARGET_MAPS
BATCH_READ(first map, 1 byte)
TARGET_CLOSE
SESSION_REVOKE
```

当前记录结果：

```text
QUERY_PASS
SESSION_PASS
PROCESS_COUNT=15
PROCESS_PID=3293
PROCESS_STARTTIME=0x528
TARGET_PASS id=0x1
MAP_COUNT=128
BATCH_STATUS=0
BATCH_BYTE=0x7f
E2E_PASS
```

这只是最小 smoke，不是压力测试，也没有覆盖所有特殊页 status 分支。

### 4.3 运行证据

```text
D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-runtime-e2e-20260921.txt
```

证据上下文：

```text
boot_id = d564a7f0-a52b-425f-ab94-6188e3f47fc7
kernel = 6.6.77-android15-8-gca30f3b4bef6-abogki440974771-4k
compiler = Android clang based on r510928, clang 18.0.0
transport = SoftAP
```

## 5. 构建方法

### 5.1 窄编译

```bash
TREE=/home/hxie7/code/miro-sukisu/android15-6.6-2025-03-clean-workspace/source-rebuild/candidate-gki-pagewalk-only-work-20260920
LLVM=/home/hxie7/code/miro-sukisu/android15-6.6-2025-03-clean-workspace/prebuilts/clang/host/linux-x86/clang-r510928/bin/
OUT=$TREE/out/pagewalk-physical-w10-r510928-j1-no-memory-gate-20260921

make -C "$TREE" O="$OUT" ARCH=arm64 LLVM="$LLVM" LLVM_IAS=1 olddefconfig
make -C "$TREE" O="$OUT" ARCH=arm64 LLVM="$LLVM" LLVM_IAS=1 -j1 drivers/misc/pagewalk/pagewalk.o
```

### 5.2 当前 full Image/modules 构建

正本脚本：

```text
D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\build-pagewalk-full-r510928-j1-no-memory-gate-20260921.sh
```

命令形态：

```bash
make -C "$TREE" O="$OUT" ARCH=arm64 LLVM="$LLVM" LLVM_IAS=1 olddefconfig
make -C "$TREE" O="$OUT" ARCH=arm64 LLVM="$LLVM" LLVM_IAS=1 -j1 Image modules
```

构建策略：

```text
-j1
无内存门禁
不启动第二条并发构建
```

这是为了避免把 Codex/Gateway 和其他工作进程挤出内存；构建时应只运行这一条 full build。

### 5.3 构建验收

必须存在且非空：

```text
arch/arm64/boot/Image
vmlinux
System.map
Module.symvers
include/generated/compile.h
include/generated/utsrelease.h
drivers/misc/pagewalk/pagewalk.o
drivers/misc/pagewalk/built-in.a
```

必须核验：

```text
CONFIG_ARM64=y
CONFIG_MODULES=y
CONFIG_MODVERSIONS=y
CONFIG_ANDROID_PAGEWALK=y
CONFIG_CC_VERSION_TEXT contains r510928
vmlinux .comment contains r510928
```

完整 hash manifest：

```text
<full output>/sha256-manifest.txt
```

## 6. Boot 打包方法

打包脚本：

```text
D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\package-pagewalk-boot-r510928-j1-20260921.py
```

该脚本做的事情：

1. 读取 preserved Android boot v4 container；
2. 检查 magic/header/kernel_size/ramdisk_size；
3. 检查裸 Image 大小等于 boot header 的 `kernel_size`；
4. 只替换 `0x1000` 开始的 kernel payload；
5. 检查 header 和 kernel 之后的 suffix 未变化；
6. 回读确认 embedded kernel hash 等于裸 Image hash；
7. 写出 manifest/report。

当前打包不能自行猜测 header、cmdline、ramdisk、dtb 或 vendor_boot 参数。输入容器必须先被实际解析并通过大小/版本校验。

## 7. 构建与运行记录

### 7.1 Full build

```text
Image SHA-256:
7cde84c96a32543d3d72a420bcb76d3b64549c41d4c16ce5ac40f48fd39bd35a

vmlinux SHA-256:
e1ff6e25bdc09ceb353507bdc9a6a0db03e361d344e38e94ab56280b7c665833

System.map SHA-256:
f686b8222951c94b35a919bb176a8a29af3b188e4b2e4bbebafc39b5d3cd4366

Module.symvers SHA-256:
4cd144c38e1afcc7c5eac55c9668193bc96e527d82be9e2b303365d3f25c2c86

pagewalk.o SHA-256:
e048412c6133e720dc6a98dfd2e1aa956a8470c5e4c3888a9b88b7ca9dd100fb
```

### 7.2 实机 smoke

已完成：

```text
boot success                         PASS
/dev/pagewalk                        PASS
PAGEWALK_QUERY                       PASS
PAGEWALK_SESSION_BEGIN               PASS
PAGEWALK_PROCESS_FIND                PASS
PAGEWALK_TARGET_OPEN                 PASS
PAGEWALK_TARGET_VALIDATE             PASS
PAGEWALK_TARGET_MAPS                 PASS
PAGEWALK_BATCH_READ                  PASS
```

本轮已完成：

```text
PAGEWALK_TRANSLATE（PTE、页内偏移、未映射 pa==0） PASS
PAGEWALK_PA_READ（正例、size/cross-page 硬拒绝） PASS
PAGEWALK_BATCH_F_SNAPSHOT                         PASS
PAGEWALK_VERIFY（match/mismatch）                  PASS
PAGEWALK_READ_RANGE（两页）                        PASS
PAGEWALK_STATS                                    PASS
当前 VMA gap leading/inter/trailing                PASS
```

历史时间点记录（已由 2026-09-24 当前验收矩阵 supersede）：

```text
特殊页 taxonomy 全覆盖
长时间压力测试
多 target 并发测试
PID 复用/进程重启回归
所有 VMA gap 边界回归
PMD/PUD block translate
G1 stale-remap 诱导与 fail-closed
```

## 8. 版本和源码边界

- 当前工作树 Makefile 是 Linux 6.6.77 版本线；构建产物 release 为 `6.6.77-4k-g8d05d8f2439f-dirty`。
- 设备 `uname` 运行 banner 为 `6.6.77-android15-8-gca30f3b4bef6-abogki440974771-4k`；两者必须在记录中分开写。
- 当前 full build 是候选树的可追溯构建，不应把它描述成设备 boot 的完整 exact source rebuild。
- 设备当前 boot 已通过 pagewalk 最小只读链路、P1/P2、扩展 ioctl、压力、PID reuse、multitarget、G1 stale-remap 和 gap 边界验收；PMD/PUD block 与七种特殊页只保留环境未诱导或静态审计结论，不把它们写成 runtime PASS。
- 任何 PID、starttime、target_id、map 地址和 session_id 都只对相应 boot/PID/starttime 上下文有效；不能跨启动或跨进程复用。

## 9. 修改规则

修改 pagewalk 源码、UAPI、配置、构建脚本、boot package 或运行证据时：

1. 先创建 dated `.pre-*.work` 副本；
2. 只在 candidate/derived copy 上操作；
3. 更新 `KERNEL_BUILD_RECORD.md`；
4. 更新本 handoff；
5. 重新编译后重新生成 hash manifest；
6. 不自动 install、flash、reboot；
7. 不改变 Gateway、Feed、Overlay 生命周期；
8. 不用 ADB 作为正常 SoftAP 数据路径前置。

## 10. 当前结论

```text
W8/W9/W10 source/static/fixture        PASS
r510928 narrow compile                 PASS
r510928 full Image/modules             PASS
boot package                           PASS
current boot success                   PASS
QUERY/session/target/maps/batch read   PASS
TRANSLATE PTE + PA_READ hard bounds    PASS
VERIFY/RANGE/SNAPSHOT/STATS/gap smoke  PASS
PMD/PUD/taxonomy runtime fixtures      NOT_INDUCED / STATIC AUDIT
stress/PID reuse/G1                    PASS
```

## 10. CGC narrow index for R0 physical pagewalk

The pagewalk source has a separate narrow CodeGraphContext mirror and registered project. This avoids indexing the full 6.6.77 kernel tree or build output.

```text
Mirror:
D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\cgc-index-pagewalk-20260921

Manifest:
D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-cgc-index-20260921.manifest.json

Report:
D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-cgc-structure-20260922.md
```

The 2026-09-22 narrow index completed successfully. CGC parsed six source files and exposed the physical path symbols and caller chain. The mirror contains only the active pagewalk C/UAPI/client/fixture files; `Kconfig` is retained for provenance but was not parsed as a code file. Runtime behavior and device evidence remain governed by the source, build record and runtime evidence, not by CGC alone.

## 11. 2026-09-23 stock-effective banner candidate (pre-flash)

The current pre-flash candidate is built from the isolated pagewalk tree with Android clang r510928 18.0.0, `LLVM_IAS=1`, hard `-j1`, and no memory gate:

```text
tree:
\\wsl.localhost\Ubuntu-24.04\home\hxie7\code\miro-sukisu\android15-6.6-2025-03-clean-workspace\source-rebuild\candidate-gki-pagewalk-only-work-20260920
output:
.../out/pagewalk-full-g1g8-stock-banner-r510928-j1-20260923-retry
retry script:
D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\build-pagewalk-full-g1g8-stock-banner-r510928-j1-20260923-retry.sh
```

The official-ROM effective identity evidence is `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\stock-rom-uname-20260923.txt`. The candidate fixes all three effective identity surfaces together:

```text
UTS_RELEASE  = 6.6.77-android15-8-gca30f3b4bef6-abogki440974771-4k
UTS_VERSION  = #1 SMP PREEMPT Mon Sep 1 06:06:55 UTC 2025
BUILD        = version 1 / Mon Sep 1 06:06:55 UTC 2025 / kleaf / build-host
LOCALVERSION = -android15-8-gca30f3b4bef6-abogki440974771-4k
AUTO         = n
LOCALVERSION = empty environment value (prevents SCM '+')
```

The package copy is:

```text
Image:
D:\Neno-Ksu-GKI\build\boot-images\staging\pagewalk-full-g1g8-stock-banner-r510928-j1-20260923\Image
Image SHA-256:
76c2c71f28b7efb6c48344ab95c3f3cb36b275651a5c2fe4713461b6941d27d9
boot candidate:
D:\Neno-Ksu-GKI\build\boot-images\candidates\boot-pagewalk-full-g1g8-stock-banner-r510928-j1-20260923.img
boot SHA-256:
ab5de79ae884fa2fe86635782b95580bb11eec8a50975d2103087112262bfdf7
```

At the 2026-09-23 pre-flash checkpoint, the boot-v4 package report and manifest both passed and the embedded kernel hash equaled the staged Image hash. The candidate was then `built_not_flashed`; section 13 records the subsequent flash and reboot.

The official package reports `CONFIG_LOCALVERSION="-4k"` and `CONFIG_LOCALVERSION_AUTO=y`, while the candidate uses the recovered effective release suffix with AUTO disabled. This is an effective banner alignment, not proof of complete stock source/Kleaf byte identity. The new ioctl/device regression harnesses have not been run on this candidate; the prior boot smoke only covers the older QUERY/session/target/maps/batch-read path.

## 12. 2026-09-23 exact banner correction

Section 11's one-space candidate is superseded. Independent extraction from the official `boot.img` found the stock banner date as `Mon Sep  1` with two spaces before the day. The exact build now fixes both `KBUILD_BUILD_TIMESTAMP` and the expected `UTS_VERSION` to that byte sequence and uses an empty `LOCALVERSION` to suppress the tree's SCM `+` suffix.

```text
exact build script:
D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\build-pagewalk-full-g1g8-stock-banner-r510928-j1-20260923-exact.sh
exact output:
.../out/pagewalk-full-g1g8-stock-banner-r510928-j1-20260923-exact
exact Image SHA-256:
7bfac99812516502056970a7b6fda527b24fbcdd59cf08da6017c9ba7844160d
exact boot candidate:
D:\Neno-Ksu-GKI\build\boot-images\candidates\boot-pagewalk-full-g1g8-stock-banner-r510928-j1-20260923-exact.img
exact boot SHA-256:
7bb3820d242bba9e367935a79e8f298820b6cfffd405c4904c4bde0f70bf9ccc
```

The official payload banner and the exact candidate `Image` banner are both 326 bytes and compare byte-for-byte equal, including the two spaces. Evidence is recorded at `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\stock-banner-compare-20260923-exact.txt` (SHA-256 `2c2803cefbb901df37064f0f737d861523d762174d6a798638afc802c386bf25`). At this 2026-09-23 checkpoint the exact package was `built_not_flashed`; this status was superseded by the 2026-09-24 device flash recorded in section 13. The new ioctl/P4 device harnesses are still not runtime-validated.

## 13. 2026-09-24 device flash and post-reboot smoke

The exact candidate was flashed to `boot_a` on fastboot serial `479dd1a7`, product `miro`, current slot `a`. No `vendor_boot`, `init_boot`, or `dtbo` partition was written. `fastboot flash boot_a` and `fastboot reboot` both returned `OKAY`.

Post-reboot evidence:

```text
boot_id: c2cc93f2-f69f-42be-8c01-a4857db8345d
slot: _a
boot_a SHA-256: 7bb3820d242bba9e367935a79e8f298820b6cfffd405c4904c4bde0f70bf9ccc
uname -r: 6.6.77-android15-8-gca30f3b4bef6-abogki440974771-4k
/dev/pagewalk: character device, mode 0600, root:root
QUERY features: 0x0000000000007fff
max_item_size: 2048
max_batch_data: 524288
legacy E2E: PASS
```

The device-side boot hash equals the exact candidate hash. Query and the existing read-only session/target/maps/batch-read E2E pass. On the same boot, the corrected extended harness also passed PTE TRANSLATE, PA_READ positive and hard-boundary cases, snapshot batch, verify, two-page range, stats, and leading/inter/trailing gap smoke. The earlier PA_READ failure was a harness false negative caused by reusing the zeroed PA from the unmapped negative test; the corrected harness preserves the successful translated PA. Stress、multitarget、old-target death fail-closed、replacement starttime binding 与 100-cycle fd/session churn 已在后续 P4 证据中 PASS；PMD/PUD block mapping、full taxonomy、exact same-PID reuse/starttime mismatch、induced stale-remap、same-distance low-address tie 与 full gap-boundary matrix 仍 pending。

## 14. 2026-09-24 P4 stress and fd/session churn acceptance — PASS

- 运行绑定：boot ID `c2cc93f2-f69f-42be-8c01-a4857db8345d`，release `6.6.77-android15-8-gca30f3b4bef6-abogki440974771-4k`，`/dev/pagewalk` mode `0600`。
- Harness source: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-stress-aarch64.c`, SHA-256 `3C0B5664CCD4F8B533593B03644BFC33E2110B270C840F10E9C951F5EC86508`。
- Harness binary: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-stress-aarch64`, 9424 bytes, SHA-256 `3D5007403109BE13ED3CF7DAE34772833AB55ACDBB879C84F1B3B115FDAE6E40`; device hash matched.
- `PAGEWALK_BATCH_READ` snapshot stress ran for 1800 seconds at five calls per second: 9000 calls, 89 session renewals, target magic remained correct, and no ioctl error, `-EINTR`, nonzero item status, incomplete item or data mismatch occurred.
- Post-stress open/session-begin/session-revoke/close churn: 100/100 PASS.
- Evidence: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-p4-runtime-acceptance-20260924.txt`, SHA-256 `3F7DC58A6B3F9A6DB2088B2516FE344DD080F0227004F84EB85AE790CCD0DC73`.
- Device temporary harnesses and log were removed after capture. No source/build/flash/reboot or Gateway/Feed/Overlay lifecycle change was made.
- Remaining: PMD/PUD block mapping, seven special-page taxonomy branches, same-distance low-address tie and complete gap-boundary matrix.

## 15. 2026-09-24 exact same-PID reuse/starttime acceptance — PASS

- Old target PID `1645` with starttime `0x118f51` was killed and reaped. Same-comm replacement reached exact PID reuse at attempt `21439`, with new starttime `0x118fe3`.
- Reusing the old target returned `TARGET_VALIDATE=-EINVAL` and old-target `BATCH_READ=-ESTALE`; no old data was accepted. A new target bound to the replacement starttime and read its replacement magic: PASS.
- Harness source: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-pidreuse-aarch64.c`, SHA-256 `B8420F4444BD02BC3A26B589831832194EFA82F9048D56705181101ADC9CA719`.
- Harness binary: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-pidreuse-aarch64`, 9552 bytes, SHA-256 `8E080C86EEF261EC21E6EBA68E97BB7294C68EC9C85CB8116392C3FC5A6475EE`.
- Evidence: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-pidreuse-acceptance-20260924.txt`, SHA-256 `69E0A5E53AD607B38CD8CC408E86CEB3956498A5239A1DCDF65714ABBE377530`.
- Remaining: PMD/PUD block mapping, seven special-page taxonomy branches, same-distance low-address tie and complete gap-boundary matrix.

## 16. 2026-09-24 G1 stale-remap freshness acceptance — PASS

- Same target/session/VA was read before and after child-side `MADV_DONTNEED`, bounded guard allocations and same-VA `MAP_FIXED` remap.
- Old mapping: PA `0x9d6b6b000`, OLD_MAGIC read PASS. New mapping: PA `0xa97bc7000`, NEW_MAGIC read PASS. `G1_PA_CHANGED_PASS` and `G1_STALE_REMAP_PASS`.
- Harness source: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-g1-stale-remap-aarch64.c`, SHA-256 `DFF7EDCB6688F9876818A48933E328E40B23D7DAB42609DA5B79DBF659110C92`.
- Harness binary: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-g1-stale-remap-aarch64`, 6720 bytes, SHA-256 `0BC17ADB6C295B531A341585E80FA242E7F868BCE96BFC7B969677A0A3316C28`.
- Evidence: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-g1-stale-remap-acceptance-20260924.txt`, SHA-256 `0ADB7AE6EA2C2E89F3A94C9E13E641EA126D2DFE3C77A0557E99D7E5354AB471`.
- Remaining: PMD/PUD block mapping, seven special-page taxonomy branches, same-distance low-address tie and complete gap-boundary matrix.

## 17. 2026-09-24 remaining acceptance disposition

- PMD block translate was attempted with a bounded 2 MiB anonymous child mapping at `0x6000000000`, `MADV_HUGEPAGE`, and `MADV_COLLAPSE`. The child returned `-ENOMEM`; the parent translate returned a normal PTE (`status=0`, `leaf=0`). Verdict: `PMD_NOT_INDUCED_ENVIRONMENT`, not a kernel failure and not a PASS.
- PUD block translate was not forced. The running device is `CONFIG_ARM64_4K_PAGES=y`, has no `CONFIG_HUGETLBFS`, and exposes no usable hugetlb pool. No 1 GiB allocation, `/dev/mem`, vendor physical mapping, or new kernel fixture was used. Verdict: `PUD_NOT_INDUCED_ENVIRONMENT`.
- The seven special-page status branches were statically audited against the active source: `VM_PFNMAP`, `VM_IO`, `VM_MIXEDMAP`, `SPECIAL_PTE`, `ZONE_DEVICE`, `RESERVED_PAGE`, and `SLAB_PAGE` are present with their distinct taxonomy returns. No safe existing userspace fixture was available in this window, so none is marked runtime PASS.
- The corrected gap harness passed leading/interior/trailing gaps, `max_dist=0`, the `max_dist` upper-bound rejection, and the `address >= task_size` rejection. The exact same-distance low-address fixture reported unavailable; the 4K page-aligned boundary equation makes exact equality unreachable, while the source comparison remains low-address-first on equal-distance ties.
- Evidence: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-remaining-acceptance-20260924.txt`, SHA-256 `8B6BA08E1B3022EA0D03338CF081D19BB865A725C064EADE09986EB5A9DF54E3`.
- PMD harness source: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-pmd-block-aarch64.c`, SHA-256 `C16EF056C9630851416AC9B6A4304B8ACCF45CB9976A9F92F34B5DC113359081`; binary size `5920` bytes, SHA-256 `8CB0F8B8A635632841EE8CC82683768CE47FB852EA8D9DB2114026ADCCED943D`.
- Device temporary PMD files and process were removed. No source repair, kernel build, flash, reboot, module install, or Gateway/Feed/Overlay lifecycle change occurred.

## 18. 2026-09-24 capability and usage document

The canonical operator-facing capability and usage document is:

 D:\Neno-Ksu-GKI\docs\PAGEWALK_CAPABILITIES_AND_USAGE_20260924.md

It supersedes the early usage snippets in sections 3-4 for current ABI limits and extended ioctl behavior. In particular, the current QUERY values are max_item_size=2048, max_batch_data=524288 and features=0x7fff. Sections 1-17 remain chronological build and acceptance records; the current disposition is the top status line plus section 17.
