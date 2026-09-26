# HWBP 读取后端替换 — 设计方案 v2 / Codex 修订版

- 状态：**契约已统一，可进入受控实现；不是编译、A2 调用点预算或目标设备兼容性已经通过。**
- 约束来源：`D:/Neno-Ksu-GKI/docs/hwbp-read-backend-boundaries-20260916.md`，A1–A5 保留。
- 本文替换本文件此前混合了会话级与每批模型的正文。旧稿及校验清单位于 `D:/Neno-Ksu-GKI/reports/hwbp-pagewalk-audit-20260916/plan-revision/`。
- 实现者：Flash 模型；独立审计者：Codex。本轮仅修订文档，不修改驱动。

## 1. 已定范围

1. mode 0 完全保留现有行为，包括 `access_remote_vm(..., FOLL_FORCE)`、错误归一化、旧请求布局及权限检查。
2. mode 1 是显式选择、显式能力声明的受限无缺页读取模式：禁止 `access_remote_vm` / `__access_remote_vm` 及同族替代入口，不允许失败后回退 mode 0。
3. 采用**每批 mm 所有权**。不保留会话级 mm，不新增 `session->mm`，不增加 exit grace 或会话总寿命参数，不改 RENEW。
4. mode 1 首版要求非零 target_id，沿用已绑定的 target/task。target_id=0 的 legacy 行为仅由 mode 0 保留。
5. 仅扩展一次性 TARGET_BATCH_READ；snapshot stream、observer、HWBP 控制和其它操作保持不变，不把新模式暗中传入流式采样。
6. 保持 A2：新增逻辑位于已有内核入口，不新增内核可调用函数/导出/全局状态。调用点预算必须对同配置的编译产物验收，未知不能算通过。
7. 不做符号改名、kallsyms/trace/probe 可见性修改或其它独立“符号整理”。内联是代码组织约束，不是不存在调用或不可观测的证明。

## 2. 源码与产物基线

### 2.1 明确可读的源码

- 内树：`D:/Neno-Ksu-GKI/source-rebuild/miro-kernel-extracted-noaux/Xiaomi_Kernel_OpenSource-cbcc4fdcaee0f6001a1db89c998894a9ff752387`
- 内树驱动：上述目录的 `drivers/misc/hwbp/hwbp.c`、`hwbp_uapi.h`、`Kconfig`、`Makefile`。
- 镜像副本：`D:/Neno-Ksu-GKI/tools/hwbp/kernel/hwbp.c` 与同目录 `hwbp_uapi.h`。
- 当前 host：`D:/Neno-Ksu-GKI/tools/membridge/membridge_client.py`。
- 本次规划时两份 hwbp.c 同为 3057 行，SHA-256 `2F535A807E3728B1CDCC1A9F3179139832F5C3D932F0B5A64ADF7BAC493757F6`。实现前重查，不覆盖并发变化。
- stand-in Makefile 标识 6.6.30。Kconfig 中 `CONFIG_ANDROID_HWBP` 和 `CONFIG_ANDROID_HWBP_MEM_READ` 均为 bool；本任务是 built-in 源码构建，不承诺可加载模块。

### 2.2 缺失的活动 worker 输入

规划时以下路径不存在：

- `D:/Neno-Ksu-GKI/tools/membridge/membridge_protocol.h`
- `D:/Neno-Ksu-GKI/tools/membridge/v2/membridge_worker.c`

`D:/Neno-Ksu-GKI/source-rebuild/membridge-removal-worktree/` 有同名文件但属于移除路线，不能默认当作 HWBP unified backend。根目录有历史 `.work` 副本，只能作为有日期/哈希的历史协议证据，不能静默升格为活动版本。

实现阶段先从交接记录与现有构建入口确定**同一套可构建的 worker/gateway/common/header 源码集合**。确实无法找到时，完成独立的内核/host 契约测试及其可实施部分，并将 worker/gateway 集成标为 BLOCKED；不得创建空壳文件或声称端到端完成。若使用历史源码建立独立研究 fixture，必须明确命名和标记其非活动性质，不写回缺失的活动路径冒充恢复成功。

### 2.3 历史镜像证据只作独立边界

已核实的历史 kernel.work SHA-256：`BCAF9A23F816DCA796F3CDD07DB821CA75559C6C23B969AF58157625324229FC`；config SHA-256：`1B72D25269A38E68E30BD2F2A0541FB05DA1C152FBE9327C5C8F8755164F0940`。其版本串为 6.6.77-android15-8-maybe-dirty-4k，offset 0x97137c 的 `04018052` 匹配既有补丁记录。

另一条谱系的 `D:/Neno-Ksu-GKI/build/kernel-baselines/controlled-hybrid-j2-20260831/vmlinux` 与 `System.map` 不证明上述目标镜像的布局/ABI/API 行为。stand-in 编译结果也不等于该 6.6.77 镜像适用性。本任务不要求刷写或连接设备才能完成文档/host 测试；运行验证单列。

## 3. 授权与每批所有权

### 3.1 保留当前可信入口

保留 open/ioctl 的 CAP_SYS_PTRACE、target_open 的对象授权、每批 target/session/ptrace 检查、逐 item session 检查和返回前 session/target 检查。授权主体是本次 ioctl 的 current 凭证，不是 opener 身份。

优先复用**现有 `hwbp_get_process_mm()` 的绑定目标选择与安全引用逻辑**，不要删掉它再按 PID 单独查找，也不因使用新原语改成未验证的裸 task->mm。当前 helper 对 target_id 使用绑定的 target->task，并取得受保护的 mm 引用；保留该语义。

本次不换成 `mm_access()` 所有权模型，不额外引入其 exec_update_lock 时序。`ptrace_may_access()` 不调用 `mm_access()`；后者反而组合 get_task_mm 和权限检查。不能把“每批授权”写成“所有实现必然每批增 mm 引用”的逻辑定理。本任务选择每批引用，只为继承清楚的安全所有权。

### 3.2 引用账本

| 资源 | owner 与取得 | 使用期 | 释放 |
| --- | --- | --- | --- |
| target 的 task 引用 | 既有 target 管理代码 | 保持既有 ctx/target 同步 | 既有 target 清理路径 |
| helper 的临时 task 引用 | 现有获取 mm 的 helper | helper 内 | helper 既有所有成功/失败出口 |
| 批次 mm 引用 | 成功的既有 helper → 本次 ioctl 局部变量 | 整批含最后身份检查，直到不再访问它 | 统一清理出口**恰好一次 mmput**；不擅自替换为 mmput_async |
| VMA/页表观察 | 每个 item 按所选 API 契约取得外部 mmap 读锁 | VMA/解析调用期间 | 对称解锁 |
| page 引用 | follow_page 的 FOLL_GET 成功结果 | 覆盖实际内容访问 | 所有映射成功/拒绝/错误出口恰好一次 put_page |
| kmap 映射 | 接受的 page | 完整 memcpy 期间 | 对称 kunmap_local |
| staging buffers | 本批 ioctl | 验证、读取、最终校验和输出 | 既有统一释放路径 |

NULL/ERR_PTR/普通指针分别处理；不得对 ERR_PTR 执行 put，也不得漏掉返回正常 page 后拒绝页类型的释放。增加 page 引用不保证映射或内容不变。

## 4. 当前 mm、撤销与输出的精确语义

### 4.1 没有会话级 mm

每批重新授权并取得一个 mm，所有 item 仅用该批局部 mm。一个批次内不得换 mm 或换 task；另一个批次可以对同一绑定任务的当前 mm 重新授权。这与旧稿“永久绑定首次 mm”“exec 永久终止整个 session”不同，旧稿那组规则已删除。

mode 1 在批次开始和最终提交检查处，对绑定任务的当前 mm 与本批持有的 mm 做身份一致性检查。检查必须在既有 target/task 生命周期保护下进行；不得裸读会话中的悬空 task 指针。保持锁顺序，短暂身份检查结束后再进行可能睡眠的操作。

### 4.2 有效性窗口与线性化点

最终提交检查是结果可交付的逻辑生效点。它包含 session、target、当前 caller 授权及本批 mm 身份一致性。

- 若在该检查前检测到 target 不再存活或 mm 已变化：mode 1 整批 -ESTALE，丢弃 staging，不交付旧 mm 数据。
- 若检测到撤销/过期/权限拒绝：保留既有错误种类，整批失败，不输出 staging。
- 生效点之后发生的 exec/revoke/策略变化可以在线性化模型中排在本次读之后；不声称能追溯撤回已经拷出的字节，也不声称物理时间上的瞬时中断。
- 不新增退出宽限。不新增运行时 exec hook 或监听服务。
- 并发关闭不能释放本批独立拥有的 mm/page/buffer 引用；既有文件/ctx 生命周期规则和所有取消清理出口都需核对。
- copy_to_user 自身失败沿用既有 EFAULT/部分用户缓冲区可见的语义，不承诺多个用户缓冲区的原子提交。

此规则不要求冻结目标写入，也不保证跨字段/跨 item 原子快照。

## 5. mode 1 首版的保守读取集合

A4 允许更小范围。本次选择明确的保守策略，不再假装 mode 0/1 对所有映射都可互换。

### 5.1 允许集合

- 有有效已绑定 target_id；长度、范围、布局合法。
- 有覆盖地址的 VMA，且 VMA 具有 **VM_READ**。
- 已驻留的普通匿名页或普通 file-backed 页；只读但 VM_READ 的 VMA 允许读取。
- 满足当前构建架构的 VMA 数据读取许可检查，与基线的 remote read 语义一致或更严格。VM_READ 本身不代替架构权限检查或 secretmem 限制。
- 本次范围在一个 PAGE_SIZE 页内；地址无需位于页首。

### 5.2 拒绝集合

拒绝 IO/PFN/MIXED 映射、hugetlb、THP/compound、devmap/zone-device、reserved/特殊/不具普通 page 支持的映射，以及不具 VM_READ 的 VMA。对返回 page 后才能确定的拒绝类型，先正确释放引用，再返回对应错误，不能进入 kmap。

不为拒绝类型构造 PFN→任意物理地址映射，不回退到远程读同族，不用自行编写的无锁多级 walk 补可读性。不为了读取大页启用拆页路径。

### 5.3 flags 和 API

首选 built-in `follow_page()`，以 **FOLL_GET** 获取页引用。可以保留 FOLL_NOFAULT 作为明确意图，但本树 follow_page 不进入完整 GUP 的 faultin_page；不能把不 fault 的证明仅归因于该位。

mode 1 **不使用 FOLL_FORCE**，通过 VM_READ 和基线不更宽的实际权限规则限制范围；mode 0 原 FOLL_FORCE 完全不动。这是依据 A4 选择更窄集合，不影响普通只读 VM_READ VMA。

禁止 FOLL_WRITE、FOLL_PIN、FOLL_TOUCH、FOLL_SPLIT_PMD、迁移等待/重试等额外语义。确认所选构建函数分支无 fault-in、页表分配或拆页；不能套用不同版本的同名函数。

必须使用真实头文件/API，不能伪造声明访问 private static helper。无法在当前构建中满足基线等价或更窄权限时拒绝该页类并报告，不绕过检查扩大范围。

### 5.4 地址与长度

使用当前构建 PAGE_SIZE，不无条件写死 4096。ARM64 地址由驱动在 API 要求的锁环境下按基线规则归一化，然后检查有效用户地址、溢出、VMA 覆盖和页内边界。

size 为 1..256；count 为 1..128；总数据不超过 32768。结构/packed offsets/整型溢出验证沿用现有批次规则。mode 0 的跨页行为不改；mode 1 跨页为该 item 的 -EINVAL。

## 6. 返回规则：mode 0 与 mode 1 分开

| 情况 | mode 1 |
| --- | --- |
| 请求头、未知 mode 位、非法布局 | 整批拒绝；保留既有请求校验错误种类 |
| target_id 为零 | 整批 -EINVAL；mode 0 的 legacy 不受影响 |
| 无 VMA | item -ENOENT |
| 未驻留 / 缺少读取权限 / 非 normal 或特殊页 | item -EFAULT |
| THP/compound/devmap/hugetlb | item -EOPNOTSUPP |
| 页内范围违反 | item -EINVAL |
| 完整读取 | item 返回正数 size |
| 中断、取消、过期、授权拒绝、目标失效 | 整批失败，进入统一清理；按既有 errno 或 mm 身份变化的 -ESTALE |

mode 1 仅返回整 item 的成功字节数或负错误，不返回部分 item 成功。失败 item 的 staging 段保持全零，不能泄漏上一轮缓冲区。无整批错误时 completed 仍表示已处理 item 数，包括失败 item，不改成成功数量。

**mode 0 原有 `nr > 0 ? nr : -EIO` 不改。** 仅 mode 1 透传上述精确 item 错误。不能全局替换归一化而破坏旧契约。

## 7. ABI 与协议：不增加任何报文字节

### 7.1 内核 UAPI

保留 ioctl 编号、结构大小、所有字段偏移及 ABI_VERSION=2。

- `HWBP_V2_MEM_READ_MODE_ACCESS_REMOTE_VM = 0U`
- `HWBP_V2_MEM_READ_MODE_FOLLOW_PAGE = 1U`
- `HWBP_V2_MEM_READ_MODE_MASK = 0x1U`
- `hwbp_v2_mem_batch.flags` bit 0 为 mode，其余位必须为零。
- 在现有 QUERY features 预留 `HWBP_V2_FEATURE_MEM_FOLLOW_PAGE = (1ULL << 13)`：当前已检查的头文件使用 bit 0..12。施工预检必须确认两份头文件及真实构建基线无占用冲突。
- 只有实现已编入的驱动才报告该 feature；不因 host 请求而假装支持。

### 7.2 网络 v2 TARGET_BATCH_READ

保持 CMD_TARGET_BATCH_READ=0x12、现有 16 字节头和 12 字节 item：

| 偏移 | 大小 | 字节序 | 内容 |
| --- | --- | --- | --- |
| 0 | 8 | BE | target handle |
| 8 | 2 | BE | count |
| 10 | 2 | BE | 原 reserved16 改作 read flags；bit 0=mode，其余零 |
| 12 | 4 | BE | reserved32，必须零 |
| 16+12*i | 8 | BE | address |
| 24+12*i | 2 | BE | size |
| 26+12*i | 2 | BE | item reserved，必须零 |

旧请求原本就在偏移 10 发送零，不是“省略了一个字段”。mode 0 请求长度和内容完全不变；响应布局保持不变。

网络 INFO 预留 `CAP_MEM_FOLLOW_PAGE = (1U << 16)`：当前 Python 常量使用到 bit 15。真实 worker/common/gateway 头文件找到后必须校验无冲突；如占用，不能擅自换数或提交冲突常量，应报告基线冲突。

能力必须贯通 driver QUERY → worker → gateway INFO → client。只有 worker 实现与驱动 feature 同时存在才公布网络 capability。新 client 未看到 capability 就对 read_mode=1 本地报不支持，不发新模式请求，不自动降级。网络 v1 只允许 mode 0。

当前客户端的 `batch_read`、TargetContext 的 `batch_read`、`batch_read_handle` 均需传递 keyword-only `read_mode=0`。保持旧位置参数可用。stream/observer 等不新增此参数或 mode 1 承诺。

worker/gateway 必须同步请求 flags 校验、未知位处理和 passthrough；ioctl 返回验证应匹配请求的已验证 mode，而不是仍要求 batch.flags==0。不能放宽其它 reserved、长度或完整性检查。

## 8. A2 的编译验收：硬门槛，尚未证明

按边界 E 的统一口径，先编译未修改 baseline，再用相同 toolchain/config/优化参数编译 candidate。保存源 commit/dirty patch、config、工具版本、命令、object/vmlinux 哈希、符号表和反汇编。

1. 比较驱动定义的全局/导出符号与新增可调用函数；新增后端不得产生新的独立内核函数或全局状态。
2. 对 mode 0 和 mode 1 分别做从既有 batch 入口开始的控制流可达性划分，统计驱动及既有 driver helper 中的直接外部内核调用机器码位置。已有授权、锁、清理和所有错误出口都纳入。
3. mode 1 的调用点数不得大于 baseline mode 0；新接口只能替换而不能借新 helper、间接调用或符号改名藏掉增量。列出 callee 依赖变化；不新增与替换无关的调用依赖。
4. 循环运行多次不重复计算同一静态调用位置；同时另报动态每批调用量，不能将静态位置数和动态频次混用。
5. 未解析的间接调用/CFI 包装/跳转尾调用单独列出；无法证明没有新增则 A2 为 UNVERIFIED。不能缩小分析范围来获得 PASS。
6. 候选若正确但超预算：保留安全版本与明确的差异表，标为 A2 FAIL；不删授权/引用/锁，不改约束，不宣称工程完成。此时不要求模型转向未经证明的手写 walk 凑数。

本计划不承诺 `follow_page` 候选必然满足该机器码预算；是否同时满足安全和 A2 只能由产物证明。A2 未通过是实际交付阻塞项。

## 9. 测试矩阵和证据口径

### 9.1 host/ABI 自动测试

- mode 0 golden 请求字节和响应解析不变，已有测试全量回归。
- mode 1 正确 flags、capability 缺失、v1 禁用、未知 mode、未知位、长度错、reserved 非零。
- 旧 client/新 worker/新 driver 的 mode 0；新 client/旧 worker；新 worker/旧 driver。不得暗降级。
- headers sizeof/offsetof 静态检查、两份头文件与驱动镜像一致性、completed 和零填充失败区。

### 9.2 内核 fixture

- 由测试进程配合生成稳定的普通匿名页、只读 VM_READ 文件页、页内非对齐字段、页尾边界；仅在稳定数据上做 mode 0/1 字节对拍。
- PROT_NONE/不具 VM_READ 页应在 mode 1 拒绝；基线可能更宽，差异是预期，不算失败。
- 无 VMA、未触碰页、THP/compound、hugetlb、device/特殊映射、tagged 地址、信号中断。
- exec/exit、并发批次、revoke/close、过期、权限拒绝与策略变化；检查引用和缓冲区释放，不接受假成功状态。
- unavailable 的页类型/config 测试必须报 SKIP/UNVERIFIED 及理由，不把模拟值当真实运行证据。

### 9.3 无缺页/无页表分配

baseline 和候选使用独立或重置的冷页 fixture；不能让 baseline 先将候选测试地址预热。目标 minflt/majflt 或 VmPTE 前后不变都不足以单独证明目标：远程 fault 可记到 caller，分配后释放可使净值为零。

使用能归因到被测请求和目标 mm 的 fault/页表分配事件证据；同时记录 caller/target 计数、VmPTE 及观测工具自身影响。把用户输出缓冲区缺页与目标远程 fault 区分。测试插桩单独存在于 fixture/测试构建，不作为最终驱动新增采样依赖。

模式 1 不进入禁用远程读入口的验证必须是分支可达性和/或受控运行证据，不是对整个二进制 grep 字符串：mode 0 按要求仍包含旧入口。

没有运行环境就报告未验证，不以源码文本匹配或目标 maps 哈希不变充当运行成功。

## 10. 实现顺序与交付状态

1. **P0 基线冻结**：读取边界、本文及实际源码；备份待改文件；确定 build/worker 来源；编译 baseline 并保存 A2 基数。不得清理用户工作树。
2. **P1 契约和测试先行**：增加 ABI/host golden 与负向测试，记录 mode 0 基线；冻结两个 capability 位的实际占用检查。
3. **P2 内核最小变更**：既有入口内加入 mode 1，复用已有 mm/target 获取逻辑，正确释放和提交；同步两份驱动/头文件。先编译和链接，再做 A1/A2 静态核验。
4. **P3 全链路透传**：仅在找到完整同源活动 worker 源时实现其校验/能力传播及 host 参数传递；缺源部分单列 BLOCKED，不伪造路径或恢复记录。
5. **P4 验证与交回**：运行可用测试；输出有限清晰的审核包，不发布、不刷写、不连接设备。设备运行验证由后续显式任务处理。

最终状态使用 PASS / FAIL / BLOCKED / UNVERIFIED 四态。只有 A1–A5、mode 0 回归、协议兼容、完整构建与要求的运行证据均达到目标时才可称完成；可以交付有明确剩余项的可审计候选，但不能称为已通过 Codex 审计。

## 11. 给 Codex 的审核包

输出目录：`D:/Neno-Ksu-GKI/reports/hwbp-pagewalk-audit-20260916/flash-implementation/`。

必须包含 baseline manifest、修改文件列表与补丁、构建日志和返回码、测试命令与原始结果、ABI 字节布局、A2 调用点对照、引用/锁清理表、权限/页类矩阵、当前状态及未验证项。新问题以实际错误和证据描述，不伪造偏移、符号、测试通过或设备状态。

本计划及边界的事实修订清单位于 `D:/Neno-Ksu-GKI/reports/hwbp-pagewalk-audit-20260916/plan-revision/changes.md`；施工 prompt 位于 `D:/Neno-Ksu-GKI/docs/hwbp-read-backend-flash-prompt.md`。
