# Pre-Flash Baseline Kernel Identity — Redmi K80 Pro (`miro`)

- 文档日期：2026-09-21
- 触发问题：设备当前跑的是 R0 physical pagewalk 内核，刷之前的内核基线未记录
- 结论等级：**E2（设备侧只读回读哈希 + 保留 boot 镜像 + 内核内嵌 IKCONFIG 三方一致）**
- 操作边界：本文件由只读离线取证生成；未连接设备、未刷写、未重启、未安装、未改动 Gateway/Feed/Overlay

---

## 1. 结论（一句话）

刷入 pagewalk 内核之前，设备 `boot_a` 上的基线内核是 **本项目自建的 GKI `deprecated/android15-6.6-2025-03` 树在 clang r510928 下的镜像，release `6.6.77-android15-8-maybe-dirty-4k`，含 KernelSU + SUSFS v2.2 + 旧 HWBP + 专用 `mem_rw`，并带 4 字节 FOLL_FORCE 内联补丁**；对应制品是 `boot-stable-susfs-v22-membridge-hwbp-foll-force-20260906.img`。

它**不是**原厂 stock，也**不是**外部 ROM 包内核。

---

## 2. 基线内核身份（可核对字段）

### 2.1 内核 banner

```text
Linux version 6.6.77-android15-8-maybe-dirty-4k (kleaf@build-host)
  (Android (11368308, +pgo, +bolt, +lto, +mlgo, based on r510928) clang version 18.0.0
   (https://android.googlesource.com/toolchain/llvm-project 477610d4d0d988e69dbc3fae4fe86bff3f07f2b5),
   LLD 18.0.0) #1 SMP PREEMPT Thu Jan  1 00:00:00 UTC 1970
```

- `kleaf@build-host` = Kleaf/GKI 构建身份；`Thu Jan 1 00:00:00 UTC 1970` = GKI 可复现构建的固定时间戳，非异常值。
- 模块 vermagic：`6.6.77-android15-8-maybe-dirty-4k SMP preempt mod_unload modversions aarch64`

### 2.2 内嵌 IKCONFIG（`extract-ikconfig` 等价抽取）

```text
CONFIG_LOCALVERSION="-4k"
CONFIG_LOCALVERSION_AUTO=y
CONFIG_ANDROID_HWBP=y
CONFIG_MEM_RW=y
CONFIG_KSU_SUSFS=y
CONFIG_KSU_SU_COMPAT_DEFAULT_OFF=y
CONFIG_MODVERSIONS=y
CONFIG_MODULES=y
```

IKCONFIG 文本 SHA-256：

```text
1b72d25269a38e68e30bd2f2a0541fb05da1c152fbe9327c5c8f8755164f0940
```

该值与设备 boot IKCONFIG 抽取正本 `D:\Neno-Ksu-GKI\source-rebuild\device-boot-6.6.77.config` 完全一致 → 基线内核就是用设备自身 boot config 构建的。

SUSFS 有效启用项 10 条（与当前 pagewalk boot 逐条相同）：

```text
CONFIG_KSU_SUSFS=y
CONFIG_KSU_SUSFS_SUS_PATH=y
CONFIG_KSU_SUSFS_SUS_MOUNT=y
CONFIG_KSU_SUSFS_SUS_KSTAT=y
CONFIG_KSU_SUSFS_SPOOF_UNAME=y
CONFIG_KSU_SUSFS_ENABLE_LOG=y
CONFIG_KSU_SUSFS_HIDE_KSU_SUSFS_SYMBOLS=y
CONFIG_KSU_SUSFS_SPOOF_CMDLINE_OR_BOOTCONFIG=y
CONFIG_KSU_SUSFS_OPEN_REDIRECT=y
CONFIG_KSU_SUSFS_SUS_MAP=y
```

### 2.3 组件版本（内核内字符串实测）

| 组件 | 基线内核 | 当前 pagewalk 内核 |
|---|---|---|
| SUSFS | `v4.1.3-23-g88d619ed@main` | `v4.2.0-93b56005@HEAD` |
| 旧 HWBP | 存在（`drivers/misc/hwbp/hwbp.c`，133 条字符串） | **移除**（0 条） |
| 专用 `mem_rw` | 存在（`/dev/mem_rw`，`drivers/mem_rw`） | **移除** |
| pagewalk | 不存在 | `drivers/misc/pagewalk`（42 条字符串） |

### 2.4 制品哈希

| 项 | 值 |
|---|---|
| boot 镜像 | `D:\Neno-Ksu-GKI\build\boot-images\candidates\boot-stable-susfs-v22-membridge-hwbp-foll-force-20260906.img` |
| boot SHA-256 | `9cf9bfb020e8c2a121676f99cfeeab205bfd44822649ec7173d4684ae562d6ae` |
| boot 大小 | 100,663,296 B |
| boot header | Android boot v4，`header_size=1584`，`kernel_size=36588032`，`ramdisk_size=0` |
| kernel payload SHA-256 | `bcaf9a23f816dca796f3cdd07db821ca75559c6c23b969af58157625324229fc` |
| kernel payload 偏移 | `0x1000` |

基线内核的**未打补丁**来源与前身：

| 变体 | boot SHA-256 | kernel SHA-256 | 状态 |
|---|---|---|---|
| S1 设备 `boot_a` 原始备份（2026-09-06 03:58） | `f8ff4af56d4a9331eb8cf92fa897b6ecbbd8974076d9c23fa87094f3e3430f42` | `b32168bdb20d5958eeba367005998e946bce3c8cb3a7d0968dbefbbdc6551637` | 已保留双份（见 §6） |
| S2 稳定 v2.2 boot（2026-09-06 23:59 构建） | `9cf9bfb020e8c2a121676f99cfeeab205bfd44822649ec7173d4684ae562d6ae` | `bcaf9a23f816dca796f3cdd07db821ca75559c6c23b969af58157625324229fc` | S1 + 4 字节 FOLL_FORCE |
| S3 = S2，即**实际刷入设备的基线** | 同上 | 同上 | 设备侧只读回读一致（见 §3） |

S2/S3 相对 S1 只差 4 字节：

```text
kernel offset 0x97137c   (boot offset 0x97237c)
original : e4 03 1f 2a   mov w4, wzr
patched  : 04 01 80 52   mov w4, #0x8   (FOLL_FORCE)
function : hwbp_v2_mem_batch_read   @ 0xffffffc08097137c
```

---

## 3. 设备侧绑定证据（为什么确定刷的就是 S3）

2026-09-08 `FOLL_FORCE` 运行验收的设备侧只读回读（`run-20260908-204919-f02ffa/post-status.json`）：

```text
9cf9bfb020e8c2a121676f99cfeeab205bfd44822649ec7173d4684ae562d6ae  /dev/block/by-name/boot_a
c037b39d-5d54-4817-9fa3-8efe4f57c4d5                  <-- boot_id
usb=adb selinux=Enforcing
vendor.membridge_worker=running
crw------- 1 root root ... /dev/mem_rw
```

同批 README 记录：

```text
Boot ID : c037b39d-5d54-4817-9fa3-8efe4f57c4d5
Kernel  : 6.6.77-android15-8-maybe-dirty-4k
Slot    : _a
boot_a SHA256 : 9cf9bfb0...2d6ae  (= FOLL_FORCE 候选镜像哈希)
```

三重绑定：**设备 `boot_a` 分区回读哈希 = S2 镜像哈希**，且该 boot 上 FOLL_FORCE 读路径真实生效（W-only / PROT_NONE 映射读通，无 `mprotect` 的 `process_vm_readv` 对照 EFAULT），`/dev/mem_rw` 存在。→ 刷 pagewalk 之前设备上跑的就是 S3。

---

## 4. 当前（pagewalk）boot 状态对照

```text
KernelRelease (uname -r, 设备实测) : 6.6.77-4k-g8d05d8f2439f-dirty
ProcVersion (设备实测)             : Linux version 6.6.77-4k-g8d05d8f2439f-dirty (root@neno-ROG)
                                     (Android clang based on r510928, version 18.0.0)
BootId                            : d564a7f0-a52b-425f-ab94-6188e3f47fc7
```

与构建产物逐字一致：

```text
<out>/pagewalk-full-r510928-j1-no-memory-gate-20260921/include/generated/utsrelease.h
  #define UTS_RELEASE "6.6.77-4k-g8d05d8f2439f-dirty"

.../include/generated/compile.h
  LINUX_COMPILE_BY   "root"
  LINUX_COMPILE_HOST "neno-ROG"
```

内核内嵌 banner 实测：`6.6.77-4k-g8d05d8f2439f-dirty (root@neno-ROG) ... #1 SMP PREEMPT Mon Sep 21 21:08:08 +08 2026`。

---

## 5. 记录纠错

### 5.1 `uname -r` 记录错误

`D:\Neno-Ksu-GKI\docs\KERNEL_BUILD_RECORD.md` §1 与 `AGENTS.md` 中的：

```text
uname -r: 6.6.77-android15-8-gca30f3b4bef6-abogki440974771-4k
```

**归属错误**。该项目记录自己已判定 `gca30f3b4bef6-abogki440974771-4k` 属于外部 ROM 包内核：

```text
docs\PROJECT_RECORD_CONSOLIDATED_20260918.md  §3 V5
  外部 ROM 包内核 | 6.6.77-android15-8-gca30f3b4bef6-abogki440974771-4k
  分发包 [7.10]K80 Pro 3.0.303[571DE]；has_mem_hwbp_ksu_susfs=false
  外部包参考/回滚基线，非当前完整基线，本工作区从未构建或刷写
```

证据：

- 外部包 boot SHA-256 `7fe011c9829fd1769d6166077f6bd6dcee90fa7d312008b1272948a0253c1a03`，与本工作区任何 boot 制品都不同；
- 设备实测 `uname -r`（2026-09-21 runtime E2E）为 `6.6.77-4k-g8d05d8f2439f-dirty`，`/proc/version` 为 `root@neno-ROG` 构建，两者一致指向本地 pagewalk 构建；
- 本工作区保留的两个真机 boot 镜像（S1 / S2）内嵌 release 均为 `6.6.77-android15-8-maybe-dirty-4k`，不含 `abogki` token。

### 5.2 pagewalk 打包 manifest 的 source kernel 哈希

`boot-pagewalk-full-r510928-j1-20260921.manifest.json` 中 `"source_kernel_sha256": "b32168bd..."` 是**原厂 stock 参考 boot 的** kernel 哈希，与该 manifest 自己声明的 `source_boot`（=`f8ff4af5...`，S1）**不匹配**。S1 的真实 kernel payload 哈希为 `b32168bdb20d5958eeba367005998e946bce3c8cb3a7d0968dbefbbdc6551637`；巧合在于二者同源（stock 内容被用作 S1 的来源基线），但字段语义仍需按上表引用。

---

## 6. 回滚材料（两份都在）

| 用途 | 路径 | SHA-256 | 大小 |
|---|---|---|---|
| 回到刷前基线（**推荐**，含 FOLL_FORCE） | `D:\Neno-Ksu-GKI\build\boot-images\candidates\boot-stable-susfs-v22-membridge-hwbp-foll-force-20260906.img` | `9cf9bfb0…2d6ae` | 100,663,296 B |
| 回到基线前身（无 FOLL_FORCE） | `D:\Neno-Ksu-GKI\build\boot-images\device-backups\boot-device-current-boot_a-20260906-035856.img`<br>`D:\Neno-Ksu-GKI\recovery_touch_20260829\live_partitions\boot_a.img` | `f8ff4af5…30f42` | 100,663,296 B |
| 原厂 stock 参考（**从未在本工作区刷写**） | `D:\Neno-Ksu-GKI\source-rebuild\package-7.10-3.0.303-571DE\` 目录分析 | boot `7fe011c9…c1a03` | — |

其余同批真机分区备份（2026-08-29 采集，供对照）：

```text
D:\Neno-Ksu-GKI\recovery_touch_20260829\live_partitions\
  boot_a.img          100663296   f8ff4af56d4a9331eb8cf92fa897b6ecbbd8974076d9c23fa87094f3e3430f42
  init_boot_a.img       8388608   2eb8e136290d9ff643fd4aef2af2160f04f777e78f497300565fabf84e7eff42
  vendor_boot_a.img   100663296   dd4b3d559cd6d53ddc76d5c184cded19422e7062ace51b90240ef409a6f3ef0a
  dtbo_a.img           25165824
  vbmeta_a.img           131072
  vbmeta_system_a.img    131072
  vendor_dlkm_live_dm7.img 87883776
  super_a_current.img 11811160064
```

---

## 7. 为什么基线身份重要（spoof 通道警告）

基线配置 `CONFIG_KSU_SUSFS_SPOOF_UNAME=y`。SUSFS 的 uname spoof 会把已启动进程的 `uname(2)` 应答伪装成**另一个**内核字符串，而 `/proc/version` banner 不受影响。这正是"`uname -r` 与 `/proc/version` 长期不一致"的机制级解释，也意味着：

- 任何依赖 `uname -r` 判断"当前跑的是哪个内核"的结论都可能被 spoof 掩盖，不能作为独立证据；
- 判定内核身份应使用 `/proc/version`、`boot_id`、`/dev/block/by-name/<slot>` 回读哈希、以及内核内嵌 banner/IKCONFIG 这类不会被 spoof 的通道；
- 基线内核与当前 pagewalk 内核**都启用**了同一组 10 条 SUSFS 配置，因此"基线/当前"的差异必须靠 banner、vermagic、IKCONFIG 与组件字符串区分，不能靠 SUSFS 配置行区分。

---

## 8. 附：本次取证工具（只读）

```text
D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\identify-baseline-kernel-20260921.py
D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\identify-baseline-uname-20260921.py
D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\diff-baseline-vs-pagewalk-kernel.ps1
D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\compare-kernel-abi-identity.ps1
D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\extract-ikconfig-identity.ps1
D:\Neno-Ksu-GKI\tools\mcp-read-probe.mjs
```

证据输出目录：

```text
D:\Neno-Ksu-GKI\findings\pagewalk-only-audit-20260920\baseline-identity-20260921\
  kernel-identity-diff-20260921.txt
  strings-baseline-boot_a-20260906.txt
  strings-pagewalk-20260921.txt
```

以上脚本只读；不写入 `build/`、不触碰设备、不改变任何 Gateway/Feed/Overlay 状态。

---

## 9. 未闭合项

- 基线内核的完整 source-to-Image 字节级重建仍未闭合：`/proc/version` 显示 `kleaf@build-host`（Kleaf 线），而工作区保留的 `Module.symvers`/generated headers 分属 make 线与 Kleaf 线，不得混用；
- S1 与"原厂 stock"的内容关系已由 `source_kernel_sha256` 字段与 manifest 描述记录为同源，但该字段语义未在任何当前正本中明确定义，引用时需按 §2.4 表逐项核对；
- boot 侧 GRUB 式 A/B 槽位：设备当前 `ro.boot.slot_suffix=_a`，基线与 pagewalk 均作用于 `_a`；未验证 `boot_b` 内容。
