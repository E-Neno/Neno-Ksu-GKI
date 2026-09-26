# R0 Physical Pagewalk 能力与使用说明

- 文档版本：2026-09-24
- ABI：PAGEWALK_ABI_VERSION = 1
- 设备节点：/dev/pagewalk
- 适用架构：AArch64、4K page、Linux 6.6.77 device boot
- 当前状态：已验收并通过；PMD/PUD block 与七种特殊页 runtime fixture 在当前设备环境不可安全诱导，按 NOT_INDUCED_ENVIRONMENT 记录，不冒充 PASS。
- UAPI 正本：候选源码树中的 drivers/misc/pagewalk/pagewalk_uapi.h

## 1. 结论先行

R0 physical pagewalk 提供的是只读的物理页表路径，不是 VMA resident-page 查询的包装：

~~~text
target PID/starttime
    -> task/mm
    -> PGD -> P4D -> PUD -> PMD -> PTE 或 block leaf
    -> phys_addr_t
    -> bounded physical read / verify
~~~

已通过的主要能力：

- QUERY、session lease、target 绑定与 target validate；
- PID/starttime fail-closed、PID reuse、old-target death；
- VMA/map 枚举和 leading/interior/trailing gap 查询；
- PAGEWALK_BATCH_READ；
- PAGEWALK_TRANSLATE 的 PTE、页内偏移和未映射清零行为；
- PAGEWALK_PA_READ 的正向回读、单页边界和 hard reject；
- PAGEWALK_VERIFY、PAGEWALK_READ_RANGE、PAGEWALK_STATS；
- PAGEWALK_BATCH_F_SNAPSHOT；
- G1 stale-remap freshness；
- 8-target isolation、1800 秒 stress、100 次 fd/session churn。

环境限制项：

- PMD block：已执行 bounded 2 MiB fixture，MADV_COLLAPSE 返回 -ENOMEM，未诱导；
- PUD block：当前 4K 配置无 HUGETLBFS/可用 1 GiB pool，未诱导；
- SPECIAL_PTE、VM_PFNMAP、VM_IO、VM_MIXEDMAP、ZONE_DEVICE、RESERVED_PAGE、SLAB_PAGE：active source 分支已静态核对，当前窗口没有安全现成 fixture，runtime 不作 PASS；
- same-distance low-address tie：4K page-aligned gap geometry 下精确等距不可达，但源码的低地址优先比较已静态确认。

## 2. 只读边界与门禁

### 2.1 永久不变量

本设备节点不提供以下能力：

- 物理写；
- 页表写；
- 目标进程内存写；
- 任意长度的 unrestricted physical read；
- 自动 PID 复用；
- 自动跨 boot 复用 session、target_id、PID、starttime 或物理地址。

PAGEWALK_TRANSLATE 只返回内核重新遍历得到的 PA 和 leaf level。PAGEWALK_PA_READ 只接受物理地址的单页范围并执行 nofault read。所有入口都没有写语义。

### 2.2 opener 和权限

- 当前设备节点权限：root:root、0600；
- open 需要 CAP_SYS_PTRACE；
- 每个时刻只允许一个 /dev/pagewalk opener；第二个 opener 返回 -EBUSY；
- ioctl 入口再次检查 CAP_SYS_PTRACE；
- STATS 只允许 opener credential 读取；
- 正常设备数据路径使用认证 Root MCP over SoftAP/LAN，不使用 ADB 作为启动前置。

### 2.3 session 和 target

- 所有 session-gated ioctl 必须携带当前 session_id；
- session lease 可选范围为 1000 到 30000 ms，默认 10000 ms；
- 长操作应在 lease 到期前调用 SESSION_RENEW；
- target 绑定 PID 和 starttime；
- PID 相同但 starttime 改变时，旧 target 必须 fail-closed；
- session revoke、lease expiry、target close、validate 失败都会清理相关状态和 PA cache；
- 一个 session 最多 16 个 target。

## 3. QUERY 能力和 ABI 上限

调用 PAGEWALK_QUERY 前将 query 结构清零，填写 version、size，其余入参字段为零。

当前设备实测：

~~~text
features         = 0x0000000000007fff
max_targets      = 16
max_batch_items  = 128
max_item_size    = 2048
max_batch_data   = 524288
lease            = 1000 / 10000 / 30000 ms
~~~

feature bits：

~~~text
bit  0  SESSION
bit  1  TARGET
bit  2  PROCESS_FIND
bit  3  TARGET_MAPS
bit  4  BATCH_READ
bit  5  READ_ONLY
bit  6  PAGEWALK
bit  7  VMA_GAP
bit  8  TRANSLATE
bit  9  PA_READ
bit 10  VERIFY
bit 11  READ_RANGE
bit 12  STATS
bit 13  SNAPSHOT
bit 14  RATE_LIMIT
~~~

ABI 常量：

~~~text
PAGEWALK_MEM_BATCH_MAX       = 128 items
PAGEWALK_MEM_ITEM_MAX        = 2048 bytes
PAGEWALK_MEM_BATCH_DATA_MAX  = 524288 bytes
PAGEWALK_PA_READ_MAX         = 4096 bytes
PAGEWALK_VERIFY_MAX          = 4096 bytes
PAGEWALK_RANGE_MAX_PAGES     = 8 pages
PAGEWALK_GAP_MAX_DISTANCE    = 1ULL << 32
~~~

QUERY 是协商入口；不要把旧版本 README 中的 256 bytes / 32768 bytes 上限带入当前 userland。

## 3.1 ioctl map 和结构体尺寸

当前 AArch64 ABI 的主要结构体尺寸：

~~~text
pagewalk_query           64 bytes
pagewalk_session         48 bytes
pagewalk_target          64 bytes
pagewalk_mem_item        16 bytes
pagewalk_mem_batch       72 bytes
pagewalk_process_record  32 bytes
pagewalk_process_query   64 bytes
pagewalk_map_record      96 bytes
pagewalk_map_query       72 bytes
pagewalk_gap_query       80 bytes
pagewalk_translate       72 bytes
pagewalk_pa_read         72 bytes
pagewalk_verify          80 bytes
pagewalk_range_read      88 bytes
pagewalk_stats           96 bytes
~~~

ioctl 编号：

~~~text
0x20  PAGEWALK_QUERY
0x21  PAGEWALK_SESSION_BEGIN
0x22  PAGEWALK_SESSION_RENEW
0x23  PAGEWALK_SESSION_REVOKE
0x24  PAGEWALK_BATCH_READ
0x25  PAGEWALK_TARGET_OPEN
0x26  PAGEWALK_TARGET_VALIDATE
0x27  PAGEWALK_TARGET_CLOSE
0x28  PAGEWALK_PROCESS_FIND
0x29  PAGEWALK_TARGET_MAPS
0x2A  PAGEWALK_TARGET_GAP
0x2B  PAGEWALK_TRANSLATE
0x2C  PAGEWALK_PA_READ
0x2D  PAGEWALK_READ_RANGE
0x2E  PAGEWALK_VERIFY
0x2F  PAGEWALK_STATS
~~~

所有 ioctl 都使用 PAGEWALK_IOC_MAGIC = 'P'；调用方应直接包含 UAPI header 生成 ioctl 编码，不要在 userland 手工猜 struct size 或编码。

## 4. 标准调用顺序

~~~text
open("/dev/pagewalk", O_RDWR | O_CLOEXEC)
    |
    +-- PAGEWALK_QUERY
    |
    +-- PAGEWALK_SESSION_BEGIN
    |
    +-- PAGEWALK_PROCESS_FIND
    |
    +-- PAGEWALK_TARGET_OPEN
    +-- PAGEWALK_TARGET_VALIDATE
    |
    +-- PAGEWALK_TARGET_MAPS / PAGEWALK_TARGET_GAP
    |
    +-- PAGEWALK_BATCH_READ
    +-- PAGEWALK_TRANSLATE
    +-- PAGEWALK_PA_READ
    +-- PAGEWALK_VERIFY
    +-- PAGEWALK_READ_RANGE
    +-- PAGEWALK_STATS
    |
    +-- PAGEWALK_TARGET_CLOSE
    +-- PAGEWALK_SESSION_REVOKE
    |
close(fd)
~~~

异常退出时也要执行 target close、session revoke 和 close；release 路径会清理剩余 context，但 userland 仍应显式释放。

## 5. 生命周期操作

### 5.1 SESSION_BEGIN / RENEW / REVOKE

SESSION_BEGIN 推荐输入：

~~~text
version       = 1
lease_ms      = 10000
session_id    = 0
flags         = 0
reserved[]    = 0
~~~

成功后保存返回的 session_id 和 expires_at_boottime_ns。所有后续 session-gated ioctl 复用同一个 session_id。长时间 stress 使用 30000 ms lease，并在到期前 renew；不要等到 expiry 后再恢复。

REVOKE 只需要当前 version 和 session_id，flags/reserved 保持零。revoke 后旧 session、target 和 cache 均不可继续使用。

### 5.2 PROCESS_FIND

PROCESS_FIND 按 comm 查找进程，返回：

~~~text
pid
starttime
comm
~~~

comm 最大为 15 个有效字符加 NUL。一次 capacity 不超过 16。调用方必须同时保存 pid 和 starttime；不能只保存 PID。

正确绑定方式：

~~~text
PROCESS_FIND(comm)
    -> record.pid + record.starttime
    -> TARGET_OPEN(pid, expected_starttime)
    -> TARGET_VALIDATE(target_id, starttime=0)
~~~

### 5.3 TARGET_OPEN / TARGET_VALIDATE / TARGET_CLOSE

TARGET_OPEN 入参必须满足：

~~~text
version              = 1
pid                  > 0
session_id           = current session
target_id            = 0
expected_starttime   = 0 或 PROCESS_FIND 得到的 starttime
starttime            = 0
flags/reserved       = 0
~~~

成功后内核返回 target_id 和 target starttime。TARGET_VALIDATE 不要把返回的 starttime 写回 request.starttime；当前 ABI 要求验证请求的 starttime 为零，由内核重新核对 task identity。

当出现以下任一情况时，不得继续使用旧 target：

- target validate 返回错误；
- PID 进程退出；
- 同 PID replacement 的 starttime 改变；
- session lease 过期；
- session 被 revoke；
- target close 已执行。

### 5.4 TARGET_MAPS

TARGET_MAPS 返回：

~~~text
start
end
file_offset
flags
name
~~~

flags：

~~~text
PAGEWALK_MAP_F_READ    = 1
PAGEWALK_MAP_F_WRITE   = 2
PAGEWALK_MAP_F_EXEC    = 4
PAGEWALK_MAP_F_SHARED  = 8
PAGEWALK_MAP_F_FILE    = 16
~~~

一次最多返回 128 条。若 flags 带 PAGEWALK_MAP_RESULT_MORE，使用返回的 next_after_start 继续分页；不要假设一次调用覆盖整个 address space。

### 5.5 TARGET_GAP

TARGET_GAP 是独立的 VMA gap 查询，不执行 VA 到 PA，也不读取目标页内容。

入参：

~~~text
address  = 查询中心地址
max_dist = 0 .. (1ULL << 32)
~~~

出参是半开区间 [gap_start, gap_end) 和 best_dist。覆盖：

- leading gap；
- inter-VMA gap；
- trailing gap；
- max_dist == 0；
- max_dist 上限检查；
- address >= task_size 的范围错误。

当前实现对等距候选使用 distance >= best_dist 拒绝后续候选，因此在可达的等距情况下保留较低地址候选。4K 页对齐下精确等距 fixture 不可构造，详见验收证据。

## 6. 读取与翻译能力

### 6.1 PAGEWALK_BATCH_READ

每个 pagewalk_mem_item 的约束：

~~~text
addr         > 0
1 <= size   <= 2048
data_offset  = data buffer 中的连续偏移
~~~

一次最多 128 items，data_capacity 不超过 524288 bytes。当前实现还要求每个 item 不跨虚拟页；跨页 item 不会被拆分，status 对应 item 返回 -EINVAL。

建议使用 PAGEWALK_BATCH_F_SNAPSHOT：

~~~text
batch.flags = PAGEWALK_BATCH_F_SNAPSHOT
~~~

snapshot flag 使整批读取持有一次 mmap_read_lock，而不是每个 item 单独往返锁。它保证批内 VMA/page-table 观察处于同一 address-space lock 窗口，但不把目标用户页的并发普通 store 变成原子多字段快照。若需要“内容一致”，使用 VERIFY 或由调用方设计固定长度 magic/checksum。

必须同时检查：

~~~text
ioctl return
batch.completed
status_ptr[count]
data_ptr[data_size]
~~~

成功 item 的 status 等于请求 size。status 为非负且小于请求 size 表示短读；负值表示该 item 的 taxonomy/error status。batch ioctl 本身返回成功，不等于每个 item 都成功。

### 6.2 PAGEWALK_TRANSLATE：VA 到 PA

PAGEWALK_TRANSLATE 是单地址翻译，不需要用户态先读取 VA 内容。

输入要求：

~~~text
version      = 1
flags        = 0
session_id   = current session
target_id    = validated target
pid          = target pid
addr         = non-zero VA
leaf_level   = 0
pa           = 0
status       = 0
reserved     = 0
~~~

成功返回：

~~~text
leaf_level = PAGEWALK_TRANSLATE_LEAF_PTE / PMD / PUD
pa         = page base PA + VA page offset
status     = PAGEWALK_STATUS_OK
~~~

失败时内核清零 pa 和 leaf_level，并在 status 中返回失败原因。实现会在同一 mmap lock 窗口内前后复验 walk result；entry 或 PA 变化时重新 walk，连续不一致则返回 PAGEWALK_STATUS_STALE。

PTE、PMD block、PUD block 的 leaf 常量：

~~~text
PAGEWALK_TRANSLATE_LEAF_PTE = 0
PAGEWALK_TRANSLATE_LEAF_PMD = 1
PAGEWALK_TRANSLATE_LEAF_PUD = 2
~~~

### 6.3 PAGEWALK_PA_READ：按 PA 单页只读

PA_READ 不绑定 target，只绑定 session。它适合在已由 TRANSLATE 得到并验证过的 PA 上做 bounded read。

输入约束：

~~~text
version    = 1
flags      = 0
session_id = current session
pa         = physical address
size       = 1 .. 4096
data_ptr   = valid user buffer
~~~

硬拒绝条件：

- size == 0；
- size > 4096；
- pa + size 溢出；
- pa 到 pa + size - 1 跨页；
- reserved 或 output 字段非零；
- 任何写语义。

成功时 completed == size、status == 0。失败时不要使用 data buffer 中的旧内容；按 status 和 completed 重新处理。

PA_READ 没有批量 PA scan ioctl。需要多个物理页时由 userland 按单页调用循环完成，保留每次 session rate limit 的节奏。

### 6.4 PAGEWALK_READ_RANGE：跨页只读

READ_RANGE 是 batch item 不跨页限制之外的 bounded range primitive。它允许一个连续 VA range 覆盖最多 8 个虚拟页，并返回逐页 status。

输入约束：

~~~text
version          = 1
flags            = 0 或 PAGEWALK_RANGE_F_SNAPSHOT
session_id       = current session
target_id        = validated target
pid              = target pid
addr             = non-zero VA
size             > 0
status_capacity  >= 需要的 page_count
status_capacity  <= 8
~~~

page_count 按 addr 的页内偏移和 size 计算，不能超过 PAGEWALK_RANGE_MAX_PAGES。data_ptr 需要容纳完整 size，status_ptr 需要容纳 page_count 个 signed status。

使用 PAGEWALK_RANGE_F_SNAPSHOT 时，整个 range 循环共享一次 mmap_read_lock。和 batch snapshot 一样，它稳定 address-space/VMA/page-table 观察窗口，不把目标页并发 store 变成原子数据快照。

必须检查：

~~~text
ioctl return
page_count
completed
status
status_ptr[page_count]
data_ptr[size]
~~~

整体 status 为 ioctl/参数/生命周期层面的结果；每页是否成功以 status_ptr 为准。

### 6.5 PAGEWALK_VERIFY：内核内比较或摘要比较

VERIFY 读取 target VA 内容，但不把被校验字节返回 userland。它有两种互斥模式：

~~~text
PAGEWALK_VERIFY_F_EXPECTED_BYTES
    expected_ptr 指向 size 个 expected bytes

PAGEWALK_VERIFY_F_SHA256
    expected_ptr 指向 32-byte SHA-256 digest
~~~

限制：

~~~text
1 <= size <= 4096
flags 必须恰好是上述两个值之一
addr 不得为零
~~~

成功且匹配：

~~~text
status    = 0
matched   = 1
completed = size
~~~

比较不匹配：

~~~text
status    = PAGEWALK_STATUS_VERIFY_MISMATCH (-4105)
matched   = 0
completed = size
~~~

VERIFY 适合代码字节确认、固定 magic、模式确认和变化检测。调用方只得到 match/status，不应再额外把相同敏感字节通过 BATCH_READ 搬出内核。

### 6.6 PAGEWALK_STATS

STATS 返回当前 opener/session 的累计计数：

~~~text
calls
items
bytes
verify_fail
rate_limited
cache_hits
cache_misses
cache_invalidations
~~~

读取 STATS 时 request 中的这些 output 字段必须先清零，flags/reserved 也必须为零。计数器用于审计本次 opener 的调用量、VERIFY 失败、rate limit 和 PA cache 行为，不跨 session 解释。

## 7. status 和 errno 处理

### 7.1 syscall errno 与 per-item status 分离

必须区分三层结果：

1. ioctl 返回值：参数、权限、session、target、资源和 copy_to_user 层；
2. batch/range 的 per-item 或 per-page status；
3. TRANSLATE、PA_READ、VERIFY、RANGE 结构体中的 status/completed/pa/matched。

PAGEWALK_BATCH_READ 返回 0，不代表所有 status_ptr item 都成功。PAGEWALK_TRANSLATE 返回 0，也可能在结构体 status 中报告未映射或特殊页状态；失败时 pa 必须为零。

### 7.2 当前 taxonomy/status

~~~text
0       PAGEWALK_STATUS_OK
-4097   PAGEWALK_STATUS_SPECIAL_PTE
-4098   PAGEWALK_STATUS_VM_PFNMAP
-4099   PAGEWALK_STATUS_VM_IO
-4100   PAGEWALK_STATUS_VM_MIXEDMAP
-4101   PAGEWALK_STATUS_ZONE_DEVICE
-4102   PAGEWALK_STATUS_RESERVED_PAGE
-4103   PAGEWALK_STATUS_SLAB_PAGE
-4104   PAGEWALK_STATUS_STALE
-4105   PAGEWALK_STATUS_VERIFY_MISMATCH
~~~

这些值通过 per-item status 或结构体 status 返回，不是 Linux syscall errno。典型 syscall errno 包括：

~~~text
-EPERM       没有 CAP_SYS_PTRACE
-EBUSY       已有其它 opener
-EINVAL      flags、reserved、边界或结构体输入不合法
-EFAULT      user pointer 不可访问
-EINTR       killable mmap lock 被信号打断
-EAGAIN      session rate limit 或内部重试路径返回的暂态错误
-ESTALE      session/target/starttime 已失效
-EOVERFLOW   地址/长度计算溢出
-EOPNOTSUPP  PA 不在可映射 system memory 范围
-ERANGE      GAP address 超出 task_size
~~~

不要将 -4097 到 -4105 当作可直接传给 strerror 的 errno。

## 8. 一致性、cache 和速率边界

### 8.1 PAGEWALK_TRANSLATE 的 freshness

当前 PA cache 为每个 file context 8 槽直映射窗口。cache key 和 freshness 信息包括：

~~~text
session_id
target_id
pid
target starttime
mm
VA page
PA page
leaf level
P4D/PUD/PMD/leaf entry values
~~~

命中前会使用当前 walk result 复验 entry 和 PA。重映射或页表 entry 变化会失效并重新 walk/reclassify；连续两次不一致返回 PAGEWALK_STATUS_STALE。target close、validate 失败、session revoke/expiry、PID/starttime mismatch 都会失效相关 cache。

### 8.2 rate limit

当前 rate limit 为每 session 每秒最多 4096 items。BATCH、TRANSLATE、PA_READ、VERIFY、RANGE 都会按 item/page 计入。超限返回 -EAGAIN，并增加 rate_limited 计数。

PA_READ 的单页循环不要通过多线程绕过节奏；批量 PA 扫描不是 kernel UAPI 能力。

### 8.3 snapshot 语义边界

SNAPSHOT 锁住的是目标 mm 的 mmap/address-space 变化窗口，主要保证 VMA/page-table 观察的一致性。它不冻结目标线程对已映射用户页执行普通 store 的行为，因此：

- 不把 snapshot 称为目标数据的全局原子快照；
- 固定 magic、VERIFY、digest 和重复读取应由调用方组合；
- 任何长 batch/range 都要处理 -EINTR、session expiry 和 target invalidation。

## 9. 最小 userland 伪代码流程

下面是调用关系，不是跨版本可直接复制的 struct 定义；实际编程必须包含当前 pagewalk_uapi.h，并按 QUERY 返回上限分配 buffer。

~~~text
fd = open("/dev/pagewalk", O_RDWR | O_CLOEXEC)
query(version=1, size=sizeof(query))
assert READ_ONLY and PAGEWALK features

session(version=1, lease_ms=10000)
SESSION_BEGIN(session)

PROCESS_FIND(session, comm, records)
target(pid=record.pid, expected_starttime=record.starttime)
TARGET_OPEN(target)
TARGET_VALIDATE(target_id, starttime=0)

TARGET_MAPS(target, paginate with next_after_start)
TARGET_GAP(target, address, max_dist)

item.addr = observed_va
item.size = min(requested_size, 2048)
item.data_offset = 0
BATCH_READ(flags=PAGEWALK_BATCH_F_SNAPSHOT,
           target, items, data, status)
check ioctl_return, completed, status[0], data

TRANSLATE(target, addr)
check ioctl_return, status, leaf_level, pa
if status == 0:
    PA_READ(session, pa, size <= 4096, pa_data)
    check status and completed

VERIFY(target, expected_bytes_or_sha256)
READ_RANGE(target, size <= 8 pages, optional snapshot)
STATS(session)

TARGET_CLOSE(target)
SESSION_REVOKE(session)
close(fd)
~~~

重要：TRANSLATE 得到的 PA、target_id、PID、starttime、session_id 都是当前 boot 和当前进程 identity 的局部观察，不得缓存到下一个 boot 或 replacement process。

## 10. 实机操作约定

### 10.1 当前设备绑定

当前验收 boot：

~~~text
device       = Redmi K80 Pro / miro
fastboot     = 479dd1a7
slot         = _a
boot_id      = c2cc93f2-f69f-42be-8c01-a4857db8345d
uname -r     = 6.6.77-android15-8-gca30f3b4bef6-abogki440974771-4k
boot_a sha256= 7bb3820d242bba9e367935a79e8f298820b6cfffd405c4904c4bde0f70bf9ccc
device       = /dev/pagewalk root:root 0600
~~~

正常运行使用认证 Root MCP over SoftAP/LAN。ADB 只属于显式开发/救援路径，不属于 pagewalk 正常数据面。

### 10.2 已验证 harness

验收 harness 位于：

~~~text
D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\
~~~

主要文件：

~~~text
pagewalk-extended-vma-aarch64.c
pagewalk-p4-runtime-aarch64.c
pagewalk-stress-aarch64.c
pagewalk-pidreuse-aarch64.c
pagewalk-g1-stale-remap-aarch64.c
pagewalk-pmd-block-aarch64.c
~~~

它们都是 freestanding AArch64 userspace harness，不是 kernel build。设备侧临时 binary、log、rc 和测试 child 在证据采集后清理。

### 10.3 freestanding harness 编译模板

使用 Android clang r510928，单个 harness 的低内存编译命令：

~~~text
/home/hxie7/code/miro-sukisu/android15-6.6-2025-03-clean-workspace/prebuilts/clang/host/linux-x86/clang-r510928/bin/clang \
  --target=aarch64-linux-android35 \
  -O2 -Wall -Wextra -Werror \
  -ffreestanding -fno-builtin -fno-stack-protector \
  -nostdlib -static -fuse-ld=lld \
  -Wl,-e,_start -Wl,--build-id=none \
  pagewalk-harness.c -o pagewalk-harness
~~~

该命令只编译 userspace harness，不触发 kernel full build。当前 acceptance 线不要求为了文档使用而重新编译 kernel。

## 11. 当前验收矩阵

### PASS

~~~text
QUERY / QUERY_EXT
legacy session / target / maps / batch-read
P1 TRANSLATE PTE + page offset + unmapped pa==0
P2 PA_READ positive + size/cross-page hard reject
G1 stale-remap freshness
G2 snapshot batch path
G3 VERIFY match/mismatch
G4 two-page RANGE
G8 STATS
8-target isolation
old-target death fail-closed
replacement starttime binding
exact PID reuse
1800-second stress
100-cycle fd/session churn
VMA leading/interior/trailing and tested boundary matrix
~~~

### NOT_INDUCED_ENVIRONMENT

~~~text
PMD block mapping
PUD block mapping
SPECIAL_PTE runtime fixture
VM_PFNMAP runtime fixture
VM_IO runtime fixture
VM_MIXEDMAP runtime fixture
ZONE_DEVICE runtime fixture
RESERVED_PAGE runtime fixture
SLAB_PAGE runtime fixture
~~~

### STATICALLY AUDITED

~~~text
seven taxonomy source branches and status mapping
same-distance low-address tie comparison
4K page-aligned geometry makes exact tie fixture unreachable
~~~

本矩阵中的 NOT_INDUCED 不表示 UAPI 缺失；表示当前设备没有安全 fixture 去触发对应页表/页属性路径。不要将环境未诱导改写为 PASS，也不要因为环境未诱导去改 kernel source。

## 12. 证据和相关正本

本轮最终剩余项验收证据：

~~~text
D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-remaining-acceptance-20260924.txt
SHA-256:
8B6BA08E1B3022EA0D03338CF081D19BB865A725C064EADE09986EB5A9DF54E3
~~~

相关正本：

~~~text
D:\Neno-Ksu-GKI\docs\PAGEWALK_PHYSICAL_README_20260921.md
D:\Neno-Ksu-GKI\docs\KERNEL_BUILD_RECORD.md
D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\HANDOFF\_PAGEWALK_ONLY_20260920.md
D:\DeltaForce_Reverse\Neno_PUBG\R0_PHYSICAL_PAGEWALK_PLAN_20260920.md
~~~

修改 UAPI、kernel source、build output、boot package 或 acceptance evidence 时，先创建 dated .pre-*.work rollback copy；不要把历史 harness 输出、PID/starttime、PA 或 session 观察升级成跨 boot 的通用值。
