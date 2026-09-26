# SUSFS v2.2 vs v2.3 蜂窝数据回归审计（K80 Pro / miro）

- 审计日期：2026-09-18
- 审计对象：`boot-sukisu-gki-susfs-full-membridge-hwbp-foll-force-sucompat-off-20260905.img`（蜂窝数据失败）与 `boot-stable-susfs-v22-membridge-hwbp-foll-force-20260906.img`（设备验证可用）
- 证据目录：`source-rebuild/audit-v22-vs-v23-20260918/`（原始 diff、脚本、镜像字符串集合、内嵌 config）
- 结论口径：本报告区分「已确证」「推断」「不可判定」；凡未在磁盘上取到证据的一律标 UNKNOWN。

---

## 1. 结论摘要

1. **两枚镜像的 SUSFS 内核侧确实换代了**：v22 镜像带 v2.2 代挂载/重定向实现（`susfs_hide_sus_mnts_for_non_su_procs: %d` 裸布尔、`susfs_open_redirect_spoof_show_map_vma`），v23 镜像带 v2.3 代实现（`susfs_is_hide_sus_mnts_for_non_su_procs_enabled` 静态键、`susfs_show_vfsmnt`/`susfs_show_mountinfo`/`susfs_show_vfsstat`、`susfs_get_current_sid`/`susfs_is_current_{init,zygote,zygote_next}_domain`/`susfs_is_sid_equal`、`susfs_open_redirect_spoof_show_map_vma_srcu`）。证据：`strings-only-v22.txt` / `strings-only-v23.txt`（SUSFS 专项字符串差集）。
2. **但工作区里那棵「v2.2 集成树」不是 v22 镜像的源码**：`candidate-gki` 的 24 个 hook 文件与 v2.3 树逐字节相同、其 50 号补丁 sha256 等于上游 `869aa62` 之后的版本、`fs/susfs.c` 等于上游 `eba2a88`（v2.3.0）版本，只有 `include/linux/susfs.h` 还写着 `"v2.2.0"`；同时它的 KernelSU 侧仍是 `e13f390` 之前的旧 API（会与更新后的 `fs/open.c`/`fs/stat.c` 调用签名不匹配）。⇒ **树级比对不能用来判定 v2.2/v2.3 差异**，v2.2 侧的可靠证据只有 v22 镜像本身的二进制与上游 `e7b2852` 标签。证据：`perfile/SUMMARY.txt`、`UPSTREAM-COMMIT-MAP.md`、`strings-v22-ksu.txt`。
3. **两枚镜像的差异共三类**：(A) KernelSU/SukiSU-Ultra 内核侧整代修订（`g88d619ed`/v4.1.3-40895 → `SukiSU-Ultra-unknown`/v4.2.0-40901）；(B) SUSFS 内核 hook 代际（上游 `869aa62`、`24beaeb`、`f836cf2`、`e13f390`、`00676ab` 等非 root 路径改动）；(C) 四个构建配置键（`TRIM_UNUSED_KSYMS`、`UNUSED_KSYMS_WHITELIST`、`MODULE_SIG_PROTECT`、`RFKILL`）及 `modules.bzl` 改动。三者**同时变化**，单次刷机观测无法区分，这是本项目此前把因果归给「SUSFS v2.3.0」的方法论缺陷。
4. 配置类差异（B 组之外）经与**原厂配置**对照后大幅降权：`TRIM_UNUSED_KSYMS=y` + `UNUSED_KSYMS_WHITELIST="abi_symbollist.raw"` + `MODULE_SIG_PROTECT=y` 正是**小米原厂内核的配置**（`source-rebuild/package-7.10-3.0.303-571DE/package-boot.config`）；相对原厂，失败候选唯一偏离是 `CONFIG_RFKILL=y`（原厂与 v22 均为 `m`），而厂商 `modules.dep` 中没有任何数据链路模块依赖 rfkill（`vendor_dlkm_a_extracted/lib/modules/modules.dep` 中 rfkill 命中 0 次）。
4. 蜂窝失败本身的设备侧证据仍指向**厂商 RIL/调制解调器侧拒呼**（`SETUP_DATA_CALL` → `OEM_DCFAILCAUSE_4(0x1004)`、`cid=-1`、`ifname=` 空、`mAttachedDataNetwork=null`），且失败 boot 的 45 个厂商模块全部正常加载（含 `rmnet_core/ipam/gsm/qmi_helpers`），所以「模块没加载」这一常见解释在同一份日志里被排除。
5. 关键观测缺口：**失败 boot 的内核日志窗口只覆盖 07:04:28–07:05:20**，而数据呼叫失败发生在 **07:01:17**；刷机前那份“基线”日志 `device-check-20260905.log` **整份无效**（每一节都是 `adb help` 输出）。因此“开机阶段 SELinux/hook 是否异常”目前**没有可判定证据**，这决定了下一步必须补采开机全量 dmesg。

---

## 2. 取证链（两枚镜像到底是什么）

| 项 | 工作镜像（v22 稳定基线） | 失败候选（sucompat-off） |
| --- | --- | --- |
| 文件 | `build/boot-images/candidates/boot-stable-susfs-v22-membridge-hwbp-foll-force-20260906.img` | `build/boot-images/candidates/boot-sukisu-gki-susfs-full-membridge-hwbp-foll-force-sucompat-off-20260905.img` |
| 镜像 SHA-256 | `9cf9bfb020e8c2a121676f99cfeeab205bfd44822649ec7173d4684ae562d6ae`（100,663,296 B） | `2e8b3e382d548e42f502d44e9a4140e20be80f96b7ea3f4275d97e670a6c3ff8`（67,108,864 B） |
| 组成 | 设备当前 `boot_a`（`f8ff4af5…`）+ 4 字节 `FOLL_FORCE` 二进制补丁（`mov w4, wzr` → `mov w4, #0x8`） | Kleaf 全新构建 `//common:kernel_aarch64_dist`，`defconfig_fragment=//common:susfs_full_defconfig` + `trim` |
| 内核 payload | `…20260906.kernel.work`（36,588,032 B） | `…sucompat-off-20260905.img.kernel.work`（36,653,568 B） |
| 二进制内 SUSFS 版本串 | `susfs is initialized! version: v2.2.0` | `susfs is initialized! version: v2.3.0` |
| 二进制内 SukiSU 修订 | 含 `g88d619ed`；构建记录 `-- SukiSU-Ultra version: 40895 [v4.1.3-93b56005@HEAD]`（`metadata/image-modules.log` L8） | 含 `SukiSU-Ultra-unknown`；构建记录 `-- SukiSU-Ultra version: 40901 [v4.2.0-SukiSU-Ultra-unknown@unknown]`（`source-rebuild/build-susfs-stage0-core-retry2-20260906.log` L196） |
| 内嵌 IKCONFIG（实测） | SHA-256 `1b72d25269a38e68e30bd2f2a0541fb05da1c152fbe9327c5c8f8755164f0940` = `metadata/device-boot-6.6.77.config` | SHA-256 `f2f5cecc55b0d92b96a3b254354a16165418f13466811a0986fb8f71bbe2cd0e` = 同名 `.config` 侧车文件 |
| GKI 基线 | `8d05d8f2439f6a6659b324db458b27fb2f53bb50`（`metadata/build-fingerprint.txt` L4/L5） | 同左（`build/manifests/susfs-full-…-20260906.json` L49） |
| SUSFS 来源 | 保留的 v2.2 输入：`susfs-recovery-20260720/kernel_patches`（WSL 树 `source-rebuild/candidate-gki`） | `susfs commit 937215cb3a1b1f333d764c366c7a49972fa8e7a0`（manifest L51）、树 `candidate-gki-susfs-full-20260906` |
| 设备行为 | 数据正常：回滚后 `rmnet_data2` `10.84.33.16/27` + `default via 10.84.33.17`（`post-rollback-baseline-check-20260905.log` L7–13） | 数据失败：`OEM_DCFAILCAUSE_4(0x1004)`、`cid=-1`、`linkStatus=0`、`ifname=`（`device-check-20260905-rerun.log` L215 起） |

**内嵌 config 与侧车 config 哈希逐位一致**（本次实测）：两枚镜像的“实际构建配置”就是被审计的两份 config，排除了“侧车配置与真实构建不符”的怀疑。

---

## 3. 方法

1. 产物清点：`build/boot-images/candidates/`、`build/configs/`、`build/manifests/`、`source-rebuild/*`。
2. 设备记录取证：`device-check-20260905-rerun.log`（失败 boot 全量诊断）、`device-check-20260905.log`（刷机前“基线”）、`post-rollback-baseline-check-20260905.log`（回滚后）、`issue-cellular-data-sucompat-off-20260905.md`。
3. 源码级三方比对（WSL，只读）：集成树 `candidate-gki`（v2.2）↔ `candidate-gki-susfs-full-20260906`（v2.3），逐文件 SHA-256 + `diff -u`；上游 clone `external-artifacts/susfs4ksu-upstream-audit-20260918`（分支 `gki-android15-6.6`，`e7b2852`=v2.2.0、`eba2a88`=v2.3.0、`937215c`=谱系头）逐 commit 归因。
4. 二进制级比对：从两枚镜像提取内嵌 IKCONFIG、提取 `strings` 集合（KSU/SUSFS 专项 + 全量）、比对差异构成。
5. 并行子代理：KSU 侧 diff、config 机制审计、设备证据时间线、上游 commit 归因、二进制差分、用户态 SUSFS 模块审计（报告见 §6 引用）。

脚本与中间产物全部落在 `source-rebuild/audit-v22-vs-v23-20260918/`（`run-wsl-v22-vs-v23.sh`、`run-wsl-perfile.sh`、`run-wsl-strings-delta.sh`、`run-wsl-allstrings.sh`、`extract-embedded-config.py`）。

---

## 4. 已确证事实

| ID | 事实 | 证据 |
| --- | --- | --- |
| F1 | 两棵**保留树**的 24 个内核 hook 文件逐字节相同（23/24 完全一致，唯一差异见 F4） | `perfile/SUMMARY.txt` |
| F2 | 两棵保留树的 `fs/susfs.c` 互差仅两处 `__maybe_unused`；且**两棵树都等于上游 v2.3.0 版本**（c556c644… = 上游 `eba2a88`/`937215c`） | `diff-fs_susfs.c.txt`、`UPSTREAM-COMMIT-MAP.md` |
| F3 | 两棵保留树的 `include/linux/susfs.h` 仅版本串 `v2.2.0`→`v2.3.0` | `diff-include_linux_susfs.h.txt` |
| F4 | `fs/proc/task_mmu.c` 仅 v2.2 树多一个本地 `VMA_PAD_START` 兜底宏（4 行） | `perfile/diff-fs_proc_task_mmu.c.txt` |
| F5 | 两棵保留树的 SUSFS 补丁目标文件集合完全相同（24 个）；`candidate-gki` 的 50 号补丁 sha256 = 上游 `869aa62` 之后版本，KernelSU 侧却仍是 `e13f390` 之前的旧 API ⇒ **该树是混合体，不能代表 v22 镜像源码** | `targets-*.txt`、`UPSTREAM-COMMIT-MAP.md` |
| F6 | 两枚镜像内嵌 config 的**功能键**差异只有 4 行：`CONFIG_RFKILL` m→y、`CONFIG_MODULE_SIG_PROTECT` 未置位→y、`CONFIG_TRIM_UNUSED_KSYMS` 未置位→y、新增 `CONFIG_UNUSED_KSYMS_WHITELIST="abi_symbollist.raw"`。**完整 diff 为 9 行**：失败侧还缺 `# CONFIG_KSU_SUSFS_DISABLE_INIT is not set` 与 `# CONFIG_KSU_SUSFS_SETRESUID_HOOK is not set` 两条注释键 ⇒ 两份 config 由**不同的 Kconfig/源码树**生成（与 F29/F30 一致）。内嵌 config 与侧车 config 哈希逐位一致 | `embedded-config-delta.txt`（`^CONFIG_` 过滤）、`CONFIG-DELTA-AUDIT.md` §2 |
| F37 | **四个配置键全部判定为“不能解释” `OEM_DCFAILCAUSE_4`**（前提：模块均已加载）：`MODULE_SIG_PROTECT` 是 Google ACK/GKI 原生项（`kernel/module/Kconfig:232`、`gki_defconfig` arm64:102、`gki_module.c`，2022），只在 `load_module` 路径上以 `-EACCES` 拦截未签名模块、且反而放宽签名（`signing.c:34 sig_enforce=false`），无法追溯已加载模块；`TRIM_UNUSED_KSYMS` 只在构建期裁剪导出（实测 ksymtab 16159→8737），唯一失效模式是加载期 `Unknown symbol`，而 **14 个数据链路模块的 1420 条 MODVERSIONS 记录 0 个 CRC 不匹配、覆盖率 100%**；`UNUSED_KSYMS_WHITELIST` 方向是**保留** KMI（8888 条含全部 15 个 `rfkill_*`）；`RFKILL=y` 是真实差异但爆炸半径限于 system_dlkm 的无线/BT 侧，vendor_dlkm 对 rfkill 零依赖、镜像导出全部 15 个 rfkill 符号 | `CONFIG-DELTA-AUDIT.md`（954 行）§1–§9、`MODULE-SYMBOL-TEST.md` |
| F38 | **符号级证实 SUSFS 换代**（把失败内核转成 ELF 后比对 kallsyms）：v22 独有 2 个 / v23 独有 14 个 `susfs_*` 符号；static key 更名（`susfs_hide_sus_mnts_for_non_su_procs` → `susfs_is_hide_sus_mnts_for_non_su_procs_enabled`）；`susfs_open_redirect_spoof_show_map_vma` → `…_srcu`；新增 sid/zygote-domain/`susfs_show_{mountinfo,vfsmnt,vfsstat}`；函数尺寸变化（`susfs_set_batch_sid` 32→448、`susfs_is_current_ksu_domain` 236→52、`show_map_vma` 728→940） | `BINARY-DIFF.md`（`_bin/failed-v23.kernel.elf`，109,301 个 kallsyms 符号；工作 ELF 116,718 个） |
| F39 | **KSU 运行时挂钩子系统只存在于 v22**：`ksu_syscall_dispatcher`、`ksu_syscall_table_hook/unhook`、`ksu_lsm_hook*`、`ksu_patch_text`、`ksu_syscall_hook_manager_*`、`tp_marker`、`hook_manager` 等符号/字符串在 v23 全部消失（v23 的 12 个 “dispatcher” 符号属 bpf/kprobe/uprobe/scsi，无关）；根因是 v23 树 `KernelSU/kernel/Kbuild` 删掉了 `hook/{lsm_hook,syscall_event_bridge,syscall_hook_manager,tp_marker,arm64/patch_memory,arm64/syscall_hook}.o`；v23 新增 `ksu_set_spoof_cpu`、`webview_zygote_umount`、`ksu_sha256`、`gki_*` msig-protect 辅助。v22 内核自述版本为 `v4.1.3-23-g88d619ed@main`（细化了 F14） | `BINARY-DIFF.md` §2b、`KSU-SIDE-DIFF.md` §3/§5 |
| F40 | **控制变量通过**：`security_hook_heads` 两枚镜像都存在且推导尺寸一致（1776 B）；25,799 个 text 符号逐字节相同；在等尺寸符号里 SUSFS/KSU 函数体的差异度并不高于全内核基线（5/53、10/141 vs 随机 48/200）⇒ 两枚镜像是**同一内核的局部改动**，不是“另一个内核” | `BINARY-DIFF.md` §2 控制组 |
| F41 | **TRIM 的实际裁剪量与可达性**：v23 导出表 8,739 条（≠ v22 的 16,159），`sock_create`、`__sock_create`、`ip_route_output_key`、`netlink_kernel_create` 等网络符号**确实被裁掉**；但按精确符号名逐个核对 381 个厂商模块的未定义导入，**没有任何模块导入 `sock_create`**（`cfg80211`/`qmi_helpers` 只含 `sock_create_kern` 等子串；二者导入的 `sock_release`/`kernel_sendmsg` 在 v23 导出表中存在 =1），且 `qmi_helpers` 在失败 boot 上确实加载成功 ⇒ TRIM 在**本设备**的厂商模块面上无可达危害 | 本报告 §8 脚本 `run-wsl-export-check.sh`、`run-wsl-trimmed-symbol-check.sh`；`_v23-exports.txt` |
| F42 | **工作镜像不对应任何保留树**：`boot-stable-susfs-v22-…kernel.work` 的 SHA-256 = 其 manifest 的 `output_kernel_sha256`，而该 manifest 记录的 source 是 `device-backup boot_a` + `0xffffffc08097137c` 处的 4 字节 `FOLL_FORCE` 补丁 ⇒ 它不是任何 Kleaf 构建产物；`candidate-gki/fs/susfs.c` 用的是**新键名**（v2.3 代），而 v22 镜像用的是旧名，二者不符 | `BINARY-DIFF.md` §3 |
| F43 | **导出表三重确认**：失败内核导出 8,737 条，由 kallsyms 恢复（109,301 符号）= `System.map` = `vmlinux.symvers` 三方一致；载荷来源验证（dist Image 36,653,568 B == `.kernel.work`，manifest sha256 == 实刷 `.img`） | `MODULE-SYMBOL-TEST.md` §1 |
| F44 | **裁剪无可达危害（反事实）**：TRIM 相对 v2.2 少 7,422 条导出，但 **7,437 条 v2.2 独有导出中没有任何一条被 381 个厂商模块引用**；“仅在候选内核下不可加载”的模块 = **0**（仅 v2.2 下不可加载的 = 1，且它在候选下反而多 7 个 `rfkill_*` 导出）。失败 boot 46 行中 33 个有本地 `.ko`：2,261 条未定义引用 = 1,940（候选 vmlinux）+ 321（其它已加载模块）+ **0 未解析**，KMI 保护违规 **0**；`rmnet_core`/`rmnet_ctl`/`rmnet_perf`/`rmnet_shs`/`ipam`/`gsim`/`usb_f_gsi` 未解析全为 0 | `MODULE-SYMBOL-TEST.md` §2–§4、`unloadable-modules.txt` |
| F45 | **白名单不是“只有 AOSP”**：`UNUSED_KSYMS_WHITELIST` 由 Makefile 通配生成，除 AOSP 列表外还含 `android/abi_gki_aarch64_xiaomi`（545）与 `_xiaomi_xring`（2833），合计 **8,824 条** ⇒ “用 AOSP 列表裁掉 Xiaomi 专属导出”的猜测不成立 | `MODULE-SYMBOL-TEST.md` §1.3 |
| F46 | **附带发现（真实但与本故障无关）**：`lb.ko` 是唯一绑定「内核已导出但不在 KMI 名单」符号的模块（`vfs_fadvise`、`read_swap_cache_async`、`__tracepoint_android_vh_mmap*`）⇒ 在 `MODULE_SIG_PROTECT=y` 下被 `-EACCES` 拒绝；它在 `modules.load` 中但两个 boot 的 `lsmod` 都没有，原厂同为 `=y` 故在原厂上同样失败。建议把这 4 个符号加入非保护名单，或从 `modules.load` 摘除 `lb.ko` | `MODULE-SYMBOL-TEST.md` §5 |
| F47 | **三个嫌疑特性的“开机可达性”已用反汇编判定**（`BINARY-GATING-AUDIT.md`）：`cpu_spoof` **不可达**——镜像内根本没有使能标志（`ksu_set_spoof_cpu` 全镜像仅 1 处、`do_set_spoof_cpu` 仅 2 处，无 `__initcall`、无 ksud 调用者），唯一武装路径是超级调用 `KSU_IOCTL_SET_SPOOF_CPU=0x40004b69`（`perm_check=only_root`）；`selinux_hide` **不可达**——两枚镜像的使能标志静止值均为 0，走 `SET_FEATURE(4)`，而且**方向与直觉相反**：v22 的 init 会 `ksu_patch_text`（补 `sel_handle_status_ops`）并 `static_key_enable`，v23 把该补丁挪到 `SET_FEATURE(4,1)` 之后 ⇒ 失败镜像在这条上更安静；**`kernel_umount` 可达**——`ksu_kernel_umount_enabled` 静止值 = **1**（唯一写者是 feature-set，只能关不能开），v23 的 `ksu_handle_umount` 只剩 `ksu_module_mounted` + `enabled` 两道门，**没有** `is_zygote`/app-uid 判断，唯一调用者是 `ksu_handle_setresuid`（门控为 uid==0 + zygote/zygote_next SID）⇒ **每次 app fork 都可能触发，无需管理器操作**；触发时执行 `override_creds(ksu_cred)` → 遍历 KSU `mount_list` → `path_umount()`，即**在调用者当前挂载命名空间里卸载 KSU 的整张 mount_list** | `BINARY-GATING-AUDIT.md`、`_gating/`（45 份反汇编证据） |
| F48 | **全镜像写者普查排除“时序被伪装”机制**：`loops_per_jiffy` 全镜像只有 1 个写者（`calibrate_delay`）；`vdso_data->clock_mode` 除 `ksu_set_spoof_cpu` 外**零写者** ⇒ 开机不可能出现被伪装的 lpj/vDSO 时钟 | `_gating/10c-writers.log`（680 万条指令扫描） |
| F49 | **用现有日志做的 A/B 检验（结论：需要重采）**：工作 boot 全量 dmesg 有 **373 条** `KernelSU: handle_setresuid from 0 to N`（N = 1000/1001/1027/1037/1053/1073/2918/10090/10167…），但 `handle umount for uid` **0 条**、`ignore non zygote child` **0 条** ⇒ 工作内核上 umount 主体从未执行；失败 boot 的日志**没有任何开机窗口**（只有 07:04:25–07:05:20 的 300 行尾巴），其 `handle_setresuid` 也是 0 条，**故该对比在现有产物上不可判定**。`handle umount for uid: %d, pid: %d` 这条日志**带 uid**，因此一次带开机窗口的失败态采集就能直接回答“哪些 uid 的挂载被拆” | 本报告 §8 索引（`dmesg-postboot.txt` L10882 起、`device-check-20260905-rerun.log` L2573–L2588） |
| F7 | 两枚镜像的 9 个 `CONFIG_KSU_SUSFS_*` 开关完全相同（SUS_PATH/SUS_MOUNT/SUS_KSTAT/SPOOF_UNAME/ENABLE_LOG/HIDE_KSU_SUSFS_SYMBOLS/SPOOF_CMDLINE_OR_BOOTCONFIG/OPEN_REDIRECT/SUS_MAP） | F6 + `build/manifests/susfs-full-…-20260906.json` L16–L30 |
| F8 | 失败 boot 的厂商数据链路模块全部加载：`rmnet_core(7 refs)`、`rmnet_ctl`、`rmnet_offload/shs/aps/perf/perf_tether/wlan/sch/mem`、`ipam(18 refs)`、`ipanetm`、`gsim`、`qmi_helpers`、`usb_f_gsi` 等 | `device-check-20260905-rerun.log` L52–L98 |
| F9 | 失败 boot 的调制解调器注册正常：`mDataRegState=0(IN_SERVICE)`、China Mobile `cmnet`、数据开关打开；失败点只在 `SETUP_DATA_CALL`（54 次 `OEM_DCFAILCAUSE_4`、0 次其他 cause） | `device-check-20260905-rerun.log` L99–L215、`DEVICE-EVIDENCE.md` |
| F10 | 失败 boot 的内核日志窗口仅 `07:04:25–07:05:20`（55 s），失败发生在 07:01；窗口内唯一 `avc: denied` 是 system_server 读 `vendor_default_prop`（与电话无关，且晚于失败 3.5 min）；窗口内 9 条 `KernelSU:` 全部出现在 07:05:19–20（采集者自己的 `su` 触发） | `device-check-20260905-rerun.log` L2288–L2588、`DEVICE-EVIDENCE.md` §2/§6 |
| F11 | 刷机前“基线”日志 `device-check-20260905.log` 整份无效：2236 行中 2222 行为逐字 `adb help`，设备数据为 0 | `DEVICE-EVIDENCE.md` §1（该文件 L174/L346/L1378/L2066 均为 `Android Debug Bridge version 1.0.41`） |
| F12 | `modules.bzl` 差异恰为删除 `net/rfkill/rfkill.ko`，与 `CONFIG_RFKILL=y`（内建）互为因果；`CONFIG_RFKILL=y` 由 `susfs_full_defconfig:6` 提供 | `run-wsl-strings-delta.sh`、`config-fragment-provenance.txt` |
| F13 | 镜像级差异构成：`rfkill` 字符串 v23 独有 78 条 / v22 独有 0 条；KSU 相关字符串 v22 独有 105 条 / v23 独有 50 条（`ksu_` 前缀 54 / 15） | `allstrings-only-v22.txt` / `allstrings-only-v23.txt` |
| F14 | 失败候选与 v2.2 基线的 KSU 修订不同：v4.1.3（40895，HEAD 93b56005，二进制 `g88d619ed`）→ v4.2.0-unknown（40901，二进制 `SukiSU-Ultra-unknown`）；兄弟 manifest 仍把 `kernelsu_commit` 记为 `93b56005…`，**与二进制自述不符** | `metadata/image-modules.log` L8、`build-susfs-stage0-core-retry2-20260906.log` L196、`build/manifests/susfs-full-…-20260906.json` L50 |
| F15 | 两枚镜像的 SUSFS hook 代际不同（v22 代 vs v23 代），专项字符串差集见 §5-A | `strings-only-v22.txt`、`strings-only-v23.txt` |
| F16 | 原厂内核配置同样启用 `TRIM_UNUSED_KSYMS=y` + `UNUSED_KSYMS_WHITELIST="abi_symbollist.raw"` + `MODULE_SIG_PROTECT=y`；失败候选相对原厂唯一偏离是 `CONFIG_RFKILL=y` | `package-boot.config` 对照（§5-B） |
| F17 | 厂商 `vendor_dlkm` 的 `modules.dep` 中 rfkill 出现 0 次 ⇒ rfkill 不构成任何厂商数据链路模块的依赖 | `vendor_dlkm_a_extracted/lib/modules/modules.dep` |
| F18 | 工作 boot（2026-09-14 全量 dmesg）中 `modprobe` 从 **stock 模块目录** `6.6.77-android15-8-gca30f3b4bef6-abogki440974771-4k` 加载 78 个 system_dlkm/GKI 模块（含 `rfkill`/`btbcm`/`btqca`/`hci_uart`/`wwan`/`zram`/`tls`），306 条 modprobe 记录中疑似失败 2 条 | `rc2b-device-acceptance-20260914/dmesg-postboot.txt` |
| F19 | ~~失败 boot 的 `lsmod`（46 个）与工作 boot 的 78 个 GKI 模块交集为空 ⇒ 未加载 system_dlkm 模块~~ **已撤回**：该 46 行是**被过滤的子集**，见 F33 | —（原证据：`device-check-20260905-rerun.log` L52–L98） |
| F33 | **失败 boot 的模块清单不可用（关键更正）**：该小节 46 行里出现的“被引用模块”共 167 个，其中 **134 个没有对应行**（含 `qca_cld3_peach_v2`、`cnss2`、`msm_drm`、`focaltech_touch`、`bam_dma` 等）⇒ 采集脚本对该清单做了过滤/截断。**因此“失败 boot 没加载 GKI/system_dlkm 模块”这一说法不成立**，`zram`/`tls`/`wwan`/`rfkill` 缺失与否无法从该日志判定；同时设备 Wi-Fi 在失败 boot 上正常工作（`wlan0` 有地址与默认路由），而 WLAN 模块 `qca_cld3_peach_v2` 恰恰不在那 46 行里 —— 这正是过滤的直接反证 | 本报告 §5-E-1、`device-check-20260905-rerun.log` L52–L98（逐行解析：names 46 / refs 167 / missing 134） |
| F20 | 工作 boot 运行时确实启用 SUSFS v2.2 与 KernelSU 功能框架：`susfs is initialized! version: v2.2.0`（t=0.327 s）、`selinux_hide` 注册（id=4）但 4.30 s 置 0、4.39 s 用户态把 `susfs_hide_sus_mnts_for_non_su_procs` 置 0 | `dmesg-postboot.txt` L1158–L1162、L2165、L6999、L7044–L7053 |
| F21 | 失败 boot 已加载的 28 个厂商模块共导入 1571 个符号，其中**没有任何** system_dlkm/GKI 模块族符号（`zram`/`tls_`/`wwan`/`rfkill`/`ppp_`/`nfc_`/`bluetooth`/`hci_`/`tipc`/`l2tp`/`macsec`/`usbnet`/`cdc_`/`virtio`/`9p`/`can_` 命中 0）⇒ 该加载集合自洽，不构成“GKI 模块被裁掉导致依赖失败”的直接反证，但也说明蜂窝失败不需要这些模块 | `failing-module-imports.txt`、`run-wsl-import-check.sh` 输出 |
| F22 | 上游 SUSFS 用户态模块是**空操作**：`susfs-recovery-20260720/ksu_module_susfs/{post-fs-data,service,boot-completed}.sh` 中每一条 `ksu_susfs` 调用都包在 `cat <<EOF >/dev/null … EOF` 里；且 v2.2.0→v2.3.0 区间用户态**只有 `module.prop` 版本串一处改动**，`ksu_susfs/jni/` diff 为空 | `USERSPACE-MODULE-AUDIT.md` §0.1/§0.2、§3.5 |
| F23 | 设备实际安装的不是上游演示模块，而是 **`sidex15/ksu_module_susfs` v1.5.2-R27（`susfs4ksu`）**，另有 `ksud` 生成的 `susfs_manager` v4.0.0；两者都会下发真实命令，但逐条机制判定后**没有任何一条能把版本号差异转成行为差异** | `USERSPACE-MODULE-AUDIT.md` §2.2/§2.3/§4 |
| F24 | **KernelSU 驱动侧存在真实差异**：v2.3 的 `feature/kernel_umount.c` 删除了 v2.2 的三段守卫（`is_appuid`/`ksu_uid_should_umount`/`is_zygote_child`），被删注释自述「su app setuid 到 untrusted_app 时若在全局命名空间里 umount，那是灾难」；同时新增 `webview_zygote_umount` 特性。`hook/setuid_hook.c` 在 v2.2 完全不含 `susfs_*`/`TIF_PROC_*`，v2.3 则调用 `susfs_set_current_proc_no_su/umounted/umounted_for_zygote_next`。两树 `drivers/kernelsu/` 约 35 个文件不同（82 vs 84 文件） | `USERSPACE-MODULE-AUDIT.md` §4.7 |
| F25 | 失败 boot 没有留下任何用户态 SUSFS 模块日志：捕获到的模块日志时间戳是 2026-06-29…07-01（以及 1970 默认 RTC 条目），**没有** 2026-09 回归 boot 的 boot-stage 记录 | `USERSPACE-MODULE-AUDIT.md` §0.8/§5 |
| F26 | 项目内至少存在三棵“v2.2 标签”树（`candidate-gki`、`...-sw-sample-v2-v22-canonical-20260916`、`susfs-recovery-20260720` 上游 clone），其中前两棵都已带 v2.3 代内核 hook（static key、`strscpy` 清扫），**没有一棵是原样上游 v2.2.0** ⇒ 任何以“v2.2 树”为基准的 A/B 都必须在报告里写清是哪一棵 | `USERSPACE-MODULE-AUDIT.md` §0.7/§1.1、`UPSTREAM-COMMIT-MAP.md` |
| F27 | **镜像级确认核守卫差异**：`KernelSU: handle umount ignore non zygote child: %d` 只存在于 v22 镜像，v23 镜像没有该字符串；v23 独有 `Failed to register webview_zygote_umount feature handler` / `webview_zygote_umount: set to %d` ⇒ 失败镜像的 `kernel_umount` 路径对「非 app UID、非 zygote 子进程」的 `setresuid` 调用者不再提前返回 | `strings-v22-ksu.txt` / `strings-v23-ksu.txt`（本报告 §8 索引） |
| F28 | 设备已安装模块的 `boot-completed.sh` 明确执行 `${KSU_BIN} feature set 1 1`（启用 KernelSU kernel-umount），该特性在两个内核里都存在 ⇒ **失败 boot 上 kernel-umount 处于启用状态**，且 F27 的守卫缺失同时生效 | `recovery_touch_20260829/device_data_adb_modules/susfs4ksu/boot-completed.sh` |
| F29 | 被当作“V22 树”的 `candidate-gki` **根本不是 SUSFS 版 KernelSU 谱系**：其 `KernelSU/` 是指向干净 `SukiSU-Ultra@93b56005` 的符号链接，`kernel/` 内 susfs 引用为 0、Kconfig 无 `config KSU_SUSFS`、其 `System.map` 中 susfs 符号数为 0 ⇒ 任何“V22↔V23 KernelSU 差异”的早期读数都是拿“未打 SUSFS 的树”比“打了 SUSFS 的树”。真正的 v2.2 KernelSU 工作树是 `SukiSU-Ultra-g88d619ed-20260915`（cf03bb2f）与 `...-canonical-20260916`（06e047a8） | `KSU-SIDE-DIFF.md` §0.1/§1/§3 |
| F30 | **失败镜像的 v2.3 KernelSU 树来自一次失败的补丁应用**：`ksu-patch-apply.rc == 1`；`kernel/core/init.c` 8 个 hunk 丢 2；`kernel/feature/kernel_umount.c` 的 hunk 被整体跳过（“Reversed (or previously applied) patch detected”）；使用到 fuzz 3；`.rej` 事后被删除；树里留有 3 个手改 `.work` 备份 | `KSU-SIDE-DIFF.md` §0.3/§4 |
| F31 | 整个 SUSFS 补丁集**不触碰** `net/` 与 `drivers/net/`（`grep -rl susfs net/` = 0）⇒ SUSFS 没有任何直接作用于 rmnet/IPA 数据路径的 hook；能触达厂商进程的 SUSFS 面全部由 `uid >= 10000` / zygote-SID / `TIF_PROC_UMOUNTED` 门控挡住；**唯一例外**是 `/proc/bootconfig` 内容替换（`fs/proc/bootconfig.c:19-28` 只测 static key，无 uid 门控），但它要求用户态先把伪造缓冲装上 | `KSU-SIDE-DIFF.md` §0.4/§7 |
| F32 | 时间线倒挂：v2.3 树日期 2026-09-06，两棵 v2.2 命名树为 2026-09-15/09-16 ⇒ 工作区里的“v2.2 树”是**事后重建的下调版本**，而设备实际在用的 v22 内核构建于 ~2026-08-29；因此“v2.2 vs v2.3”在源码层面是本项目自造的配对，不是上游发行配对 | `KSU-SIDE-DIFF.md` §0.5、`metadata/build-fingerprint.txt` |
| F34 | 与**真正的** v2.2 树（`candidate-gki-sw-sample-v2-v22-canonical-20260916`）相比，除上述文件外 `drivers/misc/hwbp/{hwbp.c,hwbp_uapi.h}` 也不同（帧捕获特性，+14/−60）⇒ 失败镜像与 v22 基线的差异并不止 SUSFS/KSU/配置三块，HWBP 驱动亦属差异面 | `KSU-SIDE-DIFF.md` §0.1/§2 |
| F35 | v2.3 的 Kbuild **整体丢弃**运行时挂钩目标（`lsm_hook`/`syscall_event_bridge`/`syscall_hook_manager`/`tp_marker`/arch `patch_memory` 文件仍在但不再编译），`setresuid` 钩子签名 2 参→3 参；这解释了 §5-B 里 v22 镜像独有那批 `hook_manager/lsm_hook/dispatcher` 字符串的来源 | `KSU-SIDE-DIFF.md` §3/§5 |
| F36 | v2.3 构建**早于**上游修复提交 `d4ea3dd`/`404b4ef`（2026-09-12，晚于 2026-09-06 构建）⇒ 失败镜像不含这两个后续修复 | `KSU-SIDE-DIFF.md` §4 |

---

## 5. 差异全量清单（按能力排序，含机制分析）

> 本节在 §6 子代理报告归档后收敛；以下为当前已可直接定性的部分。

### A. KernelSU/SukiSU-Ultra 内核侧整代差异（v4.1.3-40895 → v4.2.0-40901）

- 二进制字符串实证：v22 独有 `hook_manager: failed to register sys_enter tracepoint`、`lsm_hook: failed to patch %s`、`lsm_hook: failed to resolve security_hook_heads`、`sudo` 相关的 `dispatcher installed at slot %d`、`selinux_hide: … patch_text …`、`Permissive SELinux, enforcing` 等；v23 独有 `KernelSU Stealth: CPU identity spoofed`/`ksu_set_spoof_cpu*` 系列、`webview_zygote_umount: set to %d`、`susfs: mark no sucompat checks for pid`、`chrooted environment` 拒绝分支、`add_filename_trans`/`secctx_name` 系列。
- 这意味着失败镜像内的 KSU 具备**新的全局可见能力**（CPU 身份伪装、zygote/webview umount 处理、chroot 判定、SELinux 上下文改写），其中若干条路径**不是只对 su 进程生效**，因此不能再用“v2.3 只是隐藏功能升级”来解释差异。
- 具体哪些 hunk 影响的是一般进程（含厂商电话进程），见 `KSU-SIDE-DIFF.md`（子代理产出）与 `UPSTREAM-COMMIT-MAP.md`。

### A. SUSFS 内核 hook 代际差异（v2.2.0 → v2.3.0，镜像级已证）

镜像字符串给出的分界（`strings-only-v22.txt` / `strings-only-v23.txt`）：

| 维度 | v22 镜像（v2.2.0） | v23 镜像（v2.3.0） |
| --- | --- | --- |
| 非 su 进程的挂载表可见性 | `susfs_hide_sus_mnts_for_non_su_procs: %d`（普通 bool） | `susfs_is_hide_sus_mnts_for_non_su_procs_enabled: %d`（**static key**）+ `susfs_show_vfsmnt` / `susfs_show_mountinfo` / `susfs_show_vfsstat`（自实现 mounts/mountinfo/mountstats 输出） |
| 域判定 | 无 SID 相关符号 | `susfs_get_current_sid` / `susfs_get_sid_from_name` / `susfs_is_sid_equal` / `susfs_is_current_init_domain` / `susfs_is_current_zygote_domain` / `susfs_is_current_zygote_next_domain` |
| open 重定向 | `susfs_open_redirect_spoof_show_map_vma` | `susfs_open_redirect_spoof_show_map_vma_srcu` |
| 进程标记 | `TIF_PROC_UMOUNTED` 单一标记 | `TIF_PROC_NO_SU` / `TIF_PROC_UMOUNTED_FOR_ZYGOTE_NEXT` 分化 |

上游 commit 归因（`UPSTREAM-COMMIT-MAP.md`，`e7b2852..937215c` 共 22 个 commit，其中内核 hook 类 9 个）——**按“能否影响非 root/厂商进程”排序**：

1. **`24beaeb`**：`fs/proc_namespace.c` 的 `show_vfsmnt`/`show_mountinfo`/`show_vfsstat` 被替换为 `susfs_show_*`；触发条件是「非 KSU 域进程 + static key 打开」，**没有 uid/应用门控** ⇒ 任何厂商守护进程读取自己的挂载表时都会走自实现路径。工作机制上最贴近“厂商侧数据链路看不见某个挂载/设备路径”。
2. **`f836cf2`**：execve/faccessat/stat 的守卫从 `susfs_is_current_proc_umounted()` 改为 `susfs_is_current_proc_no_su()`；init 派生的进程不再被标 `TIF_PROC_UMOUNTED`，导致 `fs/notify/fdinfo.c`、`fs/proc/fd.c`、`fs/statfs.c` 中只认裸 umounted 标记的伪装对厂商进程失效（commit message 亦承认“对 init 派生进程不伪装也没问题”）。
3. **`e13f390`**：`do_faccessat()` 被重写（`getname_flags`+`filename_lookup` 取代 `user_path_at`）、`vfs_statx()` 进入 SUSFS 分支 ⇒ **这两个热路径对所有进程都会编译进去**。
4. **`869aa62`**：`__lookup_mnt()` 中的非 static-key 钩子（对被标记进程返回 NULL 路径）+ zygote_next 缓解；`__lookup_mnt` 属于核心路径解析，若标记误加到厂商进程，会让该进程看不到某些挂载下的路径。
5. **`00676ab`**：open 重定向移入 `path_openat`/`do_tmpfile`/`do_o_path`，使用 `SUSFS_IS_INODE_OPEN_REDIRECT_WITHOUT_UID_CHECK`（无 uid 门控），且不再清除 `O_TRUNC`。

已修/已知缺陷（同一区间的 commit message 自述，可作为“该代代码不成熟”的旁证）：`d4f50f6`（UAF：`synchronize_rcu`→`synchronize_srcu`）、`069baca`（内存泄漏/死锁）、`00676ab`（#237）、`2d7dcfb`（撤销 root 授权后仍能取得 root 会话）、`a8c720c`（sulog 中 uid/euid=0）、`3390b54`（原子上下文里 `static_branch_disable` 触发 kernel WARNING）、`701624e`/`89be29f`（`strscpy` 截断特性列表）。区间内**没有任何 commit 触及 rmnet/netlink/RIL/QMI/SETUP_DATA_CALL**，因此 SUSFS 若要造成蜂窝失败，只能是上述“非 su 进程可见性/热路径重写”的间接机制。

### B. KernelSU/SukiSU-Ultra 内核侧整代差异（v4.1.3-40895 → v4.2.0-40901）

- 二进制字符串实证：v22 独有 `hook_manager: failed to register sys_enter tracepoint`、`lsm_hook: failed to patch %s`、`lsm_hook: failed to resolve security_hook_heads`、`dispatcher installed at slot %d`、`selinux_hide: … patch_text …`、`Permissive SELinux, enforcing`；v23 独有 `KernelSU Stealth: CPU identity spoofed` / `ksu_set_spoof_cpu*` 系列、`webview_zygote_umount: set to %d`、`susfs: mark no sucompat checks for pid`、`chrooted environment` 拒绝分支、`add_filename_trans`/`secctx_name`/`sid '%u' is set for secctx_name` 系列。
- v23 的 KSU 具备**新的全局能力**：CPU 身份伪装（改 `vdso_data.clock_mode`、`elf_hwcap`、`loops_per_jiffy`）、zygote/webview umount 处理、SELinux 上下文/`filename_trans` 改写、chroot 判定。这些路径**不全是 su 专属**。
- 需要 KSU 侧源码级细节：见 `KSU-SIDE-DIFF.md`（子代理产出）。

### C. 构建配置差异（4 键 + modules.bzl）——与**原厂**配置对照后大幅降权

| 键 | 原厂 stock | v22 设备内核 | 失败候选 v23 | 判定（`CONFIG-DELTA-AUDIT.md`） |
| --- | --- | --- | --- | --- |
| `CONFIG_TRIM_UNUSED_KSYMS` | y | 未置位 | y | **CANNOT**：构建期裁剪导出（实测 ksymtab 16159→8737），唯一失效模式是加载期 `Unknown symbol`；14 个数据链路模块 1420 条 MODVERSIONS 记录 0 个 CRC 不匹配、覆盖率 100% |
| `CONFIG_UNUSED_KSYMS_WHITELIST` | `"abi_symbollist.raw"` | 未置位 | 同原厂 | **CANNOT**：方向是**保留** KMI，且该文件由 Makefile 通配生成，含 `abi_gki_aarch64_xiaomi`(545) 与 `_xiaomi_xring`(2833)，共 **8,824 条**（F45） |
| `CONFIG_MODULE_SIG_PROTECT`（`kernel/module/Kconfig:232`，`gki_module.c`，Google ACK 2022 原生） | y | 未置位 | y | **CANNOT**：只在 `load_module` 路径上以 `-EACCES` 拦未签名模块（调用图证明仅加载期，无法追溯已加载模块），且反而放宽签名（`signing.c:34 sig_enforce=false`）；7 棵 KernelSU/SukiSU 树中命中 0 |
| `CONFIG_RFKILL` | m | m | y（+ `modules.bzl` 删 `rfkill.ko`） | **CANNOT**：差异真实（健康 boot 从 `/system_dlkm` 载入 `rfkill.ko` 9 次），但 `vendor_dlkm` 对 rfkill **零依赖**、镜像导出全部 15 个 rfkill 符号，爆炸半径限于 system_dlkm 的无线/BT 侧 |
| `CONFIG_KSU_SU_COMPAT_DEFAULT_OFF` | 不适用 | y | y | **非差异项**（两份 config 都有） |
| `# CONFIG_KSU_SUSFS_DISABLE_INIT is not set`、`# CONFIG_KSU_SUSFS_SETRESUID_HOOK is not set` | — | 无此两行 | 有 | **来源标记**：两份 config 出自不同 Kconfig/源码树（F6/F29/F30） |

来源可追溯：`CONFIG_RFKILL=y` 来自 `candidate-gki-susfs-full-20260906/susfs_full_defconfig:6`（`config-fragment-provenance.txt`）；`MODULE_SIG_PROTECT=y` 来自 `arch/arm64/configs/gki_defconfig:104`；`trim` 来自 Kleaf 构建参数（`build-susfs-full-sucompat-off-20260906.log` L20–L24）。

### D. 版本字符串（v2.2.0 → v2.3.0）对用户态的影响

内核侧仅版本串不同（F3）；能产生行为差异的通路是设备上的 KernelSU 模块 / `ksu_susfs` 工具按内核自述版本与特性表决定下发哪些命令。见 `USERSPACE-MODULE-AUDIT.md`。

### E. 机制排序（现有证据下的最优判断）

| 排名 | 候选机制 | 判定 | 关键证据/反证 |
| --- | --- | --- | --- |
| 1 | **v23 无门控的 `kernel_umount` 路径**（F47）：`ksu_kernel_umount_enabled` 开机即为 1（唯一写者只能关掉），v23 的 `ksu_handle_umount` 丢掉 `is_zygote`/app-uid/`ksu_uid_should_umount` 三道内层守卫，调用者 `ksu_handle_setresuid` 在每次 app fork 都可能进入，执行时**在调用者当前挂载命名空间里 `path_umount()` 整张 KSU mount_list**；v22 同位置有这三道守卫（`bl is_zygote` + 字面量 `ignore non zygote child`，该字面量在 v23 镜像缺失＝F27 的二进制确认） | **PLAUSIBLE（唯一“开机可达且无需管理器”的机制，当前最强）** | 已证可达性（反汇编 + 唯一调用者链），但**因果未证**：现有失败日志没有开机窗口（F49），无法看到 `handle umount for uid:` 是否触发、触发了哪些 uid；该日志带 uid，因此一次带开机窗口的采集即可判定 |
| 2 | **失败镜像来自“不干净”的源码状态**：KernelSU 侧补丁 `rc=1`、`core/init.c` 8 个 hunk 丢 2、`kernel_umount.c` hunk 被跳过、`.rej` 被删、fuzz 3（F30/F35），叠加 KSU 自述 `v4.2.0-unknown` | **PLAUSIBLE（结构性）** | 它同时解释了“为什么按 SUSFS hunk 归因一直对不上”，也正好落在 F27/F47 观测到的 umount 守卫缺失上 |
| 3 | KernelSU v4.2.0 的其余全局能力（`cpu_spoof`、`selinux_hide`） | **已排除开机自启** | F47/F48：两者都要管理器发超级调用才生效；`selinux_hide` 在 v22 上反而更激进（init 即 patch_text），方向与“v23 更吵”相反 |
| 4 | `/proc/bootconfig` 内容替换无 uid 门控 | PLAUSIBLE（条件式） | F31；需用户态先 arm（设备模块默认 0），是否 arm 为 UNKNOWN |
| ~~4~~ | ~~失败 boot 未加载 system_dlkm/GKI 模块~~ **已撤回（F33，不计入排序）**：该模块清单是被过滤的子集，无法据此判断模块加载情况；“GKI 模块缺失”这一机制在现有证据下**不能成立也不能排除**，只能等下一次**未过滤**的 `/proc/modules` 采集 | 证据不足 | F33（46 行 vs 167 被引用、134 缺失）；F44 另证已加载厂商模块不依赖 GKI 模块符号 |
| 5 | **SUSFS v2.3 的“非 su 进程可见性”改动**（`24beaeb`/`869aa62`/`f836cf2`/`e13f390`） | **WEAK**（保留但降权） | S6 与 S1 同向反驳：`rmnet` 是网络接口不是挂载；`sus_path`/`sus_kstat`/`sus_map` 消费点均以 `uid ≥ 10000` 为前置，厂商进程与 `radio`(1001) 都不满足；SUSFS 完全不含 `net/` hook（F31） |
| 6 | 构建配置偏离（`RFKILL=y`/`TRIM`/`MODULE_SIG_PROTECT`/whitelist） | **已排除（CANNOT）** | F37：TRIM 唯一失效模式是加载期未知符号，而 14 个数据链路模块 1420 条 MODVERSIONS 记录 0 CRC 不匹配、覆盖率 100%；MODULE_SIG_PROTECT 是 Google ACK 原生且仅拦加载、还放宽签名；whitelist 方向是保留 KMI；RFKILL 在 vendor_dlkm 零依赖 |
| 7 | 用户态 SUSFS 模块/工具因版本串产生不同规则 | **已排除为差异项** | F22（上游用户态只有 `module.prop` 一行差异）、F23（设备装的 sidex15/susfs_manager 逐条机制均不构成版本差异） |
| 8 | 单次观测的载波/网络侧偶发 | WEAK | 234 s 内 54 次固定 cause、回滚后 10 分钟内恢复，倾向镜像相关；单次样本不能完全排除 |

### E-2. 本轮**已排除**的假设（负结果，与机制排序同等重要）

| 被排除的假设 | 排除依据 |
| --- | --- |
| 缺失导出 / TRIM 裁剪导致数据链路模块加载失败 | F44：7,437 条 v2.2 独有导出被任一厂商模块引用数 = 0；“仅候选内核不可加载”的模块 = 0；46 行中 33 个有本地 `.ko` 的模块 2,261 条未定义引用 0 未解析 |
| KMI/保护名单不匹配、受保护导出重复、未签名模块被拒、vermagic 不符 | `MODULE-SYMBOL-TEST.md` §4/§6；`security_hook_heads` 与 25,799 个 text 符号一致（F40） |
| “白名单只含 AOSP ⇒ 裁掉 Xiaomi 专属符号” | F45：白名单实际含 `abi_gki_aarch64_xiaomi`(545) + `_xiaomi_xring`(2833)，共 8,824 条 |
| 四个配置键（TRIM/whitelist/MODULE_SIG_PROTECT/RFKILL）造成回归 | F37/F41：原厂内核同样开 TRIM+MODULE_SIG_PROTECT+whitelist；MODULE_SIG_PROTECT 仅拦加载且放宽签名；RFKILL 在 vendor_dlkm 零依赖 |
| 用户态 SUSFS 模块按版本号下发不同规则 | F22/F23：上游用户态只有 `module.prop` 一行差异；设备装的 sidex15/susfs_manager 逐条机制均非版本差异 |
| SUSFS 触碰 `net/`/`drivers/net/` 数据路径 | F31：`grep -rl susfs net/` = 0；SUSFS 的 reachable 面全部被 `uid>=10000`/zygote-SID/`TIF_PROC_UMOUNTED` 门控 |
| “失败 boot 未加载 system_dlkm/GKI 模块” | F33（本报告主动撤回）：原 46 行清单是被过滤的子集（被引用模块 167 个、134 个无对应行，含 Wi-Fi 正常所必需的 `qca_cld3_peach_v2`） |
| “工作区 v2.2 树 vs v2.3 树”能代表两枚镜像的 A/B | F29/F42：被当作 v2.2 的树里 KernelSU 未打 SUSFS 补丁、且其 `susfs.c` 已是 v2.3 代；工作镜像本身不是任何保留树的构建产物 |
| “TRIM 让 24 个厂商模块符号无法解析” | 该主张源自对探针中间产物的误读，`MODULE-SYMBOL-TEST.md` §1/§9.1 三重反驳（原始 UND 列表、模块带引用计数驻留、100% CRC 覆盖） |

**仍未排除、且唯一剩下的方向**：失败镜像的**源码状态**问题（KSU 补丁 `rc=1` 半应用 + KernelSU 代人 `v4.2.0-unknown`，F35/F30/F39）以及 KSU v4.2.0 新增的全局能力（`cpu_spoof`/`selinux_hide`/`webview_zygote_umount`）是否在开机阶段被激活——这三者都需要**开机全量 dmesg** 才能判定，也正是本轮唯一无法从磁盘闭环的部分。

### E-1. 争议点与反证：`TRIM_UNUSED_KSYMS` 是否让厂商模块“解析不了符号”

用户态审计（`USERSPACE-MODULE-AUDIT.md` §6）提出过一个结论性主张：`CONFIG_TRIM_UNUSED_KSYMS=y` + `UNUSED_KSYMS_WHITELIST="abi_symbollist.raw"` 使 24 个厂商模块（`rmnet_core`/`rmnet_ctl`/`rmnet_offload`/`rmnet_shs`/`ipam`/`qmi_helpers`/`qrtr_*` 等）无法解析，从而“没有 rmnet 接口”。**本报告不采纳该主张**，理由：

1. **同一批模块在失败 boot 上确实加载成功**（F8）：`rmnet_core`（7 个引用者）、`rmnet_ctl`、`rmnet_offload`、`rmnet_shs`、`rmnet_aps`、`rmnet_perf`、`rmnet_wlan`、`rmnet_sch`、`rmnet_mem`、`ipam`（18 个引用者）、`ipanetm`、`gsim`、`qmi_helpers`、`qrtr_smd/tun/mhi` 全部出现在该 boot 的 `/proc/modules` 里。符号解析失败与“已加载且有引用计数”在同一个 boot 上不可能同时为真。
2. **TRIM 只裁掉不在 KMI 白名单里的导出**，而该构建执行了 `kmi_symbol_list_strict_mode` 检查（`build-susfs-full-sucompat-off-20260906.log` L61–L63）⇒ GKI 符号表内的符号必然存在。
3. **原厂内核对同一批厂商模块同样启用 TRIM + 白名单 + `MODULE_SIG_PROTECT`**（F16）且蜂窝数据正常。

因此该项应作为“待 S7 符号级判定复核的争议点”记录，而不是已确立的根因。若 `MODULE-SYMBOL-TEST.md` 给出与 F8 冲突的结论，以 F8（设备实测模块列表）为准，并回头检查符号判定脚本是否把“未在 AOSP 白名单”误当成“内核未导出”。

### F. 观测缺口（决定「为什么」目前无法闭环）

- 失败 boot 的开机阶段内核日志缺失（F10）：无法判断 `selinux_hide` / LSM-hook 运行时打补丁、`TIF_PROC_*` 标记、mount 隐藏是否在厂商电话进程启动时产生异常。
- “基线”日志整份无效（F11）：没有与失败 boot 同口径的成功态模块表/dmesg/avc 记录可比。
- 设备侧未记录 `getenforce`/`/sys/fs/selinux/enforce`（三份日志中均无匹配）。
- 失败 boot 窗口内出现 `audit(1788649487.680:11282)`：4 分钟内 audit 序号已到 11282。工作 boot 的对照数据是 **936 条 `avc: denied`**（`dmesg-postboot.txt`），故高 audit 序号本身属正常量级，不构成异常证据——但也说明开机阶段存在大量未被捕获的记录。
- 失败 boot 的 `===== rmnet state =====` 小节内容为 shell 语法错误、路由小节是 `ip` 用法输出 ⇒ 该次采集在数据链路维度实际上没有留下可比快照（`DEVICE-EVIDENCE.md` §2/§7）。

---

## 6. 判定实验（本轮结论的必要条件）

单次刷机把三个变量（SUSFS hook 代际、KernelSU 修订、构建配置）同时改了，任何“某一个是根因”的结论都必须靠变量隔离实验。按性价比排序：

| 编号 | 实验 | 隔离变量 | 判定标准 |
| --- | --- | --- | --- |
| E1 | 用 v2.3 源码树 + **v22 设备配置**（`metadata/device-boot-6.6.77.config`，sha `1b72d252…`）构建并刷入 | 排除构建配置 | 若蜂窝仍失败 ⇒ 配置无罪，根因在源码；若恢复 ⇒ 配置/构建路径是根因 |
| E2 | 用 v2.2 源码树（需先修复 F5 的混合体问题或改用上游 `e7b2852` + 对应 KernelSU 修订）+ 设备配置构建并刷入 | 复现“可用”基线 | 必须能复现蜂窝可用，否则 E1/E3 的对照不成立 |
| E3 | 在 E1 的树上只把 KernelSU/SukiSU 换成 v4.1.3-40895（`93b56005`） | 排除 KSU 修订 | 若恢复 ⇒ KSU v4.2.0 侧为根因 |
| E4 | 运行时特性二分（不改内核）：在能复现的失败 boot 上，用 KSU 管理器/`ksu_susfs` 逐项关闭 `selinux_hide`、CPU spoof、`webview_zygote_umount`、`hide_sus_mnts_for_non_su_procs`，每关一项重试一次数据呼叫 | 功能开关 | 定位到具体功能即锁定机制 |
| E5 | 失败态现场取证（零成本，必须先做）：`dmesg`（全量，开机即取）、`getenforce`、`cat /proc/modules \| wc -l` 与完整列表、`ip -4 addr`/`ip route`、`dmesg \| grep -iE 'avc\|selinux_hide\|spoof_cpu\|webview\|rfkill\|ipa\|rmnet\|Unknown symbol\|disagrees about version'`、`ls /system_dlkm/lib/modules/`、`logcat -b radio -d` | 观测缺口 | 直接回答 F33/F10/F11 留下的三个未知 |

E5 的采集脚本必须修掉本次暴露的三个缺陷：`device-check-20260905.log` 整份 `adb help`（F11）、`rmnet state` 小节语法错误、`ip route` 误用导致无接口快照。

**实验矩阵（配置审计给出的最优设计，`CONFIG-DELTA-AUDIT.md` 收尾建议）**：固定 GKI 提交 `8d05d8f2` + clang r510928，做 2×2——A：v2.2 源+旧配置；B：**v2.3 源 + 失败配置、只回退那 4 个配置键**（TRIM off、去掉 whitelist 行、MODULE_SIG_PROTECT off、RFKILL=m，且不跑 `olddefconfig`）；C：v2.3 源+失败配置；D：v2.2 源+失败配置。**B 是关键格**：B 正常 ⇒ 配置因果；B 与 C 同样失败 ⇒ 源码（v2.3 代）因果。每一格都必须抓开机全量 dmesg/pstore。

**现成的二分片段与一个坑**：`common/susfs_stage11_kstat_cellular_trace_debug_defconfig`（SUS_PATH+SUS_KSTAT）与 `common/susfs_stage12_path_cellular_trace_debug_defconfig`（仅 SUS_PATH）已备好，且都开了 `CONFIG_PSTORE*`（下一次即使开机失败也能从 pstore 取日志，正是本轮缺失的能力）。**但两者都依赖 `CONFIG_KSU_CELLULAR_TRACE=y`，该符号在当前所有保留树里都不存在**（`candidate-gki`、`candidate-gki-susfs-full-20260906`、`candidate-gki-sw-sample-v2-v22-canonical-20260916`、共享 `SukiSU-Ultra` 及两棵 `g88d619ed` 树，跟随符号链接检索命中均为 0）⇒ 直接拿这两个片段构建会因未知符号被丢弃或报错，必须先补回 trace 实现或从片段里删掉该行；另外两者都显式写了 `CONFIG_RFKILL=y`（与失败候选同向），做“配置回退”对照时需再出一版把 RFKILL 改回 `m`。

**E5 已经落地为可直接运行的两件套**（本轮交付，已通过语法检查）：

```powershell
# 采集失败态/成功态全量证据（自动等待 boot_completed，输出 log + summary 到 audit 目录）
pwsh -NoProfile -File D:\Neno-Ksu-GKI\source-rebuild\audit-v22-vs-v23-20260918\device-check-v2.ps1 -Label after-flash
```

- `source-rebuild/audit-v22-vs-v23-20260918/device-collector.sh`（95 行，设备侧 `su` 下运行）：15 个小节，覆盖 boot_id/slot、SELinux 模式、**完整 `/proc/modules` 计数与列表**、`/system_dlkm` 与 `/vendor_dlkm` 的 release 目录是否存在、`rfkill/zram/wwan/tls.ko` 是否在盘、全环 dmesg 的模块加载错误与 `KernelSU/susfs/selinux_hide/spoof_cpu/webview_zygote` 记录、`/data/adb/modules` 与各 `module.prop`、AVC 拒绝按 `scontext→tcontext(tclass)` 聚合 Top25、`ip -o addr|link`、`ip route show table all`、`/proc/net/dev`、telephony 关键字段、radio log 的 `SETUP_DATA_CALL/DCFAILCAUSE` 尾部。所有小节先打印分隔标记，杜绝“空小节”再次发生。
- `source-rebuild/audit-v22-vs-v23-20260918/device-check-v2.ps1`（112 行，宿主侧驱动）：等待设备与 `sys.boot_completed=1`，push 后以 `su -c 'sh …'` 执行，落盘 `device-check-v2-<label>-<ts>.log`，并自动生成判定摘要（boot_id、内核 release、SELinux 模式、模块数、`rmnet_data` 是否出现、AVC 总数、SUSFS 内核版本、system_dlkm 目录是否存在、rfkill/wwan/zram.ko 是否在盘）。

**最高优先级的一条 grep（F47/F49，决定头号机制真假）**：拿到带开机窗口的失败态 dmesg 后统计并列出

```
KernelSU: handle umount for uid: <uid>, pid: <pid>
```

工作 boot 的对照值是 **0 条**（同一日志里有 373 条 `handle_setresuid`，说明确实覆盖了 app fork 期）；v23 的内层守卫（`is_zygote`/app-uid/`ksu_uid_should_umount`）已被删除且该路径开机即启用（`ksu_kernel_umount_enabled` 静止值=1）。因此这条日志**是否出现、出现在哪些 uid** 就直接判定头号机制：出现 `uid=1001`(radio)/`uid=1000`(system) ⇒ 直接命中电话栈；只出现 ≥10000 的 app uid ⇒ 电话栈不在受害面，该机制降级。该日志自带 uid，无需额外插桩。

两个必须写进脚本纪律的陷阱（本轮踩到）：

- **过滤陷阱**：上一版采集的模块清单是子集（F33），本版改为 `cat /proc/modules` 全量并先打 `wc -l`；判定时用“被引用模块是否都在行内”自检（`refs` 与 `names` 的差集必须为空）。
- **静默加载陷阱**（`WORKING-BOOT-BASELINE.md` §1/§7.3）：健康 boot 上 494 个模块中只有 213 个有 `modprobe: Loading module` 日志，`rmnet*`/`ipam`/`cnss2`/`qca_cld3*`/`cfg80211` 等 366 个**完全静默加载** ⇒ 绝不能用“缺 modprobe 行”推断模块缺失，只能用内核自身的已加载集合（`/proc/modules`、`Modules linked in:`）。

另需注意健康 boot 的“正常噪声”清单，避免把噪声当线索：`ipa_fws` 固件回退、`mailbox channel request failed (-19)`、`uC cmd(17) status 4`、`Failed to enable HOLB monitoring (-14)`、41 次 `gsi_stop_channel busy`、`cnss2` IRQ-wake WARNING、`regulatory.db` 加载失败 —— 这些在**数据正常的 boot 上同样存在**；SELinux 方面 `avc:  denied` 必须用**两个空格**匹配（单空格匹配恒为 0），健康 boot 为 936 条、其中 933 条 `permissive=0`，radio 相关域（`radio:s0` 25 条、`minetd` 55 条、`rild`）的拒绝是既有噪声而非故障信号。

**判定用的里程碑链（来自 2026-09-14 健康 boot 基线，`WORKING-BOOT-BASELINE.md` §7.2）**——采集到的 dmesg 只要含 `Booting Linux` 就能直接判读：

| # | 匹配串 | 健康值 | 缺失含义 |
| --- | --- | --- | --- |
| 1 | `rmnet_ipa completed initialization` | 1 次 @3.207 s | IPA 探测未完成 |
| 2 | `QMI_IPA_INIT_MODEM_DRIVER_REQ_V01 response received` | 1 次 @8.774 s | **调制解调器未接受 IPA 驱动——`0x1004` 的头号嫌疑** |
| 3 | `dev(rmnet_dataN) register to IPA` | 2 次 @9.716/17.210 s | 0 次 ⇒ 没有 rmnet 接口绑定 IPA＝复现症状 |
| 4 | `remoteproc-mss is now up` | 1 次 @8.432 s | 缺失 ⇒ 调制解调器没起来 |
| 5 | `subsys-restart\|recovery … started\|is now down\|crashed` | 0 次 | 命中 ⇒ SSR 触发，与 IPA 空档做时间相关 |
| 6 | `Unknown symbol\|disagrees about version\|invalid module format\|Key was rejected` | 0 次 | 命中 ⇒ 模块 ABI 断裂，配置三键升为首要嫌疑 |

健康里程碑顺序：`rmnet_mem 1.87 → ipa probe 2.59 → rmnet_ipa completed 3.21 → MSS recovery 6.23 → mss powering up 6.71 → mss up 8.43 → MPSS AFTER_POWERUP 8.43 → QMI_IPA reply 8.77 → rmnet_dataN→IPA 9.72 → WLAN IPA ready 15.72`。这些 grep 已内置进 `device-collector.sh` 的 `IPA / rmnet / modem milestone chain` 小节，并附健康参考值。

健康 boot 的 KSU/SUSFS 运行时对照块（用于与失败态逐行比对）：`SUSFS v2.2.0`、`KernelSU version: 40819`、feature 表 `adb_root=1 kernel_umount=1 su_compat=1 sulog=0 selinux_hide=0`、`hide_sus_mnts_for_non_su_procs: 0`、`ADD_SUS_PATH ret: 0` ×9，且 **`open_redirect`/`sus_mount`/`avc_log_spoofing` 在健康 boot 上完全没有被调用过**（`WORKING-BOOT-BASELINE.md` §7.3 第 9 条）——失败态若出现这些调用，即为明确的行为分叉点。

---

## 7. 对项目 fail-closed 门的修订建议

`source-rebuild/SW_SAMPLE_V2_WRONG_BASE_INCIDENT_20260915.md` §"Mandatory prevention gates" 目前已要求「SUSFS 恰为 v2.2.0 / 记录 KSU 修订 / 配置与 stable boot 提取配置比对 / `MODULE_SIG_PROTECT=n`、`TRIM_UNUSED_KSYMS=n`、`RFKILL=m` / 无 v2.3 基名 / 蜂窝验收优先」。基于本轮审计：

1. **把“SUSFS 版本号”改成“SUSFS 补丁内容哈希”**。本轮的教训是：版本串（`include/linux/susfs.h`）与内核 hook 代际可以脱钩（保留树的 `susfs.h` 写 v2.2.0、`susfs.c` 与 24 个 hook 却是 v2.3 代，F2/F5）。
2. **要求 KernelSU/SukiSU 修订可复现**：manifest 记录的 `kernelsu_commit` 必须与镜像二进制自述一致（本轮记录 `93b56005…`，镜像自述 `v4.2.0-…-unknown`，F14）。
3. **加入“镜像二进制自检”门**：刷机前从待刷镜像内核中提取 `strings`，断言 `susfs is initialized! version: X` 与 `SukiSU-Ultra version: Y` 等于 manifest 声明值；本轮已用 `extract-embedded-config.py` 证明了这条路可行（内嵌 config + 版本串都能取到）。
4. **区分“相对原厂配置的偏离”与“相对上一版可用配置的偏离”**：`TRIM_UNUSED_KSYMS`/`MODULE_SIG_PROTECT` 与原厂一致（F16），因此不应作为否决项；真正需要解释的是 `RFKILL=y` 这类相对原厂的偏离。
5. **失败态取证脚本前置**：任何 A/B 刷机实验必须在 `sys.boot_completed=1` 后立刻全量采集 §6-E5 清单，并把采集内容与 boot_id 一起落盘；本轮失败的复现实验因缺少这一步，导致机制无法闭环。
6. **新增“补丁应用洁净度”门（本轮新增，源自 F30）**：任何进入设备候选的树，必须满足 `patch/apply rc==0`、`find -name '*.rej'` 为空、`fuzz==0`、无手改 `.work` 备份残留；失败镜像的 v2.3 KernelSU 树正是 `rc=1` + hunk 丢失 + `.rej` 被删，这种“看起来构建成功”的树会系统性污染因果归因。
7. **新增“版本可解析”门**：KernelSU/SukiSU 树必须能给出非 `unknown` 的版本自述（失败镜像为 `v4.2.0-SukiSU-Ultra-unknown@unknown`），否则视为不可复现的构建，禁止进入设备候选。
8. **新增“启动期日志可取证”门**：刷机后第一次采集必须证明拿到了 `[0.000000] Booting Linux` 行（`device-collector.sh` 的 `boot-start presence check` 小节会自动给出计数）；拿不到就不得对该 boot 作任何“开机阶段机制”结论。

---

## 8. 证据索引

主报告：本文件。原始证据目录：`source-rebuild/audit-v22-vs-v23-20260918/`

| 文件 | 内容 |
| --- | --- |
| `perfile/SUMMARY.txt`、`perfile/diff-*.txt`、`perfile/own-*.txt` | 两棵保留树 24 个 hook 文件的 SHA-256 与逐文件 diff（F1–F5） |
| `diff-fs_susfs.c.txt`、`diff-include_linux_susfs.h.txt` | `susfs.c` / `susfs.h` 差异全文 |
| `upstream-v22-to-v23-full.diff`、`compact-50-kernelpatch.diff`、`compact-ksu-patch.diff`、`seg-*.diff` | 上游 `e7b2852`(v2.2.0)→`937215c` 全量 diff 及其分段 |
| `UPSTREAM-COMMIT-MAP.md`（+`_scratch/`） | 22 个 commit 的分组、门控分析、非 root 路径排序、缺陷清单 |
| `embedded-config-stable-v22.txt`、`embedded-config-failed-v23.txt`、`embedded-config-delta.txt` | 两枚镜像内嵌 IKCONFIG 及其 4 行差异（F6） |
| `extract-embedded-config.py` | 内嵌 config/版本串提取脚本（可复用于刷机前自检） |
| `strings-v22-ksu.txt`、`strings-v23-ksu.txt`、`strings-only-*.txt`、`allstrings-*.txt` | 镜像字符串集合与差集（F13/F15） |
| `run-wsl-v22-vs-v23.sh`、`run-wsl-perfile.sh`、`run-wsl-strings-delta.sh`、`run-wsl-allstrings.sh`、`run-wsl-fragment-provenance.sh`、`run-wsl-gki-protect-strings.sh` | 只读比对脚本 |
| `config-fragment-provenance.txt` | 4 个配置键在 defconfig/BUILD 中的来源 |
| `targets-e7b2852.txt`、`targets-937215c.txt` | 上游 v2.2/v2.3 补丁目标文件集合 |
| `DEVICE-EVIDENCE.md` | 三态设备证据对比、时间线、观测缺口 |
| `WORKING-BOOT-BASELINE.md`（+`_bootmods.txt`/`_devmods.txt`） | 2026-09-14 工作 boot 全量 dmesg 基线、模块加载面、IPA/rmnet 里程碑链、SELinux 拒绝分布、复现采集清单 |
| `device-collector.sh` / `device-check-v2.ps1` | 本轮交付的失败态取证两件套（已过 `sh -n` 与 PowerShell 语法检查；内置 IPA/rmnet 里程碑判定与健康参考值） |
| `KSU-SIDE-DIFF.md` | KernelSU/SukiSU 侧逐文件差异与机制排序 |
| `CONFIG-DELTA-AUDIT.md` | 4 个配置键语义与作用域判定 |
| `BINARY-DIFF.md` | 两枚镜像的符号/字符串级差分与镜像↔源码对应关系 |
| `USERSPACE-MODULE-AUDIT.md` | `ksu_module_susfs` / `ksu_susfs` 开机行为与版本门控 |
| `MODULE-SYMBOL-TEST.md`（+ 列表文件） | 厂商模块导入符号 vs 候选内核导出/保护集合的可加载性判定 |

（子代理报告在落盘后并入本索引；若某文件缺失，以 §4/§5 中标注的原始日志与脚本为准。）
