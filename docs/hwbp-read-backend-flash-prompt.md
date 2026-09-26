# 给 Flash 实施模型的完整任务

你负责实现，Codex 负责后续独立代码审计。请在本地仓库执行任务、写实际文件和测试，不只输出示例；但不要把未验证候选称为通过审计。遵循项目 AGENTS.md，Windows 使用 pwsh。

## 0. 先读这三个文件，不再引用旧稿作决定

1. `D:/Neno-Ksu-GKI/docs/hwbp-read-backend-boundaries-20260916.md`
2. `D:/Neno-Ksu-GKI/docs/hwbp-pagewalk-read-mode-plan-v2-20260916.md`，必须看到标题中的“Codex 修订版”。
3. `D:/Neno-Ksu-GKI/docs/hwbp-read-backend-handoff-to-codex-20260916.md`

具体字段、返回规则和并发语义以第 2 份为准；A1–A5 不可放宽。若文件已发生新的实质改动，先记录 SHA-256 和差异，不假定本 prompt 的基线仍成立。不要把旧作者答复、旧“暴露面复审”或“已经批准”当作当前设计。

先列 5 行阶段清单，然后自动执行。设计选择已定，不重复提出原则性辩论。若真实源码否证某个选择，指出函数/行号/编译错误并按下面的失败规则处理，不能自行删除硬约束。

## 1. 你的实现范围

目标：为现有 HWBP V2 批读添加显式、保守、无缺页的 mode 1，完整保留 mode 0。仅进行源码/host/受控测试构建；不连接设备、不使用 ADB、不刷写、不加载模块、不发布。

优先改动范围：

- `D:/Neno-Ksu-GKI/tools/hwbp/kernel/hwbp.c`
- `D:/Neno-Ksu-GKI/tools/hwbp/kernel/hwbp_uapi.h`
- `D:/Neno-Ksu-GKI/source-rebuild/miro-kernel-extracted-noaux/Xiaomi_Kernel_OpenSource-cbcc4fdcaee0f6001a1db89c998894a9ff752387/drivers/misc/hwbp/hwbp.c`
- 上述内树同目录的 `hwbp_uapi.h`
- `D:/Neno-Ksu-GKI/tools/membridge/membridge_client.py`
- 完整、同源并已确认构建来源的 worker/gateway/common/protocol 源码，只有确定真实路径之后才能加入修改清单。
- 新测试、测试 fixture 和审核包。

不要改无关 HWBP、observer、stream、设备随机命名或认证传输功能。不要重新设计内核的符号可见性、改名隐藏调用、修改 kallsyms/trace/probe 机制。A2 的内联限制不等于允许做这些操作。

## 2. 先冻结基线，不能盲写

- 改任何现有文件前复制到审核目录的 baseline 子目录并记录原始 SHA-256；改动先在工作副本完成。不要覆盖用户并发修改。
- 不运行 git clean、git reset --hard、批量删除或恢复整个工作树。许多实际文件可能是 untracked，git diff 不能替代按文件与备份比较。
- 确认两个驱动/头文件副本的一致性。后续同步两侧，不只改一侧。
- 本任务 Kconfig 是 bool 的 built-in 路线；不是 LKM 交付。stand-in 标识 6.6.30，不得把它的构建成功宣称为历史 6.6.77 boot 兼容。
- 先定位现成构建入口、配置和工具链，编译未改 baseline，保存命令、退出码、对象/链接产物与哈希。没有 baseline 对照就不能通过 A2。
- 规划时 `D:/Neno-Ksu-GKI/tools/membridge/membridge_protocol.h` 和 `D:/Neno-Ksu-GKI/tools/membridge/v2/membridge_worker.c` 不存在。不能凭文件名从 removal worktree 或某个 `.work` 复制回去冒充活动源；先从现有交接和构建脚本确认同源源码集合。
- 找不到完整 worker 输入时，记录确切缺失项，把全链路集成标 BLOCKED；继续内核和独立 host 契约测试，不创建 stub，也不宣称端到端完成。

## 3. 已定内核实现规则

1. mode 0 原路径、FOLL_FORCE、返回规则和请求校验不变。原 `nr > 0 ? nr : -EIO` 仅在 mode 0 保留。
2. mode 1 非零 target_id，使用已经绑定的 task；优先复用 `hwbp_get_process_mm()` 的 target 选择、权限和安全 mm 引用获取。不得用裸 task->mm 替代，不新建 session->mm，不改 mmput 为异步释放，不加会话驻留或退出宽限。
3. 每批 current 凭证授权，保留 target_open、ioctl capability、逐 item session 和返回前检查。不得以减少调用点为由删去它们。
4. 一批只持一个局部 mm 引用，统一清理且只释放一次。每个成功 page 引用和 kmap 映射都必须在成功、拒绝、错误、取消路径对称释放。
5. mode 1 以标准 API 的真实契约为依据，首选 follow_page/FOLL_GET。不要添加 out-of-line helper；后端逻辑在已有入口内，必要的结构调整只涉及既有函数。不得伪造 private static API 声明或用手写无锁 walk 补兼容性。
6. 新模式只允许 VM_READ 的已驻留普通匿名/file-backed 页，包含只读 VM_READ 页；满足当前架构与基线相同或更严格的数据访问规则。mode 1 不用 FOLL_FORCE；mode 0 的 FOLL_FORCE 不动。
7. 拒绝 IO/PFN/MIXED、secret/特殊、hugetlb、THP/compound、devmap/zone-device/reserved 等不支持映射。若需要在取得 page 后判定，拒绝前也必须正确 put_page，且不可先 kmap。API 自身的限制不能省略。
8. 不用 FOLL_WRITE/FOLL_PIN/FOLL_TOUCH/FOLL_SPLIT_PMD，不 fault-in、不拆页、不等待迁移来扩大可读范围、不回退到 access_remote_vm 同族。FOLL_NOFAULT 不作为无缺页的唯一证明。
9. tagged 地址在驱动侧按所选构建基线 API 的锁要求归一化；检查用户范围、整型溢出、VMA 覆盖和单页边界。页内偏移地址合法，不要要求页首对齐；PAGE_SIZE 来自构建，不盲写 4096。
10. 成功返回 size；无 VMA 的 item 为 -ENOENT；未驻留/权限或普通页条件不满足为 -EFAULT；明确大页/devmap/hugetlb 为 -EOPNOTSUPP；mode 1 跨页为 -EINVAL。按设计区分整批错误，不将所有负值压为 -EIO。
11. staging 必须零初始化，失败 item 不能泄漏旧数据；无整批失败时 completed 是处理数量而非成功数量。
12. 在批次入口和最终提交检查确认绑定任务的当前 mm 与本批 mm 一致；检查时保障 task/target 生命周期，不随意改变锁顺序。检查前已检测到 exec/exit/mm 变化则 mode 1 整批 -ESTALE，丢弃 staging。
13. 最终授权/身份检查是逻辑提交点；之后发生的事件不追溯撤回数据，不宣称物理“立即中断”或多个用户缓冲区原子提交。copy_to_user 失败按原行为处理。

## 4. ABI/协议规则已经选定，不要重新加字段长度

内核：原 ioctl 和 struct size/offset/ABI_VERSION=2 不变；batch.flags 的 bit 0 为 mode，mask=0x1，未知位拒绝。预留 QUERY feature `HWBP_V2_FEATURE_MEM_FOLLOW_PAGE = 1ULL << 13`，先核验当前真实头文件没有占用。

网络 v2：原 CMD_TARGET_BATCH_READ=0x12 不变。16 字节请求头是 `!QHHI`：handle、count、read_flags、reserved32。**只复用原偏移 10 的 BE16 保留字段**，bit 0 为 mode，其余为零。偏移 12 的 BE32 和每项 reserved 仍必须零。item 是原 `!QHH`，12 字节；响应布局不变。

预留网络 `CAP_MEM_FOLLOW_PAGE = 1U << 16`，在完整 worker/gateway/common 头文件找到后确认未占用。占用冲突是基线问题，不允许自己偷偷换值。

能力必须贯通 driver QUERY、worker、gateway INFO、client。驱动不支持或 worker 未实现时不得公布能力。客户端未看到能力就对 mode 1 本地报不支持；v1 不允许 mode 1；都不能自动降级。mode 0 老请求字节不变。

把 keyword-only `read_mode=0` 贯通 client.batch_read、TargetContext.batch_read、batch_read_handle；原位置参数保持兼容。不要改 stream/observer 参数。

同步修改 worker/gateway 请求校验和 ioctl 返回校验：返回 flags 应匹配已验证的请求 mode，不能继续要求 batch.flags==0；其它 reserved/长度/完整性检查不放宽。

## 5. A2 是必须提交证据的硬门槛

- 同一 baseline 源、config、toolchain 和优化参数比较对象/最终产物。
- 不新增驱动导出、全局状态、独立后端函数或编译器生成的新增可调用后端实体；检查符号表，不只看 C 源码。
- 从既有 batch 入口区分 mode 0/1 可达路径，将已有 driver helper 内的外部内核调用也计入，统计机器码调用位置；循环同一位置只计一次。保留授权、锁、错误出口和释放路径在统计内。
- mode 1 调用点不得多于 baseline；不能用新 helper、间接调用、尾调用、改名或缩小统计范围藏增量。未知边单列并标 UNVERIFIED。
- A2 失败时保留正确的候选代码及对照表，交回 FAIL。不得为了达标删检查、漏引用、修改探针机制或放宽约束。不要在无证据的手写 walk 上无限试错。

## 6. 测试先行与实际验证

至少提供自动测试：

- mode 0 golden 请求/响应字节、现有回归；旧 client/新服务、缺 capability、旧驱动、新 worker 组合。
- mode 1 两个不同错误 ENOENT/EFAULT，未知 mode/flags、保留位、长度、count/size、overflow、packed offsets、completed 和失败区零填充。
- 结构 sizeof/offsetof；两份内核头/驱动一致性。
- 稳定普通匿名页、稳定只读文件页、页内非对齐、页尾边界；热页只在双方支持集合上逐字节对拍。
- 未触碰页和不存在 VMA 分开；新旧模式用独立/重置 fixture，不先用 mode 0 预热候选冷页。
- PROT_NONE、特殊映射、THP/hugetlb、tagged 地址；不能构造的测试注明 SKIP/UNVERIFIED。
- exec/exit/revoke/close/过期/权限拒绝/信号及并发批次，核对引用、锁和输出生效点。

无缺页和无页表分配必须用可归因到请求/目标 mm 的事件证据，并记录观测器干扰。目标 minflt/majflt 和 VmPTE 不变不能单独作证明。没有内核运行环境时，静态/模型测试与实际运行项分别报告，不生成假日志。

不把源码字符串匹配、dmesg 暂时无报错或 maps 哈希不变等同于并发与无缺页通过。禁止凭这类弱条件签字。

## 7. 执行顺序和结束条件

P0 基线冻结与构建/源码确认 → P1 ABI/host 测试 → P2 内核实现与编译/链接/A1-A2 核验 → P3 有真源码才集成 worker/gateway → P4 可用运行测试和交接。

完成一个阶段给简短事实摘要后继续，不反复问是否开始。某项缺真实输入或环境时精确标注 BLOCKED/UNVERIFIED，继续不依赖该项的工作。不反复安装工具或恢复无关项目来扩大任务范围。

输出目录：`D:/Neno-Ksu-GKI/reports/hwbp-pagewalk-audit-20260916/flash-implementation/`。

必须交付：

1. `baseline-manifest.json`：源码、原文件哈希、构建输入及所有修改前备份。
2. `changed-files.md` 与可复核 `changes.patch`：包括 untracked 文件，不能只有 git diff 的部分内容。
3. `build/`、`tests/`：命令、返回码、原始日志、实际结果。PASS/FAIL/SKIP 不混用。
4. `abi-contract.md`：两个 capability 值、报文字节、sizeof/offsetof、旧版本矩阵。
5. `callsite-audit.md`：A2 范围、计数、callee 依赖变化、间接边与对应产物哈希。
6. `ownership-and-locks.md`：成功/失败/中断/关闭各路径引用与锁的收支。
7. `status-matrix.md`：A1–A5、mode 0 回归、host/worker、构建、运行及目标 6.6.77 适用性分别标 PASS/FAIL/BLOCKED/UNVERIFIED。
8. `HANDOFF.md`：让 Codex 直接审计的修改摘要、重跑命令、关键风险和未完成项。

最终聊天只汇报真实结果和这些文件的绝对路径。不要声称“已通过 Codex 审计”；完成实现后停止，等待用户把审核包交给 Codex。
