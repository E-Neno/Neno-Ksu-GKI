# 项目主记录（收敛版）— Neno-Ksu-GKI

- 记录标识：`PROJECT_RECORD_CONSOLIDATED_20260918`
- 生成时间：`2026-09-18T06:00+08:00`（本机时间，Asia/Shanghai）
- 生成方式：四角色独立并行审计（A 文档谱系 / B 内核·boot·版本 / C 交付线·设备验收 / D 冲突·完整性）+ 交叉复核
- 审计证据（可审计、非本文替代品）：
  - `docs/audit-20260918/role-a-lineage.json`
  - `docs/audit-20260918/role-b-kernel-boot.json`
  - `docs/audit-20260918/role-c-delivery-lines.json`
  - `docs/audit-20260918/role-d-conflicts.json`
- 本记录定位：**后续任务的唯一入口**。任何与本记录冲突的旧文档，以本记录第 8 节裁决为准。
- 写入边界声明：本次收敛**未删除、未移动、未重命名、未覆盖**任何历史原件；**未修改**任何源码、二进制、镜像、模块、配置或构建产物。本轮新建文件仅为本文与 `docs/audit-20260918/` 下的五个审计 JSON（A–E）；修订既有 Markdown 时按约定生成了两份同目录 `.work` 备份（`AGENTS.md.pre-consolidation-20260918T0600.work`、`docs/KERNEL_VERSION_AND_MODULE_COMPATIBILITY_20260918.pre-consolidation-20260918T0600.work.md`）。既有 Markdown 的修订一律先建同目录 `.work` 备份。
- 未执行任何设备操作：无 flash、无 reboot、无 adb/fastboot、无 insmod/rmmod。全部结论基于离线既有证据。

---

## 1. 当前事实快照与证据等级

### 1.1 当前事实快照（截至 2026-09-18，全部来自离线记录）

| # | 事实 | 值 | 证据等级 |
|---|---|---|---|
| F1 | 设备 | Redmi K80 Pro / `miro` / 24122RKC7C / 序列号 `479dd1a7` | E2（设备记录） |
| F2 | 设备实际运行内核 | `6.6.77-android15-8-maybe-dirty-4k` | E2（banner + postboot） |
| F3 | 设备侧最近一次有记录的启动会话 | RC2C v2，`boot_id 18be3071-6d25-440b-9d75-d3649ef03985`（2026-09-14T03:48:59+08:00） | E2 |
| F4 | RC2C v2 冷启动结果 | PASS：`focaltech_touch` 与 `touch_btn_guard` 均 `Live`，guard 于 `[2.874440]` attach | E2 |
| F5 | 触控候选模块 | `focaltech_touch.rc2b.ko`，SHA-256 `668944aa7cfc5588337df35b991843eaaffddc24c8d36cbf64b9e6f68f3c450a`，873,888 B | E3（离线 ABI）+ E2（设备 Live） |
| F6 | 触控辅助模块 | `touch_btn_guard.ko`，SHA-256 `dec7d5987715994e73de8059570100f3b62a5501f3f03340bd91e9f3e07c4d0c`，192,744 B | E3 + E2 |
| F7 | RC2C v2 交付镜像 | `vendor_dlkm-touch-rc2c-v2.img`，SHA-256 `3ff490aed058dc889e990976a6cde6f0d31f67eb25ea6edeb72f2608a8d0bc20`，87,883,776 B | E3（双重构建一致）+ **E2 间接**（仅模块级设备哈希与加载证据；**无镜像字节的设备侧读回**） |
| F8 | 稳定 boot 基线镜像 | `boot-stable-susfs-v22-membridge-hwbp-foll-force-20260906.img`，SHA-256 `9cf9bfb020e8c2a121676f99cfeeab205bfd44822649ec7173d4684ae562d6ae`，100,663,296 B；**设备侧 `boot_a` 读回同哈希** | E3（产物哈希）+ **E2**（2026-09-08 会话 `c037b39d-5d54-4817-9fa3-8efe4f57c4d5` 设备侧 `sha256sum /dev/block/by-name/boot_a`） |
| F9 | 可控 hybrid Image 基线 | `build/kernel-baselines/controlled-hybrid-j2-20260831/Image`，kernel release `6.6.77-4k-g8d05d8f2439f-dirty`，36,522,496 B | E3（构建产物齐全，无设备动作） |
| F10 | 公开源码 stand-in | MiCode `bsp-miro-v-oss` @`cbcc4fdcaee0f6001a1db89c998894a9ff752387`，Makefile `VERSION=6 PATCHLEVEL=6 SUBLEVEL=30` → **6.6.30** | E3 |
| F11 | 自建 `vendor_boot`/`dtbo`/`init_boot` | **不存在**（明确否定结论） | E3（穷举检索） |
| F12 | AVB / 模块签名验收 | `avb_signing=NOT_PERFORMED`、`module_signature=NOT_ADDED`、`avb_acceptance=NOT_VERIFIED` | E3（否定证据） |
| F13 | 完整 6.6.77 源码→Image 可复现性 | **未闭合**（缺 exact source / generated headers / `Module.symvers`） | E3（否定证据） |
| F14 | 本记录未做的观测 | 未连接设备、未读取当前设备状态；F1–F7 均为其各自捕获时刻的状态 | 声明 |

### 1.2 证据等级定义（本记录全篇使用）

| 等级 | 名称 | 判定标准 | 可否作为"当前事实" |
|---|---|---|---|
| **E1** | 弱断言 | 仅有文字声明，无 boot_id / dmesg / 设备侧哈希 / 命令记录 | 仅可作为"已登记声明"，不得作为已证事实 |
| **E2** | 设备运行证据 | 含 boot_id 或设备侧模块哈希/dmesg/getevent/sysfs 状态，且绑定到具体会话 | 可，但仅限该次会话与该设备 |
| **E3** | 离线产物证据 | 构建产物 + 哈希 + 清单，或对本机文件重新哈希所得 | 可，但仅限产物属性，**永不代表设备状态** |
| **E4** | 历史/派生材料 | `.work`、`*.pre-*`、`inputs/`、`snapshot/`、`backup/`、`originals/`、`_recover_*`、`*-backup-*` | **不可**，仅可佐证历史 |

**判读铁律**：E3 不得升级为 E2；E1 不得升级为 E2；E4 不得升级为任何等级。本轮 D 角色对全部承重哈希做了本机重新计算（见 `role-d-conflicts.json` 的 `traceability_checks`），F5–F8 的哈希字符串均逐字符复核通过。

---

## 2. 项目资产与交付线总表

| 线 | 名称 | 主记录路径 | 日期 | 最高证据等级 | 设备动作 | 结论 |
|---|---|---|---|---|---|---|
| L1 | 设备 stock/stable boot | `build/boot-images/candidates/boot-stable-susfs-v22-…-20260906.*` + `…device-validation-20260908.md` | 2026-09-06 / 09-08 | E3 产物 + E1 声明 | 声明有一次实机正常使用测试 | 接受为稳定基线（声明），**flashed 未定** |
| L2 | controlled hybrid baseline | `build/kernel-baselines/controlled-hybrid-j2-20260831/` | 2026-08-31 / 09-01 | E3 | 无 | `hybrid-reproducible-diagnostic-not-flashable` |
| L3 | RC1 触控试验 | `source-rebuild/touch-device-trial-20260912/` + `source-rebuild/touch-candidate-20260909/`（已撤回） | 2026-09-12 | E2 | 刷入 + 重启 + 回滚 | **失败并撤回**（混合触控） |
| L4 | RC2B 离线模块交付 | `deliverables/RC2B-LAB-TEST-v1/` | 2026-09-13/14 | E3 | 无（`runtime NOT_RUN`） | 离线门禁全过 |
| L5 | RC2B vendor_dlkm 镜像 | `deliverables/RC2B-IMAGE-LAB-v1/` | 2026-09-14 | E3 | 构建方无；后由 L6 刷入 | 离线确定性通过，**运行时被拒** |
| L6 | RC2B 设备验收 | `source-rebuild/rc2b-device-acceptance-20260914/` | 2026-09-14 | E2 | 刷入 + 冷启动 + insmod/rmmod | 身份 PASS / **混合触控 REJECTED** |
| L7 | RC2B 启动链核验 | `deliverables/RC2B-CHAIN-READINESS-v1/` | 2026-09-14 | E3 | 无 | 仅离线合约/解析器 |
| L8 | RC2C v1 冷启动候选 | `deliverables/RC2C-COLD-BOOT-v1/`（已拒） | 2026-09-14 | E2 | 已刷入并启动 | **冷启动自动加载 FAIL**，被 v2 取代 |
| L9 | RC2C v2 冷启动候选 | `deliverables/RC2C-COLD-BOOT-v2/` | 2026-09-14 | E2 | 刷入 `vendor_dlkm_a` + 真实冷启动 | **PASS（当前触控交付线终点）** |
| L10 | 错误基座事故 | `source-rebuild/SW_SAMPLE_V2_WRONG_BASE_INCIDENT_20260915.md` | 2026-09-15 | E2/E3 | 设备侧在项目外启动 | **REJECTED as device-build base** |
| L11 | HWBP / MemBridge | `docs/hwbp-*.md`、`metadata/hwbp*`、`reports/hwbp-pagewalk-audit-20260916/` | 2026-08-17 … 09-16 | 混合（见 §4.4） | FOLL_FORCE 读路径有真实设备验收；HWBP 源码/对象仅离线 | 分裂：读路径 PASS；pagewalk mode-1 仅计划 |
| L12 | 6.6.30 stand-in / 诊断 | `source-rebuild/{SOURCE_REBUILD,UBUNTU_REBUILD,PATCHED_TREE}_STATUS_20260829.md` + `metadata/` | 2026-08-29 | E3 | 无 | 仅源码形态与对象级编译 |

**交付线之外的项目资产（非交付线）**：`tools/membridge/**`、`tools/zcr521-softap-bridge.mjs` + `tools/start-zcr521-softap-bridge.{ps1,vbs}`、`build/products/membridge-*`、`build/tools/*`（MemBridge/SoftAP 产品与桥接工具，属设备通道与工具工程，不进内核交付线）；`source-rebuild/SukiSU-Ultra-88d619ed.tar.gz`（KernelSU/SUSFS 归档；**工作区内无 KernelSU/SUSFS 源码树**，`src/` 仅含空 `.gitkeep`）、`source-rebuild/package-7.10-3.0.303-571DE/` + `external-artifacts/`（外部 ROM 包，参考与回滚用途）。

---

## 3. 六条版本 / 构建谱系

| # | 谱系 | 版本/标识 | 来源与提交 | 本机证据路径 | 证据等级 | 可得结论 / 边界 |
|---|---|---|---|---|---|---|
| V1 | 公开 Xiaomi 源码树 | `6.6.30`（`VERSION=6 PATCHLEVEL=6 SUBLEVEL=30`） | MiCode `Xiaomi_Kernel_OpenSource` @`cbcc4fdcaee0f6001a1db89c998894a9ff752387`，分支 `bsp-miro-v-oss`，归档 SHA-256 `e51dee2d8a81c972fa6959220d12e56a79eb95d7938f0a5c54dab7b14c5d393f` | `source-rebuild/miro-kernel-extracted-noaux/Xiaomi_Kernel_OpenSource-cbcc4fdc…/Makefile`（直接读取） | E3 | **仅为源码形态/Kconfig/HWBP stand-in**，不是设备内核 |
| V2 | 系统 clang 对象级诊断 | `6.6.30-4k-g7e7e9c6a6d43-dirty` | 基线提交 `7e7e9c6a6d43e81105fd18fdd159e36ebd292ab8`，Ubuntu 系统 Clang 18.1.3 | `source-rebuild/UBUNTU_REBUILD_STATUS_20260829.md` §诊断对象构建（第 91 行记录生成物 `include/config/kernel.release` 的取值；**该生成物未在本工作区留存**） | E3 | 仅 3 个 ARM64 对象（`mem_rw.o` / `hwbp.o` / `hw_breakpoint.o`）；**无 Image、无 `Module.symvers`** |
| V3 | GKI staging 诊断 Image（含 hybrid 基线） | `6.6.77-4k-g8d05d8f2439f-dirty` | ACK `deprecated/android15-6.6-2025-03` @`8d05d8f2439f6a6659b324db458b27fb2f53bb50` + MiCode 树 + 三补丁；Android clang r510928 | `build/kernel-baselines/controlled-hybrid-j2-20260831/kernel.release`、`metadata/kernel.release`、`metadata/build-fingerprint.txt`（`generated_kernel_release`） | E3 | **Image 级**构建；产物齐全（Image/vmlinux/System.map/`Module.symvers`/`sign-file`）；`flashable=false` |
| V4 | 设备实际内核 | `6.6.77-android15-8-maybe-dirty-4k` | 设备运行态；`kleaf@build-host`，Android clang 18.0.0 r510928 | `deliverables/RC2C-COLD-BOOT-v2/evidence/RC2C_V2_POSTBOOT_20260914.json`、`source-rebuild/touch-rc2b-20260913/reports/kernel-lineage.json`（`stable_boot.linux_banner`）、`metadata/device-boot-6.6.77.config`（`# Linux/arm64 6.6.77`） | E2 | 目标运行态；**离线无可复现的 exact source/headers/`Module.symvers`** |
| V5 | 外部 ROM 包内核 | `6.6.77-android15-8-gca30f3b4bef6-abogki440974771-4k` | 分发包 `[7.10]K80 Pro 3.0.303[571DE]`；`has_mem_hwbp_ksu_susfs=false` | `source-rebuild/hybrid-baseline/metadata/baseline-manifest.json`（`candidate_unpatched_package`） | E3 | 外部包参考/回滚基线，**非当前完整基线**，本工作区从未构建或刷写 |
| V6 | FocalTech 模块谱系 | `6.6.57-4k-g90d4b37952dd SMP preempt mod_unload modversions aarch64` | 真实 stock 模块 vermagic；candidate 为 append-only 派生 | `deliverables/RC2B-LAB-TEST-v1/evidence/module-compatibility.json`（candidate/stock/package `modinfo` 一致） | E3 + E2 | candidate 继承 stock 的 vermagic/名称/依赖；`stable_abi_crc_mismatches_zero=true` |

### 3.1 V3 与 V4/V1 的关键区分（防误读）

- V1（6.6.30）= **Xiaomi 公开树**，用于源码形态；V3（6.6.77-4k-g8d05d8f…-dirty）= **GKI common 树**在 clang r510928 下的实际 Image 构建。二者是**两棵不同的树**，不是同一标签的矛盾。
- 把整个 stand-in 只表述为"6.6.30 构建产物"**在本工作区的产物层面是不准确的**：`metadata/kernel.release`、`metadata/build-fingerprint.txt`、`build/kernel-baselines/controlled-hybrid-j2-20260831/kernel.release` 三处**字节相同**（SHA-256 `92177b5d08199397d27be485d2875ecc30aeef7b477738deb2ae3f27cd778dba`）地写着 `6.6.77-4k-g8d05d8f2439f-dirty`。
- 反之，把 V3 当成 V4 的"等价重建"**同样不准确**：V3 的 suffix 为 `-4k-g8d05d8f2439f-dirty`，V4 为 `-android15-8-maybe-dirty-4k`，且 `exact_stable_source_tree_available=false`、`exact_stable_module_symvers_available=false`。
- V6 的 `touch_btn_guard` **不共享** 6.6.57：guard 的 vermagic 是 `6.6.77-4k-g8d05d8f2439f-dirty`（`deliverables/RC2C-COLD-BOOT-v2/evidence/touch_btn_guard.modinfo.txt`）。**不得**表述为"两个交付模块同属一条 vermagic 谱系"。

### 3.2 V3 内部两个 Image 的未调和差异

`build/kernel-baselines/controlled-hybrid-j2-20260831/Image` 与 `diagnostic-recovery-androidclang-20260829/payload/Image` **同为 36,522,496 B、同为 release `6.6.77-4k-g8d05d8f2439f-dirty`，但哈希不同**（`f2d1045249e4049b8d974281b998fb0e3cfaed9343145ea2067ddcc6978ce5e6` vs `5374393069840eedcc99f278b4060458f3222971ae672d8be582c906677f1e5e`），且各自 vmlinux 也不同（179,724,872 B / `5eb27953…` vs 179,717,888 B / `1a343d14ccd419e3f5ec9abaad2c23c287c1c8cd4d85844109cd79e9216845c0`）。**任何地方都未调和此差异**；引用时必须写明是哪一个 Image。

---

## 4. 分线时间轴

### 4.1 boot / Image 线

| 时间 | 事件 | 路径 / 证据 |
|---|---|---|
| 2026-08-29 15:58 | 从设备 boot_a 经 IKCONFIG 提取目标 config（SHA `1b72d25269a38e68e30bd2f2a0541fb05da1c152fbe9327c5c8f8755164f0940`） | `metadata/device-boot-6.6.77.config` |
| 2026-08-29 17:29–17:56 | 诊断 Image 构建完成（clang r510928） | `metadata/kernel.release`、`metadata/build-fingerprint.txt`（`flashable=false`） |
| 2026-08-29 17:49 | 诊断包打包（`payload/Image` 等） | `diagnostic-recovery-androidclang-20260829/` |
| 2026-09-01 03:00 | 受控 hybrid 基线构建（`Image` + `vmlinux` + `Module.symvers`） | `build/kernel-baselines/controlled-hybrid-j2-20260831/` |
| 2026-09-06 06:06 | `boot-sukisu-gki-susfs-full-…-sucompat-off-20260905.img` 构建完成（产物名沿用 20260905） | 同名 `.manifest.json`（`built_not_flashed`） |
| 2026-09-06 07:04–07:11 | **实际刷入 → cellular 数据回归 → 回滚** | `issue-cellular-data-sucompat-off-20260905.md`、`device-check-20260905-rerun.log`、`post-rollback-baseline-check-20260905.log` |
| 2026-09-06 03:43:25 | `boot-sukisu-gki-susfs-full-…-20260906.img` 构建 | **仅 `.img` 存在（67,108,864 B）；无 manifest/sha256/config 侧车文件，故其 flashed 状态无侧车记录可引** |
| 2026-09-06 03:58 | 设备 boot_a 原始备份 | `build/boot-images/device-backups/boot-device-current-boot_a-20260906-035856.img`（`f8ff4af5…0f42`） |
| 2026-09-06 23:59 / 2026-09-07 04:03 | 稳定 boot 镜像生成（4 字节 FOLL_FORCE 补丁） | `boot-stable-susfs-v22-…-20260906.img` + `.patch-report.txt`（`flashed=false`） |
| 2026-09-08 14:29 | 稳定 boot 设备验证**声明**（无 boot_id/dmesg/设备侧哈希） | `…-20260906.device-validation-20260908.md` |
| 2026-09-15 | 外部工作区 `boot-sw-sample-v2-20260914.img` 被拒（错误基座） | `source-rebuild/SW_SAMPLE_V2_WRONG_BASE_INCIDENT_20260915.md` |

### 4.2 vendor_dlkm 线（触控载体）

| 时间 | 事件 | 路径 / 证据 |
|---|---|---|
| 2026-09-12 约 21:48 | 设备 stock `vendor_dlkm` 回滚镜像保存（SHA `5258b2e254f806fff6cb0c3ecdc7f49d92a0fa306928df24f00be9bf80cf754b`） | `deliverables/RC2B-IMAGE-LAB-v1/inputs/vendor_dlkm-stock-rollback.img` |
| 2026-09-12 | RC1 试验：刷入 `vendor_dlkm_a` → 混合触控失败 → 回滚（分区逐字节回读一致） | `source-rebuild/touch-device-trial-20260912/RESULT.md` |
| 2026-09-14 00:27 | RC2B 载体镜像 `vendor_dlkm-touch-rc2b.img`（SHA `fd0fbc4cf7d9531153e3b5b141b3481101d13da991c4f3a22aa30609c5f688d5`） | `deliverables/RC2B-IMAGE-LAB-v1/out/` |
| 2026-09-14 01:47 | RC2B 运行时被拒（4 个物理抬起见证 + 471 overlap 帧） | `source-rebuild/rc2b-device-acceptance-20260914/RUNTIME_ACCEPTANCE_RESULT.md`、两个 `.zip.RUNTIME_REJECTED.txt` |
| 2026-09-14 03:17:54 | RC2C v1 EROFS 镜像（SHA `72d4d40c538ad2af2c8028bc2ebbe4cc59f695008aa4cf04e6f274957e59e02f`） | `deliverables/RC2C-COLD-BOOT-v1/out/` |
| 2026-09-14 03:40:56 | v1 冷启动自动加载失败定位：`modules.dep` 缺 `touch_btn_guard` 索引（`===DEP===` 为空） | `deliverables/RC2C-COLD-BOOT-v2/evidence/RC2C_COLD_BOOT_LOAD_FAILURE_20260914.txt` |
| 2026-09-14 03:41:53 / 03:42:29 | 直接 `insmod` 成功（证明模块本身可加载）与 `modules.dep` 条目格式设备侧验证 | `RC2C_DIRECT_INSMOD_PROOF_20260914.txt`、`RC2C_MODULES_DEP_FORMAT_PROOF_20260914.txt` |
| 2026-09-14 03:45:41 | RC2C v2 镜像（SHA `3ff490aed058dc889e990976a6cde6f0d31f67eb25ea6edeb72f2608a8d0bc20`） | `deliverables/RC2C-COLD-BOOT-v2/out/` |
| 2026-09-14 03:48:59 | **v2 冷启动 POSTBOOT_IDENTITY_PASS**（`boot_id 18be3071…`） | `deliverables/RC2C-COLD-BOOT-v2/evidence/RC2C_V2_POSTBOOT_20260914.json` |
| 2026-09-14 03:50:58 | v2 冷启动后有限合成烟测 PASS（122 帧 / 79 采样 / 0 violation） | `RC2C_V2_COLD_BOOT_SYNTH_SMOKE.acceptance.json` |
| 2026-09-14 03:54:53 | 独立执行重建产物逐字节一致（SHA `3ff490ae…`） | `source-rebuild/rc2c-v2-independent-rebuild-v1/` |

### 4.3 触控模块线

| 时间 | 事件 | 路径 / 证据 |
|---|---|---|
| 2026-09-13 23:09 – 09-14 00:11 | RC2B 离线证据定型：vermagic/名称/依赖与 stock 一致；`stable_abi_crc_mismatches_zero=true`；`exact_stable_*_available=false` | `deliverables/RC2B-LAB-TEST-v1/evidence/module-compatibility.json`（09-13 23:09:42）、`stable-abi.json`（09-14 00:11:18） |
| 2026-09-14 00:10–00:15 | 6 次 append-only 重建，产出同一 candidate（`668944aa…`） | `source-rebuild/touch-rc2b-fresh-2026091*/`、`deliverables/RC2B-LAB-TEST-v1/evidence/FRESH_BUILD_RESULT.json` |
| 2026-09-14 02:32–02:34 | guard 源码与模块构建 | `source-rebuild/touch-btn-guard-prototype-20260914/`、`deliverables/RC2C-COLD-BOOT-v2/inputs/touch_btn_guard.rc2c.ko` |
| 2026-09-14 03:20:18 | **热加载**混合输入长跑验收：9,189 帧 / 0 violation / 0 SYN_DROPPED（**非冷启动后证据**，见 §8 C-5） | `deliverables/RC2C-COLD-BOOT-v1` 与 `-v2` 下 **字节相同** 的 `evidence/RC2C_HOT_RUNTIME_ACCEPTANCE.json` |
| 2026-09-14 03:48:59 | candidate 与 guard 于 6.6.77 设备 **冷启动自动加载后 Live** | `RC2C_V2_POSTBOOT_20260914.json` |

### 4.4 HWBP / MemBridge 线

| 时间 | 事件 | 路径 / 证据 | 等级 |
|---|---|---|---|
| 2026-08-17 / 08-18 | HWBP owner-accounting 与 ptrace observer 补丁 | `metadata/hwbp-gki-6.6-20260817-owner-accounting.patch`、`metadata/ptrace-hwbp-observer-gki-6.6-20260818.patch` | E3 |
| 2026-08-29 | 对象级编译验证（3 个 `.o`），无 Image | `source-rebuild/UBUNTU_REBUILD_STATUS_20260829.md` | E3 |
| 2026-09-08 | FOLL_FORCE 读路径真实设备验收（60/60 检查）；含设备侧 `boot_a` 哈希读回 | `build/verification/foll-force-20260908/`、`build/verification/foll-force-acceptance-20260908/` | E2 |
| 2026-09-06 | FOLL_FORCE 二进制补丁应用于稳定 boot（4 字节） | 稳定 boot `.patch-report.txt` / `.manifest.json` | E3 |
| 2026-09-14 | `touch_btn_guard` 原型构建与设备证据 | `source-rebuild/touch-btn-guard-prototype-20260914/` | E3/E2 |
| 2026-09-15/16 | HWBP pagewalk 读模式设计 + 四轮审计（A1/A2 未实现；mode-1 为计划/合约） | `docs/hwbp-*.md`、`reports/hwbp-pagewalk-audit-20260916/` | E3（计划） |
| 2026-09-16 | 曝光面复核结论（唯一根级发布件） | `reports/hwbp-pagewalk-audit-20260916/exposure-reaudit-20260916.md` | E3 |

**HWBP 线不得推导**：对象→源树/revision 的绑定未记录；`payload/Image` 是否被启动过无证据；设备断点命中捕获未记录；mode-1 的编译/A2 预算/兼容性未验证。

---

## 5. 成功 / 失败 / 未验证矩阵

| 交付线 | 镜像或产物 | 记录日期 | 设备动作（实际） | 判定 | **不能推导** |
|---|---|---|---|---|---|
| L1 稳定 boot v22 | `…-20260906.img` `9cf9bfb0…d6ae` | 09-06 构建 / 09-08 验证声明 | **产物已确认驻留设备 `boot_a`**（2026-09-08 会话 `boot_id c037b39d-5d54-4817-9fa3-8efe4f57c4d5`，设备侧 `sha256sum /dev/block/by-name/boot_a` = `9cf9bfb0…d6ae`）；**写入者/写入时刻与"实机正常"判定方式未证** | 产物驻留为 E2；"实机正常"仍为 E1 断言 | 写入 transcript、写入时刻、"正常"的观测方式（manifest 仍记 `flashed=false`） |
| L2 controlled hybrid | `Image` `f2d10452…e5e6` | 08-31/09-01 | 无 | 离线构建 PASS，**不可刷** | 设备启动兼容性、ABI、MCA 行为、源码级复现 |
| L3 RC1 | 已撤回 | 09-12 | 刷入 + 重启 + 回滚 | **FAIL / WITHDRAWN** | RC1 自身哈希（未计算）、二进制根因、FOD 成功率 |
| L4 RC2B 离线包 | `focaltech_touch.rc2b.ko` `668944aa…450a` | 09-13/14 | 无 | 离线门禁 PASS（11 portable + 13 workspace） | 设备 loader 接受、混合触控运行时 |
| L5 RC2B 镜像 | `vendor_dlkm-touch-rc2b.img` `fd0fbc4c…88d5` | 09-14 | 构建方无 | 离线确定性 PASS | AVB/dm-verity、模块签名、当前设备身份 |
| L6 RC2B 设备验收 | 同上 | 09-14 | 刷入 + 冷启动 + insmod/rmmod | **身份 PASS / 混合触控 REJECTED** | 未命中的具体调用点、synthetic-first 混合用例（未跑）、回滚是否已执行 |
| L7 链就绪 | 无镜像 | 09-14 | 无 | 仅离线合约/解析器 PASS | 当前 boot/分区身份、有效 vbmeta 与模块签名策略、AVB 签名有效性 |
| L8 RC2C v1 | `vendor_dlkm-touch-rc2c.img` `72d4d40c…e02f` | 09-14 | 已刷入并启动 | **冷启动自动加载 FAIL**（被 v2 取代） | v1 失败 boot_id/slot、闪写记录、AVB |
| L9 RC2C v2 | `vendor_dlkm-touch-rc2c-v2.img` `3ff490ae…bc20` | 09-14 | 刷入 `vendor_dlkm_a` + 真实冷启动 + insmod/rmmod | **PASS（冷启动身份 + 有限烟测）** | 写入的物理 slot（无 fastboot 记录）、AVB/签名、长时冷启动与 suspend/resume 回归、**当前（09-18）设备状态** |
| L10 错误基座 | `boot-sw-sample-v2-20260914.img` `dd687c57…9fc7` | 09-15 | 项目外设备启动 | **REJECTED** | 项目外运行细节、责任 hunk |
| L11 HWBP/MemBridge | 混合 | 08-17…09-16 | FOLL_FORCE 读路径有 E2；其余无 | **分裂**：读路径 PASS；源码/对象离线；pagewalk 计划 | 对象→源绑定、Image 是否启动、mode-1 预算与兼容 |
| L12 stand-in 诊断 | 3 个 `.o` | 08-29 | 无 | 离线源码形态 PASS | 6.6.77 Image from source、exact `Module.symvers`/headers |

### 5.1 全局否定矩阵（无证据即不得主张）

| 主张 | 状态 | 依据 |
|---|---|---|
| 任何 boot/Image 产物"冷启动通过" | **不存在**（唯一 cold-boot 级记录属触控模块交付，非内核 Image） | `role-b` `stage_classification` |
| 任何产物"AVB 验证/签名通过" | **不存在** | `avb_signing=NOT_PERFORMED`、`module_signature=NOT_ADDED`、`avb_acceptance=NOT_VERIFIED` |
| 完整 6.6.77 源码→Image 精确重建 | **未闭合** | `exact_stable_source_tree_available=false`、`exact_stable_module_symvers_available=false` |
| 自建 `vendor_boot`/`dtbo`/`init_boot` | **不存在** | 穷举检索否定结论；同名文件仅来自设备导出与外部 ROM 包 |
| RC2B 已验收 | **否** | 运行时 REJECTED |
| 9,189 帧为 v2 冷启动后证据 | **否** | 该文件自身 `cold_boot_acceptance=NOT_RUN`，且早于 v2 镜像 25 分钟 |

---

## 6. 设备 / boot / rollback / AVB / 签名状态

| 项目 | 状态 | 证据 / 等级 |
|---|---|---|
| 设备身份 | `miro` / 24122RKC7C / `479dd1a7` / 当前槽 `_a` | 多次设备捕获，E2 |
| 运行内核 | `6.6.77-android15-8-maybe-dirty-4k` | E2 |
| 已记录的设备会话 boot_id（**部分清单**） | RC1 `7c5ca6a7-f706-41dd-8cda-9bedd48dbbd7`；RC2B `7ce8b561-21cb-4a3d-af74-fdbc7f54afc3`；RC2C v2 `18be3071-6d25-440b-9d75-d3649ef03985`；**FOLL_FORCE 读路径验收 `c037b39d-5d54-4817-9fa3-8efe4f57c4d5`（09-08）**；**RC1 设备回归 `cd005504-194a-4f9c-94c0-1fc443ca9fbf`**；**链画像/预检 `c7e641c9-dff0-46fa-81b8-a8995d794d3d`（09-12）** | E2；承担交付判定的三次（RC1/RC2B/RC2C v2）已正确分离，其余三次见 `build/verification/foll-force-acceptance-20260908/` 与 `source-rebuild/touch-device-trial-20260912/`、`deliverables/RC2B-LAB-TEST-v1/inputs/historical-trial/preflight-current.txt` |
| 最近有记录的设备写入 | RC2C v2 → `vendor_dlkm_a`（`flash-rc2c-fastbootd.ps1` 强制校验 product/serialno/current-slot/is-logical/partition-size） | E2 间接（**无 fastboot 写入日志留存**） |
| 写入的物理 slot | **未记录**（保留的 flash-plan 仍为 `WritesExecuted=False`） | 未闭合 |
| 回滚材料 | stock `5258b2e2…754b`；RC2B `fd0fbc4c…88d5`；脚本动作 `RollbackRC2B` / `RollbackStock` | E3 |
| 回滚历史 | 有真实回滚：09-05（cellular）、09-12（RC1，回读逐字节一致）、09-14（RC2B 后） | E2 |
| AVB 验证 | **未验证**。四份保存的 vbmeta 头均为 `AVB0`、`flags=3`（hashtree 与 verification 两位均置位）、`signature_verified=false` | E3 |
| AVB 现行策略 | **未重新读取**。`ACCEPTANCE_CONTRACT.json` 仍将"当前有效 vbmeta flags 与模块签名强制策略"列为未收集项 | 未闭合 |
| 模块签名 | 三份 focaltech 模块（candidate/stock/package）**均无附加签名尾部**。配置须**按份引用**：设备与稳定 boot 派生配置（`metadata/device-boot-6.6.77.config`、`build/boot-images/candidates/boot-stable-susfs-v22-…-20260906.config`）中 `CONFIG_MODULE_SIG_ALL=y` 且 `CONFIG_MODULE_SIG_FORCE` / `CONFIG_MODULE_SIG_PROTECT` **均未置位**；但候选构建配置 `build/configs/susfs-full-membridge-hwbp-foll-force-20260906.config`、`build/boot-images/candidates/boot-sukisu-…-sucompat-off-20260905.config` 与 `source-rebuild/package-7.10-3.0.303-571DE/package-boot.config` 均为 **`CONFIG_MODULE_SIG_PROTECT=y`** | E3；无签名尾部一项已独立复核 |
| 加载器策略 | 未验证（`loader_policy: not_verified`） | 未闭合 |
| `verifiedbootstate=green` | 2026-08-31 单次无日期捕获的值；该文件自身声明"current ro.boot properties require a fresh fastboot read"。**不是任何候选产物的 AVB 通过断言**（D 角色裁定为 REFUTED 类，非冲突） | E3，需重读 |
| 引导锁状态 | **自相矛盾且未调和**：`device_props.txt` 出现 `ro.boot.flash.locked=1`（locked）vs `bootloader_state: fastboot previously observed unlocked=yes` | 未闭合 |
| 当前（2026-09-18）设备状态 | **本记录未观测**；所有设备结论均绑定其自身捕获时刻 | 声明 |

**AVB 术语纪律**：`flags=3` 只说明**历史保存的** vbmeta 上 hashtree 与 verification 位被置位，**不等于**"无需签名"，也**不等于**"签名有效"。

---

## 7. 历史副本与重复记录的目录规则与引用优先级

### 7.1 目录语义规则（机械可判定）

| 路径特征 | 归类 | 可否作为当前事实 |
|---|---|---|
| `docs/*.md`（非 `.work`）、根 `README.md`、`AGENTS.md`、`CODEGRAPH.md` | primary | 可（但含设备/二进制断言的须回落到 T2/T3） |
| `deliverables/RC2C-COLD-BOOT-v2/**`、`source-rebuild/rc2b-device-acceptance-20260914/**`、`build/verification/**` | primary（设备判定） | 可，仅限该会话 |
| `**/*.RUNTIME_REJECTED.txt`、`**/*.RUNTIME_HOLD.txt`、`**/RC1_WITHDRAWN.txt` | primary（否决标记） | **否决标记优先于其同级产物** |
| `deliverables/RC2B-LAB-TEST-v1/**`、`deliverables/RC2B-CHAIN-READINESS-v1/**`、`source-rebuild/rc2c-*-independent-rebuild-v1/**`、`build/kernel-baselines/**`、`build/boot-images/candidates/*.{manifest.json,sha256,config,patch-report.txt}` | derived（离线产物证据） | 可，仅产物属性 |
| `metadata/**`、`payload/**`、`diagnostic-recovery-androidclang-20260829/**`、`source-rebuild/hybrid-baseline/**`、`source-rebuild/package-7.10-3.0.303-571DE/**`、`source-rebuild/*.log` | derived | 可，仅产物属性 |
| `recovery_touch_20260829/**`、`findings/**` | snapshot（设备导出） | 仅捕获时刻，附其自带哈希 |
| `reports/**/inputs/**`、`reports/**/snapshot/**`、`reports/**/plan-revision/originals/**`、`source-rebuild/**/reports/*-backup-*`、`*.work`、`*.pre-*.work`、`*_recover_*`、`*-work`、`*-work2`、`*-work3` | **history-only（E4）** | **不可** |
| `source-rebuild/touch-candidate-20260909/**`（`RC1_WITHDRAWN.txt`）、`deliverables/RC2C-COLD-BOOT-v1/**`（冷启动被拒） | withdrawn/rejected lineage | **不可**作为当前状态 |

### 7.2 引用优先级（冲突时按序取用）

1. **本记录** `docs/PROJECT_RECORD_CONSOLIDATED_20260918.md`（唯一入口与裁决）
2. **T1 当前文档**：`docs/*.md`、`README.md`、`AGENTS.md`、`CODEGRAPH.md`、`source-rebuild/*STATUS*.md` 与事故记录
3. **T2 设备运行判定**：`deliverables/RC2C-COLD-BOOT-v2/**`、`build/verification/**`、`source-rebuild/rc2b-device-acceptance-20260914/**`、`*RUNTIME_REJECTED/HOLD*`
4. **T3 离线产物证据**：`deliverables/RC2B-LAB-TEST-v1/**`、`deliverables/RC2B-CHAIN-READINESS-v1/**`、`build/kernel-baselines/**`、`source-rebuild/*independent-rebuild*/**`
5. **T4 派生材料**：`metadata/**`、`payload/**`、`diagnostic-recovery-androidclang-20260829/**`、`hybrid-baseline/**`
6. **T5 设备导出快照**：`recovery_touch_20260829/**`、`findings/**`
7. **T6 已否决/撤回谱系**：仅作历史
8. **T7 审计输入/快照/备份/`.work`**：**仅作历史，永不作为当前事实**

### 7.3 重复族归并（族根 + 成员；不得静默漏掉）

| 族 | 族根 | 成员 glob / 列表 | 权威成员 |
|---|---|---|---|
| work-progress | `docs/` | `work-progress.pre-{hwbp-owner-20260817,softap-20260820,softap-audit-fix-20260820}.work.md`（**live 文件缺失**） | 无（最新为 audit-fix 检查点，且仅可标注为"检查点"） |
| `AGENTS.md` | 根 | `AGENTS.md.pre-{postgres-memory-20260901-183003,cgc-rebuild-wrapper-20260901-224547,kernel-version-lineage-20260918-055024,consolidation-20260918T0600}.work` | `AGENTS.md` |
| CODEGRAPH.md | 根 | `CODEGRAPH.md.pre-{cgc-autostart-20260902-013436,cgc-mcp-supervisor-20260902-014627,cgc-rebuild-wrapper-20260901-224547,postgres-memory-20260901-183003}.work` | `CODEGRAPH.md` |
| RC2B-LAB-TEST 镜像对 | `deliverables/RC2B-LAB-TEST-v1` | `source-rebuild/rc2b-independent-unpack-v1/RC2B-LAB-TEST-v1/**`（50/50 哈希一致） | `deliverables/RC2B-LAB-TEST-v1` |
| RC2B 候选模块 | `deliverables/RC2B-LAB-TEST-v1/out/` | `touch-rc2b-20260913/out/`、`touch-rc2b-fresh-2026091*/out/`、两个 RC2C `inputs/` | 同哈希四处，任一处皆可；引用写"族" |
| RC2B stock 模块 | `payload/` | `deliverables/RC2B-LAB-TEST-v1/inputs/{stock.ko,runtime-stock.ko}`、`touch-rc2b-20260913/out/stock.roundtrip.ko` | `payload/focaltech_touch_stock.ko` |
| RC2B fixes.o | 交付件 | 交付件 + 6 次 fresh 运行（`7a6a9064…021e`，2,472 B；`.work-pre-teardown-fix` 2,408 B 为历史） | `deliverables/RC2B-LAB-TEST-v1/out/fixes.o` |
| RC2B fresh 运行 | `source-rebuild/` | `touch-rc2b-fresh-20260913-{231911,232222-334,232655-050,234125-044,235333-810}`、`touch-rc2b-fresh-20260914-001026-365` | `…20260914-001026-365` |
| RC2B 报告备份 | `source-rebuild/touch-rc2b-20260913/reports/` | `{event-fresh-sync,evidence-hardening,kernel-contract-sync,lab-test-readiness-sync,worker-queue-sync}-backup-2026*` + `evidence-recheck-20260913-2312/2313*` | `reports/` 根级 live 文件 |
| RC2B handoff/report 草稿 | `source-rebuild/touch-rc2b-20260913/` | `HANDOFF_RC2B_20260913.md` 十个 `.work/.pre-*` 同族；`RC2B_OFFLINE_REPORT.md` 八个 `.work-pre-*` | 两个 live 文件（29,394 B / 20,922 B） |
| RC2B 临时工作树 | `source-rebuild/` | `touch-rc2b-20260913-{rebuild-work,rebuild-work2,rebuild-work3,teardown-work}` | 无（全部被取代） |
| HWBP 审计快照 | `reports/hwbp-pagewalk-audit-20260916/` | `{codex-implementation-audit-20260916-015323/snapshot,codex-revision-2-audit-20260916-022538/snapshot,codex-fix-20260916-024004/before,flash-review-handoff}/**` | live 树；最近为 `codex-fix…/before` |
| HWBP 审计输入 | 同上 | `{inputs,handoff-review/inputs,reply-review/inputs,reply-2-review/inputs}/**` | 无（inputs 定义即非权威；v1 pagewalk 计划在 `docs/hwbp-pagewalk-read-mode-plan-20260914.md` 与 `reports/hwbp-pagewalk-audit-20260916/inputs/docs/` 各存一份，**同哈希 `1ef85a94…`**，以 `docs/` 为准） |
| HWBP 提交副本 | 同上 | `flash-implementation/**` vs `codex-implementation-audit-…/submission/**`（`HANDOFF.md` `2d19aa23…`、`changes.patch` `1a15320a…` 字节相同） | `flash-implementation` |
| HWBP plan-revision | 同上 | `plan-revision/{originals,drafts}/**` + `*.pre-publish.work.*` + `flash-review-handoff/*.work` | live 四文件（含 `exposure-reaudit-20260916.md`） |
| metadata 与诊断包 | 根 `metadata/` | `diagnostic-recovery-androidclang-20260829/metadata/**`（差异仅 `SHA256SUMS`、新增 `source-revisions.txt`、更长的 `TOUCH_DRIVER_RECOVERY_ANALYSIS`） | `metadata/` + `payload/` |
| RC2C v1/v2 共享文件 | `deliverables/RC2C-COLD-BOOT-v2` | `postboot-verify.ps1`、`evidence/RC2C_HOT_RUNTIME_ACCEPTANCE.json`、`smooth-selected-region-v3-rc2c-evaluation.json`、`src/evaluate_touch_trace_rc2c.py`、`evidence/touch_btn_guard.*`、三份 inputs | **v2**（v1 已被拒） |
| recovery 记录 | `recovery_touch_20260829/` | 根级 vs `zip_verify/` 各自一份（`recovery_manifest.json` 等） | 根级 |
| recovery path-safe ZIP | `recovery_touch_20260829/` | `*_pathsafe.zip` vs 普通命名 ZIP（同尺寸） | 普通命名 ZIP |
| 设备导出触控模块 | `recovery_touch_20260829/zip_verify/` | `{sorted,unsigned,signed,hardened,test_synth}` + `source-rebuild/touch-trial-20260831/**` | `zip_verify/`（属已撤回 RC1/参考谱系） |
| `payload` 与 RC1 | `payload/` | `focaltech_touch_patched.ko`（`28e990ad…`，1,231,216 B）= 设备导出 `focaltech_touch_unsigned.ko` | 属**已撤回 RC1**；当前候选用 RC2B 族 |

**禁止**：把上表右列之外的成员（尤其 `inputs/`、`snapshot/`、`backup/`、`.work`）当作主证据。

---

## 8. 冲突裁决与未闭合事项

每条格式：**来源 → 竞争主张 → 裁决 → 保留的不确定性**。全部由 D 角色独立读盘复核（`docs/audit-20260918/role-d-conflicts.json`）。

### C-1 版本标签：6.6.30 vs 6.6.77-4k-g8d05d8f…-dirty（RESOLVED）

- **来源**：`AGENTS.md`、`docs/KERNEL_VERSION_AND_MODULE_COMPATIBILITY_20260918.md` vs `metadata/kernel.release`、`metadata/build-fingerprint.txt`、`build/kernel-baselines/controlled-hybrid-j2-20260831/kernel.release`、`source-rebuild/touch-rc2b-20260913/reports/kernel-lineage.json`
- **裁决**：**非矛盾，是两棵树**。6.6.30 = Xiaomi MiCode 公开树（`bsp-miro-v-oss` @`cbcc4fdc…`）；`6.6.77-4k-g8d05d8f2439f-dirty` = GKI common 树（`8d05d8f2…`）在 clang r510928 下的 Image 级构建。`AGENTS.md` 与版本记录在**其自述范围内**正确。
- **实际缺陷**：版本记录表只列 `6.6.30-4k-g7e7e9c6a6d43-dirty`，**漏列** `6.6.77-4k-g8d05d8f2439f-dirty` 这条 Image 级构建 → 已在本轮修订中补入。
- **保留不确定性**：`6.6.77-4k-g8d05d8f2439f-dirty` 仅由 `kernel.release` + `build-fingerprint.txt` + 产物集合佐证，**无留存的构建命令行**可复现该字符串。

### C-2 `6.6.30-4k-g7e7e9c6a6d43-dirty` 为"有构建记录、无留存产物"的 release 串（**PARTIAL**，终审修正）

- **来源**：`docs/KERNEL_VERSION_AND_MODULE_COMPATIBILITY_20260918.md` 第 16 行 vs 全库检索
- **证据（终审修正后）**：该字符串**确有承载记录**——`source-rebuild/UBUNTU_REBUILD_STATUS_20260829.md` 第 91 行在其 `## Diagnostic object build` 节中记录该对象级构建生成的 `include/config/kernel.release` 值为 `6.6.30-4k-g7e7e9c6a6d43-dirty`（基线提交 `7e7e9c6a6d43…`）。**但该生成物本身未在本工作区留存**，本机无对应 `kernel.release` 文件。另：`reports/hwbp-pagewalk-audit-20260916/codex-implementation-audit-20260916-015323/checks/wsl-readonly-provenance.txt` 与同目录 `audit-report.md` 第 13 行给出 `VERSION=6/PATCHLEVEL=6/SUBLEVEL=30` 与 HEAD `7e7e9c6a6d43…` 的 WSL 只读校验树事实。
- **裁决**：它是**有构建状态记录、无留存产物**的 release 串。**不得**声明为"本机留存/可复现"的 release（§3 V2 已按其构建记录正确列为诊断对象构建 release），也**不得**反向表述为"无任何承载的纯语法合成"（D 角色原裁定因检索不全而过度；本轮按终审下调为 PARTIAL）。
- **保留不确定性**：该对象级构建发生在 WSL 侧，其输出树未纳入本工作区；HWBP pagewalk 校验用的 6.6.30 WSL 树基线为 `7e7e9c6a…`，与 GKI staging 树 `8d05d8f2…` **不同**，单一行的"stand-in"处理仍把两棵不同基线的 6.6.30 树压缩成了一条。

### C-3 flash 状态冲突（一）：`sucompat-off-20260905.img`（CONFIRMED-CONFLICT，裁定"已刷入"）

- **来源**：同名 `.manifest.json`（`status=built_not_flashed`、`device_actions` 全 false，写入 09-06T06:06:38）vs `issue-cellular-data-sucompat-off-20260905.md`（09-06T07:11:03）+ `device-check-20260905-rerun.log`（07:05:19）+ `post-rollback-baseline-check-20260905.log`（07:11:03）
- **裁决**：**权威来源是 issue 记录与两份设备日志**：该镜像**已实际刷入、启动、复现 cellular 回归并回滚**（`OEM_DCFAILCAUSE_4(0x1004)`、回滚后 `rmnet_data2 10.84.33.16/27` + 默认路由恢复）。manifest 是**早于首次设备操作约 58 分钟**（`06:06:38 → 07:05:19`）的构建期快照，**不是否认**。
- **保留不确定性**：**无 fastboot 写入日志留存**；设备日志从未写出镜像哈希。该次设备会话与 `2e8b3e38…` 字节的绑定，依赖 issue 文档中"设备操作前记录的哈希"+ 会话身份（`_a`、同一内核 release），而非设备侧哈希读回。

### C-4 flash 状态冲突（二）：稳定 boot v22（CONFIRMED-CONFLICT，裁定"未定"）

- **来源**：同名 `.manifest.json`（09-07T04:03:02，`flashed=false`、`rebooted=false`）vs `…device-validation-20260908.md`（09-08T14:29:57，15 行断言）
- **裁决**：**两者可并存但不能互证**。manifest 为冻结的构建记录；验证注记为次日（09-08）的分类变更，且注记自身声明"不重写历史 manifest"。注记的"设备证据"是**断言**：无 boot_id、无 dmesg、无设备侧 `sha256sum`、无闪写记录。
- **已被证伪的关键保留项（终审 E2）**：原文曾把"被测对象是否就是本补丁产物"列为**无法从磁盘区分**——现已证伪。`build/verification/foll-force-acceptance-20260908/run-20260908-204919-f02ffa/post-status.json` 的设备侧 shell 记录首两行为 `9cf9bfb020e8c2a121676f99cfeeab205bfd44822649ec7173d4684ae562d6ae  /dev/block/by-name/boot_a` 与 boot_id `c037b39d-5d54-4817-9fa3-8efe4f57c4d5`；该摘要与候选镜像**逐字节相同**（本记录独立复核通过）。故 2026-09-08 该会话中，活动 `boot_a` 分区内容**确实等于** `boot-stable-susfs-v22-…-20260906.img`。
- **仍保留的不确定性**：写入者与写入时刻（无 fastboot transcript）、`flashed=false` 侧车与设备事实并存的原因、"实机正常"的观测方式（该 15 行注记未记载测试方法）。
- **附带缺陷**：同一 manifest 的 `root_cause_boundary.confirmed` 断言了一条设备因果结论，而该 manifest 同时声明无任何设备动作。

### C-5 运行证据时间异常：9,189 帧热加载（CONFIRMED-CONFLICT，裁定"不得当作 v2 冷启动后证据"）

- **来源**：`deliverables/RC2C-COLD-BOOT-v{1,2}/evidence/RC2C_HOT_RUNTIME_ACCEPTANCE.json`（**两处字节相同**，SHA-256 `c0aa3a0e872e082389c23f221cb8362f15cb0e5beb02bf09ed245bdf6210d890`，1057 B，mtime 均为 `2026-09-14T03:20:18.298`）
- **证据**：该文件**自身字段** `cold_boot_acceptance="NOT_RUN"`，且**无 boot_id**；v2 镜像构建于 03:45:41、v2 冷启动 `boot_id 18be3071…` 记录于 03:48:59 —— 均晚于该文件 25–28 分钟。当时的上一设备会话是 RC2B `7ce8b561…`。
- **裁决**：它是**热加载混合输入**证据，**有效**于"模块 loader/ABI/运行时兼容"与"guard 热加载混合输入通过"；**不得**表述为"v2 冷启动后的 9,189 帧验收"。
- **放置缺陷**：`deliverables/RC2C-COLD-BOOT-v2/README.md` 第 82 行把该数字放在 `## 冷启动证据` 节内（句子本身标注了"HOT-LOAD"，标签诚实但节位误导）。
- **保留不确定性**：**无任何留存文件记录**该 9,189 帧运行所在的 boot_id；"pre-v2"是由 mtime 顺序 + `NOT_RUN` 字段推断，非文件内陈述。

### C-6 过期快照陷阱：RC2C v2 `evidence/IMAGE_RESULT.json`（CONFIRMED-CONFLICT）

- **来源**：`deliverables/RC2C-COLD-BOOT-v2/evidence/IMAGE_RESULT.json`（`2026-09-14T03:45:56.652`，`cold_boot_acceptance="V1_AUTOLOAD_REJECTED; V2_NOT_RUN"`、`device_operations_by_builder=NONE`）vs `RC2C_V2_POSTBOOT_20260914.json`（`03:48:59.648`）+ `MANIFEST.json` / `.validation.json`（`cold_boot=PASS`）
- **裁决**：**当前记录是后者**。前者是构建方作用域记录，冻结于 v2 写入前 3 分钟且从未修订；`device_operations_by_builder=NONE` 字面为真（构建方确实未做设备操作）。它是 **stale-by-scope，不是 false**。
- **陷阱放大**：同一过期串被逐字复制到 `source-rebuild/rc2c-v2-independent-rebuild-v1/IMAGE_RESULT.json`（`03:55:07`），使 `V2_NOT_RUN` 现在存在于两个包中。
- **保留不确定性**：任何只读包内 `evidence/IMAGE_RESULT.json` 作为包级判定的消费者，都会读到 `V2_NOT_RUN`；`validate.py` 不做该字段门禁。

### C-7 冷启动通过的可回溯性（RESOLVED，判定"确认"）

- **来源**：`RC2C-COLD-BOOT-v2/README.md` 第 3 行 + `MANIFEST.json`（`cold_boot=PASS`）
- **裁决**：**确认**。设备侧判别链完整：v1 状态下 `===FILES===` 两个模块文件在盘、`===LOAD===` 三行在册、`===DEP===` **为空**（`RC2C_COLD_BOOT_LOAD_FAILURE_20260914.txt`，03:40:56）→ 设备侧 `modprobe -D` 条目格式验证（`RC2C_MODULES_DEP_FORMAT_PROOF_20260914.txt`，03:42:29）→ v2 冷启动后两个模块均 `Live`（03:48:59），故盘上 `modules.dep` 必已在 03:42 与 03:48 之间改变，这正是 v2 写入所做的。镜像摘要亦与闪写脚本固定门（`flash-rc2c-fastbootd.ps1` 第 19 行 `3ff490ae…`、第 113 行 `partition-size == 87883776`）一致。
- **保留不确定性**：**无 fastboot 写入 transcript**；写入时刻未记录；v2 启动时**无设备侧 vbmeta/AVB 重读**，故不能说明 09-14 当日验证策略仍为历史 `flags=3`。

### C-8 冷启动有限烟测的 oracle 覆盖（CONFIRMED-CONFLICT，需限定）

- **来源**：`RC2C_V2_COLD_BOOT_SYNTH_SMOKE.acceptance.json`（`PASS`，全部 checks true）vs 同目录 `.evaluation.json`（`status="fail"`，`final_active_slots=[0]`、`final_btn_touch=1`）
- **裁决**：`PASS` 在其**自声明 oracle**（≥70/80 采样 + 生命周期/不变量门）下成立，且 `post_active_mask_zero` 由设备状态文件独立支撑（`active_mask=0`、`test_synth_loaded=0`）。**缺陷**：`raw_evaluator_status_note` 只解释了 79<100 的采样数，**未披露** `final_active_slots=[0] / final_btn_touch=1`（捕获结束时仍有物理接触按下）。
- **纠正边界**：这是 80 帧有限烟测，"冷启动被接受"**不得**放大为"通用评测器通过"。
- **保留不确定性**：无法从留存文件判定该残留 slot-0 接触是测试停止时人手仍在屏上，还是未释放帧；`active_mask=0` 不能解决此问题（它跟踪 guard 视角的 `ABS_MT_TRACKING_ID`，非宿主捕获尾部）。

### C-9 `BYTE_IDENTICAL` 标签范围丢失（RESOLVED，需限定）

- **来源**：`INDEPENDENT_REBUILD.json`（`BYTE_IDENTICAL`）→ 传播到 4 个下游记录与 2 处 `validate.py` 成功行
- **裁决**：测量本身可靠（两处 87,883,776 B 摘要相同，D 角色已复核），**但标签在每一跳都丢失范围**：在 GKI 工作区中"independent rebuild / BYTE_IDENTICAL"天然被读成内核/Image 主张。
- **正确读法**：**带填充的 EROFS `vendor_dlkm` 分区镜像**在固定输入下跨两次同一构建器执行**逐字节确定**。**不**复现且**不得**暗示：任何内核 Image、任何 6.6.77 内核构建、任何源码→Image 绑定、任何已签名/AVB 有效产物。
- **保留不确定性**：独立运行**按引用复用** `src/build_image.py`，故构建器自身的共享缺陷会被同样复现而不被该检查捕获。

### C-10 AVB 主张漂移（REFUTED 两项子主张）

- **来源**：`deliverables/RC2B-CHAIN-READINESS-v1/README.md`（正确把 `flags=3` 读为 hashtree+verification 双置位，并声明"不得把重新签名当作无条件前置"）vs `deliverables/RC2B-IMAGE-LAB-v1/src/build_image.py:29`、`deliverables/RC2C-COLD-BOOT-v2/src/build_image.py:53` 的 `AVB footer requires a separate signing workflow`
- **裁决**：子主张"某记录暗示重新签名是强制的"在报告层**REFUTED**，仅作为**输入拒绝理由**存活于脚本门消息中；子主张"某记录声称 AVB/签名通过"**在所有被打开的记录中 REFUTED**。
- **残余完整性缺口**：RC2C 的 `IMAGE_RESULT.json` **静默丢掉了** RC2B 携带的 `avb_acceptance` 键，使最新包的 AVB 未验证披露更弱。
- **保留不确定性**：`flags=3` 仅对**四份保存的** vbmeta 捕获（2026-08-29 期）成立；**没有任何记录验证当前顶层/适用 vbmeta**。

### C-11 RC2B 冻结记录 vs 设备拒绝（CONFIRMED-CONFLICT）

- **来源**：`deliverables/RC2B-CHAIN-READINESS-v1/SAVED_CHAIN_PROFILE.json`（00:40:18，`runtime_acceptance=NOT_RUN`、`device_operations=NONE`）、`source-rebuild/touch-rc2b-20260913/RC2B_OFFLINE_REPORT.md`（00:19:23，`device_flash: pending`）vs `source-rebuild/rc2b-device-acceptance-20260914/RUNTIME_ACCEPTANCE_RESULT.md`（01:47:54，REJECTED）+ 两个 `.zip.RUNTIME_REJECTED.txt`（01:47:54）
- **裁决**：**冻结于事件之前的记录，不是否认**。设备事件晚 88+ 分钟。正确读法：**RC2B 冷启动身份 PASS，混合 physical-release-first FAIL（4 个 `BTN_TOUCH=UP` 见证、471 overlap 帧）→ `RUNTIME_REJECTED_MIXED_TOUCH`**。
- **保留不确定性**：链就绪包与离线报告在拒绝后**从未重发**，只打开 `RC2B-CHAIN-READINESS-v1/` 的读者会看到 `NOT_RUN` 而无拒绝指针。

### C-12 `verifiedbootstate=green`（REFUTED，非冲突）

- **来源**：`source-rebuild/hybrid-baseline/metadata/device-evidence.txt`（2026-08-31）
- **裁决**：**REFUTED 为冲突**。在本平台历史上 unlocked bootloader 与 verified boot green 可共存（仅由 `.work` 历史文件佐证，故不就"当前"下结论）；`flags=3` 是**分区级** hashtree/verification 关闭位，不强制非 green；green **也不**证明任何候选镜像被验证。
- **可记录的问题**：该值是无日期捕获的单次断言，其自身第 7 行已声明"current ro.boot properties require a fresh fastboot read"，且**无持久化的 `ro.boot` transcript**。
- **保留不确定性**：`479dd1a7` 在 **2026-09-18** 的锁/验证状态**未被任何文件确立**。

### C-13 交付包一致性 vs 表述缺陷（RESOLVED）

- **测量**：RC2C v2 `MANIFEST.json` 全部 30 条（尺寸 + SHA-256）**重算 0 不符**（含 `evidence/RC2C_V2_POSTBOOT_20260914.json` `21ed8410…`、`evidence/IMAGE_RESULT.json` `52003ac2…`、候选镜像）。
- **序列自洽性检查**：RC2B 拒绝 01:47:54 → guard 源码 02:32:16 → guard `.ko` 02:34:14 → v1 镜像 03:17:54 → 热加载验收 03:20:18 → v1 `modules.dep` 失败 03:40:56 → 直接 `insmod` 证明 03:41:53 → dep 格式证明 03:42:29 → v2 镜像 03:45:41 → v2 冷启动 03:48:59 → v2 烟测 PASS 03:50:58 → 独立重建 03:54:53。**次序内部自洽**。
- **裁决**：包级完整性 **PASS**；弱点是**作用域与标签**，不是损坏。已记录四项：（1）一个 stale 构建方字段传播到两处；（2）一个范围丢失的字节一致性标签传播到六个下游记录；（3）冷启动烟测未披露一处原始评测器差异；（4）v2 包内 `touch_btn_guard.modinfo.txt` 的**跨交付路径泄漏**（指向 v1 的 `inputs/` 路径，属复制件而非 v2 重新捕获）。
- **附带记录**：`deliverables/RC2B-IMAGE-LAB-v1.zip.RUNTIME_HOLD.txt` 与 `RC2B-LAB-TEST-v1.zip.RUNTIME_HOLD.txt`（00:54）为更早的临时 `insmod` 复用尝试留下的**中间 HOLD**，已被 01:47 的 `RUNTIME_REJECTED` 取代，但两个标记**同时留在盘上**。

### 8.1 未闭合事项（OPEN）

| # | 未闭合事项 | 为什么不能闭合 |
|---|---|---|
| O1 | 稳定 v22 的**写入 transcript、写入时刻与"实机正常"测试方法** | **部分闭合**：产物驻留设备 `boot_a` 已由设备侧哈希证实（09-08 会话 `c037b39d…`）；仍缺 flash transcript、写入时刻与测试方法记录 |
| O2 | 任何 flash 的 fastboot 写入 transcript 与写入物理 slot | 全库检索无 `WRITE_COMPLETE` / `REBOOT_COMMAND_COMPLETE` 留存 |
| O3 | 当前有效 vbmeta 与模块签名强制策略 | 仅 2026-08-29 期四份 vbmeta 捕获；需设备重读 |
| O4 | 设备引导锁状态 | `ro.boot.flash.locked=1` vs "unlocked=yes" 自相矛盾，无新读 |
| O5 | 6.6.77 设备内核的 exact source / generated headers / `Module.symvers` | 缺失（多次明示 `false`） |
| O6 | V3 两个同 release 但不同哈希的 Image 的差异来源 | 无构建记录调和 |
| O7 | 9,189 帧运行所属 boot_id | 文件内无字段 |
| O8 | RC2B 混合触控未命中的具体调用点；synthetic-first 混合用例 | 未跑 / 二进制根因待定 |
| O9 | HWBP 对象→源树/revision 绑定；`payload/Image` 是否启动过 | 无记录 |
| O10 | 设备 dtbo 与外部包 dtbo 不同哈希且 `baseline-manifest.json` 无 dtbo/vbmeta 条目 | 未调和 |
| O11 | `docs/work-progress.md`（live 文件）缺失 | 仅存三个检查点快照 |
| O12 | `source-rebuild/external-artifacts/**` 无入库哈希 | README 自述未计算，外层 ZIP 已删 |
| O13 | 根级 `%SystemDrive%/ProgramData/Microsoft`（字面未展开变量产物）、根 ` link`、`common/`/`prebuilts/`/`src/` 来源 | 无范围内文档说明 |
| O14 | 全部 T2/T3 产物的 VCS 血缘 | `git status` 显示 `deliverables/`、`reports/`、`source-rebuild/`、`metadata/`、`payload/`、`build/**` 乃至 `AGENTS.md`/`CODEGRAPH.md` **均未追踪**；`git log` 仅 `b79f1a1`(init) 与 `9eb1c6c`(docs journey) |

---

## 9. "禁止误称"清单

以下表述被本记录**明令禁止**，每项后附正确表述。

| # | 禁止表述 | 正确表述 |
|---|---|---|
| N1 | "公开源码树构建产物只有 6.6.30" | 公开 Xiaomi 树为 6.6.30；GKI staging 树在 clang r510928 下的 **Image 级**构建为 `6.6.77-4k-g8d05d8f2439f-dirty` |
| N2 | "`6.6.30-4k-g7e7e9c6a6d43-dirty` 是本机复现的内核 release" | 该串有构建状态记录（`UBUNTU_REBUILD_STATUS_20260829.md` 第 91 行的生成物 `kernel.release` 值），但该生成物未在本工作区留存；也不是无据合成 |
| N3 | "项目已能完整复现 6.6.77 内核 Image" | 缺 exact source / generated headers / `Module.symvers`；**未闭合** |
| N4 | "hybrid / diagnostic Image 可刷写" | 两者均 `flashable=false` / `hybrid-reproducible-diagnostic-not-flashable` |
| N5 | "某个 Image 冷启动通过" | 全项目**无**内核 Image 的冷启动通过记录；唯一 cold-boot 级记录属触控模块交付 |
| N6 | "本项目 flash 了稳定 boot 镜像并完成验证" | 可陈述：**设备 `boot_a` 内容哈希已确认等于该产物**（09-08 会话 `c037b39d…`，E2）；**不可**陈述本项目执行过 flash（无 transcript），"实机正常"仍为 E1 断言 |
| N19 | "`CONFIG_MODULE_SIG_PROTECT` 未置位"（不加限定） | 设备/稳定派生配置未置位；**三份候选构建配置为 `=y`**，引用必须写明是哪一份（见 §6） |
| N20 | "该 `vendor_dlkm` 镜像字节已在设备上被验证" | 设备侧仅对**模块文件**做了哈希；无镜像字节读回。镜像级结论仅为"两次构建一致 + 冷启动后模块 Live" |
| N7 | "AVB / 模块签名已验证" | `NOT_VERIFIED` / `NOT_PERFORMED` / `NOT_ADDED`；`flags=3` 仅历史保存头 |
| N8 | "重新签名是刷入的无条件前置" | 对保存的 `flags=3` 配置不成立；脚本中的 AVB 门是对含 AVB footer 的 **stock 输入**的拒绝理由 |
| N9 | "RC2B 已通过设备验收" | RC2B 冷启动身份 PASS，**混合触控 REJECTED** |
| N10 | "RC2C v1 可用" | v1 冷启动自动加载 FAIL，已被 v2 取代 |
| N11 | "v2 冷启动后的 9,189 帧验收" | 9,189 帧是**热加载**证据，该文件自身 `cold_boot_acceptance=NOT_RUN`；v2 冷启动后证据仅为 122 帧有限烟测 |
| N12 | "独立重建 = 内核可复现" | 仅**带填充的 EROFS `vendor_dlkm` 分区镜像**逐字节确定；"independent" 为同一构建器的独立执行 |
| N13 | "两个交付模块共享同一条 vermagic" | `focaltech_touch` 为 6.6.57 谱系；`touch_btn_guard` 为 `6.6.77-4k-g8d05d8f2439f-dirty` |
| N14 | "项目自建过 vendor_boot / dtbo / init_boot" | **不存在**；同名文件仅来自设备导出与外部 ROM 包 |
| N15 | "`verifiedbootstate=green` 说明候选镜像通过了验证" | green 是设备级状态值，且为 2026-08-31 单次无日期捕获，需重读 |
| N16 | "`RC2C-COLD-BOOT-v2/evidence/IMAGE_RESULT.json` 的 `V2_NOT_RUN` 是包的当前判定" | 该字段为构建方作用域的过期快照；当前判定见 `RC2C_V2_POSTBOOT_20260914.json` 与 `MANIFEST.json` |
| N17 | "manifest 的 `device_actions=false` 证明未刷入" | manifest 为构建期快照，可能早于设备操作；判 flash 须用设备日志与事故记录 |
| N18 | "9,189 帧 = 混合触控端到端合格" | 该证据同时含 `final_btn_touch=0`、0 violation，但**未**覆盖长时冷启动与 suspend/resume |

---

## 10. 来源索引（全部被归并记录）

> 规则：每份项目记录至少一条；嵌套副本按**族**归并时列出**族根 + 成员 glob/列表**。`status` 取值：`primary` / `derived` / `snapshot` / `inputs` / `backup` / `work` / `archive` / `unknown`。本表不复制大文件正文。

### T1 — 当前文档（primary）

| path | glob | kind | status | 用途 |
|---|---|---|---|---|
| `D:\Neno-Ksu-GKI\docs\PROJECT_RECORD_CONSOLIDATED_20260918.md` | 本体 | md | primary（本文） | 唯一入口与裁决记录 |
| `D:\Neno-Ksu-GKI\docs\KERNEL_VERSION_AND_MODULE_COMPATIBILITY_20260918.md` | 本体 | md | primary | 内核版本谱系与触控模块兼容性（本轮已修订） |
| `D:\Neno-Ksu-GKI\AGENTS.md` | `AGENTS.md` | md | primary | 项目代理协议与内核版本谱系绑定声明 |
| `D:\Neno-Ksu-GKI\CODEGRAPH.md` | `CODEGRAPH.md` | md | primary | CGC 索引范围与维护协议 |
| `D:\Neno-Ksu-GKI\README.md` | `README.md` | md | primary | 项目概览、设备事实、构建/刷机命令 |
| `D:\Neno-Ksu-GKI\docs\` 其余当前文档 | `docs/{从零开始的K80Pro内核折腾之旅,membridge-softap-operations,membridge-ncm-operations,membridge-protocol-v2-handoff-20260719,membridge-ncm-hwbp-handoff,unified-hwbp-ncm-plan}.md` | md | primary | 项目旅程、SoftAP/NCM 运行手册、协议与 HWBP 交接 |
| `D:\Neno-Ksu-GKI\docs\hwbp-*.md` | `docs/hwbp-{pagewalk-read-mode-plan-v2-20260916,read-backend-boundaries-20260916,read-backend-handoff-to-codex-20260916,read-backend-flash-prompt}.md` + `docs/hwbp-pagewalk-read-mode-plan-20260914.md`（v1；与 `reports/hwbp-pagewalk-audit-20260916/inputs/docs/` 副本**同哈希 `1ef85a94…`**，15,783 B） | md | primary | 当前 HWBP pagewalk 读模式设计与边界（5 个成员，v2 组与 plan-revision published manifest 哈希一致） |
| `D:\Neno-Ksu-GKI\reports\hwbp-pagewalk-audit-20260916\exposure-reaudit-20260916.md` | 本体（2, 5） | md | primary | 曝光面复核结论（根级发布件） |

### T2 — 设备运行判定（primary / 否决标记）

| path | glob | kind | status | 用途 |
|---|---|---|---|---|
| `D:\Neno-Ksu-GKI\deliverables\RC2C-COLD-BOOT-v2\` | `deliverables/RC2C-COLD-BOOT-v2/{README.md,MANIFEST.json,TEST_PLAN.md,validate.py,flash-rc2c-fastbootd.ps1,postboot-verify.ps1,evidence/**,src/**,inputs/**,out/**}` | 交付包 | primary | **当前触控交付终点**：v2 冷启动 PASS |
| 同上 证据子集 | `evidence/{RC2C_V2_POSTBOOT_20260914.json,RC2C_V2_COLD_BOOT_SYNTH_SMOKE.acceptance.json,RC2C_V2_COLD_BOOT_SYNTH_SMOKE.evaluation.json,RC2C_COLD_BOOT_LOAD_FAILURE_20260914.txt,RC2C_DIRECT_INSMOD_PROOF_20260914.txt,RC2C_MODULE_INDEX_DIAG_20260914.txt,RC2C_MODULES_DEP_FORMAT_PROOF_20260914.txt,INDEPENDENT_REBUILD.json,IMAGE_RESULT.json,RC2C_HOT_RUNTIME_ACCEPTANCE.json,touch_btn_guard.modinfo.txt,touch_btn_guard.c}` | json/txt | primary（`IMAGE_RESULT.json` 为过期作用域） | 冷启动决定性证据与判别链 |
| `D:\Neno-Ksu-GKI\source-rebuild\rc2b-device-acceptance-20260914\` | `{RUNTIME_ACCEPTANCE_RESULT.md,RUNTIME_ACCEPTANCE_RESULT.json,identity.txt,dmesg-summary.json,physical-baseline-*,synth-only-*,mixed-physical-up-first-*,post-failure-state.txt,dmesg-*,rc2b-*.txt}` | 记录/日志 | primary | RC2B 设备拒绝的完整证据 |
| `D:\Neno-Ksu-GKI\source-rebuild\rc2b-runtime-e1ed9c8a3479\` | 本体 | 记录 | primary（HOLD） | 早期 `insmod` 复用尝试的**中间 HOLD**，非验收 |
| `D:\Neno-Ksu-GKI\source-rebuild\touch-device-trial-20260912\` | `{RESULT.md,RESULT.pre-acceptance.md,REAL_DEVICE_REGRESSIONS.json,DEVICE_RESULT.json,mixed-delayed-events.log,rollback-after-mixed-failure.log,postboot-dmesg.txt,trial/**,inspect-live.txt,preflight-current.txt}` | 记录/日志 | primary（含 device 快照） | RC1 设备失败与回滚核对 |
| 否决标记族 | `deliverables/{RC2B-IMAGE-LAB-v1,RC2B-LAB-TEST-v1}.zip.RUNTIME_REJECTED.txt`、`deliverables/RC2B-*.zip.RUNTIME_HOLD.txt`、`deliverables/RC2C-COLD-BOOT-v1.RUNTIME_REJECTED.txt`、`deliverables/RC2C-COLD-BOOT-v1.zip.RUNTIME_REJECTED.txt`、`source-rebuild/candidate-gki-susfs-full-20260906.RUNTIME_REJECTED.txt`、`source-rebuild/touch-candidate-20260909/RC1_WITHDRAWN.txt` | txt | primary（否决） | 否决标记**优先于同级产物** |
| `D:\Neno-Ksu-GKI\build\verification\` | `{foll-force-20260908,foll-force-acceptance-20260908,softap-recovery-20260908-203155}/**` | 记录 | primary | FOLL_FORCE 读路径与 SoftAP 恢复的设备验收 |
| `D:\Neno-Ksu-GKI\deliverables\flash-rc2b-fastbootd-20260914.ps1` | 本体 | 脚本 | derived | RC2B 代刷脚本（校验门参考） |

### T3 — 离线产物证据（primary / derived）

| path | glob | kind | status | 用途 |
|---|---|---|---|---|
| `D:\Neno-Ksu-GKI\deliverables\RC2B-LAB-TEST-v1\` | `{README.md,MANIFEST.json,READINESS.json,SOURCE_TRANSFORMS.json,TEST_PLAN.md,validate.py,requirements.txt,evidence/**,inputs/**,out/**,src/**,tools/**}` | 交付包 | primary | RC2B 模块离线 ABI/接口证据（`evidence/` 共 **18 个文件**：17 个 JSON + `clang-version.txt`） |
| 同上 关键证据 | `evidence/{module-compatibility.json,stable-abi.json,strict-binary-evidence.json,machine-code-tests-rc2b.json,full-worker-regressions.json,kernel-workqueue-api-execution.json,kernel-inner-workqueue-execution.json,queue-kernel-contract-parity.json,event-order-regressions.json,evidence-negative-controls.json,FRESH_BUILD_RESULT.json,exact-runtime-pair.json,clang-version.txt,python-environment.json}`（另 `full-worker-negative-controls.json`、`interface-and-masks.json`、`post-bridge-negative-control.json`、`trace-evaluator-controls.json` 见同目录） | json/txt | primary | 承载 F5 与 vermagic/CRC 结论 |
| `D:\Neno-Ksu-GKI\deliverables\RC2B-CHAIN-READINESS-v1\` | `{README.md,MANIFEST.json,ACCEPTANCE_CONTRACT.json,PARSER_TESTS.json,SAVED_CHAIN_PROFILE.json,src/inspect_saved_chain.py}` | 交付包 | primary | 启动链/vbmeta 保存画像与验收合约（`avb_acceptance=NOT_VERIFIED`） |
| `D:\Neno-Ksu-GKI\deliverables\RC2B-IMAGE-LAB-v1\` | `{README.md,MANIFEST.json,TEST_PLAN.md,validate.py,evidence/**,inputs/**,out/**,src/**}` + `.zip` + `.zip.sha256` + `.validation.json` | 交付包 | archive（**运行时被拒**） | RC2B 载体镜像与历史设备结果 |
| `D:\Neno-Ksu-GKI\deliverables\RC2C-COLD-BOOT-v1\` | `{README.md,MANIFEST.json,TEST_PLAN.md,validate.py,flash-rc2c-fastbootd.ps1,postboot-verify.ps1,evidence/**,inputs/**,out/**,src/**}` + `.zip` + `.validation.json` | 交付包 | archive（**冷启动被拒**） | v1 冷启动失败与 v1/v2 共享文件来源 |
| `D:\Neno-Ksu-GKI\build\kernel-baselines\` | `{controlled-hybrid-j2-20260831/**,readiness.patch.txt}` | 构建产物 | derived | V3 Image 基线（Image/vmlinux/System.map/`Module.symvers`） |
| `D:\Neno-Ksu-GKI\build\boot-images\candidates\` | `{*.img,*.manifest.json,*.sha256,*.config,*.patch-report.txt,*.gki-info.txt,*.elf.work,*.kernel.work,device-check-20260905*.log,post-rollback-baseline-check-20260905.log,issue-cellular-data-sucompat-off-20260905.md,*.device-validation-20260908.md}` | 产物+日志 | derived | boot 候选族与唯一 Image 级设备验证记录 |
| `D:\Neno-Ksu-GKI\build\boot-images\device-backups\` | `boot-device-current-boot_a-20260906-035856.img{,.kernel.work,.kernel.work.config.work}` | 产物 | derived | 稳定 boot 补丁的源镜像与回滚材料 |
| `D:\Neno-Ksu-GKI\build\configs\` `build\manifests\` | `{membridge-hwbp-foll-force-runtime-20260905,susfs-full-membridge-hwbp-foll-force-20260906,susfs-stage0-core-20260906}.config`、`susfs-full-{kernelsu-adaptation-20260906.patch,membridge-hwbp-foll-force-20260906.json,membridge-hwbp-foll-force-20260906.txt}` | config/patch | derived | 候选构建配置与补丁清单 |
| `D:\Neno-Ksu-GKI\build\logs\bazel-query-kernel-aarch64-20260901.log` | 本体 | log | derived | Kleaf 目标解析日志 |
| `D:\Neno-Ksu-GKI\metadata\` | `{build-fingerprint.txt,kernel.release,device-boot-6.6.77.config,generated.config,hw_breakpoint.o,hwbp.o,mem_rw.o,image-modules.log,olddefconfig.log,SHA256SUMS,RECOVERY_CONTINUATION_20260829.md,TOUCH_DRIVER_RECOVERY_ANALYSIS_20260829.md,memrw-clean-base-6.6.77-20260706.patch,hwbp-gki-6.6-20260817-owner-accounting.patch,ptrace-hwbp-observer-gki-6.6-20260818.patch}` | 混合 | derived | 诊断包元数据与补丁（承载 V3 串） |
| `D:\Neno-Ksu-GKI\payload\` | `{Image,Module.symvers,sign-file,vmlinux,focaltech_touch_stock.ko,focaltech_touch_patched.ko}` | 产物 | derived（`patched.ko` 属撤回 RC1） | 诊断 Image 与 stock 模块权威副本 |
| `D:\Neno-Ksu-GKI\diagnostic-recovery-androidclang-20260829\` | `{README.md,payload/**,metadata/**,scripts/verify.sh}` + `.zip`/`-r1.zip` | 打包件 | derived | 诊断包快照（`metadata` 与根 `metadata/` 有差异） |
| `D:\Neno-Ksu-GKI\source-rebuild\` 顶层状态与事故记录 | `{KLEAF_RESTORE_STATUS_20260901.md,HYBRID_REBUILD_STATUS_20260831.md,SOURCE_REBUILD_STATUS_20260829.md,UBUNTU_REBUILD_STATUS_20260829.md,PATCHED_TREE_STATUS_20260829.md,TOUCH_NEXT_STEP_20260829.md,TOUCH_PACKAGE_BASELINE_20260831.md,TOUCH_DRIVER_RECOVERY_ANALYSIS_20260829.md,RECOVERY_CONTINUATION_20260829.md,CELLULAR_REGRESSION_REPAIR_20260906.md,SW_SAMPLE_V2_WRONG_BASE_INCIDENT_20260915.md,record-cellular-repair-memory-20260906.sql}` | md/sql | primary（`SOURCE_REBUILD_STATUS_20260829.md` 自述历史） | Kleaf 恢复、hybrid 决策、源码重建状态、事故与修复 |
| `D:\Neno-Ksu-GKI\source-rebuild\hybrid-baseline\` | `{README.md,metadata/{baseline-manifest.json,artifact-boundary.sha256,device-evidence.txt,mca-modules.sha256,mca-source-status.txt,public-source-snapshot.txt,source-inputs.sha256,source-tree-relation.txt},prebuilt/mca/lib/modules/**（54 个 .ko）,scripts/*}` | 基线 | derived | 双层基线与 54 个不透明预编译 MCA 模块 |
| `D:\Neno-Ksu-GKI\source-rebuild\touch-rc2b-20260913\` | `{HANDOFF_RC2B_20260913.md,RC2B_OFFLINE_REPORT.md,src/**,out/**,inputs/**,tools/**,reports/*.json,reports/*.md,reports/*.txt}`（排除 `.work`/`*-backup-*`/`evidence-recheck-*`） | 源+报告 | primary | RC2B 离线根（candidate 与 roll-up 权威） |
| `D:\Neno-Ksu-GKI\source-rebuild\touch-rc2b-fresh-20260913-{231911,232222-334,232655-050,234125-044,235333-810}\`、`touch-rc2b-fresh-20260914-001026-365\` | 每族 `**` | 构建运行 | derived | 6 次 append-only 重建（同一 candidate） |
| `D:\Neno-Ksu-GKI\source-rebuild\rc2b-independent-unpack-v1\`、`rc2b-independent-validation-v1\`、`rc2b-image-independent-rebuild-v1\`、`rc2c-image-independent-rebuild-v1\`、`rc2c-v2-independent-rebuild-v1\` | 每族 `**` | 独立验证 | derived | 独立解包/验证/重建（EROFS 确定性） |
| `D:\Neno-Ksu-GKI\source-rebuild\touch-rc2c-v2-image-20260914\`、`touch-rc2c-image-20260914\`、`touch-btn-guard-prototype-20260914\`、`touch-cgc-overlay-20260913\` | 每族 `**` | 构建 | derived | v2/v1 镜像构建树、guard 原型、CGC overlay |
| `D:\Neno-Ksu-GKI\source-rebuild\miro-kernel-extracted-noaux\` | `Xiaomi_Kernel_OpenSource-cbcc4fdc…/**`（含顶层 `Makefile`） | 源码 | derived | **V1 6.6.30 的直接证据**（Makefile 三元组） |
| `D:\Neno-Ksu-GKI\source-rebuild\` 脚本族 | `{patch-stable-boot-foll-force-20260906.py,extract-patched-kernel-20260906.py,verify-patched-*.sh,disasm-bad-hwbp-call-20260906.sh,stable-hwbp-v2-mem-batch-read-20260906.disasm,stable-kallsyms-20260906.txt,stable-boot-a-20260906.elf.work,*.log}` | 脚本/日志 | derived | 稳定 boot 补丁与提取过程证据 |
| `D:\Neno-Ksu-GKI\source-rebuild\package-7.10-3.0.303-571DE\`、`external-artifacts\` | `{images/{boot,init_boot,vendor_boot,dtbo,vbmeta,vbmeta_system}.img,package-analysis.json,logical-partitions/**,README.md}` | 外部包 | archive（**无入库哈希**） | V5 外部 ROM 包与参考/回滚材料 |

### T4 — 已否决 / 撤回谱系（archive）

| path | glob | kind | status | 用途 |
|---|---|---|---|---|
| `D:\Neno-Ksu-GKI\source-rebuild\touch-candidate-20260909\` | `**`（含 `RC1_WITHDRAWN.txt`、`deliverables/*.pre-withdrawal-20260912.*`） | 树 | archive | 已撤回 RC1 全线；其中任何哈希均指被拒产物 |
| `D:\Neno-Ksu-GKI\source-rebuild\touch-audit-20260908\`（旧记录中的 `touch-audit-20260808` 为误写，磁盘上不存在）、`touch-trial-20260831\`、`touch-rc2-20260912\` | 每族 `**` | 树 | archive | RC2B 之前的前身与审计材料 |
| `D:\Neno-Ksu-GKI\source-rebuild\rollback\` | `hwbp.c.{canonical,wsl-candidate-gki,candidate-gki}.pre-foll-force-20260906.work` | work | backup | 三份 FOLL_FORCE 之前的 `hwbp.c` |

### T5 — 设备导出快照（snapshot）

| path | glob | kind | status | 用途 |
|---|---|---|---|---|
| `D:\Neno-Ksu-GKI\recovery_touch_20260829\` | `{live_partitions/**,zip_verify/**,reconstructed官改_recovery_v2_20260829/**,recovery_manifest.json,RECOVERY_STATUS.md,recovery_selfcheck.json,image_magic_check.json,*.zip,*_pathsafe.zip,...}` | 设备导出 | snapshot | boot/init_boot/vendor_boot/dtbo/vbmeta 与模块的设备侧权威快照 |
| `D:\Neno-Ksu-GKI\findings\` | `{memory-boot-series-*,rc2b-runtime-callsite-20260913/**,softap-*,zcr521-usb-backup-20260912/**}` | 设备转储 | snapshot | 分日期设备内存/进程/getevent/kprobe 转储 |
| `D:\Neno-Ksu-GKI\reports\hwbp-pagewalk-audit-20260916\` | `{audit-report.md,author-reply-2.md,reply-2-review/**,flash-implementation/**,flash-revision-2/**,codex-fix-20260916-024004/**,plan-revision/**,...}` | 审计 | derived/snapshot | HWBP pagewalk 四轮审计与实现提交 |
| `D:\Neno-Ksu-GKI\reports\hwbp-pagewalk-audit-cgc-20260915.log` | 本体 | log | derived | CGC 索引/查询记录 |

### T6 — 审计输入 / 快照 / 备份 / `.work`（**history-only，E4**）

| path | glob | kind | status | 用途 |
|---|---|---|---|---|
| `D:\Neno-Ksu-GKI\docs\` 检查点族 | `docs/work-progress.pre-*.work.md`（3）、`docs/membridge-softap-operations.pre-softap-audit-fix-20260820.work.md`、`docs/KERNEL_VERSION_AND_MODULE_COMPATIBILITY_20260918.pre-consolidation-20260918T0600.work.md`（本轮备份） | work | work | 仅供参考；**live `work-progress.md` 已缺失** |
| 根级 pre-edit 族 | `{AGENTS.md,CODEGRAPH.md,.mcp.json}.pre-*.work*`（共 9） | work | work | 编辑前状态 |
| HWBP 输入树族 | `reports/hwbp-pagewalk-audit-20260916/{inputs,handoff-review/inputs,reply-review/inputs,reply-2-review/inputs}/**` | inputs | inputs | 四棵冻结审计输入树（v1 pagewalk 计划仅存于 `inputs/docs/`） |
| HWBP 快照族 | 同上 `{codex-implementation-audit-20260916-015323/snapshot,codex-revision-2-audit-20260916-022538/snapshot,codex-fix-20260916-024004/before,flash-review-handoff,plan-revision/originals,plan-revision/drafts}/**` | snapshot/backup | snapshot | 渐进快照与发布前草稿 |
| RC2B 报告备份族 | `source-rebuild/touch-rc2b-20260913/reports/{*-backup-2026*,evidence-recheck-20260913-2312*,evidence-recheck-20260913-2313*,*.work*}` | backup/work | backup | 同步前备份与中间复核 |
| RC2B 草稿族 | `source-rebuild/touch-rc2b-20260913/{HANDOFF_RC2B_20260913.md.pre-*.work,HANDOFF_RC2B_20260913.md.work-pre-*,RC2B_OFFLINE_REPORT.md.work-*}`（共 18） | work | work | 判定早于运行拒绝的草稿 |
| RC2B 临时工作树 | `source-rebuild/{touch-rc2b-20260913-rebuild-work,touch-rc2b-20260913-rebuild-work2,touch-rc2b-20260913-rebuild-work3,touch-rc2b-20260913-teardown-work,membridge-removal-worktree,miro-kernel-windows}/**` | work | work | 全部被取代 |
| Kleaf 状态草稿 | `source-rebuild/KLEAF_RESTORE_STATUS_20260901.md{,.work,.pre-device-baseline-20260908.work}` | work | work | 编辑前状态 |
| 恢复目录 | `D:\Neno-Ksu-GKI\_recover_compare_20260827\`、`_recover_git_20260827\` | 目录 | archive | 恢复期比较/git 材料 |
| 未解释根条目 | `D:\Neno-Ksu-GKI\%SystemDrive%\ProgramData\Microsoft\Windows\Caches\*.db`（**3 个 Windows 缓存数据库副本**）、根级**单字符目录名 U+F05C**（私有使用区字符）、`common/`、`prebuilts/`、`src/`（仅空 `.gitkeep`）、`qcom/`、`vendor/` | 混合 | **unknown** | 字面未展开变量产物、私有使用区字符目录与未说明来源的树 |

### T7 — 本轮审计证据（本次新建）

| path | glob | kind | status | 用途 |
|---|---|---|---|---|
| `D:\Neno-Ksu-GKI\docs\audit-20260918\role-a-lineage.json` | 本体 | json | primary（本轮） | A 角色：目录语义分级、引用优先级、重复族、缺口 |
| `D:\Neno-Ksu-GKI\docs\audit-20260918\role-b-kernel-boot.json` | 本体 | json | primary（本轮） | B 角色：六条版本线 + 全部 boot/Image 阶段判定 |
| `D:\Neno-Ksu-GKI\docs\audit-20260918\role-c-delivery-lines.json` | 本体 | json | primary（本轮） | C 角色：12 条交付线归并与矩阵 |
| `D:\Neno-Ksu-GKI\docs\audit-20260918\role-d-conflicts.json` | 本体 | json | primary（本轮） | D 角色：13 项冲突裁决 + 承重哈希复核 + 过度声明扫查 |

> 归并覆盖声明：A 角色共归并 **46 条族根记录**（引用优先级 7 层），另列 **43 条 history-only 条目**、**27 组重复族**、**13 项缺口**；B 角色核验 7 条版本线 + 10 件 boot/Image 事实；C 角色归并 12 条交付线；D 角色产出 14 项冲突/完整性条目、9 项时间线异常、9 项承重事实可回溯性复核、11 条裁决。本节按族列出族根与成员 glob，未静默丢弃任何族。

---

## 11. 审计方法与独立性声明

### 11.1 平台能力与角色拆分的如实记录

- 本平台**确实支持真正的多代理并行 spawn**。本轮采用协调者-工作者（orchestrator-worker）模式：一次 fan-out 同时启动 **4 个独立子代理**（角色 A/B/C/D），每个子代理拥有**独立上下文与独立系统提示**，**互不可见**，各自自行读盘，并被约束为**只能写自己那一份证据 JSON**。
- 因此 A–D 是**真实并行独立审计**，不是模拟阶段。角色 E 为**第二次独立 spawn**（前一轮未参与主笔），在主记录落盘后执行对抗式终审。
- **但必须如实标注的独立性边界**：
  1. A–D 的**冲突裁决与最终归并由主协调者（主笔）完成**，主笔同时是主记录作者。E 是唯一未参与主笔的审计轮。
  2. A–D **共享同一套硬性约束与背景知识**（同一段 COMMON 前言），因此其"独立"体现在**读盘与结论独立**，而非问题设定独立。
  3. 本轮的**问题边界由请求方给定**（六条版本线、五类交付线、四类冲突），角色不自行选择审计范围。
  4. 所有角色均受**同一只读约束**，无法对设备做新观测；因此对"当前设备状态"类问题，全部角色只能是"未观测"。

### 11.2 各角色输入 / 输出 / 交叉复核关系

| 角色 | 是否主笔 | 输入 | 输出 | 被谁复核 |
|---|---|---|---|---|
| A 文档/历史谱系 | 否 | 工作区自身文件系统 | `role-a-lineage.json` | D（冲突角度）、E（路径存在性） |
| B 内核/boot/版本 | 否 | 同上 | `role-b-kernel-boot.json` | C（交付线角度）、E（哈希/时间线） |
| C 交付线与设备验收 | 否 | 同上 | `role-c-delivery-lines.json` | B（阶段判定角度）、E（覆盖完整性） |
| D 冲突/完整性 | 否 | 同上 + 只读 PowerShell 哈希/时间戳 | `role-d-conflicts.json` | 主笔（采信前逐条比对来源）、E（对抗复核） |
| 主笔（协调者） | **是** | A–D 输出 + 自身读盘 | **本记录** | **E** |
| E 终审 | 否 | 本记录 + A–D 输出 + 工作区 | `role-e-final-audit.json` + 本记录 §12 | 请求方 |

### 11.3 交叉复核的实质结论

- **哈希层面**：D 角色对本机文件**重新计算**并确认 F5–F8 四处摘要逐字符一致，并重算 RC2C v2 `MANIFEST.json` 全部 30 条（尺寸 + SHA-256）**0 不符**。E 角色做了第二次独立重算（见 §12）。
- **时间线层面**：D 角色给出 9 项时间线异常，其中 4 项构成真实"过期记录陷阱"（C-5、C-6、C-11，以及 sucompat-off manifest）。
- **对抗层面**：D 角色**驳回了 2 项自己提出的候选冲突**（C-10 的"重新签名被强制"、C-12 的 `verifiedbootstate=green` 矛盾），说明裁决不是单向确认偏误；D 的过度声明扫查对四类强主张（精确重建、刷写成功、AVB/签名成功、内核产物的设备验证）均给出"未发现"结论。

### 11.4 本轮一致性检查（路径与计数）

- 主记录引用的路径/glob 经**两轮**核验：主笔自查 **63/64 通过**（唯一未通过项为探测脚本中的 WSL 路径 `/home/hxie7/...`，非本记录引用）；终审角色 E 扩展枚举并核验 **215 项，5 项不存在**（全部为已修复缺陷 E1/E4/E7×2/E17），§10 枚举的 **143 条引用全部可解析**。
- §10 的族计数已按 A 角色输出修正为实际值（46 条族根 / 43 条 history-only / 27 组重复族 / 13 项缺口 / 7 层引用优先级）。
- 哈希层面：主笔自查 14 项关键摘要在位；终审角色 E **122 项比对 0 不符**。

---

## 12. 终审结果（角色 E）

> 本节由**未参与主笔**的独立审计轮（角色 E）出具；其完整报告见 `docs/audit-20260918/role-e-final-audit.json`。

> 本节由**未参与主笔**的独立审计轮（角色 E）出具；其完整报告见 `docs/audit-20260918/role-e-final-audit.json`（47,785 B）。

### 12.1 裁决

**`PASS_WITH_DEFECTS`** —— 初版主记录发现 **17 项缺陷**（2 high / 9 medium / 6 low）并给出 20 条可直接落地的修改。截至本文定稿，**17 项已全部修复**并在下文逐项登记。

### 12.2 对抗式检查结果

| 检查 | 结果 |
|---|---|
| 路径存在性 | **215 项检查 / 5 项不存在**（E1、E7×2、E4、E17）；§10 枚举的 **143 条引用全部可解析** |
| 哈希一致性 | **122 项比对 / 0 不符** —— 含 F5–F8、两个 Image 与 vmlinux 对、MiCode 归档 `e51dee2d…`、RC2C v2 `MANIFEST.json` 30/30 重算、RC2B-LAB-TEST 与独立解包 50/50、发布清单 5/5、四份 vbmeta 头均 `AVB0`/`flags=3` |
| 时间线一致性 | **51 项核验 / 6 项不符**；2026-09-14 整条 RC2C 序列**逐毫秒精确** |
| 覆盖完整性 | 10 项必备要素**全部存在**；六条版本线**全部在位**；仅 3 处偏薄（§4 boot 日期、§6 boot_id 清单、§10 索引完整性） |
| 过度声明扫查 | 精确/bit-for-bit 内核重建、刷写成功、AVB/签名成功、"内核产物已设备验证"、Image 冷启动 —— **五类强主张均未发现越界，记录在这五点上是自律的** |
| 反向（低估）扫查 | **发现 3 处低估**，其中 1 处 high（见 E2），改变了 L1 判定 |

### 12.3 两项 high 缺陷与处置

**E2（高危，反向发现，改变判定）** —— 初版把稳定 v22 的 flash 状态判为"未定"，并断言"被测对象是否就是本补丁产物**无法从磁盘区分**"。该断言被**证伪**：`build/verification/foll-force-acceptance-20260908/run-20260908-204919-f02ffa/post-status.json` 的设备侧 shell 记录首两行为

```text
9cf9bfb020e8c2a121676f99cfeeab205bfd44822649ec7173d4684ae562d6ae  /dev/block/by-name/boot_a
c037b39d-5d54-4817-9fa3-8efe4f57c4d5
```

即 **2026-09-08 该会话的活动 `boot_a` 分区内容逐字节等于稳定 boot 候选镜像**，且会话带 boot_id。该发现**不是过度声明方向，而是低估方向**：一个真实存在的 E2 级设备事实被初版压缩成了"未定"。
- **处置**：已升级 F8 与 L1（产物驻留 = E2；"实机正常"仍为 E1）；C-4 的关键保留项改写为已证伪 + 余留不确定性；O1 改为**部分闭合**；N6 改写为"可陈述产物驻留、不可陈述本项目执行过 flash"。主笔在采纳前已**独立复核**该文件与候选镜像哈希（一致）。

**E1（高危）** —— §2 引用了 `src/GKI_KernelSU_SUSFS`，该路径**不存在**（`src/` 仅含 0 B 的 `.gitkeep`，`git ls-files` 无匹配）。
- **处置**：已删除该引用，改为实际存在的 `source-rebuild/SukiSU-Ultra-88d619ed.tar.gz`，并明确"工作区内无 KernelSU/SUSFS 源码树"。

### 12.4 其余 15 项缺陷与处置（均已修复）

| ID | 级别 | 问题 | 处置 |
|---|---|---|---|
| E3 | medium | §4.1 把 sucompat-off 的构建/刷入/回滚记为 09-05，磁盘为 **09-06**（与自身 C-3 矛盾） | 日期改为 `2026-09-06 06:06` / `07:04–07:11`，并注明产物名沿用 20260905 |
| E4 | medium | §4.1 为 `…-20260906.img` 引用了**不存在**的 `.manifest.json` | 改为"仅 `.img`（03:43:25，67,108,864 B）；无 manifest/sha256/config 侧车" |
| E5 | medium | §8 C-2 声称该 release 串"无任何承载"，与 §3 V2 自相矛盾；实际承载在 `UBUNTU_REBUILD_STATUS_20260829.md` 第 91 行 | C-2 降级为 **PARTIAL** 并改写证据；§3 V2 与 N2 统一为"有构建状态记录、无留存产物" |
| E6 | medium | §8 C-3 的"26 分钟"算错 | 改为"约 58 分钟（06:06:38 → 07:05:19）" |
| E7 | medium | §2 的 `tools/zcr521-softap-bridge.*` 只匹配 `.mjs`，漏掉两个启动器 | 改为 `tools/zcr521-softap-bridge.mjs` + `tools/start-zcr521-softap-bridge.{ps1,vbs}` |
| E8 | medium | §6 声称恰有 3 个 boot_id，磁盘≥6 | 改为**部分清单**并补入 `c037b39d…`、`cd005504…`、`c7e641c9…`；删除"三者"表述 |
| E9 | medium | F7 把 v2 **镜像**评为"E2（刷入后冷启动）"，违反自身 E3≠E2 铁律 | 改为"E3 + **E2 间接**（仅模块级设备哈希/加载证据，无镜像字节读回）"；新增 N20 |
| E10 | medium | §6 的 `CONFIG_MODULE_SIG_PROTECT 未置位` 未限定，三份候选配置实为 `=y` | 按份限定并列出三份 `=y` 配置；新增 N19 |
| E11 | medium | §7.3 称 v1 pagewalk 计划仅存于 `inputs/docs/`；§10 只列 5 个 `docs/hwbp-*.md` 中的 4 个 | 改为"两处同哈希 `1ef85a94…`，以 `docs/` 为准"；T1 补入第五个成员 |
| E12 | low | `stable-abi.json` 实为 09-14 00:11，非 09-13 23:07–23:11 | 日期改为 `2026-09-13 23:09 – 09-14 00:11` |
| E13 | low | FOLL_FORCE 记为"09-05 / 09-08"，实际只有 09-08 证据 | 改为 `2026-09-08` |
| E14 | low | "19 个 evidence JSON" 实为 17 JSON / 18 文件，且 glob 重复一项 | 更正计数、去重、补列 4 个遗漏成员 |
| E15 | low | `%SystemDrive%\…\Microsoft`（空）实含 3 个 `.db`；根 ` link` 实为单字符 U+F05C | 两处均按实际改写 |
| E16 | low | 两份本轮 `.work` 备份未入索引；§写入边界声明被自身备份证伪 | 补入 AGENTS.md 族与 docs work 行；改写边界声明 |
| E17 | low | `touch-audit-20260808` 无法解析 | 改为 `touch-audit-20260908`，并注明旧名为误写 |

### 12.5 终审后仍未闭合的不确定性（保留）

1. 稳定 v22 的**写入 transcript、写入时刻**，以及 `flashed=false` 侧车与设备事实并存的原因。
2. "实机正常"的**观测方式**（15 行注记未记载测试方法）。
3. 任何 flash 的写入**物理 slot**（全库无 fastboot 记录）。
4. 当前有效 vbmeta 与模块签名强制策略（需设备重读）。
5. V3 两个同 release 但不同哈希 Image 的差异来源。
6. 9,189 帧运行所属 boot_id（文件内无字段）。
7. RC2B 混合触控未命中的具体调用点；synthetic-first 混合用例未跑。
8. 6.6.77 设备内核的 exact source / generated headers / `Module.symvers`。
9. `6.6.30-4k-g7e7e9c6a6d43-dirty` 的对象级构建输出树未纳入本工作区。

> **终审结论**：主记录在"禁止过度声明"方向上是自律的（五类强主张均未越界），本轮真正的风险来自**反向**——低估一处已存在的设备级证据（E2）与三处索引/日期不准。17 项缺陷均已修复；本记录可作为后续任务的唯一入口。
