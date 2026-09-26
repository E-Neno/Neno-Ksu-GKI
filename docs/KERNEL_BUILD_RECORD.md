# Kernel Build Record — 当前内核构建类工程正本

> **状态：ACTIVE / MUST READ**
>
> 本文件是当前内核构建、配置、补丁、模块、boot 产物和版本谱系的操作正本。任何内核类工程开始前必须先读取本文件；任何构建、配置修改、源码修改、补丁修改、工具链修改、产物重生成或设备验收完成后，必须在本文件追加一条记录。历史审计文档仍保留，但不得覆盖本文件的当前裁决。

- 首次建立：2026-09-20 +08:00
- 最近复核：2026-09-24（exact pagewalk boot_a 刷入、P4/G1、remaining acceptance 与 capability/usage documentation）
- 项目：`D:\Neno-Ksu-GKI`
- 相关设备：Redmi K80 Pro / `miro`
- 当前稳定 SUSFS 线：v2.2；v2.3 候选线标记为 `RUNTIME_REJECTED`，不得作为新候选基底。

## 1. 当前设备运行内核：以实机输出为准

当前快照来自 2026-09-24 刷入后设备 MCP 只读验收；刷前历史快照见下方后续版本谱系条目：

```text
uname -r:
6.6.77-android15-8-gca30f3b4bef6-abogki440974771-4k

/proc/version:
Linux version 6.6.77-android15-8-gca30f3b4bef6-abogki440974771-4k (kleaf@build-host) (Android (11368308, +pgo, +bolt, +lto, +mlgo, based on r510928) clang version 18.0.0 (https://android.googlesource.com/toolchain/llvm-project 477610d4d0d988e69dbc3fae4fe86bff3f07f2b5), LLD 18.0.0) #1 SMP PREEMPT Mon Sep  1 06:06:55 UTC 2025

uname -a:
Linux localhost 6.6.77-android15-8-gca30f3b4bef6-abogki440974771-4k #1 SMP PREEMPT Mon Sep  1 06:06:55 UTC 2025 aarch64 Toybox

ro.bootimage.build.fingerprint:
Redmi/miro/miro:15/AQ3A.250226.002/OS3.0.303.0.WOMCNXM:user/release-keys

ro.build.version.incremental:
OS3.0.303.0.WOMCNXM

ro.boot.slot_suffix:
_a

boot_id:
c2cc93f2-f69f-42be-8c01-a4857db8345d

/dev/block/by-name/boot_a SHA-256:
7bb3820d242bba9e367935a79e8f298820b6cfffd405c4904c4bde0f70bf9ccc
```

### 1.1 读取规则

- 当前设备内核大版本和 ABI 目标：**Linux 6.6.77 / AArch64 / 4K**。
- `uname -r`、`/proc/version`、boot fingerprint 是不同来源字段；当前记录保留原值，不把它们强行拼成一个未经证明的 exact source/build 标识。
- 当前 `/proc/version` 与刷入 Image 的 stock-effective banner 完全一致；设备分区 hash 与 exact boot 候选相同。banner 一致不等于完整 stock source/Kleaf byte identity。
- 6.6.30 只属于公开 Xiaomi 源码 stand-in/对象级诊断线，不是设备当前运行内核。

## 2. MCA 纠正：当前项目构建不使用 MCA

### 2.1 当前有效结论

**当前定制构建链和 boot 内核均不引用 MCA。** 不得把 MCA 源码、MCA 模块、`private_mca_source=missing` 或 Xiaomi MCA 私有树写成当前内核构建依赖、缺失输入、阻塞项或必须恢复的源码。

已完成的增量核实：

- 7 份 config：`mca` 0 命中；
- 24 个构建日志：MCA 0 命中；
- L-A/L-B/Kleaf 产物模块列表：MCA 0 命中；
- 当前构建脚本与 manifest：MCA 0 命中；
- boot 内核 config/kallsyms/定向字符串：无真实 MCA 构建引用。

设备侧若看到 `mca*.ko`，那是 Xiaomi 原厂 vendor 层预编译模块的 stock 运行态，不是本项目源码、构建输入或 boot 内核功能。当前实机只读快照显示 `/proc/modules` 中 46 个 `mca*` 模块；该事实不得反推为“本项目使用过 MCA”。

`private_mca_source=missing` 只属于 2026-08-29 恢复期旧记录 `diagnostic-recovery-androidclang-20260829/metadata/source-revisions.txt:15` 及其历史派生文档；它已从当前有效构建结论中移除。历史证据可以保留，不能重新提升为当前 blocker。

### 2.2 MCA 相关禁用表述

禁止写：

```text
当前 6.6.77 构建缺 MCA 源码
当前 boot 因为 MCA 源码缺失而无法闭合
需要恢复 MCA 私有源码才能继续构建
```

应写：

```text
当前项目构建链不使用 MCA；设备 vendor 层的原厂 mca*.ko 与本项目构建无关。
```

## 3. 6.6.77 构建输入与谱系

### 3.1 已找到的 6.6.77 输入

WSL 工作区：

```text
/home/hxie7/code/miro-sukisu/android15-6.6-2025-03-clean-workspace/
├── source-rebuild/candidate-gki/
├── source-rebuild/candidate-gki-susfs-full-20260906/
├── source-rebuild/candidate-gki-susfs-v22-native-scan-work-20260919/
└── source-rebuild/gki-common-android15-6.6-2025-03/
```

- `Makefile`：`SUBLEVEL=77`；
- common base：`8d05d8f2439f6a6659b324db458b27fb2f53bb50`；
- 设备 boot config：`D:\Neno-Ksu-GKI\source-rebuild\device-boot-6.6.77.config`，SHA-256 前缀 `1B72D252...`；
- WSL generated headers：`out/recovery-androidclang/include/generated/`，含 `autoconf.h`、`utsrelease.h`、`compile.h`、`bounds.h`、`asm-offsets.h`、`vdso-offsets.h`、`uapi/` 等；
- make 线 `Module.symvers`：1,027,521 B，SHA-256 前缀 `C88C7BB6...`；
- Kleaf 线 `Module.symvers`：560,102 B，SHA-256 前缀 `9FA9B23F...` / `E6CED560...`；
- WSL Android toolchain：`prebuilts/clang/host/linux-x86/clang-r510928`，clang 18.0.0；
- D: 侧工具链归档：`D:\Neno-Ksu-GKI\source-rebuild\android-clang-r510928.tar.gz`。

### 3.2 三条 6.6.77 构建线

| 线 | 用途 | 主要产物/状态 |
|---|---|---|
| L-A | make 诊断线 | release `6.6.77-4k-g8d05d8f2439f-dirty`；Image SHA 前缀 `53743930...`；离线诊断 |
| L-B | controlled-hybrid-j2 | release 同上；Image SHA 前缀 `F2D10452...`；`hybrid-reproducible-diagnostic-not-flashable` |
| L-C | Kleaf/GKI 恢复线 | `kleaf-bootstrap-20260901` / `kleaf-bootstrap-susfs-20260906`；dist 产物存在；不得自动等同于设备 exact boot rebuild |

当前构建规则：

- 6.6.77 source/config/generated headers/Module.symvers/toolchain 已有实物，可以继续做可追溯构建和比较；
- 任何候选必须明确标注所属谱系、source commit、config hash、generated headers、symvers、toolchain、构建命令和产物 hash；
- 不能把 L-A、L-B、L-C 之间的产物混用；不能把某条线的 `System.map` 或 `Module.symvers` 当成另一条线的输入；
- `touch-btn-guard-prototype/Module.symvers` 为空文件，是占位件，禁止使用。

## 4. 当前构建入口

### 4.1 内核 6.6.77 输入/构建

具体入口随构建线记录，不得只写“编译了内核”：

```text
make 线：
make -C <candidate-gki> O=<out> ARCH=arm64 LLVM=<clang-r510928>/bin/ LLVM_IAS=1 Image modules

Kleaf 线：
//common:kernel_aarch64_dist
```

每次执行必须记录：

```text
source_tree
source_commit
source_dirty_state
config_path + sha256
out_dir
compiler + version
build_command
Module.symvers path + sha256
generated headers manifest/hash
Image/vmlinux/System.map/module outputs + sha256
flashable / not-flashable
设备动作：none / install / reboot / flash / validation
```

### 4.2 MemBridge C 栈

- 当前产品打包入口：`D:\Neno-Ksu-GKI\tools\membridge\product\build-lan-product.ps1`；它接收预编译的 worker/gateway/proxy/HWBP 并打包 KernelSU ZIP，**不编译 C**。
- 历史 C 编译配方：`D:\Neno-Ksu-GKI\tools\membridge\v2\build.ps1.pre-gateway-path-assert-20260818.work`；live `v2/build.ps1` 和 worker/gateway/common/protocol active source 当前仍按历史快照管理，不得将 `.work` 重命名冒充活动源码。
- MemBridge 当前来源、构建和实机证据：`D:\DeltaForce_Reverse\findings\wgcp-audit-20260920-live\AUDIT_REPORT.md`。

## 5. 构建/修改后的强制更新协议

任何以下动作完成后，都必须追加记录，不得只在聊天中报告：

- 内核源码、Kconfig、defconfig、config fragment、SUSFS/KernelSU patch 修改；
- generated headers、`Module.symvers`、toolchain、Kleaf/make 参数变化；
- worker/gateway/common/protocol 或 MemBridge 构建输入变化；
- 任何 Image、boot、vendor_dlkm、ko、KernelSU module 或 MemBridge ZIP 重建；
- 安装、重启、刷入、回滚或设备验收。

追加记录的最小字段：

```text
[UTC/local timestamp]
change_id / task
reason
source tree + commit + dirty state
config + hash
generated headers + hash/manifest
Module.symvers + hash
toolchain + version
build entrypoint + exact command
outputs + hashes
runtime/device action
verification result
rollback artifact
remaining uncertainty
```

原件和旧记录必须保留；修改本文件前先生成同目录 `.pre-*.work.md` 副本。当前记录的详细原始证据位于：

```text
D:\Neno-Ksu-GKI\findings\k66-77-provenance-20260920\REPORT.md
D:\Neno-Ksu-GKI\findings\k66-77-provenance-20260920\EVIDENCE-INDEX.md
D:\Neno-Ksu-GKI\findings\k66-77-provenance-20260920\incremental-no-mca-20260919\REPORT.md
D:\Neno-Ksu-GKI\findings\k66-77-provenance-20260920\incremental-no-mca-20260919\evidence\
D:\DeltaForce_Reverse\findings\wgcp-audit-20260920-live\AUDIT_REPORT.md
```

## 6. 当前记录变更日志

### 2026-09-19 — 下一阶段计划与活动输入再基线

- 本轮仅做只读核实与计划文档更新；未构建、未连接或修改设备、未刷机、未重启；
- 当前计划：`D:\Neno-Ksu-GKI\reports\hwbp-pagewalk-audit-20260916\codex-fix-20260916-024004\next-stage-plan-current.md`，SHA-256 `51D6256A85F9FDDD9B15848E501CAD0678D55A924E6BF2F04920D25DAE3773F9`；
- worker 已 byte-exact 复现到部署 SHA-256 `C4278EA4...`；gateway 原 stack-capture 世代源码仍缺，最佳重建 `D7FD1350...` 非 byte-identical，残差限定在 `validate_observer_record` +12 B 与 `gateway_loop` +40 B；
- WSL 实际发行版为 `Ubuntu-24.04`；6.6.77 v2.2 目标树 `candidate-gki-susfs-v22-native-scan-work-20260919` 已重新只读核对存在，HEAD `8d05d8f2439f6a6659b324db458b27fb2f53bb50`，`SUBLEVEL=77`；构建前必须重复执行存在性/身份 preflight；
- 纠正旧冻结表：`B79FBCF7...` 属于 2026-09-16 的 `membridge_client.py`，不是 `test_membridge_client.py`；现行已记录 L3 集成版本分别为 `membridge_client.py` = `133B447E907677ECA1BBECF5E30F2A32ACA87BF89BAB088D320B3DCE29897DAD`、`test_membridge_client.py` = `A90D4F25DEB6A1AD5B038144C66284F520A0F65269DCDDDA04C089000D87D149`；read-backend 冻结 C/UAPI 未变；
- host 侧后续以现行 client/test 重新基线，保留 09-16/09-18 `.work` 备份作为回归与回滚；任何无法映射到已记录任务和备份锚的漂移均为 NO-GO；
- no-MCA 增量报告 SHA 前缀勘误为 `698B0655924E...`。

### 2026-09-20 06:33:14 +08:00 — 实机运行基线复核

- 只读通道：zcr521 MCP / LAN MemBridge；无 ADB 数据面；
- 记录 `uname -r`、`/proc/version`、boot fingerprint、slot；
- 设备未重启、未刷入、未安装、未改 SUSFS/Overlay/LAN；
- 设备当前大版本确认：Linux 6.6.77 / AArch64 / 4K。

### 2026-09-20 — no-MCA 增量核实

- DeepSeek Max 子代理执行只读增量审计；未创建子代理/会话；
- 结论：当前构建链和 boot 内核不使用 MCA；vendor 层原厂预编译模块与本项目无关；
- 主报告已修订，旧报告保留为 `.pre-no-mca-20260919.work` 回滚件；
- 报告 SHA-256：`698B0655924E...`（增量报告）；主报告当前 SHA-256 前缀 `C63CBED0...`；
- 详见：`incremental-no-mca-20260919/REPORT.md`。

### 2026-09-20 — 6.6.77 provenance 补查

- 已找到 6.6.77 source/config/generated headers/Module.symvers/toolchain/build manifest 的实物；
- 结论从“没有 6.6.77 构建输入”纠正为“输入已找到；不同构建线必须分层，设备 runtime banner 与离线候选不能强行等同”；
- MCA 不属于当前构建依赖，历史 `private_mca_source=missing` 不再作为当前 blocker。

## 7. 每次内核工程启动时的默认读取顺序

1. 本文件 `D:\Neno-Ksu-GKI\docs\KERNEL_BUILD_RECORD.md`；
2. `D:\Neno-Ksu-GKI\docs\PROJECT_RECORD_CONSOLIDATED_20260918.md`；
3. `D:\Neno-Ksu-GKI\docs\KERNEL_VERSION_AND_MODULE_COMPATIBILITY_20260918.md`；
4. 当前任务指定的 build manifest / source revision / evidence 目录；
5. 历史 `.work`、recovery、旧审计材料只能作为证据，不得覆盖本文件。

## 8. 当前未闭合项

- `uname -r` 与 `/proc/version` 的 release/banner 不同，当前记录保留二者，未未经证据强行合并；
- 设备 stable boot 与每条离线候选构建线的 exact source-to-Image 字节级绑定仍需按具体产物证据判断；
- 这不是 MCA 缺失问题；不得重新引入 MCA 作为 blocker；
- 任何新结论必须附 source/config/toolchain/build/output/runtime 上下文。


### 2026-09-20 — pagewalk-only Phase 3 isolated line: offline build and closure audit

- 操作范围：仅在独立副本 `candidate-gki-pagewalk-only-work-20260920` 上进行；稳定树未修改、未构建、未安装、未刷机、未重启；设备动作 `none`。
- rollback：`D:\Neno-Ksu-GKI\docs\KERNEL_BUILD_RECORD.pre-pagewalk-phase3-20260920.work.md`；SHA-256 `84E5EA78F344C65DB046D4D07122AB0FD1EE20CFDF748DBD202E0760A4028689`。
- source tree：`/home/hxie7/code/miro-sukisu/android15-6.6-2025-03-clean-workspace/source-rebuild/candidate-gki-pagewalk-only-work-20260920`；HEAD `8d05d8f2439f6a6659b324db458b27fb2f53bb50`；继承的 SUSFS/KSU 工作树状态保留，pagewalk-only 新增闭包在该副本内。
- rollback tree：`/home/hxie7/code/miro-sukisu/android15-6.6-2025-03-clean-workspace/source-rebuild/candidate-gki-pagewalk-only-pre-phase3-20260920`；HEAD 同上；原件保留。
- canonical pagewalk：A，`D:\Neno-Ksu-GKI\tools\hwbp\kernel\hwbp.c`，SHA-256 `CD67590C1F3943260188499257E17D4AECBA8788BF3691E96D5D24900DECD51F`；B 被排除，理由及 M 编译等价证据见 `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-only-phase3-manifest.json`。
- KSU/SUSFS：固定 `KernelSU 93b560056ca72c350e597462b2f02063e9c62284` + SUSFS `v2.2.0` + 本地适配；未合入远程候选。
- config：`out/pagewalk-only-20260920/.config`；SHA-256 `E357BBBC914238FF814A6130C75C76D32939C6363EF4F3EE31B5D17E13B5B20A`；`CONFIG_ANDROID_PAGEWALK=y`；`CONFIG_ANDROID_HWBP`、`CONFIG_ANDROID_HWBP_MEM_READ`、`CONFIG_MEM_RW` 未启用；KSU/SUSFS 有效启用项保持不变。
- config gate：针对 `CONFIG_KSU_SUSFS*` 的受限字面 diff 精确为 **2 条 input-only undefined legacy not-set 符号行**：`CONFIG_KSU_SUSFS_DISABLE_INIT` 与 `CONFIG_KSU_SUSFS_SETRESUID_HOOK`。当前、pre-Phase-3、稳定三棵树的 `KernelSU/kernel/Kconfig` 哈希相同，均不定义这两项；最终 generated `.config` 同样不含这两项。当前 Kconfig 定义并启用的 SUSFS 相关符号共 10 项，值全部与设备输入一致；defined-but-disabled 为 0。因此准确口径是“1 个差异类别 / 2 条字面符号行”，字面完全一致门禁仍为 `NO-GO`。
- generated inputs：来源 `source-rebuild/out/recovery-androidclang/include/generated/`、对应 `arch/arm64/include/generated/`、`Module.symvers`；本线 output `Module.symvers` SHA-256 `4CD144C38E1AFCC7C5EAC55C9668193BC96E527D82BE9E2B303365D3F25C2C86`。
- toolchain：`prebuilts/clang/host/linux-x86/clang-r510928`；LLVM/clang 18 系列；命令：`make -C <tree> O=<out> ARCH=arm64 LLVM=<clang-r510928>/bin/ LLVM_IAS=1 Image modules`。
- build result：最终离线构建 `PASS`，完整日志 `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\phase3-build-20260920-final.log`；release `6.6.77-4k-g8d05d8f2439f-dirty`。
- outputs：
  - `Image` 36,456,960 B，SHA-256 `8FE7A3EBDECB87A7211C2ED14DA720EC428A3861D6B631EDB51E0415355173CA`；
  - `vmlinux` 179,684,488 B，SHA-256 `77A111169ACE2C0539DB5DE5B69020B0F57E1D539D4B087255A6C3929057ECC2`；
  - `System.map` 5,135,886 B，SHA-256 `C6F44EF7C2464A669105F25A0327B655749864598382F8F2197F1FA003FA142E`；
  - pagewalk object 194,960 B，SHA-256 `7AA9C5ED39BFBFF8CE60FFF67C04DE75CD424AF5BC0FD8EA4057FC7969E159EA`；
  - pagewalk built-in archive 140 B，SHA-256 `F7D11EA208CCB2AA921A2A4AE2149615E149E401B896C7E2A9EF873D47615547`。
- userland：独立 `tools/pagewalk/pagewalk_protocol.py` / `pagewalk_client.py` 已创建；ABI layout self-test 和 Python `py_compile` 均通过；尚未接入稳定线 MemBridge/Gateway，也未触设备。
- closure gate：旧 `CONFIG_ANDROID_HWBP`、`HWBP_V2_*`、`hwbp_ptrace_observer_notify`、`drivers/misc/hwbp`、专用 `drivers/mem_rw`、`/dev/mem_rw`、`MEM_RW_WRITE`、`HWBP_OP_*` 引用均为 0；generic kernel symbols containing `mem_rw` 不属于旧 MemBridge 闭包。
- final status：离线 pagewalk-only kernel build `PASS`；SUSFS 字面配置 gate、用户态协议集成、vendor ABI/boot/vendor_boot/dtbo/AVB 产物门禁仍未闭合；设备动作保持 `none`；flash/install/reboot `NO-GO`。

### 2026-09-20 — pagewalk-only Phase 3 final artifact record correction

- Final manifest: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-only-phase3-manifest.json`; SHA-256 `B20B9AD26A3680EBD6E33D65456CCCC923D23C0921E0787F37DDCB5AD9E20F02`.
- Final report: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\PHASE3_FINAL_REPORT_20260920.md`; SHA-256 `66D22E62E8CBF04A4B99529789754149DC36D00077CC9F9CC8BA87083FA44F94`.
- Final build log: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\phase3-build-20260920-final.log`; exit `0`.
- The final generated `.config` was rebuilt from the pagewalk-only source after removing dedicated `mem_rw` registration and after restoring the two stale HWBP hook files to HEAD. Stable tree status remained byte-for-byte equal to the frozen status file.
- Remaining hard gate is unchanged: literal SUSFS comparison against the device boot input has two input-only undefined legacy not-set lines (`CONFIG_KSU_SUSFS_DISABLE_INIT` and `CONFIG_KSU_SUSFS_SETRESUID_HOOK`) absent from current Kconfig and the final generated config; all 10 currently defined active SUSFS values are preserved. Vendor ABI/boot artifact gates and runtime userland integration remain open. No device action occurred.

### 2026-09-20 — pagewalk-only SUSFS config-lineage correction

- Scope: documentation/config-lineage correction only. No source edit, rebuild, module packaging, device connection, install, flash, or reboot occurred.
- Copy-first rollback: `D:\Neno-Ksu-GKI\docs\KERNEL_BUILD_RECORD.pre-pagewalk-config-lineage-correction-20260920.work.md`; SHA-256 `3CEB7CD7DEC573467EEDD5A98F8050DCBD754010DA207267E5713B93AA8E9048`.
- Report rollback: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\PHASE3_FINAL_REPORT_20260920.pre-config-lineage-correction-20260920.work.md`; SHA-256 `08C42AA637F07CE41393D0EC0E34AC21F6E99390CE7FF41096EB9054602B6FB8`.
- Manifest rollback: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-only-phase3-manifest.pre-config-lineage-correction-20260920.work.json`; SHA-256 `E5132CA37F8D056187E21BE7421C7D4662EF3C92886452ED576EF65BC56D8709`.
- Classification report: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\SUSFS_CONFIG_LINEAGE_AUDIT_20260920.md`; SHA-256 `E250A48B837BD13D6736BDADD5E723C12E9F9CC8F422DF17DAA60E52C2E8A46D`.
- Machine-readable classification: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\susfs-config-classification-20260920.json`; SHA-256 `453B9273A93ABFEC85F4A2641D29D2482FAE32BEC5512C97B86E76FAE8E0318D`.
- Classification: active `10`; defined-but-disabled `0`; undefined-legacy-input `2` (`CONFIG_KSU_SUSFS_DISABLE_INIT`, `CONFIG_KSU_SUSFS_SETRESUID_HOOK`). Effective active SUSFS values are preserved; literal equality remains `NO-GO` pending a separate lineage acceptance decision.
- Provenance correction: `pagewalk-final.config.20260920` SHA-256 `92C4FC6D1CC6B9D54E917639CCBAA2374354926C64ECBDCE8372E814F2669DB0` is byte-identical to `out/pagewalk-only-20260920/.config.old`; it is the immediate pre-final-sync intermediate, not the recorded final `.config` (`E357BBBC914238FF814A6130C75C76D32939C6363EF4F3EE31B5D17E13B5B20A`).
- Updated manifest SHA-256: `72F4B37153E8632C856DDA9922D445E4FAB4C7DA5850C264801ACC7017B02FDD`.
- Updated Phase 3 report SHA-256: `A23C57851B2E94293BC102EE68E1A8C0E4C3193AD2F47F4F139F7E5D4D219332`.
- Final status remains unchanged: offline pagewalk-only build `PASS`; literal SUSFS config gate, userland runtime integration, vendor ABI/vendor_boot/dtbo/AVB, and clean-reset reproduction remain open; device action `none`; flash/install/reboot `NO-GO`.

### 2026-09-20 — pagewalk-only local userland fixture

- Scope: pagewalk-only work tree and documentation only. Stable tree unchanged; no kernel rebuild, module packaging, `/dev/pagewalk` open, MemBridge/Gateway connection, device action, install, flash, or reboot.
- Copy-first record rollback: `D:\Neno-Ksu-GKI\docs\KERNEL_BUILD_RECORD.pre-pagewalk-userland-fixture-20260920.work.md`; SHA-256 `4C933616CCC563582D16E1987DB0634A05B652B8DAA73F1ADBB730D371850D14`.
- Report rollback: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\PHASE3_FINAL_REPORT_20260920.pre-userland-fixture-20260920.work.md`; SHA-256 `A23C57851B2E94293BC102EE68E1A8C0E4C3193AD2F47F4F139F7E5D4D219332`.
- Manifest rollback: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-only-phase3-manifest.pre-userland-fixture-20260920.work.json`; SHA-256 `72F4B37153E8632C856DDA9922D445E4FAB4C7DA5850C264801ACC7017B02FDD`.
- Added `tools/pagewalk/test_pagewalk_client.py`; SHA-256 `84EE890CB957FEC87442DD8FB51FBE3A612324CAC24B5EF426975853F6D9C09E`.
- Test command: `cd <tree>/tools/pagewalk && PYTHONDONTWRITEBYTECODE=1 python3 -m unittest -v test_pagewalk_client.py`.
- Result: `PASS`, 9/9 tests. Coverage: query, session lifecycle, process find, PID/starttime mismatch fail-closed, target validate/close, paginated maps, resident-only batch read, per-item fault status, errno wrapping, exact ioctl sequence.
- Log: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-userland-fixture-20260920.log`; SHA-256 `699E85C4C7DA8089B80E50F5FBB03618A2C817AEA3854CB7431D330A9F6D6EF0`.
- Updated manifest SHA-256: `B20B9AD26A3680EBD6E33D65456CCCC923D23C0921E0787F37DDCB5AD9E20F02`.
- Updated report SHA-256: `66D22E62E8CBF04A4B99529789754149DC36D00077CC9F9CC8BA87083FA44F94`.
- Gate impact: local direct-control fixture is now `PASS`; runtime device/Gateway integration remains `OPEN`; flash/install/reboot remains `NO-GO`.

### 2026-09-20 — pagewalk guarded-build wrapper memory hardening

- Scope: guarded build entry only; stable kernel tree, device state, Gateway, Feed and Overlay were not modified or controlled.
- Copy-first rollback: `D:\Neno-Ksu-GKI\docs\KERNEL_BUILD_RECORD.pre-pagewalk-memory-guard-20260920.work.md`; wrapper rollback: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\invoke-pagewalk-build-guarded-20260920.pre-20260921-continue-memory-guard.work.ps1` and syntax-fix snapshot.
- Wrapper SHA-256: `B2CE2083F71C0EAE70548C4284C39BDD1C5E9B3429439DB6E068F8676E2B7F78`.
- Removed Gateway health/process checks from the active wrapper path; the build requires only host/WSL memory and no existing pagewalk build.
- Jobs remains hard-limited to 1; WSL MemAvailable parsing now strips NUL bytes and uses the correct PowerShell regex.
- Start gate: Windows free physical memory `>=4.0 GiB` for the first guarded attempt; measured peak dropped free memory to `1.770 GiB`, so the active wrapper is now tightened to `>=6.0 GiB`; runtime abort floor is now `2.5 GiB`, commit headroom remains `>=8.0 GiB` at start and `4.0 GiB` at runtime; per-process virtual-memory limit remains `4 GiB` in the Linux script.
- CheckOnly evidence: D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-build-memory-preflight-20260920.json, passed with Windows free 4.741 GiB, commit headroom 12.943 GiB, WSL available 7.137 GiB.
- Build action remains offline SamePath only; no install, flash, reboot or device action.

### 2026-09-20 — pagewalk SamePath attempt stopped by memory guard

- Scope: one offline SamePath reproducibility attempt on the isolated pagewalk-only output; no stable-tree, device, Gateway, Feed or Overlay mutation/control.
- Preflight passed at start with Windows free 4.109 GiB, commit headroom 12.315 GiB, WSL available 7.129 GiB, Jobs=1.
- Runtime evidence: D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-build-memory-runtime-20260920.json; minimum Windows free 1.770 GiB, minimum commit headroom 9.729 GiB, abort reason windows_free_below_2_GiB, wrapper exit 93.
- The guard terminated only the pagewalk wrapper/compile pattern. No matching pagewalk processes remain; Gateway was not queried or stopped.
- Build log: D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-r510928-samepath-rebuild-20260920.log; the stopped point was generated-header work before the kernel image completed.
- Partial output was preserved at out/pagewalk-only-r510928-repro-a-aborted-20260921; rollback output out/pagewalk-only-r510928-repro-b-20260920 remains intact with Image present.
- Wrapper hardening after the measured peak: active start gate >=6.0 GiB Windows free physical memory; runtime free-memory floor 2.5 GiB; Jobs remains hard-limited to 1.
- Status: no successful SamePath rebuild yet; do not retry until the stricter preflight passes. No install, flash, reboot or device action.

### 2026-09-20 — explicit no-memory-gate pagewalk SamePath run requested

- User-directed change: remove host/WSL memory preflight, runtime memory abort, ulimit -v, and preflight token checks for this isolated pagewalk-only build attempt.
- Active script: D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\rebuild-pagewalk-r510928-samepath-20260920.sh; SHA-256 8A022ACFD9FD3B679A8295E28F8DAE74AACE040024AEDF70A03854F94F1B8727.
- Concurrency: PAGEWALK_JOBS=2 / make -j2; no Gateway/Feed/Overlay lifecycle calls.
- Retained only bounded output-path/rollback checks in the shell script; stable tree, device, install, flash and reboot remain untouched.
- Previous aborted output was preserved separately before the SamePath script resets its A output.

### 2026-09-20 — physical page-table walker W1/W2 narrow compile

- Scope: isolated pagewalk-only work tree source change and narrow object compile only. Stable tree, device state, Gateway, Feed and Overlay were not modified or controlled; no install, flash or reboot occurred.
- Work tree: `\\wsl.localhost\Ubuntu-24.04\home\hxie7\code\miro-sukisu\android15-6.6-2025-03-clean-workspace\source-rebuild\candidate-gki-pagewalk-only-work-20260920`.
- Copy-first rollback: `drivers/misc/pagewalk/pagewalk.c.pre-physical-pa-walk-20260920-v2.work`; original SHA-256 `4B1A9B71166E8A49F622F029F5A87701C434AFF5A80B6D797E0AA59DACD69D24`; `drivers/misc/pagewalk/Kconfig.pre-physical-pagewalk-w12-20260920.work` preserves the pre-label-change Kconfig.
- Implemented W1/W2 in active `drivers/misc/pagewalk/pagewalk.c`: AArch64 `pgd_offset_pgd` → `p4d_offset` → `pud_offset` → `pmd_offset` → `pte_offset_kernel`; PTE PA extraction via `pte_val(pte) & PTE_ADDR_MASK`; PMD/PUD leaf block offset via `pmd_page_paddr`/`pud_page_paddr`; bounded physical read via `phys_to_virt` + `copy_from_kernel_nofault`; no write primitive.
- Active source SHA-256: `722322DDA8C227D960F8DB758612C7B367EF6D9974D0C1E7AB11DDD15965A6F1`. Active Kconfig SHA-256: `B0649282BD5450FDA11D57D95F2455D9AFF51CC0CFF49986F5F3F83BED7B2DE3`.
- Static translation gate: PASS. Active source contains no `find_vma`, `follow_page`, or `kmap_local_page`; those symbols remain only in dated rollback copies and old userland fixture labels.
- Build output: `out/pagewalk-physical-w12-20260920`; generated config has `CONFIG_ANDROID_PAGEWALK=y`.
- Build command: `make -C <tree> O=<out> ARCH=arm64 LLVM=<clang-r510928>/bin/ LLVM_IAS=1 -j2 drivers/misc/pagewalk/pagewalk.o` after `olddefconfig`.
- Build result: PASS; object `drivers/misc/pagewalk/pagewalk.o`, 192152 B, SHA-256 `005F0CC70CF278D3C7B8BED4F615738EEF8FCB30F654D074F3151DB71B2C8A12`. Log: `<tree>/out/pagewalk-physical-w12-20260920/compile.log`, SHA-256 `780F32BCACB368CE0879FBB1C730A0134CBF97EA866DFE9C0A9B285EBD2181C6`.
- Gate status: W1/W2 source and narrow compile `PASS`; W3 PA cache, W4/W7 explicit physical-read/buffer contract, W6 lock layering, W8 status taxonomy, W9 D-cache line cache and W10 VMA-gap search remain `OPEN`. This is not evidence of a full Image/modules build or runtime device validation.

### 2026-09-20 — physical page-table walker W3/W6/W7 narrow compile

- Scope: isolated pagewalk-only work tree source change and narrow object compile only. Stable tree, device state, Gateway, Feed and Overlay were not modified or controlled; no install, flash or reboot occurred.
- Copy-first rollback: `drivers/misc/pagewalk/pagewalk.c.pre-w6w7-20260921.work` preserves the pre-W6/W7 source; `drivers/misc/pagewalk/Kconfig.pre-physical-pagewalk-w6w7-20260920.work` preserves the pre-label Kconfig.
- W3: added a single-entry PA cache keyed by `session_id + pid + target starttime + VA page`; session clear and session begin invalidate it; cache store is rejected outside the active session. Cache hits still pass bounded physical-range validation before read.
- W6: read helper now has explicit `mm_locked`; `false` acquires/release `mmap_read_lock_killable`, `true` avoids recursive locking. Current batch path passes `false`.
- W7: physical read helper now has explicit `kernel_buf` and separate kernel/user destination handling. User destination uses a bounded PAGE_SIZE scratch buffer plus `copy_to_user`; current batch path passes `kernel_buf=true` and retains one final staged copyout.
- Active source SHA-256: `2A79456AF3A7B1B37CC96F27FE64EA2021AD448494D0B02E4C479D7A011AA710`; active Kconfig SHA-256: `B0649282BD5450FDA11D57D95F2455D9AFF51CC0CFF49986F5F3F83BED7B2DE3`.
- Build command: `make -C <tree> O=<out> ARCH=arm64 LLVM=<clang-r510928>/bin/ LLVM_IAS=1 -j2 drivers/misc/pagewalk/pagewalk.o` after `olddefconfig`.
- Build result: PASS; `CONFIG_ANDROID_PAGEWALK=y`; object `drivers/misc/pagewalk/pagewalk.o`, 195360 B, SHA-256 `7E8E057A035573162EA659D75310A78ECBA184659FC75D8EBCA1FD160F0E2461`. Log: `<tree>/out/pagewalk-physical-w12-20260920/compile.log`, SHA-256 `8EDDFA84150F5230B89BCD156275CCB1E034FEE1B5B91E6FA185F035B59D3E10`.
- Static gate: PASS; active source contains no `find_vma`, `follow_page`, or `kmap_local_page` translation path. Rollback copies and old fixture labels are excluded from the active gate.
- Gate status: W1/W2/W3/W6/W7 source and narrow compile `PASS`; W8 status taxonomy, W9 D-cache line cache and W10 VMA-gap search remain `OPEN`. No full Image/modules build or runtime device validation is claimed.

### 2026-09-20 — physical walker explicit PMD/PUD huge-leaf condition

- Scope: one-line W2 source refinement plus narrow pagewalk object compile. Stable tree, device state, Gateway, Feed and Overlay were untouched; no install, flash or reboot.
- W2 source now explicitly tests `pud_trans_huge(pud) || pud_leaf(pud)` and `pmd_trans_huge(pmd) || pmd_leaf(pmd)` before applying `pud_page_paddr`/`pmd_page_paddr` plus block offset. This remains a VA→PA translation branch; no VMA lookup or resident-page lookup was reintroduced.
- Active source SHA-256: `16A8A8085F5644F45643F7313F7DD68CA83E8CCBF24B26DB40D9FEC292BA1328`; object `drivers/misc/pagewalk/pagewalk.o`, 195360 B, SHA-256 `7E8E057A035573162EA659D75310A78ECBA184659FC75D8EBCA1FD160F0E2461`.
- Build result: PASS with `CONFIG_ANDROID_PAGEWALK=y`, clang-r510928, `ARCH=arm64`, `-j2`; log SHA-256 `8EDDFA84150F5230B89BCD156275CCB1E034FEE1B5B91E6FA185F035B59D3E10`.
- Gate status unchanged: W1/W2/W3/W6/W7 `PASS`; W8/W9/W10 `OPEN`; no full Image/modules build or runtime validation claimed.

### 2026-09-20 — physical walker W2 artifact hash correction

- Correction only: the preceding W2 entry carried the pre-refinement object hash. The final object after the explicit `pud_trans_huge`/`pmd_trans_huge` refinement is `drivers/misc/pagewalk/pagewalk.o`, 195360 B, SHA-256 `484D7617FF423A1FF8FCD6B7389E2C85D1768AD211401179FF79D0190CC4E8D0`.
- Final active source SHA-256 remains `16A8A8085F5644F45643F7313F7DD68CA83E8CCBF24B26DB40D9FEC292BA1328`; compile log SHA-256 remains `7ECDC81F744EF49BF43689252B95FFCA94F2CBFDEBB36C42AD59E9CBD0F3E523`.

### 2026-09-20 — physical pagewalk W8 special-page taxonomy source slice (compile deferred)

- Scope: continued only on the isolated candidate work tree; no stable-tree change, device action, install, flash, reboot, Gateway, Feed or Overlay control.
- Copy-first rollback: `drivers/misc/pagewalk/pagewalk.c.pre-w8-20260920.work`, `drivers/misc/pagewalk/pagewalk_uapi.h.pre-w8-20260920.work`, and dated userland fixture/protocol rollback copies under `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920`.
- W8 UAPI status constants added outside Linux's `MAX_ERRNO` range: `PAGEWALK_STATUS_SPECIAL_PTE=-4097`, `PAGEWALK_STATUS_VM_PFNMAP=-4098`, `PAGEWALK_STATUS_VM_IO=-4099`, `PAGEWALK_STATUS_VM_MIXEDMAP=-4100`, `PAGEWALK_STATUS_ZONE_DEVICE=-4101`, `PAGEWALK_STATUS_RESERVED_PAGE=-4102`, `PAGEWALK_STATUS_SLAB_PAGE=-4103`.
- The VA->PA primitive remains PGD/P4D/PUD/PMD/PTE traversal. `pte_special()` now annotates the extracted PA; `pagewalk_classify_special()` performs only auxiliary VMA/page-flag classification under the existing `mm` read lock. It never supplies or replaces the physical translation.
- VMA classification precedence is deterministic: `VM_PFNMAP`, then `VM_IO`, then `VM_MIXEDMAP`; page classification then checks zone-device, reserved and slab pages. Special mappings are rejected before PA cache store and physical read.
- Userland protocol mirror and fixture were updated. WSL fixture result: `10/10 PASS`, including six distinct special-status values and non-errno-range assertions.
- Active source SHA-256: `EFF2842562D967BA92807B4E9897A53EC8BFA3959E0C37270FD0C965D04B8C95`.
- Active UAPI SHA-256: `6D07890A81F1E8525BE4F7B33072A1B908E35FE502430360DAEC0DC5583796C2`.
- Userland protocol SHA-256: `E2B4F6AD9195F5857D351DC38E1FB211C1E3C2F070A0ECB7C5412B0A466DA118`; fixture SHA-256: `8862132C92618CD41AA1DEF6945B38CB7E0B8F7519057D61518EA2064C877491`.
- Narrow compile status: **DEFERRED by user request**. Two wrapper attempts failed before `make` due PowerShell-to-WSL quoting/argument construction; no valid compiler invocation or build result exists. No full Image/modules build was started.
- Gate status: W1/W2/W3/W6/W7 remain previously compiled `PASS`; W8 source/fixture slice implemented and fixture `PASS`, kernel compile pending; W9/W10 remain `OPEN`; runtime device validation is not claimed.


### 2026-09-20 — physical pagewalk W9 D-cache line-size source slice (compile deferred)

- Scope: candidate work tree only; no stable-tree change, device action, install, flash, reboot, Gateway, Feed or Overlay control.
- Copy-first rollback: `drivers/misc/pagewalk/pagewalk.c.pre-w9-20260920.work`; documentation rollback copies use `.pre-w9-20260920.work` beside the build record, handoff and plan.
- W9 added `pagewalk_dcache_line_size_cached()`. On AArch64, the assembler `dcache_line_size` macro is not a C callable API; the C path uses the kernel's safe `cache_line_size()` interface, validates positive power-of-two values no larger than `PAGE_SIZE`, falls back to `L1_CACHE_BYTES`, and publishes the result once with `cmpxchg`.
- `pagewalk_read_phys_nofault()` now bounds each nofault copy by both remaining bytes in the physical page and remaining bytes in the cache line. This does not cross a page, enlarge the requested range, add a write primitive, or alter VA-to-PA translation.
- W9 static gate: PASS. Verified cache header/API, cached helper, fallback validation, single publication, page clamp, cache-line clamp, nofault copy, PGD/P4D/PUD/PMD/PTE path, and absence of `follow_page()`/`kmap_local_page()` in active source.
- Active source SHA-256: `8D31816F88525C86C1C24B300382652B9C10441BABEF92CBCCCA33531A00F2DC`.
- Narrow compile status: **DEFERRED by user request**. No compiler invocation was started for W9; no object hash or compile PASS is claimed.
- Gate status: W1/W2/W3/W6/W7 remain previously compiled `PASS`; W8 source/fixture slice and W9 source/static slice are complete pending compile; W10 remains `OPEN`; runtime device validation is not claimed.

### 2026-09-20 — physical pagewalk W10 independent VMA-gap search (compile deferred)

- Scope: candidate work tree and isolated pagewalk userland fixture only; stable tree, device state, install, flash, reboot, Gateway, Feed and Overlay were untouched.
- Copy-first rollback: `drivers/misc/pagewalk/pagewalk.c.pre-w10-20260920.work`, `pagewalk_uapi.h.pre-w10-20260920.work`, and dated userland rollback copies under `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920`.
- W10 adds an explicit `PAGEWALK_TARGET_GAP` ioctl and `PAGEWALK_FEATURE_VMA_GAP` capability. The bounded query accepts `address` and `max_dist` up to `1ULL << 32`, and returns a half-open gap `[gap_start, gap_end)` plus `best_dist`.
- Kernel helpers implemented: `consider_vma_gap`, `try_adjacent_gaps`, and `search_vma_gaps`. Search covers the leading gap, inter-VMA gaps and trailing gap up to `mm->task_size`; ties retain the first lower-address gap. The operation holds a killable `mmap_read_lock` and performs no page-table walk, PA-cache access, physical read or write.
- Userland protocol/client/fixture were synchronized. `GapQuery` ABI size is 80 bytes. Fixture result: ABI layout `PASS`, `11/11 PASS`, including exact-gap and bounded `ENOENT` cases.
- W10 static gate: PASS. Confirmed helper reachability, VMA-iterator-only search, max-distance bound, task-size bound, ioctl dispatch, feature reporting, no connection to `pagewalk_walk_va_to_pa()`, and continued absence of `follow_page()`/`kmap_local_page()` in active source.
- Active source SHA-256: `065906411E5B938B96EE50FDE292E500CE3ECEE1B95576713BCF1CD054E5390F`.
- Active UAPI SHA-256: `795BD51F248133EF17CC049DF4464F511B9F14781BAEA72BA5C6DAF34AD6D46F`.
- Userland protocol/client/fixture SHA-256: `481F9286778597C3BA95709A7F12F12AC8FF83D0C4841C3FB55130F64752BAFD`, `15A4CA1074FCDC1EBF70DB0452A374CEC846871E498F57BB92E6B38A2B93C2F7`, `CB8D7451B93E2BC2993A8F505A00159A2F2AFAB0BE7C4419EC384FF6D471760D`.
- Narrow kernel compile: deferred by user request. No W10 compiler invocation, object hash or compile PASS is claimed. W8/W9/W10 source and fixture gates are complete; one later fresh-memory-preflight `-j2` narrow compile remains pending. No full Image/modules build or runtime device validation is claimed.

### 2026-09-21 — combined W8/W9/W10 narrow object compile

- Scope: candidate pagewalk-only work tree; no stable-tree change, device action, install, flash, reboot, Gateway, Feed or Overlay control. No full Image/modules build was started.
- Memory preflight: Windows free physical memory `5.13 GiB`; WSL `MemAvailable` `7,513,980 kB`; WSL swap free `8,388,608 kB`; no residual make/clang/pagewalk build processes. Build concurrency fixed at `-j2`.
- Build input: copied existing candidate `out/pagewalk-physical-w12-20260920/.config` into a new output directory, ran `olddefconfig`, confirmed `CONFIG_ARM64=y`, `CONFIG_MODULES=y`, `CONFIG_ANDROID_PAGEWALK=y`.
- Command: `make -C <candidate> O=<candidate>/out/pagewalk-physical-w10-20260921 ARCH=arm64 LLVM=<candidate>/prebuilts/clang/host/linux-x86/clang-r510928/bin LLVM_IAS=1 -j2 drivers/misc/pagewalk/pagewalk.o`.
- Result: **PASS**. Object: `out/pagewalk-physical-w10-20260921/drivers/misc/pagewalk/pagewalk.o`, size `206552` bytes, SHA-256 `2e29b9ca3b3bad38184b9ff511302f8be67cf94d5afb371320a04f945e84f425`.
- Compile log SHA-256: `3f07de3e06069bd92cdab8a864341bad6179d77af4957986df178f6061f602d6`; generated `.config` SHA-256: `e357bbbc914238ff814a6130c75c76d32939c6363ef4f3ee31b5d17e13b5b20a`.
- Diagnostic scan found no compiler warning/error diagnostics; matches for `error.h` and `str_error.o` are filenames/symbol names only.
- Post-build memory: Windows free physical memory `2.97 GiB`; WSL `MemAvailable` `7,463,664 kB`; WSL swap remained fully free. No residual build processes.
- Gate status: W1/W2/W3/W6/W7 previously compiled `PASS`; W8/W9/W10 source, static gates, fixtures and combined narrow object compile `PASS`. This remains insufficient for full Image/modules reproducibility or runtime/device validation.

### 2026-09-21 — DeepSeek provenance correction before r510928 narrow rebuild

- Scope: documentation/build-helper correction only; candidate source, stable tree, device state, Gateway, Feed and Overlay untouched.
- Copy-first rollback: `D:\Neno-Ksu-GKI\docs\KERNEL_BUILD_RECORD.pre-20260921-ds-toolchain-fix.work.md`, corresponding handoff/plan/script `.pre-20260921-ds-toolchain-fix.work` copies.
- DeepSeek read-only audit verdict: `CONDITIONAL`; no P0 in W8/W9/W10 physical-walk code, UAPI, fixture or VA→PA/VMA-gap separation.
- Provenance issue: the 2026-09-21 W10 object was built by system `Ubuntu clang 18.1.3` because the candidate-local clang path was absent and the `LLVM` value lacked a trailing slash. It remains syntax/compile evidence only and is not counted as r510928 provenance evidence.
- Correct toolchain verified at `/home/hxie7/code/miro-sukisu/android15-6.6-2025-03-clean-workspace/prebuilts/clang/host/linux-x86/clang-r510928/bin/`; first version line: Android clang 18.0.0 based on r510928.
- Normative make templates were corrected to use `LLVM=<clang-r510928>/bin/`; the W10 helper now uses the verified absolute toolchain path with a trailing slash, asserts the compiler version before make, and asserts `.config`/object compiler provenance after make.
- Memory decision: current Windows free physical memory was approximately 4 GiB with no build process, so the corrected narrow rebuild is selected at `-j1` with per-process virtual-memory cap and runtime monitoring. Full `Image modules` remains deferred until a separate memory-safe preflight.

### 2026-09-21 — corrected r510928 narrow pagewalk compile, j1, memory gate disabled by user

- Scope: isolated candidate pagewalk-only work tree and fresh narrow output only. Stable tree, device state, install, flash, reboot, Gateway, Feed and Overlay were untouched. No full `Image modules` build was started.
- The preceding guarded retry was stopped by its own memory floor at Windows free `2.07 GiB` (exit `93`); no target make/clang process remained. It is not counted as a compiler failure.
- User-directed build policy for this run: no memory preflight and no runtime memory abort; hard build concurrency `-j1`.
- Script: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\build-pagewalk-r510928-narrow-j1-no-memory-gate-20260921.sh`.
- Build output: `\\wsl.localhost\Ubuntu-24.04\home\hxie7\code\miro-sukisu\android15-6.6-2025-03-clean-workspace\source-rebuild\candidate-gki-pagewalk-only-work-20260920\out\pagewalk-physical-w10-r510928-j1-no-memory-gate-20260921`.
- Toolchain: `/home/hxie7/code/miro-sukisu/android15-6.6-2025-03-clean-workspace/prebuilts/clang/host/linux-x86/clang-r510928/bin/`; `.config` and ELF `.comment` both report Android clang based on `r510928`, version `18.0.0`.
- Command: `make -C <candidate> O=<out> ARCH=arm64 LLVM=<clang-r510928>/bin/ LLVM_IAS=1 -j1 drivers/misc/pagewalk/pagewalk.o`, after `olddefconfig`.
- Result: **PASS**. Object: `drivers/misc/pagewalk/pagewalk.o`, size `206968` bytes, SHA-256 `096e579c7a9219f30873ae999a873aa3c906ced8ccd09c9de870e5dbacb342c1`.
- Compile log SHA-256: `ffd090125b5fe72df34aa7ba69d5df82ef82cca418491e1cce024221dbef5b55`; generated `.config` SHA-256: `1ca95de6fc7bba94fb9efd4bf5f86d97a1ab47d5e434586a68aa9c8ddc5fa425`.
- `CONFIG_ARM64=y`, `CONFIG_MODULES=y`, and `CONFIG_ANDROID_PAGEWALK=y` were confirmed. Diagnostic scan found no compiler warning/error diagnostics.
- Post-build Windows free physical memory was `2.886 GiB`; WSL swap remained unused; no residual targeted make/clang processes were present.
- W8/W9/W10 source/static/fixture gates plus corrected r510928 narrow object provenance are now closed. Full Image/modules reproducibility and runtime/device validation remain unclaimed.

### 2026-09-21 — full Image/modules build with verified r510928, j1, no memory gate

- Scope: fresh output under the isolated candidate pagewalk-only tree. Stable tree, device state, install, flash, reboot, Gateway, Feed and Overlay were untouched. No runtime/device validation was performed.
- User-directed build policy: one compiler job (`-j1`), no memory gate and no runtime memory abort. The build was polled at one-minute intervals until the validation marker appeared.
- Script: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\build-pagewalk-full-r510928-j1-no-memory-gate-20260921.sh`.
- Output: `\\wsl.localhost\Ubuntu-24.04\home\hxie7\code\miro-sukisu\android15-6.6-2025-03-clean-workspace\source-rebuild\candidate-gki-pagewalk-only-work-20260920\out\pagewalk-full-r510928-j1-no-memory-gate-20260921`.
- Command: `make -C <candidate> O=<output> ARCH=arm64 LLVM=<clang-r510928>/bin/ LLVM_IAS=1 -j1 Image modules`, after copying the verified narrow `.config` and running `olddefconfig`.
- Result: **PASS**. Build validation completed at `2026-09-21 21:09:19 +08:00`.
- Required artifacts present and non-empty: `arch/arm64/boot/Image`, `vmlinux`, `System.map`, `Module.symvers`, `.config`, `include/generated/compile.h`, `include/generated/utsrelease.h`, `drivers/misc/pagewalk/pagewalk.o`, and `drivers/misc/pagewalk/built-in.a`.
- Hashes: `Image` `7cde84c96a32543d3d72a420bcb76d3b64549c41d4c16ce5ac40f48fd39bd35a`; `vmlinux` `e1ff6e25bdc09ceb353507bdc9a6a0db03e361d344e38e94ab56280b7c665833`; `System.map` `f686b8222951c94b35a919bb176a8a29af3b188e4b2e4bbebafc39b5d3cd4366`; `Module.symvers` `4cd144c38e1afcc7c5eac55c9668193bc96e527d82be9e2b303365d3f25c2c86`; pagewalk object `e048412c6133e720dc6a98dfd2e1aa956a8470c5e4c3888a9b88b7ca9dd100fb`.
- Provenance: `.config` `CONFIG_CC_VERSION_TEXT` and `vmlinux` ELF `.comment` both report Android clang based on `r510928`, version `18.0.0`. `CONFIG_ARM64=y`, `CONFIG_MODULES=y`, and `CONFIG_ANDROID_PAGEWALK=y` are present.
- Evidence: manifest `sha256-manifest.txt` SHA-256 `04717b0ca7acb289f3a6e619a40acfa126d6a587bebc0afb8dc5288cf065e02d`; full-build log SHA-256 `667af3ef94a41211a26cf5c83489132dffde64f09a22c9c0013fe94ee63c1836`.
- Diagnostic scan found no compiler warning/error diagnostics. WSL swap remained unused; no residual targeted `make`/`clang`/`ld.lld` process remained after completion.
- Gate status: W8/W9/W10 source/static/fixture, corrected r510928 narrow compile, and full `Image/modules` reproducibility are **PASS**. Module loading and runtime/device validation remain unclaimed.
- Post-build helper check: the generated shell helper had one CRLF on the final `exit 0` line, which caused a wrapper-level numeric-argument message after the successful validation. The helper was normalized to LF, `bash -n` now passes, and no build was rerun.

### 2026-09-21 — package full Image into Android boot v4 container

- Scope: local packaging only; source boot and raw `Image` were preserved. No install, flash, reboot, device, Gateway, Feed or Overlay action occurred.
- Script: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\package-pagewalk-boot-r510928-j1-20260921.py`.
- Source boot container: `D:\Neno-Ksu-GKI\build\boot-images\device-backups\boot-device-current-boot_a-20260906-035856.img`.
- Source raw Image: `D:\Neno-Ksu-GKI\build\boot-images\staging\pagewalk-full-r510928-j1-20260921\Image`, SHA-256 `7cde84c96a32543d3d72a420bcb76d3b64549c41d4c16ce5ac40f48fd39bd35a`.
- Output: `D:\Neno-Ksu-GKI\build\boot-images\candidates\boot-pagewalk-full-r510928-j1-20260921.img`.
- Container validation: Android boot header v4, `header_size=1584`, kernel payload offset `0x1000`, `kernel_size=36588032`, `ramdisk_size=0`. All bytes outside the kernel payload are unchanged; embedded kernel SHA-256 equals the raw Image SHA-256.
- Output boot SHA-256: `34de5d778290e3fd18b570f78b5bf7b3121bcbed486963cb36592d29988e5b39`.
- Manifest: `D:\Neno-Ksu-GKI\build\boot-images\candidates\boot-pagewalk-full-r510928-j1-20260921.manifest.json`; report: `D:\Neno-Ksu-GKI\build\boot-images\candidates\boot-pagewalk-full-r510928-j1-20260921.package-report.txt`.
- Classification: `built_not_flashed`; device/runtime acceptance is not claimed.

### 2026-09-21 — first-device read-only pagewalk E2E smoke — PASS

- Scope: current boot only; no reboot, flash, install, Gateway lifecycle change or write operation. Temporary AArch64 syscall harnesses were served over the already-connected SoftAP and removed after each run; local HTTP server was stopped.
- Device evidence: boot ID `d564a7f0-a52b-425f-ab94-6188e3f47fc7`; `/dev/pagewalk` exists as `root:root` mode `0600`; running kernel reports `6.6.77-android15-8-gca30f3b4bef6-abogki440974771-4k` and `/proc/version` reports Android clang r510928 18.0.0.
- Historical query smoke (**PASS**, pre-extension boot): features `0x00000000000000ff`, limits `max_targets=16`, `max_batch_items=128`, `max_item_size=256`, `max_batch_data=32768`, lease `1000/10000/30000 ms`.
- Historical-value note: this is the **2026-09-21 pre-extension boot observation**. It is superseded for the current pagewalk capability line by the 2026-09-24 values: features `0x0000000000007fff`, `max_item_size=2048`, and `max_batch_data=524288`; the original values remain unchanged here as historical evidence.
- E2E harness: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-e2e-smoke-aarch64`, SHA-256 `18eb9edf9a1c5685c88043b624b8907ede6a2c2003a0e74d49daff5f5e93c646`.
- E2E result: `SESSION_BEGIN`, `PROCESS_FIND`, `TARGET_OPEN`, `TARGET_VALIDATE`, `TARGET_MAPS`, and one-item `BATCH_READ` all **PASS**. Recorded target was `comm=sh`, `pid=3293`, `starttime=0x528`; target id `1`; map count `128`; first map `[0x55a4740000,0x55a474a000)`; batch status `0`; one read byte `0x7f`.
- Evidence file: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-runtime-e2e-20260921.txt`, SHA-256 `2c0a73f96ce49a98008ead5a28369505e3b12bbc71346c0ff44e7622b60e364e`.
- Boundary: this is a minimal read-only runtime smoke test for the current PID/starttime and does not claim stress coverage or every special-page/status-taxonomy branch. No physical write, page-table write or process-memory write was performed.

### 2026-09-21 — pre-flash baseline kernel identity recovery (read-only offline)

- Task: the device currently boots the pagewalk kernel; the pre-flash kernel baseline was unrecorded. Recovered from preserved artifacts, no device connection, no install, flash or reboot. Device link was `probing` at the time (`lanProbeFailures=105`), so this is a fully offline determination.
- Copy-first record rollback: `D:\Neno-Ksu-GKI\docs\KERNEL_BUILD_RECORD.pre-baseline-identity-20260921.work.md`; SHA-256 `995E090B300CF9A40900E82CE96C919BC9D30537AE27F4C46309EEE35FDB238A`.
- New reference doc: `D:\Neno-Ksu-GKI\docs\BASELINE_KERNEL_IDENTITY_20260921.md`.
- Conclusion (E2): the pre-flash baseline was the project-built GKI `deprecated/android15-6.6-2025-03` kernel, release `6.6.77-android15-8-maybe-dirty-4k`, containing KernelSU + SUSFS `v4.1.3-23-g88d619ed@main` + legacy `drivers/misc/hwbp` + dedicated `drivers/mem_rw`, plus the 4-byte FOLL_FORCE inline patch. It is neither factory stock nor the external ROM package kernel.
- Baseline artifact: `D:\Neno-Ksu-GKI\build\boot-images\candidates\boot-stable-susfs-v22-membridge-hwbp-foll-force-20260906.img`; boot SHA-256 `9cf9bfb020e8c2a121676f99cfeeab205bfd44822649ec7173d4684ae562d6ae`; kernel payload SHA-256 `bcaf9a23f816dca796f3cdd07db821ca75559c6c23b969af58157625324229fc`; boot v4, `kernel_size=36588032`, `ramdisk_size=0`.
- Device-side binding: 2026-09-08 acceptance `post-status.json` read back `/dev/block/by-name/boot_a` = `9cf9bfb0…2d6ae`, boot_id `c037b39d-5d54-4817-9fa3-8efe4f57c4d5`, kernel `6.6.77-android15-8-maybe-dirty-4k`, slot `_a`, with `/dev/mem_rw` present and FOLL_FORCE reads effective. Three-way identity (device partition readback = retained image = embedded banner) is closed.
- Unpatched predecessor preserved twice: `build\boot-images\device-backups\boot-device-current-boot_a-20260906-035856.img` and `recovery_touch_20260829\live_partitions\boot_a.img`, both boot SHA-256 `f8ff4af56d4a9331eb8cf92fa897b6ecbbd8974076d9c23fa87094f3e3430f42`, kernel payload `b32168bdb20d5958eeba367005998e946bce3c8cb3a7d0968dbefbbdc6551637`.
- Embedded IKCONFIG of the baseline = device boot config, SHA-256 `1b72d25269a38e68e30bd2f2a0541fb05da1c152fbe9327c5c8f8755164f0940`: `CONFIG_LOCALVERSION="-4k"`, `CONFIG_LOCALVERSION_AUTO=y`, `CONFIG_ANDROID_HWBP=y`, `CONFIG_MEM_RW=y`, `CONFIG_KSU_SUSFS=y`, `CONFIG_KSU_SU_COMPAT_DEFAULT_OFF=y`, `CONFIG_MODVERSIONS=y`. Baseline vermagic `6.6.77-android15-8-maybe-dirty-4k SMP preempt mod_unload modversions aarch64`.
- **Historical record correction (2026-09-21 pre-flash snapshot):** the previously recorded `uname -r: 6.6.77-android15-8-gca30f3b4bef6-abogki440974771-4k` belonged to the external ROM package kernel (consolidated record §3 V5, boot SHA-256 `7fe011c9…c1a03`, `has_mem_hwbp_ksu_susfs=false`, not built or flashed in that earlier workspace state). The pre-flash pagewalk boot then reported `6.6.77-4k-g8d05d8f2439f-dirty`. That historical state was superseded by the exact pagewalk boot_a flash recorded on 2026-09-24; the current device banner is recorded at section 1 above.
- Mechanism note: both the baseline and the pagewalk kernel enable `CONFIG_KSU_SUSFS_SPOOF_UNAME=y`, so `uname(2)` can be spoofed while `/proc/version` is not. Kernel identity must therefore be established from `/proc/version`, boot_id, slot partition readback hash, and embedded banner/IKCONFIG — never from `uname -r` alone.
- Minor correction: in `boot-pagewalk-full-r510928-j1-20260921.manifest.json` the field `source_kernel_sha256` = `b32168bdb20d…` is the factory-stock reference boot's kernel hash, not the kernel of the declared `source_boot` (`f8ff4af5…`, whose kernel is also `b32168bdb20d…` by shared origin). Field semantics remain undefined in the current record; cite the tables in `BASELINE_KERNEL_IDENTITY_20260921.md` §2.4 instead.
- Tools (read-only): `findings\pagewalk-only-audit-20260920\{identify-baseline-kernel-20260921.py,identify-baseline-uname-20260921.py,diff-baseline-vs-pagewalk-kernel.ps1,compare-kernel-abi-identity.ps1,extract-ikconfig-identity.ps1}`; `tools\mcp-read-probe.mjs` (MCP handshake + read-only tool call only). Evidence: `findings\pagewalk-only-audit-20260920\baseline-identity-20260921\`.
- Remaining uncertainty: exact source-to-Image byte-level rebuild of the baseline is still open (`kleaf@build-host` banner vs the retained make-line `Module.symvers`/generated headers must not be mixed); `boot_b` content unverified; `source_kernel_sha256` field semantics undefined.

### 2026-09-21 — L3 SW_SAMPLE x2 hwbp ABI offline compile (compile-only)

- Task: compile the SW_SAMPLE x2 ABI hwbp candidate in an isolated copy. No device connection, install, flash, reboot, daemon start, or game smoke was performed.
- Copy-first rollback: `D:\Neno-Ksu-GKI\docs\KERNEL_BUILD_RECORD.pre-hwbp-x2-20260921.work.md`.
- Source worktree: `/home/hxie7/code/miro-sukisu/android15-6.6-2025-03-clean-workspace/source-rebuild/candidate-gki-hwbp-x2-20260921.work`; base commit `8d05d8f2439f6a6659b324db458b27fb2f53bb50`; dirty count `60` inherited from the candidate input. This is not an exact clean device-source identity.
- Kernel target: Linux `6.6.77`, AArch64, 4K; `CONFIG_ANDROID_HWBP=y`, `CONFIG_MODVERSIONS=y`, `CONFIG_LOCALVERSION="-4k"`.
- Output work directory: `/home/hxie7/code/miro-sukisu/android15-6.6-2025-03-clean-workspace/source-rebuild/out/hwbp-x2-20260921-compile.work`.
- Config SHA-256: `dc12763e021fc643331bba252b218e4da64ac0163843f453b4b5e4c80336923f`.
- Generated-header manifest SHA-256: `9c4509911169b1dac3cf6d65bababe3e6f3c4931977c4604646233f400e2c4d9`.
- `Module.symvers` SHA-256: `c88c7bb67f428cc8b46dd7d49ed0efd5130948745b02c73f924d69455a26f8bb`.
- Toolchain: Android clang-r510928, clang 18.0.0.
- Exact command: `make -C candidate-gki-hwbp-x2-20260921.work O=out/hwbp-x2-20260921-compile.work ARCH=arm64 LLVM=.../clang-r510928/bin/ LLVM_IAS=1 -j1 Image`.
- Outputs: `Image` SHA-256 `0632f9c72e6a554e2ea586c9bb25e879f6d447b83b06e48d8b42f02373caf128`, `vmlinux` SHA-256 `95e67acdbdad77d04bd0d89e461fa3ddfb4c047cf1104946ea2c736c7ba4fac5`, `System.map` SHA-256 `f55eac79080026d33c261acb56d859552e0285d1d030d08887d5477d56b5e974`, hwbp object SHA-256 `8c5521297eb2a8b3a4d44fe5bf98f7caf536511d9ac34b25344ff5121b842f5c`.
- Verification: object compile PASS; Image link PASS; `vmlinux` contains `hwbp_sample_capture_x2` at `ffffffc0809705e8`; `Image` is AArch64, little-endian, 4K-page format.
- Artifact class: `PASS_COMPILE_ONLY`, `flashable=false`. No boot package was generated. Do not treat this as device-compatible or installable.
- Remaining gates: userspace canonical source pin remains `NOT PASS` because live v2 C sources/compile entry are missing and gateway byte-exact reconstruction is unresolved; `no_game_smoke_blocked=true` remains.
- Evidence: `D:\DeltaForce_Reverse\findings\l3_sw_sample_x2_abi_20260921\KERNEL_HWBP_X2_BUILD_20260921.md`, `kernel-hwbp-x2-build-20260921.json`, `kernel-hwbp-x2-obj-build-20260921.log`, `kernel-hwbp-x2-image-build-20260921.log`.

### 2026-09-22 — date correction for preceding x2 compile entry

- The preceding entry labeled `2026-09-21 — L3 SW_SAMPLE x2 hwbp ABI offline compile` records the worktree/output labels `20260921`; the compile and verification were actually completed during the September 22, 2026 continuation turn.
- No artifact hash, source path, command, or device-action field changes. The authoritative execution evidence remains `D:\DeltaForce_Reverse\findings\l3_sw_sample_x2_abi_20260921\KERNEL_HWBP_X2_BUILD_20260921.md` and `kernel-hwbp-x2-build-20260921.json`.
- This is a timestamp correction only; the artifact remains `PASS_COMPILE_ONLY`, `flashable=false`, and device action `none`.

### 2026-09-22 — L3 SW_SAMPLE x2 boot v4 离线候选打包

- Scope: copy-first offline packaging only. No device install, flash, reboot, service start, or game smoke occurred during this packaging step.
- Source x2 Image: `D:\DeltaForce_Reverse\findings\l3_sw_sample_x2_abi_20260921\boot-x2-package-20260922.work\Image.x2.source`; SHA-256 `0632f9c72e6a554e2ea586c9bb25e879f6d447b83b06e48d8b42f02373caf128`; size `36522496` bytes.
- Preserved base boot v4: `D:\DeltaForce_Reverse\findings\l3_sw_sample_x2_abi_20260921\boot-x2-package-20260922.work\base-boot-v4.img`; SHA-256 `f8ff4af56d4a9331eb8cf92fa897b6ecbbd8974076d9c23fa87094f3e3430f42`; size `100663296` bytes.
- Container parse: Android boot header v4, `header_size=1584`, kernel payload offset `0x1000`, `kernel_size=36588032`, `ramdisk_size=0`.
- Size delta: x2 Image is `65536` bytes smaller than the preserved container kernel_size. A zero-filled `65536`-byte tail was appended in a derived copy only; padded embedded-kernel SHA-256 `52ffdefb7b4b3181e29565f1ed5794f80b3111abdc102791d92f93966875be2f`.
- Candidate boot: `D:\DeltaForce_Reverse\findings\l3_sw_sample_x2_abi_20260921\boot-x2-package-20260922.work\boot-hwbp-x2-padded-20260922.img`; SHA-256 `7a51011f9a38c5b1fdbe1ab1be5e1966495424679408dedf938e0e73f0d0127a`; size `100663296` bytes.
- Structural checks: Android magic/header/payload bounds/prefix preservation/suffix preservation/embedded-payload equality all PASS in the derived copy.
- Artifact status: `built_not_flashed`; `flashability=CANDIDATE_ONLY_NOT_DEVICE_VALIDATED`. Do not promote this to a device-compatible boot solely from the structural package checks.
- Release identity note: x2 `vmlinux` contains `6.6.77-4k-g8d05d8f2439f-dirty`; the post-reboot device status before this package step reported `6.6.77-android15-8-maybe-dirty-4k`. This release/provenance difference remains open and must be checked before any device action.
- Report: `D:\DeltaForce_Reverse\findings\l3_sw_sample_x2_abi_20260921\boot-x2-package-20260922.work\BOOT_X2_PACKAGE_REPORT_20260922.md`.
- Handoff: `D:\DeltaForce_Reverse\findings\l3_sw_sample_x2_abi_20260921\KERNEL_FLASH_HANDOFF_20260922\KERNEL_FLASH_HANDOFF_20260922.md`.
- Rollback copy for this record update: `D:\Neno-Ksu-GKI\docs\KERNEL_BUILD_RECORD.pre-hwbp-x2-boot-package-20260922.work.md`.

### 2026-09-22 — L3 SW_SAMPLE x2 boot_a 实机刷写与重启证据

- Scope: explicit device action after offline package completion. Fastboot serial `479dd1a7`, product `miro`, unlocked, slot-count 2, current slot `a`; only `boot_a` was written. No vendor_boot/init_boot/dtbo write.
- Candidate: `D:\DeltaForce_Reverse\findings\l3_sw_sample_x2_abi_20260921\KERNEL_FLASH_HANDOFF_20260922\boot-hwbp-x2-padded-20260922.img`; size `100663296`; SHA-256 `7a51011f9a38c5b1fdbe1ab1be5e1966495424679408dedf938e0e73f0d0127a`.
- fastboot `flash boot_a` returned `OKAY`; fastboot `reboot` returned `OKAY`. Bootloader did not support `fastboot fetch`, so no fastboot-side readback was claimed.
- Post-reboot root readback: `/dev/block/by-name/boot_a` SHA-256 `7a51011f9a38c5b1fdbe1ab1be5e1966495424679408dedf938e0e73f0d0127a`, exact match to the candidate.
- Post-reboot kernel: `6.6.77-4k-g8d05d8f2439f-dirty`, Android clang 18.0.0/r510928, AArch64, `#3 SMP PREEMPT Tue Sep 22 04:54:20 +08 2026`, slot `_a`.
- `/proc/kallsyms` contains `hwbp_sample_capture_x2`; `/dev/mem_rw` present; dynamic HWBP device node present as `/dev/zxnlre`.
- Userspace module state: `membridge_product` active; worker/gateway/tls_proxy running. SoftAP/LAN was not yet ready at the immediate probe and the Gateway temporarily used the authorized USB-ADB recovery/status bridge; normal L3 gameplay data path remains SoftAP/LAN-first.
- Evidence: `D:\DeltaForce_Reverse\findings\l3_sw_sample_x2_abi_20260921\DEVICE_FLASH_BOOT_EVIDENCE_20260922.md`.
- Remaining: fresh SoftAP/LAN endpoint, fresh game PID/starttime/maps/session, x2 capability handshake, same-call x2 rows, two independent nonzero materials/replay; no world-coordinate claim yet.

### 2026-09-22 — L3 SW_SAMPLE x2 daemon x2fix2 离线构建与包身份闭环

- Scope: copy-first userspace daemon/proxy/package work only. No device install, flash, reboot, service lifecycle change, or game smoke in this entry.
- Work tree: D:\DeltaForce_Reverse\findings\l3_sw_sample_x2_abi_20260921\final-package-20260922-x2fix2.work.
- Source changes: local x2 UAPI include; MEMBRIDGE_CAP_SW_SAMPLING_X2=0x40000; x2 record v2/360-byte negotiation and validation; feature-gated worker capability publication; bootstrap fail-closed validation; observer ABI retained.
- C outputs: worker SHA-256 2ea36780d67c6bed105927af16d5915f4b7bd65a658fed8d489822f6119151e2; gateway SHA-256 3118cc8d2c8f06106a4ab804306abb2c0baa17b5e65f5f7bce37595e10e7cbd8.
- Go proxy: Go 1.27.1 gofmt/go test/go vet/build PASS; membridge_tls_proxy SHA-256 411b9fe46da4f3e9b0fe65f5d44d6ed17454f4621ee536af4802e2cf45d30f01.
- Offline fixtures: Python x2 ABI fixtures PASS; native daemon capability fixtures PASS; package ZIP re-hash and all four replacement/preserved-entry identities PASS.
- Derived package: D:\DeltaForce_Reverse\findings\l3_sw_sample_x2_abi_20260921\final-package-20260922-x2fix2.work\product\membridge-hwbp-daemon-20260922-999999\membridge-hwbp-product.zip; SHA-256 8e100249d5ed197c19583ee3e1e4af41d19026572ac2875b49783a6e680d621a.
- Preserved hwbp_client SHA-256 9f614e9e189dabb8af9e873549bad151d7c341083c3b8eaed39d089523433037; no kernel Image/boot artifact was rebuilt by this entry.
- Evidence: D:\DeltaForce_Reverse\findings\l3_sw_sample_x2_abi_20260921\OFFLINE_X2_CAPABILITY_FIX_20260922.md, offline-x2-capability-fix-20260922.json, daemon-derivation.json.
- Result: built_not_installed; device BridgeInfo.capabilities & 0x40000 remains pending and must be preflighted before any game session.
- Rollback copy for this record update: $rollback; SHA-256 $rollbackHash.

### 2026-09-23 — x2fix2 daemon module 安装前验收与 KernelSU pending update

- Scope: explicit user-requested device action. Current device was read before mutation through authenticated LAN MCP; no game was running/entered and no L3 session was created.
- Current kernel identity before install: release 6.6.77-4k-g8d05d8f2439f-dirty, AArch64, clang/r510928, slot _a.
- Current /dev/block/by-name/boot_a SHA-256: 7a51011f9a38c5b1fdbe1ab1be5e1966495424679408dedf938e0e73f0d0127a; exact match to the recorded x2 boot candidate. No kernel reflash was performed in this step.
- x2 symbol presence before install: hwbp_v2_query, hwbp_sample_capture_x2 present in /proc/kallsyms.
- Previous live userspace hashes: worker c4278ea473a63816732abc971550028c64030dc9a71d7b3212f8c55b2e5c6f56, gateway 6d674216a6c9aa0ad0bd32bc7a34dccce0a2d05ecf4bcd8b25f5ca1a6b720552, proxy 870f94f849288c721809cebd1a10e285912bd13c8addbe4203c4b8e03aabc43.
- x2fix2 module ZIP: D:\DeltaForce_Reverse\findings\l3_sw_sample_x2_abi_20260921\final-package-20260922-x2fix2.work\product\membridge-hwbp-daemon-20260922-999999\membridge-hwbp-product.zip; SHA-256 8e100249d5ed197c19583ee3e1e4af41d19026572ac2875b49783a6e680d621a; verified before upload.
- Copy-first rollback: KernelSU module backup created at /data/local/tmp/membridge_product-pre-x2fix2-20260922.zip before installation.
- Installation: uploaded to /data/local/tmp/membridge-hwbp-product-x2fix2.zip with verified SHA-256; KernelSU accepted install into /data/adb/modules_update/membridge_product. pendingUpdate=true,
ebootRequired=true.
- Pending-update identity readback: worker 2ea36780d67c6bed105927af16d5915f4b7bd65a658fed8d489822f6119151e2; gateway 3118cc8d2c8f06106a4ab804306abb2c0baa17b5e65f5f7bce37595e10e7cbd8; proxy 411b9fe46da4f3e9b0fe65f5d44d6ed17454f4621ee536af4802e2cf45d30f01; preserved hwbp_client 9f614e9e189dabb8af9e873549bad151d7c341083c3b8eaed39d089523433037.
- Device action status: installed_pending_reboot; reboot is the next explicit step. No capability claim is made until post-reboot BridgeInfo.capabilities & 0x40000 is read.
- Evidence: $evidence.
- Rollback copy for this record update: D:\Neno-Ksu-GKI\docs\KERNEL_BUILD_RECORD.pre-membridge-x2fix2-device-install-20260923.work.md.

### 2026-09-23 — x2fix2 post-reboot capability preflight PASS

- Scope: post-reboot read-only acceptance after the explicit x2fix2 module installation. No game launch, no process identity/session creation, and no sample capture.
- Transport: LAN 192.168.1.4:27443, source 192.168.1.5; Gateway returned to LAN after reboot; no normal data-path ADB use.
- Kernel identity: slot _a, release 6.6.77-4k-g8d05d8f2439f-dirty, boot_a SHA-256 7a51011f9a38c5b1fdbe1ab1be5e1966495424679408dedf938e0e73f0d0127a; symbols hwbp_v2_query and hwbp_sample_capture_x2 present.
- KernelSU active module hashes: worker 2ea36780d67c6bed105927af16d5915f4b7bd65a658fed8d489822f6119151e2, gateway 3118cc8d2c8f06106a4ab804306abb2c0baa17b5e65f5f7bce37595e10e7cbd8, proxy 411b9fe46da4f3e9b0fe65f5d44d6ed17454f4621ee536af4802e2cf45d30f01, hwbp_client 9f614e9e189dabb8af9e873549bad151d7c341083c3b8eaed39d089523433037.
- Capability query: daemon=3 protocol=2 capabilities=0x4f7ff max_batch=128 max_read=256 port=0; 0x4f7ff & 0x40000 != 0 (325631 & 262144 != 0).
- Result: x2_capability_preflight=PASS; the previous 0xF7FF blocker is cleared.
- Next boundary: only a fresh in-game PID/starttime/maps bind followed by SW_SAMPLE-only x2 smoke. No HWBP_ADD, writer watchpoint, ptrace observer, Frida, or game-memory writes.
- Evidence: $report, $json.
- Rollback copy for this record update: $recordBackup.

### 2026-09-22 — live SW_SAMPLE x2 add ABI mismatch (blocked)

- Fresh game identity: PID 25152, starttime 8056, MainThread-UE4; TARGET_OPEN and TARGET_MAPS passed.
- BridgeInfo: daemon=3 protocol=2 capabilities=0x4f7ff; CAP_SW_SAMPLING_X2=0x40000 present.
- Differential probe: legacy SW_SAMPLE_ADD/ENABLE/DISABLE/CLEAR passed; first x2 SW_SAMPLE_ADD(x2_capture=true) returned -22 (EINVAL); x2 GET was not reached and valid x2 material count was zero.
- No HWBP_ADD, writer watchpoint, ptrace observer, Frida, or game-memory write. Daemon remained healthy after cleanup/status read.
- Conclusion: runtime split state—worker/query advertises x2, but active kernel SW_SAMPLE_ADD validator rejects x2 config. Do not run another game session until exact flashed kernel UAPI/handler identity is reconciled and a no-game x2 add/clear preflight passes.
- Evidence: D:\DeltaForce_Reverse\findings\l3_sw_sample_x2_abi_20260921\LIVE_X2_CAPTURE_BLOCK_20260922.md, live-x2-capture-block-20260922.json.
- Rollback copy: $backup.

### 2026-09-23 — R0 physical pagewalk G1-G8/P1-P4 stock-effective pre-flash candidate

- Scope: isolated R0 physical pagewalk candidate build and Android boot-v4 packaging only. The stable tree, device state, Gateway, Feed and Overlay were not modified or controlled. No module install, flash or reboot occurred.
- Stock identity evidence: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\stock-rom-uname-20260923.txt`, sourced from `D:\Neno-Ksu-GKI\rom\miro_OS3.0.303.0.WOMCNXM_16.0\images\boot.img` (SHA-256 `7fe011c9829fd1769d6166077f6bd6dcee90fa7d312008b1272948a0253c1a03`). The recovered effective values are `UTS_RELEASE=6.6.77-android15-8-gca30f3b4bef6-abogki440974771-4k`, `UTS_VERSION=#1 SMP PREEMPT Mon Sep 1 06:06:55 UTC 2025`, `KBUILD_BUILD_VERSION=1`, `KBUILD_BUILD_TIMESTAMP=Mon Sep 1 06:06:55 UTC 2025`, `KBUILD_BUILD_USER=kleaf`, and `KBUILD_BUILD_HOST=build-host`.
- Effective banner controls: `CONFIG_LOCALVERSION="-android15-8-gca30f3b4bef6-abogki440974771-4k"`, `CONFIG_LOCALVERSION_AUTO=n`, `LOCALVERSION=` (empty environment value), and the fixed `KBUILD_BUILD_*` values above. The empty `LOCALVERSION` is required because this kernel tree appends SCM `+` when the variable is unset even with `CONFIG_LOCALVERSION_AUTO=n`.
- Identity boundary: the official package exposes `CONFIG_LOCALVERSION="-4k"` and `CONFIG_LOCALVERSION_AUTO=y`; the complete Kleaf/source SCM suffix cannot be uniquely recovered from the package. This candidate therefore matches the effective `linux_banner`/`UTS_VERSION`/utsname release, but is not claimed to be byte-identical to the stock source or Kleaf build.
- Build input: candidate tree `\\wsl.localhost\Ubuntu-24.04\home\hxie7\code\miro-sukisu\android15-6.6-2025-03-clean-workspace\source-rebuild\candidate-gki-pagewalk-only-work-20260920`; retry output `out/pagewalk-full-g1g8-stock-banner-r510928-j1-20260923-retry`; Android clang r510928 18.0.0, `LLVM_IAS=1`, hard `-j1`, no memory gate, and `MALLOC_ARENA_MAX=2`.
- The first full build completed compilation but correctly failed its identity gate because `utsrelease.h` and `linux_banner` ended in `...-4k+`. Its output remains preserved at `out/pagewalk-full-g1g8-stock-banner-r510928-j1-20260923`. A copy-first retry with `LOCALVERSION=` regenerated the affected release/banner objects and passed all artifact/provenance checks.
- Retry validation: `Image` SHA-256 `76c2c71f28b7efb6c48344ab95c3f3cb36b275651a5c2fe4713461b6941d27d9`; `vmlinux` `00ae2ba890d4ea07b38b17151e3b9ee72594270575cae85fe87a86051db5eee`; `System.map` `f8972fc8313f4f3bd9a5e2e0ec8d09af84a120d088fb828075ebacd06e2628d0`; `Module.symvers` `4cd144c38e1afcc7c5eac55c9668193bc96e527d82be9e2b303365d3f25c2c86`; pagewalk object `5b76a58452fac9d86b7e860798544527a11dd47b1b2ce9cd12e301e114a78f55`; `built-in.a` `bd87269c0dde9fd30564f23cc7fe7863841171ca0f23edfcd1ca6371572709bb`; retry manifest `237a3d329b8ca5831b409f0fcaf818cfa7b986ff1bb9ab14a97b4bf9a1af04d1`.
- Generated identity checks passed for the first retry's one-space self-check: `include/generated/utsrelease.h` declares the target release; `include/generated/compile.h` reports `kleaf`, `build-host`, and the r510928 Android clang string; `vmlinux` contains the one-space `Linux version ... #1 SMP PREEMPT Mon Sep 1 06:06:55 UTC 2025` line. That candidate is superseded by the exact two-space correction in the following entry.
- Boot package: raw Image was staged at `D:\Neno-Ksu-GKI\build\boot-images\staging\pagewalk-full-g1g8-stock-banner-r510928-j1-20260923\Image` and embedded into the preserved source boot `D:\Neno-Ksu-GKI\build\boot-images\device-backups\boot-device-current-boot_a-20260906-035856.img` (source SHA-256 `f8ff4af56d4a9331eb8cf92fa897b6ecbbd8974076d9c23fa87094f3e3430f42`). The v4 package passed header/prefix/suffix/kernel-size/embedded-kernel checks.
- Candidate: `D:\Neno-Ksu-GKI\build\boot-images\candidates\boot-pagewalk-full-g1g8-stock-banner-r510928-j1-20260923.img`, size `100663296`, SHA-256 `ab5de79ae884fa2fe86635782b95580bb11eec8a50975d2103087112262bfdf7`; package manifest SHA-256 `5218a1a0daaea87fb897a1bedde7b816ae129f7b7805d7918b3efd127b3c0c71`; report SHA-256 `f09794c5e7e52e01d92f511823ac80edbc7da6c9b4aca7431933b57fc1d7f5be`.
- Current status: `built_not_flashed`; `flashed=false`; `rebooted=false`; `installed=false`. The old device smoke record does not validate the new G1/G2/P1/P2/G3/G4/G8 paths. New-device taxonomy/stress/multitarget/PID-reuse/gap/translate/PA-read harness execution remains pending for the later explicit device window.
- Rollback copies: `D:\Neno-Ksu-GKI\docs\KERNEL_BUILD_RECORD.pre-pagewalk-stock-banner-20260923.work.md`; `D:\Neno-Ksu-GKI\docs\PAGEWALK_PHYSICAL_README_20260921.pre-stock-banner-20260923.work.md`; `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\HANDOFF\_PAGEWALK_ONLY_20260920.pre-stock-banner-20260923.work.md`; `D:\DeltaForce_Reverse\Neno_PUBG\R0_PHYSICAL_PAGEWALK_PLAN_20260920.pre-stock-banner-20260923.work.md`.

### 2026-09-23 — correction: exact stock UTS_VERSION candidate is canonical

- Audit correction: the preceding `...20260923.img` candidate used a one-space `Mon Sep 1` timestamp and is superseded. The official boot payload contains two spaces in the day field: `Mon Sep  1`; the prior self-check was self-referential and did not catch this byte difference.
- Exact build controls are now fixed in `build-pagewalk-full-g1g8-stock-banner-r510928-j1-20260923-exact.sh`: `KBUILD_BUILD_TIMESTAMP="Mon Sep  1 06:06:55 UTC 2025"`, `STOCK_UTS_VERSION="#1 SMP PREEMPT Mon Sep  1 06:06:55 UTC 2025"`, `KBUILD_BUILD_VERSION=1`, user `kleaf`, host `build-host`, `CONFIG_LOCALVERSION="-android15-8-gca30f3b4bef6-abogki440974771-4k"`, `CONFIG_LOCALVERSION_AUTO=n`, and empty `LOCALVERSION`.
- Independent payload comparison: official `boot.img` payload banner and exact candidate `Image` banner are both 326 bytes and compare equal byte-for-byte, including the two spaces. This closes the effective `linux_banner`/`UTS_VERSION`/utsname release alignment gate; it still does not prove complete stock source/Kleaf byte identity.
- Comparison evidence: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\stock-banner-compare-20260923-exact.txt`, SHA-256 `2c2803cefbb901df37064f0f737d861523d762174d6a798638afc802c386bf25`.
- Exact output: `out/pagewalk-full-g1g8-stock-banner-r510928-j1-20260923-exact`; `Image` SHA-256 `7bfac99812516502056970a7b6fda527b24fbcdd59cf08da6017c9ba7844160d`; `vmlinux` `8f36f954f92736d0e10866c3dcdeffa65ddf63558dddf4848b7942ef8fffa66d`; `System.map` `c6f7f198dab7c8bf44f21c8ff4fcb9904245484bf94ef832daf484b478fc3cd3`; `Module.symvers` `4cd144c38e1afcc7c5eac55c9668193bc96e527d82be9e2b303365d3f25c2c86`; `utsversion.h` `3d27e4e1b9cc401e228a99807236881dff337b43b333696126034f0fd7c8656b`; pagewalk object `5b76a58452fac9d86b7e860798544527a11dd47b1b2ce9cd12e301e114a78f55`; exact build manifest `af67141a371968d48bc9fa3fa57ff1bcbf470c1ccb01a1feb01d4a74ec57613f`.
- Canonical package: `D:\Neno-Ksu-GKI\build\boot-images\candidates\boot-pagewalk-full-g1g8-stock-banner-r510928-j1-20260923-exact.img`, size `100663296`, SHA-256 `7bb3820d242bba9e367935a79e8f298820b6cfffd405c4904c4bde0f70bf9ccc`; package manifest SHA-256 `b00aacc77fcec8006747ec53ac20a6a467d856c6b62b6d1743dc7acb76110eb5`; report SHA-256 `7b877046375577bbdb7b084b8cd86fb29e72dd55c2bcdb0ba4954f836a08e93b`.
- Status at this pre-flash checkpoint: `built_not_flashed`; `flashed=false`; `rebooted=false`; `installed=false`. The one-space candidate remains preserved for audit comparison only and must not be flashed. This state was superseded by the 2026-09-24 flash entry below. New ioctl/P4 device harness execution remains pending.

### 2026-09-24 — R0 exact pagewalk boot_a flash and post-reboot smoke — PASS

- Scope: explicit user-requested device action. Only `boot_a` was written; `vendor_boot`, `init_boot`, and `dtbo` were untouched. Gateway/Feed/Overlay were not started, stopped, or restarted.
- Preflight: fastboot serial `479dd1a7`, product `miro`, unlocked, slot-count `2`, current slot `a`, `has-slot:boot=yes`. The preserved pre-flash device-side `/dev/block/by-name/boot_a` hash was `7a51011f9a38c5b1fdbe1ab1be5e1966495424679408dedf938e0e73f0d0127a`.
- Candidate: `D:\Neno-Ksu-GKI\build\boot-images\candidates\boot-pagewalk-full-g1g8-stock-banner-r510928-j1-20260923-exact.img`, size `100663296`, SHA-256 `7bb3820d242bba9e367935a79e8f298820b6cfffd405c4904c4bde0f70bf9ccc`.
- `fastboot flash boot_a` returned `Sending 'boot_a' ... OKAY` and `Writing 'boot_a' ... OKAY`; `fastboot reboot` returned `OKAY`.
- Post-reboot identity: boot ID `c2cc93f2-f69f-42be-8c01-a4857db8345d`, slot `_a`, device-side `boot_a` SHA-256 exactly equals the candidate, `uname -r=6.6.77-android15-8-gca30f3b4bef6-abogki440974771-4k`, and `/proc/version` contains the exact `kleaf@build-host`, r510928, `#1 SMP PREEMPT Mon Sep  1 06:06:55 UTC 2025` banner.
- `/dev/pagewalk`: present as `character device`, mode `0600`, owner `root:root`.
- New-boot QUERY smoke: `QUERY_PASS`, features `0x0000000000007fff`, `max_targets=16`, `max_batch_items=128`, `max_item_size=2048`, `max_batch_data=524288`, lease limits `1000/10000/30000 ms`. Query harness SHA-256 `6f95c2aa96387f8e85dcbb3274ce22ad27d5957f3d140b9c84a7f5ebada5da34`.
- Existing read-only E2E smoke: `E2E_PASS`; harness SHA-256 `18eb9edf9a1c5685c88043b624b8907ede6a2c2003a0e74d49daff5f5e93c646`; target `comm=sh`, PID `3287`, starttime `0x4cc`, target id `1`, map count `128`, batch status `0`, first byte `0x7f`. Temporary harnesses were removed after execution.
- Evidence: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-device-flash-evidence-20260924.txt`.
- Status: `flashed=true`; `rebooted=true`; `installed=false`; `device_acceptance=PASS_FOR_QUERY_AND_LEGACY_E2E`. The new P4 taxonomy/stress/multitarget/PID-reuse/gap/TRANSLATE/PA_READ regression matrix is not claimed by this smoke.

### 2026-09-24 — R0 extended ioctl read-only acceptance — P1/P2 and partial P4 PASS

- Scope: read-only device acceptance against the already-running exact pagewalk boot. No kernel source/config/build/output change, install, flash, reboot, Gateway/Feed/Overlay lifecycle action or write primitive.
- Device binding: boot ID `c2cc93f2-f69f-42be-8c01-a4857db8345d`; slot `_a`; `boot_a` SHA-256 `7bb3820d242bba9e367935a79e8f298820b6cfffd405c4904c4bde0f70bf9ccc`; release `6.6.77-android15-8-gca30f3b4bef6-abogki440974771-4k`.
- Fresh harness target binding: `comm=sh`, PID `3287`, starttime `0x4cc`, target ID `1`; session was created and revoked within the harness.
- Corrected harness source: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-extended-vma-aarch64.c`, SHA-256 `93D75D507E8E6000ABB24285FA80B64F2A55E2AE0B54210672502C856AB4888B`. Binary: `pagewalk-extended-vma-aarch64-paread-fix-20260924-pid`, SHA-256 `7193D851388E1869EDF79C6406DA9A95E1BA49305188AD77CE9334467DFCB761`, size `11536` bytes. Compiler: Android clang r510928 18.0.0; static freestanding AArch64; `-O2 -Wall -Wextra -Werror`.
- Observed PASS: `QUERY_EXT`; VMA leading/inter/trailing gap smoke; `PAGEWALK_BATCH_F_SNAPSHOT`; PTE `PAGEWALK_TRANSLATE` (`pa=0x8b1f59000`, leaf `0`), page-offset translation (`pa=0x8b1f59001`), and unmapped translation with non-OK status and zero PA; `PAGEWALK_PA_READ` positive round trip (`0x7f`, equal to VA batch-read) plus size 0/4097/cross-page hard rejects; VERIFY match/mismatch (`-4105`); two-page RANGE; STATS.
- Correction: the earlier PA_READ `-95` was a harness false negative. Its unmapped negative translate test overwrote `tr.pa` with zero before the positive PA_READ. The original source is preserved as `pagewalk-extended-vma-aarch64.c.pre-paread-harness-fix-20260924.work`; corrected code stores `translated_pa`. No kernel repair was made or justified by that result.
- Evidence: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-extended-acceptance-20260924.txt`, SHA-256 `235e6f3a30fa043218fb1b8d9a095d8bf7c0339e5d1162fade98d7c18e3ac286`.
- Remaining not accepted: PMD/PUD block mappings; seven special-page taxonomy branches; 30-minute stress/100-cycle fd-session churn; eight-target isolation; PID reuse/starttime fail-closed; induced G1 stale-remap; same-distance low-address tie; complete gap-boundary matrix.

### 2026-09-24 — R0 P4 continuous stress and fd/session churn acceptance — PASS

- Scope: read-only runtime acceptance against boot ID `c2cc93f2-f69f-42be-8c01-a4857db8345d` and release `6.6.77-android15-8-gca30f3b4bef6-abogki440974771-4k`. No kernel source/config/generated-header/build/output change, module install, flash, reboot, physical write, page-table write, target process-memory write, or Gateway/Feed/Overlay lifecycle action occurred in this step.
- Harness source: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-stress-aarch64.c`, SHA-256 `3C0B5664CCD4F8B533593B03644BFC33E2110B270C840F10E9C951F5EC86508`.
- Harness binary: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-stress-aarch64`, 9424 bytes, SHA-256 `3D5007403109BE13ED3CF7DAE34772833AB55ACDBB879C84F1B3B115FDAE6E40`; device-side hash matched exactly. The test page was locked with `mlock()` and each batch used `PAGEWALK_BATCH_F_SNAPSHOT`.
- Stress oracle: one target, one 8-byte magic item per batch, five calls per second for 1800 seconds, 30000 ms session lease, renewal every 20 seconds. Any ioctl error, `-EINTR`, nonzero item status, incomplete item, or magic mismatch aborts the harness.
- Observed: `STRESS_1800S_PASS calls=9000`, `renew=89`; no `-EINTR`, ioctl failure, item-status failure, incomplete item, or magic mismatch occurred. Post-stress `FD_SESSION_CHURN_PASS cycles=100` also passed.
- Evidence: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-p4-runtime-acceptance-20260924.txt`, SHA-256 `3F7DC58A6B3F9A6DB2088B2516FE344DD080F0227004F84EB85AE790CCD0DC73`.
- Cleanup: device-side stress, P4 runtime, extended VMA harnesses and stress log were removed after evidence capture; no residual stress process remained. Gateway closeout was `gateway_ready=true`, `link_state=ready`, `transport=lan`, `last_link_error=null`.
- Current P4 status: multi-target isolation, old-target death fail-closed, replacement starttime binding, 1800-second stress and 100-cycle fd/session churn are PASS. Exact same-PID reuse/starttime mismatch, PMD/PUD block translate, seven special-page taxonomy branches, induced G1 stale-remap, same-distance low-address tie and complete gap-boundary matrix remain unclaimed.
- Rollback copy for this record update: `D:\Neno-Ksu-GKI\docs\KERNEL_BUILD_RECORD.pre-pagewalk-p4-stress-20260924.work.md`.

### 2026-09-24 — R0 exact same-PID reuse/starttime fail-closed acceptance — PASS

- Scope: read-only runtime acceptance on boot ID `c2cc93f2-f69f-42be-8c01-a4857db8345d`, release `6.6.77-android15-8-gca30f3b4bef6-abogki440974771-4k`. No kernel source/config/build/output mutation, module install, flash, reboot, physical write, page-table write, target process-memory write, or Gateway/Feed/Overlay lifecycle action.
- Accepted source: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-pidreuse-aarch64.c`, SHA-256 `B8420F4444BD02BC3A26B589831832194EFA82F9048D56705181101ADC9CA719`.
- Accepted binary: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-pidreuse-aarch64`, 9552 bytes, SHA-256 `8E080C86EEF261EC21E6EBA68E97BB7294C68EC9C85CB8116392C3FC5A6475EE`; device hash matched.
- The harness bound an old target to PID `1645` and starttime `0x118f51`, killed/reaped it, and induced exact PID reuse at attempt `21439`. The replacement kept PID `1645` but had starttime `0x118fe3`.
- Old target reuse checks: `TARGET_VALIDATE` returned `-EINVAL`; old-target `BATCH_READ` returned `-ESTALE`; no old data was accepted. A new target bound to the replacement starttime and read the replacement magic successfully.
- Evidence: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-pidreuse-acceptance-20260924.txt`, SHA-256 `69E0A5E53AD607B38CD8CC408E86CEB3956498A5239A1DCDF65714ABBE377530`.
- Cleanup: device-side pidreuse harness/log and first-pass copies were removed after evidence capture; no residual pidreuse process remained.
- Rollback copy for this record update: `D:\Neno-Ksu-GKI\docs\KERNEL_BUILD_RECORD.pre-pagewalk-pidreuse-20260924.work.md`.

### 2026-09-24 — R0 G1 stale-remap freshness acceptance — PASS

- Scope: read-only runtime acceptance on boot ID `c2cc93f2-f69f-42be-8c01-a4857db8345d`, release `6.6.77-android15-8-gca30f3b4bef6-abogki440974771-4k`. No kernel source/config/build/output mutation, module install, flash, reboot, physical write, page-table write, target process-memory write, or Gateway/Feed/Overlay lifecycle action.
- Accepted source: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-g1-stale-remap-aarch64.c`, SHA-256 `DFF7EDCB6688F9876818A48933E328E40B23D7DAB42609DA5B79DBF659110C92`.
- Accepted binary: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-g1-stale-remap-aarch64`, 6720 bytes, SHA-256 `0BC17ADB6C295B531A341585E80FA242E7F868BCE96BFC7B969677A0A3316C28`; device hash matched.
- Oracle: same target/session/VA was translated and read before and after child-side `MADV_DONTNEED`, 128 guard-page allocations and `MAP_FIXED` remap. Old and new magic values both matched; old PA `0x9d6b6b000`, new PA `0xa97bc7000`.
- Result: `G1_PA_CHANGED_PASS`; `G1_STALE_REMAP_PASS`. The accepted path observed a changed PTE/PA rather than serving the old cached physical page.
- First same-PA attempt was not counted; its old/new magic reads passed but the allocator reused the same physical page. The accepted revision added bounded guard allocations and produced a distinct PA.
- Evidence: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-g1-stale-remap-acceptance-20260924.txt`, SHA-256 `0ADB7AE6EA2C2E89F3A94C9E13E641EA126D2DFE3C77A0557E99D7E5354AB471`.
- Cleanup: device-side G1 harness/log and same-PA attempt copies were removed after evidence capture; no residual G1 process remained.
- Rollback copy for this record update: `D:\Neno-Ksu-GKI\docs\KERNEL_BUILD_RECORD.pre-pagewalk-g1-remap-20260924.work.md`.

### 2026-09-24 — R0 remaining runtime acceptance and environment disposition

- Scope: read-only acceptance only on the already-running exact stock-effective boot. No kernel source/config/generated-header/build/output mutation, module install, flash, reboot, physical write, page-table write, target process-memory write, or Gateway/Feed/Overlay lifecycle action.
- PMD harness source D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-pmd-block-aarch64.c SHA-256 `C16EF056C9630851416AC9B6A4304B8ACCF45CB9976A9F92F34B5DC113359081` compiled with Android clang r510928 as static freestanding AArch64. Binary size `5920` bytes; SHA-256 `8CB0F8B8A635632841EE8CC82683768CE47FB852EA8D9DB2114026ADCCED943D`.
- Runtime PMD attempt used only a bounded 2 MiB child mapping. `MADV_COLLAPSE` returned `-ENOMEM`; the translation fallback returned a valid PTE (`status=0`, `leaf=0`). Verdict: `PMD_NOT_INDUCED_ENVIRONMENT`; no kernel defect or PMD PASS is claimed.
- PUD verdict: `PUD_NOT_INDUCED_ENVIRONMENT`. The device is AArch64 4K pages with `CONFIG_HUGETLBFS` disabled and no usable hugetlb pool. No 1 GiB allocation, `/dev/mem`, vendor physical region, or new kernel fixture was attempted.
- Taxonomy static audit: active source contains distinct branches for `SPECIAL_PTE`, `VM_PFNMAP`, `VM_IO`, `VM_MIXEDMAP`, `ZONE_DEVICE`, `RESERVED_PAGE`, and `SLAB_PAGE`. Runtime fixtures for all seven were not safely inducible in this window; they remain `NOT_INDUCED`, not PASS.
- VMA gap matrix: leading/interior/trailing gaps, `max_dist=0`, maximum-distance rejection and `address >= task_size` rejection are accepted by the corrected harness. The same-distance low-address runtime fixture is mathematically unreachable for page-aligned 4K gap boundaries under the implementation's `gap_end - 1` distance convention; the equal-distance comparison was statically audited as low-address-first.
- Evidence: `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\pagewalk-remaining-acceptance-20260924.txt`, SHA-256 `8B6BA08E1B3022EA0D03338CF081D19BB865A725C064EADE09986EB5A9DF54E3`.
- Device PMD temporary files and child were removed. This entry does not change the accepted build artifact or boot identity. Rollback copies: `D:\Neno-Ksu-GKI\docs\PAGEWALK_PHYSICAL_README_20260921.md.pre-pagewalk-remaining-acceptance-20260924.work.md`, `D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\HANDOFF\_PAGEWALK_ONLY_20260920.md.pre-pagewalk-remaining-acceptance-20260924.work.md`, and `D:\Neno-Ksu-GKI\docs\KERNEL_BUILD_RECORD.md.pre-pagewalk-remaining-acceptance-20260924.work.md`.

### 2026-09-24 — R0 capability and usage documentation

- New operator-facing canonical document: D:\Neno-Ksu-GKI\docs\PAGEWALK_CAPABILITIES_AND_USAGE_20260924.md.
- The document records the accepted ABI and operation order: QUERY, session lease, PROCESS_FIND, TARGET_OPEN/VALIDATE, MAPS/GAP, BATCH_READ, TRANSLATE, PA_READ, VERIFY, READ_RANGE, STATS, target close, session revoke and close.
- It updates the effective current limits to max_item_size=2048 and max_batch_data=524288, records feature bits 0 through 14 including TRANSLATE, PA_READ, VERIFY, READ_RANGE, STATS, SNAPSHOT and RATE_LIMIT, and documents per-item status versus ioctl errno handling.
- Core invariants remain unchanged: one opener, CAP_SYS_PTRACE, session gating, PID/starttime fail-closed, no physical/page-table/process-memory write, single-page PA_READ, no cross-page batch item and bounded range of at most eight pages.
- README corrections mark the old 256/32768 values as superseded and point to the new capability document. Historical acceptance sections remain time-point records; current disposition is the top status and latest remaining-acceptance section.
- Rollback copies: D:\Neno-Ksu-GKI\docs\PAGEWALK_PHYSICAL_README_20260921.md.pre-capabilities-usage-20260924.work.md, D:\Neno-Ksu-GKI\docs\KERNEL_BUILD_RECORD.md.pre-capabilities-usage-20260924.work.md, and D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\HANDOFF\_PAGEWALK_ONLY_20260920.md.pre-capabilities-usage-20260924.work.md.

## 2026-09-24 kcmsg 架构重建构建（源码切换 + 窄编译 + full build）— PASS

- 触发：R0 读取线架构重建（命名空间中性化 + 设备注册重构 + ABI 编码重排），构建输入 `D:\Neno-Ksu-GKI\findings\pagewalk-exposure-audit-20260924\fixes\stealth\out-strict\`（hardening T1-T20 + 架构重建 S1-S7，离线审计产物）。
- 源码切换：新增 `drivers/misc/kcmsg/{kcmsg.c,kcmsg_uapi.h,Kconfig,Makefile}`、`tools/kcmsg/`；父级 `drivers/misc/{Kconfig,Makefile}` 引用切换（`.pre-20260924-kcmsg-rename.work` 备份）；旧 `drivers/misc/pagewalk/` 原样保留为历史/回滚材料，不再参与构建。
- 窄编译门：`out/kcmsg-narrow-r510928-j1-20260924`，`make -j1 drivers/misc/kcmsg/kcmsg.o` 一次通过；`CONFIG_ANDROID_KCMSG=y`，旧符号清零。
- Full build：`out/kcmsg-full-r510928-j1-20260924-rebuild`（克隆 exact 产物作增量基），Android clang r510928 / 18.0.0，`-j1`，`KBUILD_BUILD_*`/`LOCALVERSION` 环境与 exact 线一致。产物齐备（Image、vmlinux、System.map、Module.symvers、kcmsg.o、built-in.a）；`UTS_RELEASE`/`compile.h`/`linux_banner` 与 stock 身份逐字节一致；`CONFIG_ANDROID_KCMSG=y`。
- 验证：System.map 57 个 kcmsg 符号、0 个旧前缀符号；指纹扫描（旧驱动 token + 品牌/构建 id token）0 命中。`sha256-manifest.txt` 在输出目录。
- 重要澄清（断言修正）：vmlinux `.strtab` 的 `STT_FILE "pagewalk.c"` 是 **stock 内核自带 `mm/pagewalk.c`**（`linux/pagewalk.h` 页表遍历库）编译单元名，属 stock 身份内容、每台 Linux 内核都有，不是本线足迹，**不得改名**（改名反而制造新指纹）。首轮指纹断言正则过宽（bare `Neno` 误伤 `lineno`/`zoneno` 等 stock 串），已修正为精确 token + `pagewalk.c` 白名单后复验 PASS。
- 未执行：boot v4 打包、刷入（需用户确认）、实机 P5' 验收矩阵。

## 2026-09-24 kcmsg boot v4 打包 — PASS（built_not_flashed）

- 脚本：`D:\Neno-Ksu-GKI\findings\pagewalk-exposure-audit-20260924\fixes\package-kcmsg-boot-r510928-j1-20260924.py`（exact 打包线改路径复用）。
- 输入：base boot `boot-device-current-boot_a-20260906-035856.img` + staging `kcmsg-full-r510928-j1-20260924-rebuild\Image`（SHA-256 `850ad0f29e4e88bf9c77d0805d01d23eb869efdaeeb9d09bdda335b6fea92536`，与构建产物一致）。
- 校验：Android boot header v4 / header_size 1584 / payload `0x1000` / kernel_size 36588032（与裸 Image 尺寸精确相等）/ ramdisk 0；header 前缀与 suffix 逐字节未变；内嵌 kernel 回读 hash == Image hash。
- 产物：`D:\Neno-Ksu-GKI\build\boot-images\candidates\boot-kcmsg-full-r510928-j1-20260924-rebuild.img`（SHA-256 `d3b0a323be7e70dad8657fa34c9962fb4f2eec4d8ec37d4333a1fded18891c3d`）+ `.manifest.json` + `.package-report.txt`。
- 状态：**built_not_flashed**。未执行：刷入（需用户确认）、实机 P5' 验收矩阵。

## 2026-09-24 kcmsg boot_a 刷入 + 实机验收 — PASS

- 刷入：`fastboot flash boot_a`（serial 479dd1a7，slot a，仅 boot_a）+ `fastboot reboot`，均 OKAY。候选 `boot-kcmsg-full-r510928-j1-20260924-rebuild.img`（SHA-256 `d3b0a323be7e70dad8657fa34c9962fb4f2eec4d8ec37d4333a1fded18891c3d`）。
- 新 boot_id `8cd571b9-475d-4ae2-bc3d-7636a5d9e484`；`uname -r` 与 `/proc/version` 与 stock banner 逐字节一致。
- 静态面：/proc/misc 无条目、/proc/devices 仅 `431 kcmsg`、config.gz 仅 `CONFIG_ANDROID_KCMSG=y`、kallsyms 仅 kcmsg_*、/dev 与 /sys/class/misc 无节点。
- 验收（r510928 freestanding harness）：query-smoke PASS（0x7fff/2048/524288/lease 三值）；e2e 全链 PASS（BATCH_STATUS=0 语义实机确认）；否定用例 4/4 PASS（tag-only -22、VERIFY 跨页 -22、PA_READ 未登记 -2、降权 -1 fail-closed）。
- SELinux 发现（E3 类）：/data 手工节点为 `system_data_file` 标签被拒（EACCES），devtmpfs /dev 节点 `device` 标签可开；瞬态节点落点定为 /dev/<随机名>。
- 证据：`D:\Neno-Ksu-GKI\findings\pagewalk-exposure-audit-20260924\kcmsg-device-acceptance-20260924.txt`。设备侧临时节点/harness 已清理。
- 待补验收：stress/g1/pidreuse/p4/pmd/extended-vma 六个回归 harness 在新内核重跑、B1 直方图基线、app 上下文探测器。


## 2026-09-25 L3 native no-game R8 acceptance — PASS

- Scope: user-space read-only acceptance of the R7 self-fixture recorder via configured LAN Root MCP. No kernel/source/config/boot/module change, flash, reboot, game/Feed/Overlay operation, or game-memory access.
- Boot 8cd571b9-475d-4ae2-bc3d-7636a5d9e484; release 6.6.77-android15-8-gca30f3b4bef6-abogki440974771-4k; KCMSG major 431; 4096-byte pages. These were read again on device, not inferred from old notes.
- Native artifact SHA-256 b9a465cf0ac9b0ae713d5adcab703c905abdce327a3a7828d2f3d98c74284822; host/device hashes match. Each run used a new private directory and transient /dev node; no existing artifacts were overwritten.
- Run 1: PID 26992 / starttime 8924866; Run 2: PID 31605 / starttime 8929273. Both: QUERY 0x7fff, 7 maps, two successful 32-byte reads, exact 64-byte fixture oracle, exit 0, exact host transcript replay.
- Both runs explicitly checked TARGET_CLOSE, SESSION_REVOKE and FD_CLOSE. Independent follow-up confirmed temporary nodes/directories absent, fixture comms no longer running, and unchanged boot identity.
- Evidence: D:/DeltaForce_Reverse/findings/l3_t3_samecall_plan_audit_20260924/p2.work/native_no_game/r8-device-evidence-20260925/ ; report: D:/DeltaForce_Reverse/findings/l3_t3_samecall_plan_audit_20260924/p2.work/T3_P2_PROGRESS_20260925_R8_DEVICE_NOGAME.md . Complete run configs, commands, MCP results, captures, receipts and hashes retained.
- Boundary: no-game read/record/replay PASS only. Fresh software P2 bundle producer remains incomplete; same-call and coordinate publication remain blocked. No claim of cryptographic producer or kernel-source attestation.
- Rollback for this documentation-only append: D:/Neno-Ksu-GKI/docs/KERNEL_BUILD_RECORD.md.pre-20260925-l3-native-nogame-r8.work ; pre-append SHA-256 95c15dc8d62efcf86ee09717abf79ea40b9e2a1533f950034563d6e0896bc0b4.

## 2026-09-25 R4 isolated pre-game userspace acceptance - STARTED

- Scope: Android/AArch64 API35 candidate on SDK36; mock adapter/socket tests and KCMSG self-process QUERY/FIND/MAPS/read/close/revoke only, via current configured LAN Root MCP. No game/Feed/Overlay start, product service replacement, kernel/module build or load, flash, reboot, or game memory access.
- Candidate: D:/DeltaForce_Reverse/findings/l3_t3_samecall_plan_audit_20260924/p2.work/canonical_userspace_pregame_r4.work/ . Runtime runner generates a fresh private directory and transient /dev node from the freshly observed KCMSG major; verifies artifact hashes and removes only its exact created paths.
- Initial read-only preflight: sampler node absent. No sampler acceptance or game-entry permission is inferred from mocked tests or C compilation.
- Evidence target: candidate evidence/device-run-01/ (fresh run config, results, hashes, cleanup and boot check). Completion is recorded separately after execution.
- Copy-first record backup: D:/Neno-Ksu-GKI/docs/KERNEL_BUILD_RECORD.md.pre-20260925-r4-pregame.work ; SHA-256 21233f3fafaf00e45205794446f8e4f4f80033f0c9a71663513abf0b709a7510.

## 2026-09-25 R4 isolated pre-game userspace acceptance - COMPLETED WITH CLOSED RELEASE GATES

- Candidate: D:/DeltaForce_Reverse/findings/l3_t3_samecall_plan_audit_20260924/p2.work/canonical_userspace_pregame_r4.work/ . No kernel source/config/build/module/boot change, module load, flash, reboot or game/Feed/Overlay operation. Existing product services were not replaced.
- Six C binaries build as API35/AArch64 PIE using NDK r27b; actual device is SDK36. Host 67 adapter checks, 17 wire tests, SIGPIPE regression, sanitizer/static checks, 9 Go tests and 9 TLS/Unix tests pass. TLS host fixture keeps mTLS1.3/ALPNv3/leaf allowlist/token/UID-GID hardening; arm64 device TLS remains unaccepted.
- Initial device run01 failed only the mocked adapter stage (42/67 failures), before the real KCMSG node/test. Bionic ioctl unsigned-overload symbol rename bypassed the original macro. Header-first mock definition fixed it; original failure and successful cleanup remain in evidence.
- Device runs02 and03 pass all 67 mock checks, closed-peer check, and real self-only QUERY -> fresh PROCESS_FIND -> TARGET_MAPS -> exact 256-byte own-page BATCH_READ -> TARGET_CLOSE -> SESSION_REVOKE. Per-run PID/starttime, SHA-256 and stdout/stderr are in the separate operations.json/config.json files. Both use fresh private directories/transient /dev nodes and verify complete cleanup and unchanged boot 8cd571b9-475d-4ae2-bc3d-7636a5d9e484.
- Fresh sampler node checks remain absent. No sampler or same-call evidence was inferred. GAME_ENTRY_ALLOWED=false, promotion_allowed=false, same_call_evidence=false, coordinate_publication=false; device sampler, full device TLS and canonical product source pin remain open.
- Final independent host check: zero Feed processes. Overlay status disabled; installed worker stopped; existing TLS services unchanged. The aggregate Gateway Feed query failed, so the independent query is retained instead of silently treating that failure as a confirmed status.
- Report: candidate ACCEPTANCE.md. Source/build/evidence manifests and tools/verify_release.py support read-only offline integrity verification. No Git stage/commit/push.
- Copy-first completion backup: D:/Neno-Ksu-GKI/docs/KERNEL_BUILD_RECORD.md.pre-20260925-r4-final.work ; SHA-256 26d0a636c8f49722c3ec07dc7bc33b849583ae9ad663b37a7ba958d0cac3ea38.

## 2026-09-25 R5 isolated TLS/KCMSG own-fixture acceptance - STARTED

- Scope: candidate source copy only; fresh temporary device directory and KCMSG node; device loopback TLS1.3 -> UID2919 proxy -> gateway -> worker -> own new fixture. No game/Feed/Overlay lifecycle, product replacement, module load, kernel change, flash, reboot, ADB, Frida or game-memory operation.
- Fresh prerequisite: swsamp absent from /dev, /proc/misc and /proc/devices; sampler smoke remains blocked and cannot be inferred from TLS or mocked tests.
- Evidence: D:/DeltaForce_Reverse/findings/l3_t3_samecall_plan_audit_20260924/p2.work/canonical_userspace_pregame_r5.work/evidence/tls-device-run-01/ .
- Copy-first backup: D:/Neno-Ksu-GKI/docs/KERNEL_BUILD_RECORD.md.pre-20260925-r5-tls-start.work; SHA-256 0083797fc7fb74f959a172acb1cdced7aee0ef2a24f2ba24de10971060f52477.

## 2026-09-25 R5 isolated device TLS acceptance - COMPLETED WITH CLOSED GAME GATES

- Scope: userspace-only candidate and isolated own fixture, no kernel source/config/build, module load, boot image change, flash or reboot. Transport used the existing bridge's current configured LAN; no ADB.
- Two clean device runs pass real loopback TLS1.3/mTLS/leaf allowlist/ALPNv3/token and Unix UID/GID isolation through KCMSG FIND/MAPS/READ. Each runs 9 subtests and exactly matches a 256-byte oracle. PID/starttime 21704/11674585 and 15783/11697140 are evidence-bound historical identities.
- Three temporary run roots/nodes, including failed run01, are independently confirmed absent. Passing runs reaped all target/worker/gateway/proxy children. Final boot remains 8cd571b9-475d-4ae2-bc3d-7636a5d9e484; release 6.6.77-android15-8-gca30f3b4bef6-abogki440974771-4k.
- R5 builds 8 Android C/assembly binaries plus 4 Go binaries; 29 source/ABI input hashes are checked before and after builds. Final binaries are byte-identical to tested artifacts. Host adapter67/wire17/Go9/TLS9/sanitizers/static audit PASS.
- Sampler fixture compiled; /dev/swsamp and matching registration remain absent. Device executable returns BLOCKED_NODE_ABSENT/exit77 before capture. No sampler source-to-current-kernel or positive runtime compatibility claim is made.
- Six canonical product source/build files remain missing. CANDIDATE_SOURCE_INPUT_PIN=PASS is not CANONICAL_PRODUCT_SOURCE_PIN. GAME_ENTRY_ALLOWED=false, promotion_allowed=false, same_call_evidence=false, coordinate_publication=false.
- No game/Feed/Overlay lifecycle, product service replacement, game-memory access, Git stage/commit/push or memory-database write. Failure logs and rollback copies retained.
- Evidence/report: D:/DeltaForce_Reverse/findings/l3_t3_samecall_plan_audit_20260924/p2.work/canonical_userspace_pregame_r5.work/ACCEPTANCE.md .

## 2026-09-25 session-window sampler R7 - STARTED

- Copy-first candidate: D:/DeltaForce_Reverse/findings/l3_t3_samecall_plan_audit_20260924/p2.work/capture_only_session_p2_r7.work . R6 and R5 source/evidence remain unchanged.
- Scope: independent P2 vsdmem/vsdm cdev candidate, no fixed node, CAP_SYS_PTRACE gates, pagination cursor correction, session-only load/delete_module ownership and randomized 0700 device fixture artifacts.
- Status: source migration started; not yet built, loaded or runtime accepted. No boot/kernel-image/product-service replacement, game/Feed/Overlay lifecycle action, ADB or game-memory access.
- Both clean runs must pass functional and independent artifact/module cleanup oracles; any unverified cleanup is a failure.

## 2026-09-25 session-window sampler R7 - LOAD ACCEPTANCE STARTED

- Offline module build PASS: vsdmem.ko SHA-256 47f7c995e68c4e6c50f6344ff59ea50b16ee52aa2c5ac60ab96fa0be19c464c2; 41 imported symbol CRCs match accepted active output; KCFI enabled; 9 offline contract tests PASS.
- Fresh pre-load binding PASS: boot 8cd571b9-475d-4ae2-bc3d-7636a5d9e484; active vmlinux Build ID b44f3782c28e7f6444d3ecea52e90efdf9774edd matches /sys/kernel/notes; boot_a and accepted boot candidate SHA match; runtime config matches pinned active output. compile.h differs only build user/host, machine/compiler match; evidence records rather than suppresses this difference.
- Device SELinux remains Enforcing. Existing Gateway selected configured LAN; no ADB. Module and vsdm registration confirmed absent before load.
- Next operation: isolated own-fixture session owner loads this exact candidate, closes FDs and calls delete_module, deletes random private 0700 artifacts, then host independently checks absence. Stop after any failed round; do not substitute compile success for runtime acceptance.
- No game, Feed, Overlay, installed-product service or boot-image mutation. Kernel taint is recorded, not cleared or hidden.

## 2026-09-25 R7 session-window sampler — OWN-FIXTURE ACCEPTANCE COMPLETED

- Candidate/report: D:/DeltaForce_Reverse/findings/l3_t3_samecall_plan_audit_20260924/p2.work/capture_only_session_p2_r7.work/ACCEPTANCE.md. Copy-first R5/R6 originals: 16 hash-identical inputs; no product promotion.
- Existing fixplan P2 vsdmem/vsdm bare cdev, CAP_SYS_PTRACE open/ioctl checks and transient random 0600 /dev open-unlink nodes. Module exists only inside owned capture sessions and exits with ordinary delete_module; no idle residency/forced unload/autoload.
- Final two clean normal runs: 48 and 44 exact-oracle records, zero dropped, four negatives each. Historical PID/starttime 24373/12121646 and 24515/12121724; bound to boot 8cd571b9-475d-4ae2-bc3d-7636a5d9e484 and the run ledgers.
- Deterministic SIGTERM after enable: expected functional interruption, cleanup PASS, child reaped, delete_module success. Earlier polling-injection failures remain preserved and excluded from cancellation acceptance.
- Final independent check: all seven run roots and 42 ledger-owned artifact/node paths absent; vsdmem sysfs/proc registration and vsdm cdev absent; SELinux Enforcing, taint 13824 unchanged. Random executables lived only in private root-owned 0700 directories and were removed.
- Module SHA-256 47f7c995e68c4e6c50f6344ff59ea50b16ee52aa2c5ac60ab96fa0be19c464c2; 41 import CRCs validated; running release 6.6.77-android15-8-gca30f3b4bef6-abogki440974771-4k, Build ID b44f3782c28e7f6444d3ecea52e90efdf9774edd, active config and installed boot hash matched. No claim based on 6.6.30 stand-in equivalence.
- No game/Feed/Overlay, installed product, boot image, ADB/Frida/HWBP or game-memory operation. GAME_ENTRY_ALLOWED=false; promotion_allowed=false; game_same_call_evidence=false; coordinate_publication=false. Canonical product ownership and actual game same-call evidence remain separate unresolved gates. Owner SIGKILL/kernel/power loss cleanup is not guaranteed.


## 2026-09-25 R8 authenticated session sampler integration - RUNTIME TEST STARTED

- Copy-first candidate: D:/DeltaForce_Reverse/findings/l3_t3_samecall_plan_audit_20260924/p2.work/userspace_sampler_integration_r8.work. R5/R7 originals remain pinned; candidate is not installed-product source ownership.
- Android userspace and TLS builds PASS; reused immutable R7 vsdmem.ko SHA256 47f7c995e68c4e6c50f6344ff59ea50b16ee52aa2c5ac60ab96fa0be19c464c2. No new kernel/Image/boot/module build, no flash or reboot.
- Planned runtime: fresh kernel/config/boot binding before every run; actual dynamically discovered SoftAP/configured LAN; exact-interface/exact-peer TLS1.3 mTLS and token authentication. Only newly spawned own fixture identity/maps/data are used.
- Existing P2 vsdmem/vsdm identity and random open-unlink 0600 cdev nodes; session-only module load/unload, root-owned 0700 directories and random test executable names. Supervisor receipts plus independent root/artifact/module absence are mandatory.
- Two clean end-to-end fixture runs and bounded enabled-disconnect, TLS idle, supervisor SIGTERM and own-target exit tests are planned; NOT yet runtime accepted. Module unload uses ordinary delete_module, never forced. Taint/SELinux are recorded, not cleared or hidden.
- No game/Feed/Overlay start/stop, game-memory access, installed-product replacement, ADB, Git stage/commit/push or memory write. Game same-call/coordinate/publication/product-promotion gates remain false.
- Wire-v3 adapter is explicit; it is not legacy-v2 protocol parity. KCMSG exposes exact-comm PROCESS_FIND, not legacy PROCESS_SCAN. Unsupported scan stays fail-closed rather than using proc/ADB fallback.

## 2026-09-25 R8 authenticated LAN sampler - PRE-GAME CANDIDATE ACCEPTED

- Report: D:/DeltaForce_Reverse/findings/l3_t3_samecall_plan_audit_20260924/p2.work/userspace_sampler_integration_r8.work/ACCEPTANCE.md. Versioned wire-v3 candidate; installed services and the legacy v2 collector were not replaced.
- Actual PC -> configured LAN -> TLS1.3/mTLS/token -> gateway/worker -> KCMSG + exact R7 vsdmem module passed twice: 91/95 same-record 12-byte own-fixture oracles, zero dropped; raw replay PASS.
- Existing fixplan P2 vsdmem/vsdm identity, random open-unlink 0600 cdevs, session-only load/ordinary delete_module. Random executables stay inside root-owned 0700 directories. Ten loads/ten unloads; no forced/fallback unload.
- Enabled disconnect, TLS idle timeout, supervisor SIGTERM and own-target exit cleanup PASS. Final four roots/64 owned paths/eight abstract sockets absent; children reaped; module/cdev absent. Boot 8cd571b9-475d-4ae2-bc3d-7636a5d9e484, SELinux Enforcing and taint 13824 unchanged.
- Ten Android and four Go artifacts pinned. Host 67 adapter/17 wire/11 Go/9 TLS/7 parser/3 audit tests plus ASan/UBSan PASS. 49 original inputs unchanged; R7 seal still verifies.
- No game/Feed/Overlay, game-memory, product-service, boot, ADB or Git/memory-write operation. Actual game caller evidence remains uncollected. Six canonical v2 source/build files, product migration/ownership and PROCESS_SCAN parity remain unresolved; fixture acceptance does not promote them.
- GAME_ENTRY_ALLOWED=false; diagnostic_only=true; game_same_call_evidence=false; coordinate_publication=false; promotion_allowed=false. See COMPATIBILITY.md for the adapter and next boundary.


## 2026-09-25 P2 actual-entry integration - OWN-FIXTURE ACCEPTANCE STARTED

- Workspace: D:/DeltaForce_Reverse/findings/l3_t3_samecall_plan_audit_20260924/p2.work/l3_r8_integration.work. Copy-first active collector/orchestrator/assembler/launcher edits, explicit wire-v3 and VSD-v1 conversion; R7/R8 seals remain immutable.
- Built one derived Android userspace supervisor adding explicit serve-only mode; no fixture is spawned in request mode. No kernel/module rebuild: reuse R7 module 47f7c995e68c4e6c50f6344ff59ea50b16ee52aa2c5ac60ab96fa0be19c464c2.
- Test actual start_l3_auto.work.ps1 CaptureOnly entry against two new owned fixtures, then authenticated serve-only/no-target smoke. Fresh boot/config/Build-ID/image binding required before each window.
- P2 vsdmem/vsdm naming unchanged; random 0600 open-unlink nodes, random executables under 0700 roots, ordinary session-end delete_module and full ledger cleanup mandatory. No game/Feed/Overlay, installed-product replacement, ADB, boot operation or memory write.
- Exact unique FIND and TARGET_MAPS are the implemented acquisition dependency; no PROCESS_SCAN parity claim and no proc identity fallback. Missing independent caller/stack/oracle evidence must still reject bundle promotion.

## 2026-09-25 P2 actual-entry integration - PRE-GAME ACCEPTANCE COMPLETED

- Report: D:/DeltaForce_Reverse/findings/l3_t3_samecall_plan_audit_20260924/p2.work/l3_r8_integration.work/ACCEPTANCE.md. Existing P2 collector/orchestrator/assembler and actual PowerShell capture-only launcher integrated; separate owned-request/serve-only path tested. No installed-product replacement.
- Final qualification: two clean actual-entry fixture captures 63/63 records; full CaptureRequest path against an independently hosted fixture 65 records; zero drops and independent 12-byte oracles PASS. Three loads/three ordinary unloads, no fallback/forced unload. Serve-only/no-target and separate fixture host load zero modules.
- First failed functional attempt correctly rejected unbound re-FIND on a pinned connection; client now pins identity on revalidation, regression-tested. Failed attempt retained and cleaned, not counted as clean functional acceptance. All this integration's attempts: six loads/six ordinary unloads.
- Fresh binding before each window matched R7 boot/config/Build-ID/boot-image attestation. Exact R7 module SHA256 47f7c995e68c4e6c50f6344ff59ea50b16ee52aa2c5ac60ab96fa0be19c464c2 reused; no kernel/module build or boot operation. One derived userspace owner built with pinned NDK; source/binary pins in build/owner-manifest.json.
- Final independent verification: all nine roots / 144 ledger-owned paths / 18 abstract sockets absent; children reaped; vsdmem/vsdm absent; boot 8cd571b9-475d-4ae2-bc3d-7636a5d9e484, SELinux Enforcing, taint 13824 unchanged. Device executables random inside root-owned 0700 directories; original fixplan P2 nodes unchanged.
- 64 offline regressions PASS; R8 244-file and R7 87-file seals verified unchanged. Exact FIND/MAPS satisfies this capture path; generic PROCESS_SCAN unsupported, not a blocker. Historical v2 filename restoration not required by selected versioned-candidate route.
- Stop at current game-derived caller/stack/oracle/selector/Actor evidence. No game/Feed/Overlay lifecycle action, game-memory operation, ADB, Git commit or memory write. Game evidence/publication/promotion gates remain false.

## 2026-09-26 L3 current-process bounded capture — STARTED

- Continuation of task 01a0d8be-680f-7002-b9b7-5e99fa3d2099; evidence at D:/DeltaForce_Reverse/findings/l3_capture_20260926.work.
- Reuse sealed R8 wire-v3 userspace and exact R7 capture-only module, no build/flash/reboot. Discover current exact game identity/maps through authenticated FIND/MAPS before choosing any PC scope.
- Dynamic SoftAP/configured LAN only. Separate serve-only discovery has no fixture and no sampler load. A bounded capture, if executable scope and identity are proven, uses session-only ordinary load/unload and independent cleanup.
- No ADB, Frida, HWBP, ptrace, game-memory write, game/Feed/Overlay restart, Git operation or agent-memory write. Same-call/publication/promotion gates remain false until current independent evidence passes.


## 2026-09-26 L3 continuation — BLOCKED_AT_AUTHENTICATED_TARGET_DISCOVERY

- Report: D:/DeltaForce_Reverse/findings/l3_capture_20260926.work/REPORT.md. Game foreground observed; configured LAN/mTLS and fresh owner FIND positive control passed, but tested game exact-comm FIND requests returned -116. No game PID/starttime/TID accepted and no game sample captured. ESTALE conflates zero-result and identity-check failures; precise exclusion cause remains unproven.
- Four serve-only windows, zero module loads/unloads, no fixture sampling. A separate HTTP503 initialization attempt performed no device staging. Final independent check: 4 roots / 64 owned paths / 8 abstract sockets absent; owned children reaped. Boot 8cd571b9-475d-4ae2-bc3d-7636a5d9e484, taint 13824, SELinux Enforcing unchanged.
- R8 integration and R7/R8 parent seals verified. No kernel/source/module build, flash/reboot, game/Feed/Overlay restart, installed-service change, ADB, Frida, HWBP, ptrace operation, game-memory access or memory-database write. Same-call/publication/promotion gates remain false.

## 2026-09-26 L3 discovery-v1 userspace-only validation - STARTED

- Evidence: D:\DeltaForce_Reverse\findings\l3_discovery_live_20260926.work. Explicit current task approval; dynamic SoftAP/configured LAN only.
- Copy-first derived userspace owner removes sampler environment. No module file staged; exact candidate worker/gateway/proxy reused from offline seal.
- Two bounded clean windows planned. Owned renamed-leader process/thread positive control precedes game PROCESS_SCAN and GameThread membership.
- Client permits only AUTH/PING/INFO/SCAN. No game memory reads/writes, sampling, HWBP, ADB, Frida, Feed/Overlay action, kernel/module build/load or boot operation.

## 2026-09-26 L3 discovery-v1 userspace-only validation - BLOCKED

- Result: D:\DeltaForce_Reverse\findings\l3_discovery_live_20260926.work\evidence\run-result.json. Completed windows=1.
- Live discovery accepted=False. Error=['RuntimeError: owner exited before READY: {"kind":"owner_cleanup","cleanup_result":"PASS","ready":true,"stage":"session-window","signal":17,"loads":0,"unloads":0,"fallback_unload":false,"unload_errno":0,"children_reaped":true}\ndevice open: -2\n'].
- Game samples=0; same-call/publication/promotion remain false. Each window records owned cleanup and boot/taint/SELinux checks; do not promote absence of a receipt into cleanup success.

## 2026-09-26 L3 discovery-v1 userspace-only validation - STARTED

- Evidence: D:\DeltaForce_Reverse\findings\l3_discovery_live_20260926.work. Explicit current task approval; dynamic SoftAP/configured LAN only.
- Copy-first derived owner leaves VSD_NODE absent: sampler capability disabled. VSD_MODULE is only a nonexistent-path marker required by the legacy ephemeral KCMSG node wrapper; no module file staged. Sealed worker/gateway/proxy unchanged.
- Two bounded clean windows planned. Owned renamed-leader process/thread positive control precedes game PROCESS_SCAN and GameThread membership.
- Client permits only AUTH/PING/INFO/SCAN. No game memory reads/writes, sampling, HWBP, ADB, Frida, Feed/Overlay action, kernel/module build/load or boot operation.

## 2026-09-26 L3 discovery-v1 userspace-only validation - PASS

- Result: D:\DeltaForce_Reverse\findings\l3_discovery_live_20260926.work\evidence\retry-02\run-result.json. Completed windows=2.
- Live discovery accepted=True. Error=[].
- Game samples=0; same-call/publication/promotion remain false. Each window records owned cleanup and boot/taint/SELinux checks; do not promote absence of a receipt into cleanup success.

## 2026-09-26 L3 discovery-v1 live validation - INDEPENDENT CLOSEOUT

- Acceptance: D:\DeltaForce_Reverse\findings\l3_discovery_live_20260926.work\ACCEPTANCE.json. Two clean authenticated schema-v1 windows passed; first startup failure preserved and cleaned.
- Window-bound game PID=31662, starttime=16687561, comm=MainThread-UE4, UID=10293, boot=8cd571b9-475d-4ae2-bc3d-7636a5d9e484. Game build identity not collected.
- Both windows returned the same 15 GameThread members. Membership is accepted; no unique sampling thread selected and no samples collected.
- Final independent cleanup: 3 roots / 48 ledger paths / 6 abstract sockets absent; loads=unloads=0; boot, taint and SELinux unchanged. Feed stopped, Overlay disabled, installed proxy identities unchanged.
- Legacy startup coupling required a nonexistent-path VSD_MODULE marker for transient KCMSG nodes while VSD_NODE remained absent. No module file staged and INFO capabilities=231. Sealed discovery worker/gateway/proxy unchanged.
- No kernel/module build/load, flash/reboot, ADB/Frida, game memory request or game restart. Same-call/publication/promotion remain false.

## 2026-09-26 L3 current-match discovery and mapping - STARTED

- Evidence: D:\DeltaForce_Reverse\findings\l3_match_sampling_20260926.work
- Fresh authenticated process/thread/maps; no sampling module or game writes. Dynamic SoftAP/configured LAN; Feed/Overlay untouched.

## 2026-09-26 L3 current-match discovery and mapping - PASS

- Evidence: D:\DeltaForce_Reverse\findings\l3_match_sampling_20260926.work\evidence\inspect-01
- Fresh identity: {"pid": 31662, "starttime": 16687561}. Cleanup verified=True. No game samples.

## 2026-09-26 L3 current-match bounded sampling - STARTED

- Evidence: D:\DeltaForce_Reverse\findings\l3_match_sampling_20260926.work\evidence\sample01
- Exact pinned R7 module and accepted discovery-v1 userspace; fresh process/thread/maps on authenticated wire-v3.
- Diagnostic coarse PC profile over fresh executable libUE4 mapping; all current GameThread members plus leader, 5ms period, bounded windows.
- No game-memory writes, HWBP, ADB, Frida, game/Feed/Overlay restart, boot change or product replacement.

## 2026-09-26 L3 current-match bounded sampling - FAIL

- Evidence: D:\DeltaForce_Reverse\findings\l3_match_sampling_20260926.work\evidence\sample01
- Identity: {"pid": 31662, "starttime": 16687561}; raw records=0.
- Cleanup verified=True; failure=RemoteError: remote status -116.
- Diagnostic only. Independent caller/stack/writer oracle not established; publication/promotion remain false.

## 2026-09-26 L3 threadbind1 owned non-leader fixture - STARTED

- Copy-first derived userspace candidate only: D:\DeltaForce_Reverse\findings\l3_match_sampling_20260926.work\candidate.work
- Explicit ADD revision 1 binds process and thread starttimes independently; original kernel/module and product unchanged.
- 36 ASan/UBSan identity checks passed. Owned fixture and negative identity/revision controls precede game retry.

## 2026-09-26 L3 threadbind1 owned non-leader fixture - FAIL

- Evidence: D:\DeltaForce_Reverse\findings\l3_match_sampling_20260926.work\evidence\threadbind-fixture01
- Records=0; cleanup=True; failure=EOFError: peer closed.

## 2026-09-26 L3 threadbind1 owned non-leader fixture - STARTED

- Copy-first derived userspace candidate only: D:\DeltaForce_Reverse\findings\l3_match_sampling_20260926.work\candidate.work
- Explicit ADD revision 1 binds process and thread starttimes independently; original kernel/module and product unchanged.
- 36 ASan/UBSan identity checks passed. Owned fixture and negative identity/revision controls precede game retry.

## 2026-09-26 L3 threadbind1 owned non-leader fixture - PASS

- Evidence: D:\DeltaForce_Reverse\findings\l3_match_sampling_20260926.work\evidence\threadbind-fixture02
- Records=50; cleanup=True; failure=None.

## 2026-09-26 L3 current-match bounded sampling - STARTED

- Evidence: D:\DeltaForce_Reverse\findings\l3_match_sampling_20260926.work\evidence\sample02
- Exact pinned R7 module and accepted discovery-v1 userspace; fresh process/thread/maps on authenticated wire-v3.
- Diagnostic coarse PC profile over fresh executable libUE4 mapping; all current GameThread members plus leader, 5ms period, bounded windows.
- No game-memory writes, HWBP, ADB, Frida, game/Feed/Overlay restart, boot change or product replacement.

## 2026-09-26 L3 current-match bounded sampling - FAIL

- Evidence: D:\DeltaForce_Reverse\findings\l3_match_sampling_20260926.work\evidence\sample02
- Identity: {"pid": 31662, "starttime": 16687561}; raw records=0.
- Cleanup verified=True; failure=ProtocolError: all bounded thread windows were empty.
- Diagnostic only. Independent caller/stack/writer oracle not established; publication/promotion remain false.

## 2026-09-26 L3 current-match bounded sampling - STARTED

- Evidence: D:\DeltaForce_Reverse\findings\l3_match_sampling_20260926.work\evidence\sample03
- Exact pinned R7 module and accepted discovery-v1 userspace; fresh process/thread/maps on authenticated wire-v3.
- Diagnostic coarse PC profile over fresh executable libUE4 mapping; all current GameThread members plus leader, 5ms period, bounded windows.
- No game-memory writes, HWBP, ADB, Frida, game/Feed/Overlay restart, boot change or product replacement.

## 2026-09-26 L3 current-match bounded sampling - FAIL

- Evidence: D:\DeltaForce_Reverse\findings\l3_match_sampling_20260926.work\evidence\sample03
- Identity: {"pid": 31662, "starttime": 16687561}; raw records=0.
- Cleanup verified=True; failure=EOFError: peer closed.
- Diagnostic only. Independent caller/stack/writer oracle not established; publication/promotion remain false.

## 2026-09-26 L3 threadbind1 owned non-leader fixture - STARTED

- Copy-first derived userspace candidate only: D:\DeltaForce_Reverse\findings\l3_match_sampling_20260926.work\candidate.work
- Explicit ADD revision 1 binds process and thread starttimes independently; original kernel/module and product unchanged.
- 36 ASan/UBSan identity checks passed. Owned fixture and negative identity/revision controls precede game retry.

## 2026-09-26 L3 threadbind1 owned non-leader fixture - PASS

- Evidence: D:\DeltaForce_Reverse\findings\l3_match_sampling_20260926.work\evidence\threadbind-fixture03
- Records=49; cleanup=True; failure=None.

## 2026-09-26 L3 current-match bounded sampling - STARTED

- Evidence: D:\DeltaForce_Reverse\findings\l3_match_sampling_20260926.work\evidence\sample04
- Exact pinned R7 module and accepted discovery-v1 userspace; fresh process/thread/maps on authenticated wire-v3.
- Diagnostic coarse PC profile over fresh executable libUE4 mapping; all current GameThread members plus leader, 5ms period, bounded windows.
- No game-memory writes, HWBP, ADB, Frida, game/Feed/Overlay restart, boot change or product replacement.

## 2026-09-26 L3 current-match bounded sampling - PASS

- Evidence: D:\DeltaForce_Reverse\findings\l3_match_sampling_20260926.work\evidence\sample04
- Identity: {"pid": 31662, "starttime": 16687561}; raw records=2.
- Cleanup verified=True; failure=None.
- Diagnostic only. Independent caller/stack/writer oracle not established; publication/promotion remain false.

## 2026-09-26 L3 current-match bounded sampling - STARTED

- Evidence: D:\DeltaForce_Reverse\findings\l3_match_sampling_20260926.work\evidence\sample05
- Exact pinned R7 module and accepted discovery-v1 userspace; fresh process/thread/maps on authenticated wire-v3.
- Diagnostic coarse PC profile over fresh executable libUE4 mapping; all current GameThread members plus leader, 5ms period, bounded windows.
- No game-memory writes, HWBP, ADB, Frida, game/Feed/Overlay restart, boot change or product replacement.

## 2026-09-26 L3 current-match bounded sampling - FAIL

- Evidence: D:\DeltaForce_Reverse\findings\l3_match_sampling_20260926.work\evidence\sample05
- Identity: {"pid": 31662, "starttime": 16687561}; raw records=0.
- Cleanup verified=True; failure=ProtocolError: all bounded thread windows were empty.
- Diagnostic only. Independent caller/stack/writer oracle not established; publication/promotion remain false.

## 2026-09-26 L3 current-match sampling - INDEPENDENT CLOSEOUT

- Evidence: D:\DeltaForce_Reverse\findings\l3_match_sampling_20260926.work
- Current PID=31662/starttime=16687561; 2 raw game records from TID=27669/thread starttime=16867259. Both x2=-EFAULT; strict same-call acceptance remains false. Independent repeat empty.
- Copy-first userspace threadbind1 candidate and separate raw diagnostic validation; exact R7 kernel module unchanged. 36 identity and 20 raw-validator checks plus TLS regressions passed. Owned fixture captures 50 and 49 records excluded from game counts.
- Independent cleanup: 9 roots, 144 paths, 18 abstract sockets absent; 46 ordinary loads/46 ordinary unloads; no fallback. Boot/taint/SELinux unchanged; Feed stopped; Overlay disabled.
- No kernel/module build, boot operation, game write/restart, Frida, ADB, HWBP, installed-service replacement, Git or memory-database write.

## 2026-09-26 L3 VSD diagnostic extension - OFFLINE PRE-DEVICE

- Derived workspace only: `D:/DeltaForce_Reverse/findings/l3_predevice_diag_20260926.work`. Baseline R7 `vsdmem.ko` SHA-256 `47f7c995e68c4e6c50f6344ff59ea50b16ee52aa2c5ac60ab96fa0be19c464c2` unchanged.
- New candidate source adds separate `VSD_DIAG` ioctl `0x24`, explicit diagnostic ABI v1 / 192 bytes, counters for callback/rejection/range/nofault/capture/ring drop and stopped task-clock snapshot. Existing VSD record ABI v1 / 360 bytes and strict L3 acceptance unchanged. `VSD_CAP_DIAGNOSTICS` is optional; old module returns unsupported for this path.
- Prepared kernel output cloned copy-first into this workspace; `Module.symvers` SHA-256 `4cd144c38e1afcc7c5eac55c9668193bc96e527d82be9e2b303365d3f25c2c86`. Module-only out-of-tree build with r510928 clang, `ARCH=arm64 LLVM=1 LLVM_IAS=1 -j1` PASS. No Image/boot rebuild.
- Candidate module: `candidate.work/kernel/vsdmem.ko`, SHA-256 `49d6df21760eeda30685efdcc02f438e66e0c56ec58bc5fc37d852d6d4ee6493`, 264336 bytes, ELF64 AArch64 REL, expected 6.6.77 vermagic. All 42 imported symbol CRCs match the cloned active `Module.symvers`; new `perf_event_read_value` CRC `0xfd6169af` matches.
- Android NDK r27b API35 AArch64 worker/gateway/fixture/owner builds PASS; pinned Go 1.26.5 TLS builds and tests PASS. Host wire 21 tests, adapter 67, raw validator 20, diagnostic ABI 11, diagnostic client 8, Go protocol suite and static audit PASS. Details and hashes: `package/predevice-manifest.json`.
- Historical 2026-09-26 game capture remains 2 raw / 0 valid x2 / L3 not accepted. No device contact, module load, boot flash/reboot, installed-service replacement, game-memory write, game/Feed/Overlay operation, ADB, Frida, HWBP or Git operation occurred in this offline work.
- Runtime acceptance PENDING: exact live boot/config/notes recheck, new-module owned fixture load/unload plus 192-byte diagnostic response and independent cleanup. Then fresh game PID/thread/maps/build and caller-bound window, never historical session reuse. Do not mistake offline CRC compatibility for device load acceptance.

## 2026-09-26 L3 VSD diagnostic owned-fixture - STARTED

- Evidence target: D:/DeltaForce_Reverse/findings/l3_predevice_diag_20260926.work/evidence/fixture01; unique attempt, no overwrite.
- Copy-first record rollback: D:/Neno-Ksu-GKI/docs/KERNEL_BUILD_RECORD.md.pre-l3-diag-fixture-20260926T060542736Z.work; SHA-256 477cb88f8084537e28d4e759ef5f077da17ef112069258913ee9548854d86272.
- Offline gates PASS: 9 packaged binaries, 42 imported CRCs, strict L3 unchanged. Fresh dynamic LAN endpoint discovered via Gateway; no ADB/USB NCM/Frida.
- Planned: live boot/config/notes/SELinux/taint/module-absent pin; ephemeral owned module/fixture, VSD_DIAG 192-byte counter oracle, 12-byte writer oracle, normal load/unload and independent cleanup. No game sampling or game memory write.

## 2026-09-26 L3 VSD diagnostic owned-fixture fixture01 - FAIL-CLOSED

- Evidence: D:/DeltaForce_Reverse/findings/l3_predevice_diag_20260926.work/evidence/fixture01/operations.json and transport.json.
- Failure: historical BOOT pin 8cd571b9-475d-4ae2-bc3d-7636a5d9e484 differs from fresh f7a909e8-c0aa-4e44-881e-92ff40e9c2fe. Static RELEASE/CONFIG_SHA/BOOT_A_SHA/NOTES/SELINUX/MODULES_DISABLED/SIG_ENFORCE/KCMSG_MAJOR all match.
- Failure occurred before private root creation, module upload/load or fixture execution. No game sampling. Retry requires copy-first derived runner with fresh boot-bound attestation, static pin equality, and independent cleanup.

## 2026-09-26 L3 VSD diagnostic owned-fixture fixture02 - STARTED

- Derived runner: D:/DeltaForce_Reverse/findings/l3_predevice_diag_20260926.work/tools/run_fixture_currentboot.work.py; original runner unchanged.
- Fresh boot attestation requires two identical preflight observations and exact historical static pins; current BOOT and TAINT are newly bound for the run.
- Evidence attempt fixture02, copy-first kernel record rollback
D:/Neno-Ksu-GKI/docs/KERNEL_BUILD_RECORD.md.pre-l3-diag-fixture02-20260926T060926561Z.work
. Owned fixture only; any failed oracle stops before game sampling.

## 2026-09-26 L3 VSD diagnostic owned-fixture fixture02 - FAIL-CLOSED

- Evidence: D:/DeltaForce_Reverse/findings/l3_predevice_diag_20260926.work/evidence/fixture02. Fresh current boot attestation PASS; dynamic LAN and TLS 1.3 mTLS/ALPN PASS.
- INFO returned capability mask 0xff; inherited legacy r8_client required exactly 0x3f, so it rejected before sampler ADD/module load.
- Owner cleanup PASS; loads=0, unloads=0, independent cleanup PASS, boot/taint/SELinux unchanged. No diagnostic capture, no game sampling.
- Derived runner backed up to
D:/DeltaForce_Reverse/findings/l3_predevice_diag_20260926.work/tools/run_fixture_currentboot.work.py.pre-info.work
. Adapt only current capability contract and fixture oracle path, keep strict ABI and cleanup gates.

## 2026-09-26 L3 VSD diagnostic owned-fixture fixture03 - STARTED

- Evidence: D:/DeltaForce_Reverse/findings/l3_predevice_diag_20260926.work/evidence/fixture03.
- Copy-first derived runner adapts exact current INFO capabilities 0xff (observed fixture02) and retains exact 360-byte record/12-byte oracle and 192-byte DIAG checks.
- Record rollback:
D:/Neno-Ksu-GKI/docs/KERNEL_BUILD_RECORD.md.pre-l3-diag-fixture03-20260926T061205157Z.work
. Original package/source and prior attempts unchanged; own-fixture only.

## 2026-09-26 L3 VSD DIAG Gateway allowlist fix - STARTED

- Fixture03 evidence: D:/DeltaForce_Reverse/findings/l3_predevice_diag_20260926.work/evidence/fixture03; command 0x2c EOF, module ordinary load/unload 1/1, independent cleanup PASS.
- Root cause: derived candidate src/membridge_common.c::membridge_command_allowed omitted MEMBRIDGE_CMD_SW_DIAG although worker and TLS proxy supported it.
- Copy-first source-only tree: D:/DeltaForce_Reverse/findings/l3_predevice_diag_20260926.work/candidate-gwfix.work; separate package-gwfix.work cloned from sealed package. Original candidate/module/package unchanged.
- Record rollback:
D:/Neno-Ksu-GKI/docs/KERNEL_BUILD_RECORD.md.pre-l3-diag-gwfix-20260926T061659991Z.work
. Plan: add exact allowlist entry, rebuild Android userspace only, verify host dispatch and hashes, rerun owned fixture.

## 2026-09-26 L3 VSD diagnostic owned-fixture fixture04 - STARTED

- Evidence: D:/DeltaForce_Reverse/findings/l3_predevice_diag_20260926.work/evidence/fixture04.
- Derived source allowlist test PASS; Android NDK r27b/API35 AArch64 PIE rebuild PASS; gwfix package with pinned worker/gateway hashes and original module SHA verified offline.
- Original sealed candidate/package/runner retained. Fresh boot double-observation, own fixture only, independent cleanup gate unchanged.
- Record rollback:
D:/Neno-Ksu-GKI/docs/KERNEL_BUILD_RECORD.md.pre-l3-diag-fixture04-20260926T061951196Z.work
.

## 2026-09-26 L3 VSD diagnostic owned-fixture fixture04 - PASS

- Evidence: D:/DeltaForce_Reverse/findings/l3_predevice_diag_20260926.work/evidence/fixture04.
- Boot f7a909e8-c0aa-4e44-881e-92ff40e9c2fe; Linux 6.6.77, config/boot_a/notes static pins matched, SELinux Enforcing and taint 13824 unchanged.
- VSD_DIAG 192 bytes: callbacks=15, captured=15, records=15, reject_range=0, reject_copy=0, ring_dropped=0; task_clock_ns=157391980. Exact 12-byte own-fixture oracle separately PASS on 95 records.
- Ordinary module loads=2/unloads=2, fallback_unload=false, independent cleanup PASS. Game samples=0; L3 not promoted.
- Gateway allowlist fix package: D:/DeltaForce_Reverse/findings/l3_predevice_diag_20260926.work/package-gwfix.work; original sealed package unchanged.
- Record rollback:
D:/Neno-Ksu-GKI/docs/KERNEL_BUILD_RECORD.md.pre-l3-diag-fixture04-result-20260926T062054040Z.work
.

## 2026-09-26 L3 current-match bounded sampling - STARTED

- Evidence: D:\DeltaForce_Reverse\findings\l3_predevice_diag_20260926.work\evidence\diaggame01
- Exact pinned gateway-fix package and own-fixture PASS; fresh process/thread/maps and runtime code fingerprint on authenticated wire-v3.
- Diagnostic coarse PC profile plus stopped VSD_DIAG per thread; all current GameThread members plus leader, 5ms period, bounded windows.
- No game-memory writes, HWBP, ADB, Frida, game/Feed/Overlay restart, boot change or product replacement.

## 2026-09-26 L3 current-match bounded sampling - PASS

- Evidence: D:\DeltaForce_Reverse\findings\l3_predevice_diag_20260926.work\evidence\diaggame01
- Identity: {"pid": 7799, "starttime": 23536}; raw records=0.
- Cleanup verified=True; failure=None.
- Diagnostic only. Independent caller/stack/writer oracle not established; publication/promotion remain false.

## 2026-09-26 L3 current-match bounded sampling - STARTED

- Evidence: D:\DeltaForce_Reverse\findings\l3_predevice_diag_20260926.work\evidence\diaggame02
- Exact pinned gateway-fix package and own-fixture PASS; fresh process/thread/maps and runtime code fingerprint on authenticated wire-v3.
- Diagnostic coarse PC profile plus stopped VSD_DIAG per thread; all current GameThread members plus leader, 5ms period, bounded windows.
- No game-memory writes, HWBP, ADB, Frida, game/Feed/Overlay restart, boot change or product replacement.

## 2026-09-26 L3 current-match bounded sampling - PASS

- Evidence: D:\DeltaForce_Reverse\findings\l3_predevice_diag_20260926.work\evidence\diaggame02
- Identity: {"pid": 7799, "starttime": 23536}; raw records=0.
- Cleanup verified=True; failure=None.
- Diagnostic only. Independent caller/stack/writer oracle not established; publication/promotion remain false.

## 2026-09-26 L3 current-match bounded sampling - STARTED

- Evidence: D:\DeltaForce_Reverse\findings\l3_predevice_diag_20260926.work\evidence\diaggame03
- Exact pinned gateway-fix package and own-fixture PASS; fresh process/thread/maps and runtime code fingerprint on authenticated wire-v3.
- Bounded user-PC profile plus stopped VSD_DIAG per thread; all current GameThread members plus leader, 5ms period, bounded windows.
- No game-memory writes, HWBP, ADB, Frida, game/Feed/Overlay restart, boot change or product replacement.

## 2026-09-26 L3 current-match bounded sampling - PASS

- Evidence: D:\DeltaForce_Reverse\findings\l3_predevice_diag_20260926.work\evidence\diaggame03
- Identity: {"pid": 7799, "starttime": 23536}; raw records=20.
- Cleanup verified=True; failure=None.
- Diagnostic only. Independent caller/stack/writer oracle not established; publication/promotion remain false.

## 2026-09-26 L3 current-match bounded sampling - STARTED

- Evidence: D:\DeltaForce_Reverse\findings\l3_predevice_diag_20260926.work\evidence\diaggame04
- Exact pinned gateway-fix package and own-fixture PASS; fresh process/thread/maps and runtime code fingerprint on authenticated wire-v3.
- Bounded user-PC profile plus stopped VSD_DIAG per thread; all current GameThread members plus leader, 5ms period, bounded windows.
- No game-memory writes, HWBP, ADB, Frida, game/Feed/Overlay restart, boot change or product replacement.

## 2026-09-26 L3 current-match bounded sampling - PASS

- Evidence: D:\DeltaForce_Reverse\findings\l3_predevice_diag_20260926.work\evidence\diaggame04
- Identity: {"pid": 7799, "starttime": 23536}; raw records=18.
- Cleanup verified=True; failure=None.
- Diagnostic only. Independent caller/stack/writer oracle not established; publication/promotion remain false.

## 2026-09-26 L3 VSD diagnostic current-game bounded capture - CLOSEOUT

- Evidence/report: D:/DeltaForce_Reverse/findings/l3_predevice_diag_20260926.work/REPORT_DEVICE_20260926.md. Boot f7a909e8-c0aa-4e44-881e-92ff40e9c2fe; game PID/starttime 7799/23536; GameThread 21881/242734.
- Narrow scope diaggame01/02: 0 raw; current game callbacks rejected by PC filter, not by absent sampler. In-match broad scope diaggame03/04: 38 raw, 15 same-record readable 12-byte x2; 13 libUE4, 1 base.odex, 1 libart. Semantic coordinate writer/selector and strict L3 accepted remain 0.
- Current libUE4 first 256-byte runtime fingerprint matched both windows/local cache; two candidate code regions 96 B each live-vs-cache equal. Local cache Build-ID 2cdcd1a90870be747f3090993b73383359c17f47; runtime Build-ID note nofault read -EFAULT, therefore not directly verified.
- All game owner windows ordinary load/unload 14/14, independent cleanup PASS, no module fallback, boot/taint/SELinux unchanged. No game memory writes, ADB/USB NCM/Frida, game/Feed/Overlay restart, session promotion or Git operation.
- Record rollback:
D:/Neno-Ksu-GKI/docs/KERNEL_BUILD_RECORD.md.pre-l3-diag-game-closeout-20260926T063928375Z.work
.

## 2026-09-26 L3 current-match bounded sampling - STARTED

- Evidence: D:\DeltaForce_Reverse\findings\l3_predevice_diag_20260926.work\evidence\inmatchdiag05
- Exact pinned gateway-fix package and own-fixture PASS; fresh process/thread/maps and runtime code fingerprint on authenticated wire-v3.
- Bounded user-PC profile plus stopped VSD_DIAG per thread; all current GameThread members plus leader, 5ms period, bounded windows.
- No game-memory writes, HWBP, ADB, Frida, game/Feed/Overlay restart, boot change or product replacement.

## 2026-09-26 L3 current-match bounded sampling - PASS

- Evidence: D:\DeltaForce_Reverse\findings\l3_predevice_diag_20260926.work\evidence\inmatchdiag05
- Identity: {"pid": 17896, "starttime": 493876}; raw records=22.
- Cleanup verified=True; failure=None.
- Diagnostic only. Independent caller/stack/writer oracle not established; publication/promotion remain false.

## 2026-09-26 L3 current-match bounded sampling - STARTED

- Evidence: D:\DeltaForce_Reverse\findings\l3_predevice_diag_20260926.work\evidence\inmatchwriter07
- Exact pinned gateway-fix package and own-fixture PASS; fresh process/thread/maps and runtime code fingerprint on authenticated wire-v3.
- Bounded user-PC profile plus stopped VSD_DIAG per thread; all current GameThread members plus leader, 5ms period, bounded windows.
- No game-memory writes, HWBP, ADB, Frida, game/Feed/Overlay restart, boot change or product replacement.

## 2026-09-26 L3 current-match bounded sampling - PASS

- Evidence: D:\DeltaForce_Reverse\findings\l3_predevice_diag_20260926.work\evidence\inmatchwriter07
- Identity: {"pid": 17896, "starttime": 493876}; raw records=0.
- Cleanup verified=True; failure=None.
- Diagnostic only. Independent caller/stack/writer oracle not established; publication/promotion remain false.

## 2026-09-26 L3 current-match bounded sampling - STARTED

- Evidence: D:\DeltaForce_Reverse\findings\l3_predevice_diag_20260926.work\evidence\inmatchwriter08
- Exact pinned gateway-fix package and own-fixture PASS; fresh process/thread/maps and runtime code fingerprint on authenticated wire-v3.
- Bounded user-PC profile plus stopped VSD_DIAG per thread; all current GameThread members plus leader, 5ms period, bounded windows.
- No game-memory writes, HWBP, ADB, Frida, game/Feed/Overlay restart, boot change or product replacement.

## 2026-09-26 L3 current-match bounded sampling - PASS

- Evidence: D:\DeltaForce_Reverse\findings\l3_predevice_diag_20260926.work\evidence\inmatchwriter08
- Identity: {"pid": 17896, "starttime": 493876}; raw records=0.
- Cleanup verified=True; failure=None.
- Diagnostic only. Independent caller/stack/writer oracle not established; publication/promotion remain false.

## 2026-09-26 L3 current-match bounded sampling - STARTED

- Evidence: D:\DeltaForce_Reverse\findings\l3_predevice_diag_20260926.work\evidence\inmatchcluster09
- Exact pinned gateway-fix package and own-fixture PASS; fresh process/thread/maps and runtime code fingerprint on authenticated wire-v3.
- Bounded user-PC profile plus stopped VSD_DIAG per thread; all current GameThread members plus leader, 5ms period, bounded windows.
- No game-memory writes, HWBP, ADB, Frida, game/Feed/Overlay restart, boot change or product replacement.

## 2026-09-26 L3 current-match bounded sampling - PASS

- Evidence: D:\DeltaForce_Reverse\findings\l3_predevice_diag_20260926.work\evidence\inmatchcluster09
- Identity: {"pid": 17896, "starttime": 493876}; raw records=16.
- Cleanup verified=True; failure=None.
- Diagnostic only. Independent caller/stack/writer oracle not established; publication/promotion remain false.

## 2026-09-26 DFM L3 new-PID in-match generated-code diagnostic - CLOSED

- Report: D:/DeltaForce_Reverse/findings/l3_predevice_diag_20260926.work/REPORT_INMATCH_GENERATED_20260926.md. Boot f7a909e8-c0aa-4e44-881e-92ff40e9c2fe; new game PID/starttime 17896/493876; GameThread TID/starttime 32354/777838. Old PID 7799 addresses rejected before read.
- Authenticated read-only generated-code snapshot: anonymous RWX VMA 0x78FD6A3000-0x78FD790000, 966656/970752 bytes covered; first 4 KiB nofault EFAULT. Live 420 B writer/caller candidate code excerpt matched the saved snapshot exactly. Static x2-selected 12 B writer candidate located, but narrow runtime windows 0/2043 and 0/8085 callbacks; active wider cluster 16 records/16 readable x2, not an accepted coordinate oracle.
- Independent owner cleanup PASS for all nine attempts; transient VSD module ordinary loads/unloads 17/17, no fallback. No kernel/source/boot/module binary change; no game-memory write, ADB, USB NCM, Frida, HWBP, game/Feed/Overlay restart or L3 Session promotion. Strict L3 accepted=0, diagnostic_only=true.

## 2026-09-26 L3 current-match bounded sampling - STARTED

- Evidence: D:\DeltaForce_Reverse\findings\l3_predevice_diag_20260926.work\evidence\inmatchx2cluster10
- Exact pinned gateway-fix package and own-fixture PASS; fresh process/thread/maps and runtime code fingerprint on authenticated wire-v3.
- Bounded user-PC profile plus stopped VSD_DIAG per thread; all current GameThread members plus leader, 5ms period, bounded windows.
- No game-memory writes, HWBP, ADB, Frida, game/Feed/Overlay restart, boot change or product replacement.

## 2026-09-26 L3 current-match bounded sampling - PASS

- Evidence: D:\DeltaForce_Reverse\findings\l3_predevice_diag_20260926.work\evidence\inmatchx2cluster10
- Identity: {"pid": 17896, "starttime": 493876}; raw records=6.
- Cleanup verified=True; failure=None.
- Diagnostic only. Independent caller/stack/writer oracle not established; publication/promotion remain false.

## 2026-09-26 DFM L3 active x2-variant bounded follow-up

- Evidence: D:/DeltaForce_Reverse/findings/l3_predevice_diag_20260926.work/evidence/inmatchx2cluster10. Same boot and game PID/starttime 17896/493876, GameThread 32354/777838. 2000 ms/100 us window: 7563 callbacks, 6 captured readable x2, 0 dropped; all PCs precede selected-x2 callsites, so strict L3 accepted=0.
- Ordinary transient module load/unload 1/1; independent cleanup PASS. No kernel/module binary or boot change, game-memory write, ADB/USB NCM/Frida/HWBP, game/Feed/Overlay lifecycle action or Session promotion.

## 2026-09-26 Repository hygiene and Git publication boundary

- Organized version-control boundaries for documentation, text patches, host tools and offline tests. Build trees, raw findings, device backups, private keys, local agent/MCP configuration and rollback copies remain local; existing paths and artifacts were not moved or deleted.
- Applied documentation entrypoints, text line-ending attributes and whitespace-only cleanup in existing documentation/tool wrappers. Patch/diff payloads retain their original bytes. No functional kernel source, configuration, generated header, Module.symvers, toolchain, Image/boot/module binary or device-state change occurred.
- Validation ran in an independent copy: Node offline bridge/handshake/connection-stability 66 tests PASS; MemBridge Python 35 tests PASS; UHID Python 8 tests PASS; Go TLS proxy/PKI tests PASS. This is not a kernel rebuild or device acceptance claim.
- Local rollback and audit data: .git/workspace-hygiene/20260926-165534/. Publication excludes real credentials; test-only placeholder key/token markers were reviewed separately.
