# HWBP 页表遍历读取模式 — 设计方案

- 日期: 2026-09-14
- 目标: Redmi K80 Pro (`miro`), Android 16/API 36, kernel 6.6.77 GKI 自编译树
- 范围: `drivers/misc/hwbp/hwbp.c` 的读取原语替换, 及其 UAPI / 协议 / host 侧配套改动

---

## 1. 目标

把"读取目标进程内存"的原语从 `access_remote_vm()` 换成页表级读取, 消除以下五条可观测痕迹:

1. 对 `access_remote_vm` / `__access_remote_vm` 的调用(可被 kprobe 按符号名挂载)
2. 目标 `mm_struct` 的 `mm_users` / `mm_count` 变化
3. `get_task_mm()` / `ptrace_may_access()` 调用
4. 目标进程的 `minflt` / `pgmajfault`(不退化成缺页)
5. `kthread_use_mm()` 借用窗口及其调度风险

不改动 host 侧协议语义(`BATCH_READ` 请求/响应布局保持), 不引入写入能力, 不动 session gate / target 绑定 / 租赁语义。

---

## 2. 现状

### 2.1 当前读路径

| 层 | 位置 | 行为 |
| --- | --- | --- |
| 驱动 | `drivers/misc/hwbp/hwbp.c:2767` `hwbp_v2_mem_batch_read()` | 校验 → 取 mm → 逐 item `access_remote_vm(mm, addr, buf, size, FOLL_FORCE)`(`:2822`) |
| 取 mm | `hwbp.c:2683` `hwbp_get_process_mm()` | `find_get_task_by_vpid` → `task_tgid_nr==pid` → `ptrace_may_access(PTRACE_MODE_ATTACH_REALCREDS)` → `get_task_mm()` |
| UAPI | `tools/hwbp/kernel/hwbp_uapi.h:453` `struct hwbp_v2_mem_batch`; `:517` `HWBP_V2_MEM_BATCH_READ = _IOWR('H', 0x24, ...)` | `items_ptr` / `data_ptr` / `status_ptr` / `data_capacity` / `completed` |
| 上限 | `hwbp_uapi.h:24-27` | `BATCH_MAX=128`, `ITEM_MAX=256`, `BATCH_DATA_MAX=128*256=32768` |
| 协议 | `tools/membridge/membridge_protocol.h`, `membridge_client.py:33-34` | `MAX_BATCH=128`, `MAX_READ_SIZE=256`, payload ≤ 64 KiB |

### 2.2 两个驱动副本已分叉

| 副本 | 行数 | 用途 |
| --- | --- | --- |
| `source-rebuild/miro-kernel-extracted-noaux/.../drivers/misc/hwbp/hwbp.c` | 2809 | 内树实编版本 |
| `tools/hwbp/kernel/hwbp.c` | 3057 | 仓库工作副本 |

本文行号以**内树副本**为准。补丁生成前需先确定 canonical 并同步两侧。

### 2.3 KMI 导出面(实测)

来源: `payload/Module.symvers`(16676 条) + `source-rebuild/stable-kallsyms-20260906.txt`

| 符号 | kallsyms | Module.symvers | 可用于 LKM |
| --- | --- | --- | --- |
| `follow_pte` | `T` `0xffffffc0803303d4` | `EXPORT_SYMBOL_GPL` | 是 |
| `follow_pfn` | `T` `0xffffffc0803304a4` | `EXPORT_SYMBOL` | 是 |
| `vm_normal_page` | `T` `0xffffffc080326418` | `EXPORT_SYMBOL_GPL` | 是 |
| `mm_access` | — | `EXPORT_SYMBOL_GPL` | 是 |
| `get_pid_task` / `find_task_by_vpid` / `find_vpid` / `pid_task` | — | `EXPORT_SYMBOL(_GPL)` | 是 |
| `copy_from_user_nofault` | `T` `0xffffffc0802d8868` | `EXPORT_SYMBOL_GPL` | 是 |
| `kmap_local_page` / `kunmap_local` | 不在 kallsyms | — | 头文件 static inline |
| **`follow_page`** | `T` `0xffffffc080320478` | **未导出** | **否, 必须内树** |
| **`find_get_task_by_vpid`** | `T` `0xffffffc0800d9bd4` | **未导出** | **否, 必须内树** |
| `access_remote_vm` / `__access_remote_vm` | `T` `0xffffffc080330bb8` / `0xffffffc080330858` | 未导出(现状经 `_copy_to_user` 内联路径) | — |
| `walk_page_range` | `T` `0xffffffc080341a20` | `EXPORT_SYMBOL_GPL` | 是, 但不适用(§3.4) |

这张表决定了可选的实现只有两条。

---

## 3. 路线 A — `follow_pte()` 系(可作为 LKM)

### 3.1 形态

`follow_pte()` 是内核导出的 PTE 级解析器, 内部完成 PGD→P4D→PUD→PMD 的各级检查与 `pte_offset_map_lock`。用它意味着不自写 walk, 4 KiB 路径由内核维护, 本路线因此可以做成可加载模块, 不必改 boot。预期签名(6.6 系列):

```c
int follow_pte(struct vm_area_struct *vma, unsigned long address,
               pte_t **ptepp, spinlock_t **ptlp);
```

成功时同时返回 PTE 映射与页表锁(调用方负责 `pte_unmap_unlock()`), 失败时不持有任何锁。上游在 6.5 附近有过一次签名调整(去掉 vma 参数 / 改用 `ptl` 返回变体), 若本树为调整后的形态, 适配量为一行。

### 3.2 实现

```c
static int hwbp_mem_read_pagewalk(pid_t pid, unsigned long addr,
                                  void *kbuf, size_t size)
{
	struct task_struct *task;
	struct mm_struct *mm;
	struct vm_area_struct *vma;
	struct page *page = NULL;
	pte_t *ptep = NULL;
	pte_t pte;
	spinlock_t *ptl = NULL;
	void *va;
	int ret = 0;

	if (!IS_ALIGNED(addr, PAGE_SIZE) || size > PAGE_SIZE ||
	    (addr & ~PAGE_MASK) + size > PAGE_SIZE)
		return -EINVAL;

	rcu_read_lock();
	task = find_task_by_vpid(pid);
	if (task)
		get_task_struct(task);
	rcu_read_unlock();
	if (!task)
		return -ESRCH;
	if (!thread_group_leader(task) || task_tgid_nr(task) != pid) {
		ret = -EINVAL;
		goto out_task;
	}

	/* 不取 mm_users: 页表由 mmap_lock 保护, mm 身份由会话 + starttime 绑定保证 */
	mm = task->mm;
	if (!mm) {
		ret = -EINVAL;
		goto out_task;
	}

	if (mmap_read_lock_killable(mm)) {
		ret = -EINTR;
		goto out_task;
	}

	vma = find_vma(mm, addr);
	if (!vma || vma->vm_start > addr) {
		ret = -ENOENT;
		goto out_unlock;
	}
	if (vma->vm_flags & (VM_PFNMAP | VM_IO)) {
		ret = -EFAULT;
		goto out_unlock;
	}
	/* 大页在 PTE 级不可见, 显式拒绝而不是静默返回半页数据 */
	if (is_vm_hugetlb_page(vma)) {
		ret = -EOPNOTSUPP;
		goto out_unlock;
	}
	{
		pgd_t *pgd = pgd_offset(mm, addr);
		p4d_t *p4d = p4d_offset(pgd, addr);
		pud_t *pud = pud_offset(p4d, addr);
		pmd_t *pmd = pmd_offset(pud, addr);

		if (pmd_none(*pmd) || pmd_bad(*pmd)) {
			ret = -EFAULT;                 /* 冷地址: 不分配 pmd */
			goto out_unlock;
		}
		if (pmd_trans_huge(*pmd) || pmd_devmap(*pmd)) {
			ret = -EOPNOTSUPP;
			goto out_unlock;
		}
	}

	ret = follow_pte(vma, addr, &ptep, &ptl);
	if (ret)
		goto out_unlock;                        /* -ENOENT / -EFAULT 原样透传 */

	pte = ptep_get(ptep);
	if (!pte_present(pte) || pte_special(pte)) {
		ret = -EFAULT;
		goto out_pte;
	}
	page = vm_normal_page(vma, addr, pte);
	if (!page) {
		ret = -EFAULT;
		goto out_pte;
	}

	get_page(page);
	pte_unmap_unlock(ptep, ptl);
	ptep = NULL;
	ptl = NULL;
	mmap_read_unlock(mm);

	va = kmap_local_page(page);
	memcpy(kbuf, va + (addr & ~PAGE_MASK), size);
	kunmap_local(va);
	put_page(page);
	put_task_struct(task);
	return (int)size;

out_pte:
	pte_unmap_unlock(ptep, ptl);
out_unlock:
	mmap_read_unlock(mm);
out_task:
	put_task_struct(task);
	return ret;
}
```

### 3.3 本路线的四个风险与处置

**R1 — `follow_pte()` 可能为冷地址分配 pmd。** 该函数在 `pmd_none()` 时会走 `pmd_alloc()`, 使目标进程的页表凭空多出一页, 而这可以被 `/proc/pid/smaps_rollup` 的 `VmPTE` 对比抓到。处置: §3.2 在调用前先做只读的 `pmd_none()` / `pmd_bad()` 预检并直接返回 `-EFAULT`。若预检通过而 `follow_pte` 仍分配了 pmd(理论上不会, 但需实测确认), 备选是把本路线限定为"只读已知热区", 由 host 侧保证采样点已驻留。

**R2 — `follow_pte()` 的签名与锁契约随内核版本变动。** 见 §3.1。以树内 `mm/memory.c` 与 `include/linux/mm.h` 的实际声明为准。

**R3 — 只持 `mmap_lock` 读锁、不持 `mm_users`, 直接解引用 `task->mm`。** 目标进程 `execve` 会换 mm, `exit_mmap` 会拆页表。`mmap_lock` 读锁能保证 walk 期间页表结构不被改, 但**不保证 `task->mm` 这个指针本身的生命周期**。处置: 若实测存在窗口, 改用 `mm_access()`(KMI 可用, 且不增加 `mm_users`), 或退化为 `mmget_not_zero()` + `mmput_async()` 接受计数变化的代价。这是本路线唯一的正确性悬点。

**R4 — THP / devmap / hugetlb 全部显式拒绝。** `-EOPNOTSUPP` 由 host 侧在建立 target 时避开(读 `/proc/pid/smaps` 的 `AnonHugePages` / `KernelPageSize` 标记不可用采样点)。这个取舍是刻意的: 支持大页需要自己判 `pmd_trans_huge` 后的 PFN 偏移映射, 收益小、风险高。

### 3.4 不适用的变体

`walk_page_range()` 虽然已导出, 但不适用于本用途: `mm_walk_ops` 回调签名不提供 `spinlock_t *`, 无法在其中安全执行 `get_page()` / `kmap_local_page()`; 且它对 `pte_hole`(无 VMA 覆盖区间)的语义与"拒绝"需求相反。它适合做只读审计工具, 不适合做读原语。

---

## 4. 路线 B — 内树 `follow_page()` GUP 解析器

### 4.1 形态

`follow_page()` 就是内核 GUP 的解析器, 原生覆盖 THP / devmap / hugetlb / `pte_special` 判定。该符号未导出, 因此本路线要求驱动编进内核树 —— 本项目自编 boot, 这是既有流程。

关键在 flags 组合:

| flag | 作用 | 去掉后的后果 |
| --- | --- | --- |
| `FOLL_GET` | 取页引用 | 离开 `mmap_lock` 后无法安全访问 |
| `FOLL_NOFAULT` | 禁止 fault-in | 冷地址会走 `handle_mm_fault`, 在目标留下 minflt 并把页读进来 |
| `FOLL_FORCE` | 允许读只读 VMA | 与基线行为不一致(基线带 `FOLL_FORCE`) |

不用 `FOLL_WRITE`: 本原语无写语义。

### 4.2 实现

```c
static int hwbp_mem_read_followpage(pid_t pid, unsigned long addr,
                                    void *kbuf, size_t size)
{
	struct task_struct *task;
	struct mm_struct *mm;
	struct vm_area_struct *vma;
	struct page *page;
	void *va;
	int ret = 0;

	if (!IS_ALIGNED(addr, PAGE_SIZE) || size > PAGE_SIZE ||
	    (addr & ~PAGE_MASK) + size > PAGE_SIZE)
		return -EINVAL;

	rcu_read_lock();
	task = find_task_by_vpid(pid);
	if (task)
		get_task_struct(task);
	rcu_read_unlock();
	if (!task)
		return -ESRCH;
	if (!thread_group_leader(task) || task_tgid_nr(task) != pid) {
		ret = -EINVAL;
		goto out_task;
	}

	mm = task->mm;
	if (!mm) {
		ret = -EINVAL;
		goto out_task;
	}

	if (mmap_read_lock_killable(mm)) {
		ret = -EINTR;
		goto out_task;
	}

	vma = find_vma(mm, addr);
	if (!vma || vma->vm_start > addr) {
		ret = -ENOENT;
		goto out_unlock;
	}
	if (vma->vm_flags & (VM_PFNMAP | VM_IO)) {
		ret = -EFAULT;
		goto out_unlock;
	}

	page = follow_page(vma, addr, FOLL_GET | FOLL_NOFAULT | FOLL_FORCE);
	if (!page) {
		ret = -EFAULT;                  /* 未驻留: 不 fault, 明确失败 */
		goto out_unlock;
	}
	if (IS_ERR(page)) {
		/* -EEXIST: VM_PFNMAP 类映射, 无 struct page */
		ret = (PTR_ERR(page) == -EEXIST) ? -EFAULT : (int)PTR_ERR(page);
		goto out_unlock;
	}
	if (PageReserved(page) || is_zone_device_page(page)) {
		put_page(page);                 /* 非 normal 页: 不进 kmap */
		ret = -EFAULT;
		goto out_unlock;
	}

	mmap_read_unlock(mm);

	va = kmap_local_page(page);
	memcpy(kbuf, va + (addr & ~PAGE_MASK), size);
	kunmap_local(va);
	put_page(page);
	put_task_struct(task);
	return (int)size;

out_unlock:
	mmap_read_unlock(mm);
out_task:
	put_task_struct(task);
	return ret;
}
```

### 4.3 本路线的三个风险与处置

**R5 — `FOLL_GET | FOLL_NOFAULT | FOLL_FORCE` 的组合校验。** `check_vma_flags()` 与 `follow_page_mask()` 对 flag 组合有 `WARN_ON` / `VM_BUG_ON` 级别的断言, 尤其 `FOLL_FORCE` 与 `FOLL_NOFAULT` 同时出现是否被接受需要以本树源码为准。若被拒绝, 处置是去掉 `FOLL_FORCE` 并接受"只读 VMA 返回 `-EFAULT`", 或改用 `pagewalk` 路线读只读页(路线 A 的 `pte_present` 判定天然允许只读页)。

**R6 — 大页返回值语义。** `follow_page()` 命中 THP 时返回的是 head page(或按 `FOLL_SPLIT_PMD` 语义返回 tail), 而 `kmap_local_page(page) + offset` 的偏移计算按 4 KiB 页假定。处置: 在 `follow_page` 之前先用 §3.2 同一段 `pmd_trans_huge` / `pmd_devmap` 预检拒绝大页, 把返回值语义问题挡在门外。

**R7 — 与 R3 同源。** 本路线同样不持 `mm_users`, 同样依赖 `mmap_lock` + 会话绑定。处置同 R3。

### 4.4 两路线对照

| 维度 | A: `follow_pte` | B: `follow_page` |
| --- | --- | --- |
| 部署形态 | 可作为 LKM | 必须内树 |
| walk 责任 | 内核(PTE 级) | 内核(GUP 解析器) |
| pmd 分配 | 需前置预检拦截(R1) | 不发生(`FOLL_NOFAULT`) |
| THP / devmap | 自行前置拒绝(R4) | 原生判定, 但需前置拒绝以固定返回值语义(R6) |
| 特殊页判定 | `pte_special` + `vm_normal_page` | `-EEXIST` + `PageReserved`/`is_zone_device_page` |
| 锁契约 | `follow_pte` 返回持有 `ptl` | 无页表锁外泄 |
| flag 组合风险 | 无 | `FOLL_FORCE`+`FOLL_NOFAULT` 需确认(R5) |
| 只读 VMA | 可读(PTE present 即可) | 依赖 `FOLL_FORCE` 被接受 |
| 主要悬点 | R1 pmd 分配 / R3 mm 生命周期 | R5 flag 校验 / R6 返回值语义 / R3 |

两条路线落在同一个函数位置、共用同一套 mm 生命周期处理, 建议**同时实现、以差分对拍决定主线**, 而不是先选一条。

---

## 5. 共用设计约定

### 5.1 不变量

| # | 不变量 |
| --- | --- |
| I1 | 对 present 且 normal 的页, 返回字节数与数据与基线 `access_remote_vm(mm, addr, buf, size, FOLL_FORCE)` 逐字节相同 |
| I2 | 未映射 / 未驻留地址返回 `-EFAULT`, 不重试, 不进入任何 fault 路径 |
| I3 | 目标 `mm->mm_users` / `mm_count` / `task_struct` refcount 在整批读取前后不变 |
| I4 | 不为冷地址分配页表中间层; 不设置 A/D 位; 不 `set_page_dirty` |
| I5 | 新代码的调用表中不出现 `access_remote_vm` / `__access_remote_vm` / `get_task_mm` / `ptrace_may_access` / `kthread_use_mm` |
| I6 | 全程只持 `mmap_lock` 读锁 + 页表自旋锁 |
| I7 | `pte_special` / `VM_PFNMAP` / `VM_IO` / zone device 页一律 `-EFAULT`, 不进 `kmap` |
| I8 | `read_mode == 0` 时逐字节走原路径(旧 host 行为不变) |

### 5.2 错误码语义

| 情况 | 返回 |
| --- | --- |
| 成功读满 `size` | `size` |
| 无 VMA 覆盖 | `-ENOENT` |
| 有 VMA 但 PTE 非 present | `-EFAULT` |
| `pte_special` / 非 normal page | `-EFAULT` |
| 大页(THP / devmap / hugetlb) | `-EOPNOTSUPP` |
| 地址非页内对齐或跨页 | `-EINVAL` |
| 锁获取被信号中断 | `-EINTR` |

`-ENOENT` 与 `-EFAULT` 的区分是刻意的: 前者是"地址压根不在任何映射里"(契约层信号), 后者是"映射在但这一页当前不可读"(本轮采样无效)。host 侧按此区分处置, 不重试。

### 5.3 调用约束

1. 单 item 必须页内且不跨页: `(addr & ~PAGE_MASK) + size <= PAGE_SIZE`。
2. 大页区间由 host 侧避开(读 `/proc/pid/smaps` 标记), 而非驱动每次判定。
3. host 收到 `-EFAULT` 视为该采样点本轮无效, 不重试; 连续 N 轮失败才触发契约校验(沿用现有 fail-closed 语义)。

---

## 6. 改动清单

| # | 文件 | 改动 |
| --- | --- | --- |
| 1 | `tools/hwbp/kernel/hwbp_uapi.h`(及内树副本) | 新增 `HWBP_V2_MEM_READ_MODE_ACCESS_REMOTE_VM 0U` / `_PAGEWALK 1U` / `_FOLLOW_PAGE 2U` / `_F_MODE_MASK 0x3U`; `struct hwbp_v2_mem_batch.flags` 语义从 "must be zero" 改为携带 mode 低 2 位 |
| 2 | `drivers/misc/hwbp/hwbp.c` | 新增 `hwbp_mem_read_pagewalk()` 与 `hwbp_mem_read_followpage()`; `hwbp_v2_mem_batch_read()` 的 item 循环按 mode 分派 |
| 3 | 同上 | `hwbp_validate_mem_items()` 增加 mode 相关校验(对齐 / 不跨页 / size ≤ `ITEM_MAX`) |
| 4 | 同上 | mode ≠ 0 时不再调用 `hwbp_get_process_mm()`, 改走本方案的 task/mm 获取路径 |
| 5 | `tools/membridge/membridge_protocol.h` | v2 batch 请求新增 1 字节 `read_mode`(保留位, 旧 host 不发则默认 0) |
| 6 | `tools/membridge/v2/membridge_worker.c` | `unified_batch_read()` 透传 `read_mode`, 其它零改动 |
| 7 | `tools/membridge/membridge_client.py` | `batch_read(..., read_mode=0)` 可选参数, 常量表不动 |
| 8 | 新增 `tools/hwbp/hwbp_pagewalk_difftest.c` | 设备侧差分对拍: 同批地址分别以 mode 0/1/2 读取, 逐字节比对 `status` 与 `data`, 并对比读前后 `/proc/<pid>/smaps_rollup` 的 `VmPTE` 与 `/proc/<pid>/stat` 的 minflt/majflt |
