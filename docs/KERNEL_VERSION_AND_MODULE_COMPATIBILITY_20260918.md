# 内核版本谱系与模块兼容性记录

- 日期：2026-09-18（同日补入 Image 级基线与设备验证范围边界）
- 状态：已核验；用于避免把源码重建边界与已完成的触控模块运行验收混为一谈。
- 适用范围：`miro` / Redmi K80 Pro 的 GKI、`focaltech_touch` RC2B/RC2C 触控交付线，以及 6.6.30 public-source stand-in 上的 HWBP 源码工作。
- 主记录入口：**`docs/PROJECT_RECORD_CONSOLIDATED_20260918.md`**（项目唯一主记录；本文件是其版本谱系与触控模块兼容性的专项说明，冲突时以主记录裁决为准）。
- 本轮修订前备份：`docs/KERNEL_VERSION_AND_MODULE_COMPATIBILITY_20260918.pre-consolidation-20260918T0600.work.md`。

## 结论

公开 Xiaomi 源码树为 Linux 6.6.30；这条路径用于源码形态、Kconfig 和受控编译验证，不能声称为目标设备 6.6.77 stable boot 的精确源码、generated headers、`Module.symvers` 或 Image 重建上下文。**需要并列表述、不可省略的是**：本工作区另有一条 **Image 级**构建谱系——GKI common 树（`8d05d8f2439f6a6659b324db458b27fb2f53bb50`）在 Android clang r510928 下的受控 hybrid 构建，生成 release **`6.6.77-4k-g8d05d8f2439f-dirty`** 的 `Image`/`vmlinux`/`System.map`/`Module.symvers`（`build/kernel-baselines/controlled-hybrid-j2-20260831/`）。因此"stand-in 只有 6.6.30 构建产物"是**不准确**的表述：对象级（系统 clang）为 6.6.30 系，Image 级（Android clang）为 `6.6.77-4k-g8d05d8f2439f-dirty`，二者**都不是**设备 `6.6.77-android15-8-maybe-dirty-4k` 的 exact rebuild。

该缺口不否定触控模块交付线的兼容性：RC2B `focaltech_touch` candidate 继承真实 stock 模块的 6.6.57 vermagic/依赖谱系，并已在运行 `6.6.77-android15-8-maybe-dirty-4k` 的设备上 cold boot 后实际加载，后续热加载验收完成 9,189 帧且零 violation。因此，FocalTech 模块对当前 6.6.77 device kernel 的 loader、ABI 和运行兼容性已验证；未闭合的仅是完整、精确、可复现的 6.6.77 kernel source-to-Image 重建绑定。

## 版本层级

| 层级 | 版本/标识 | 作用 | 可得结论 |
| --- | --- | --- | --- |
| public-source stand-in（源码） | `6.6.30` | HWBP/内核源码形态与 Kconfig | 不可替代 6.6.77 exact source rebuild |
| 诊断对象构建 release（系统 clang 18.1.3） | `6.6.30-4k-g7e7e9c6a6d43-dirty` | 仅 3 个 ARM64 对象的编译记录 | 不构成设备 Image 或模块载入证明；该串为**派生合成**，无本机构建命令行 |
| 受控 hybrid **Image** 基线（Android clang r510928） | `6.6.77-4k-g8d05d8f2439f-dirty` | GKI staging 树的 Image/vmlinux/System.map/`Module.symvers` | `hybrid-reproducible-diagnostic-not-flashable`；**离线构建，无设备动作** |
| FocalTech stock/RC2B candidate | `6.6.57-4k-g90d4b37952dd SMP preempt mod_unload modversions aarch64` | 真实 stock 模块及其 append-only candidate 谱系 | candidate 与 stock 的 vermagic、名称和依赖一致 |
| 触控辅助模块 `touch_btn_guard` | `6.6.77-4k-g8d05d8f2439f-dirty SMP preempt mod_unload modversions aarch64` | 在 GKI staging 树中新建的 guard 模块 | **与 FocalTech 不共享 vermagic 谱系**，不得合并表述 |
| 实际设备运行态 | `6.6.77-android15-8-maybe-dirty-4k` | 目标 boot/runtime | candidate 已在该内核下真实 `Live` |
| 外部 ROM 包内核 | `6.6.77-android15-8-gca30f3b4bef6-abogki440974771-4k` | 分发包 `[7.10]K80 Pro 3.0.303[571DE]` | 参考/回滚基线，非当前完整基线；本工作区未构建未刷写 |

## 受控 hybrid Image 基线（`6.6.77-4k-g8d05d8f2439f-dirty`）

- 路径：`build/kernel-baselines/controlled-hybrid-j2-20260831/`（`Image` 36,522,496 B / SHA-256 `f2d1045249e4049b8d974281b998fb0e3cfaed9343145ea2067ddcc6978ce5e6`；`vmlinux` 179,724,872 B；`System.map`；`Module.symvers`；`sign-file`；`generated.config`）
- 记录日期：2026-08-31 构建 / 2026-09-01 归档
- 源：ACK `deprecated/android15-6.6-2025-03` @`8d05d8f2439f6a6659b324db458b27fb2f53bb50` + MiCode `bsp-miro-v-oss` @`cbcc4fdcaee0f6001a1db89c998894a9ff752387` + `memrw`/`hwbp`/`ptrace` 三补丁
- 自述分类：`BUILD_CONTEXT.txt` → `classification=hybrid-reproducible-diagnostic-not-flashable`；`metadata/build-fingerprint.txt` → `flashable=false`
- **可得结论**：该 Image 级构建真实存在且产物齐全，可用于离线形态与配置对照。
- **不能推导**：未在设备上启动过；不是设备 `6.6.77-android15-8-maybe-dirty-4k` 的等价重建；其 `Module.symvers` 不得当作设备符号表使用；`release` 串虽为 `6.6.77-4k-g…-dirty`，但与 `diagnostic-recovery-androidclang-20260829/payload/Image`（同为 36,522,496 B、同 release 串）**哈希不同**（`f2d10452…` vs `53743930…`），引用必须写明是哪一个。

## stable boot 设备验证与范围边界

- 记录：`build/boot-images/candidates/boot-stable-susfs-v22-membridge-hwbp-foll-force-20260906.device-validation-20260908.md`（2026-09-08）
- 镜像：`…-20260906.img`，100,663,296 B，SHA-256 `9cf9bfb020e8c2a121676f99cfeeab205bfd44822649ec7173d4684ae562d6ae`（对设备 `boot_a` 备份仅做 4 字节 FOLL_FORCE 二进制补丁）
- **证据等级：E1（弱断言）**。该记录仅 15 行，来源自述为"user-confirmed physical-device test"，**无 boot_id、无 dmesg、无设备侧 `sha256sum`、无闪写记录**；其同级 `.manifest.json` 仍写 `built_not_flashed` / `flashed=false`。
- **不能推导**：不能据该记录主张"本项目 flash 了该产物"；也不能排除被测对象是设备既有的稳定 boot（manifest 的 `source_sha256` 等于保留的 stock `boot_a`）。
- 全项目**唯一**具备完整设备证据链的冷启动记录属于触控模块交付（`deliverables/RC2C-COLD-BOOT-v2/evidence/RC2C_V2_POSTBOOT_20260914.json`，`boot_id 18be3071-6d25-440b-9d75-d3649ef03985`），**不覆盖任何内核 Image**。

## Loader/ABI 机制

设备配置 `metadata/device-boot-6.6.77.config` 启用 `CONFIG_MODVERSIONS=y`。在保留的内核模块 loader 实现中，`kernel/module/version.c` 的 `same_magic()` 会在模块带 CRC 时跳过 vermagic 第一个空格前的 kernel-version token，并比较后续 ABI flags；因此 6.6.57 与 6.6.77 的 release token 差异本身不是 ABI blocker。RC2B candidate 的 `__versions` 条目存在，候选与目标稳定内核的受检导出符号 CRC mismatch 为零。该机制说明静态版本串差异为何不是直接拒载结论；真正的接受结果由下述设备运行证据确认。

## 决定性证据

1. `deliverables/RC2B-LAB-TEST-v1/evidence/module-compatibility.json`
   - candidate 与 stock/package module 的 vermagic、名称、依赖匹配；
   - `stable_abi_crc_mismatches_zero: true`；
   - candidate SHA-256：`668944aa7cfc5588337df35b991843eaaffddc24c8d36cbf64b9e6f68f3c450a`；
   - 该文件同时保留“exact stable source tree/Module.symvers unavailable”的重建边界。
2. `deliverables/RC2B-LAB-TEST-v1/evidence/stable-abi.json`
   - stable ELF 与 boot bytes 匹配；
   - checked provider CRC 均匹配，`crc_mismatches` 为空；
   - layout 与 CFI callback typeword 检查通过。
3. `deliverables/RC2C-COLD-BOOT-v2/evidence/RC2C_V2_POSTBOOT_20260914.json`
   - device kernel 为 `6.6.77-android15-8-maybe-dirty-4k`；
   - 上述 candidate SHA 已位于 `/vendor_dlkm/lib/modules/focaltech_touch.ko` 并以 `focaltech_touch ... Live` 加载；
   - 未记录 fatal dmesg match。
4. `deliverables/RC2C-COLD-BOOT-v2/evidence/RC2C_HOT_RUNTIME_ACCEPTANCE.json`
   - `HOT_RUNTIME_ACCEPTED`；
   - 9,189 frames、0 violations、0 `syn_dropped`；
   - physical/synthetic mixed input 共存运行并在结束时恢复空 slot/`BTN_TOUCH=0`。

## 不得作出的推论

- 不得把 6.6.30 Makefile/诊断 release 写成设备的 6.6.77 exact source build。
- 不得用 6.6.30 的源码行号、结构体布局或编译结果直接推导 6.6.77 machine code/ABI。
- 不得只靠 vermagic 文本不同就判断 FocalTech candidate 必然拒载。
- 不得把已完成的 FocalTech module runtime acceptance 扩展成“整个 6.6.77 kernel 已可由现有 public tree 完整复现”。
- **不得**把本项目 stand-in 表述为“只有 6.6.30 构建产物”：Image 级构建产物 `6.6.77-4k-g8d05d8f2439f-dirty` 真实存在（见上文“受控 hybrid Image 基线”）。
- **不得**把该 `6.6.77-4k-g8d05d8f2439f-dirty` Image 当作设备 `6.6.77-android15-8-maybe-dirty-4k` 的等价重建或可刷写镜像（自述 `not-flashable`）。
- **不得**声称任何内核 Image 在本项目内完成过设备冷启动或设备验收；唯一冷启动记录属触控模块交付。
- **不得**把 `touch_btn_guard` 并入 FocalTech 的 6.6.57 vermagic 谱系（其 vermagic 为 `6.6.77-4k-g8d05d8f2439f-dirty`）。
- **不得**把 9,189 帧热加载验收表述为“RC2C v2 冷启动后验收”（该文件自身 `cold_boot_acceptance=NOT_RUN`）。
- **不得**仅凭 `build/boot-images/candidates/…device-validation-20260908.md` 主张“本项目 flash 了稳定 boot 镜像”（该记录为 15 行弱断言，且同级 manifest 记为 `built_not_flashed`）。

## 工作区证据优先级

0. **项目主记录（入口与裁决）**：`docs/PROJECT_RECORD_CONSOLIDATED_20260918.md`。本文件与其冲突时，以主记录第 8 节的冲突裁决为准。
1. **当前设备运行结论**：`deliverables/RC2C-COLD-BOOT-v2/`。
2. **离线模块 ABI/接口结论**：`deliverables/RC2B-LAB-TEST-v1/`。
3. **源码 stand-in 与 HWBP 设计约束**：`source-rebuild/miro-kernel-extracted-noaux/`、`docs/hwbp-*.md`。
4. **历史审计输入或备份**：`reports/**/inputs/`、`reports/**/snapshot/`、`reports/**/plan-revision/originals/`、`source-rebuild/**/reports/*-backup-*`、`.work` 文件；它们只能作为历史证据，不能覆盖前三级的当前结论。
