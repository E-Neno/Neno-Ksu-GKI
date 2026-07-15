# Neno K80 Pro GKI 内核项目

这是 Redmi K80 Pro（`miro` / SM8750）的 GKI 内核开发项目，用来保存稳定 boot、候选 boot、构建日志、补丁记录和后续驱动/性能优化文档。

更新时间：2026-07-16

## 当前状态

### 内核基线

仓库中最后一份有证据的真机验证是 2026-07-14 的 stage9 clean 开发基线：

```text
D:\Neno-Ksu-GKI\build\boot-images\candidates\boot-sukisu-gki-susfs-stage9-clean-ksu88-memrw-batch-20260714.img
```

SHA-256：

```text
A12F554BBD7FA83596E801CC99F435C4C334016A0574FE998A2AE6AA8B4771B4
```

对应 postflash（刷机后）日志为
`build\logs\postflash-susfs-stage9-clean-memrw-batch-20260714-011213.txt`。日志确认
内核 `6.6.77-android15-8`、SukiSU `4.1.3-23-g88d619ed`、完整 SUSFS 配置、
`CONFIG_MEM_RW=y`、128 项批量读取、WiFi 和蜂窝 NR。这个镜像是后续补丁开发
基线，不含 session gate（会话授权门），底层写 ioctl 仍存在。

2026-07-15 的 ADB 只读盘点确认手机当前报告
`6.6.77-android15-8-maybe-dirty-4k`、Android 16/API 36、SELinux `Enforcing`
和 USB=`adb`。这些字段与开发基线同属 6.6.77 系列，但不能唯一证明当前运行的
就是上面的 boot 文件；本轮没有读取/比对 boot 分区哈希。

保留的最小稳定回滚版：

```text
D:\Neno-Ksu-GKI\build\boot-images\current\boot-sukisu-gki-susfs-minimal-rfkill-ksu40819.img
```

session-gate 候选已经生成不可刷的 native Kbuild diagnostic Image
（原生内核诊断镜像），但正式 Kleaf/Bazel、KMI/ABI、modules、boot/AVB 和真机
启动验证仍未完成。详见 [MemBridge TLS proxy](tools/membridge/tlsproxy/README.md)。

### MemBridge 状态

- 旧 daemon 的回环、Unix socket、mTLS 和只读协议链路已有历史实测。
- NCM hardening（加固）源码已补齐，但最新 Go proxy 改动尚未重新编译；没有切换
  USB，也未确认实际接口名。现有 `/data/adb` Unix socket 路径还有祖先目录遍历
  缺口，因此 NCM 脚本当前明确阻塞。
- v2 worker/gateway 和测试程序已通过 Android NDK r27b/API 35 dynamic PIE
  （动态位置无关可执行文件）编译；Android common/process tests 均通过，测试文件
  已从设备移除。生产路径已固定为 vendor/data/vendor/dev/socket，并提供 AID、Soong、
  init、ueventd 和 SELinux 集成输入；这些输入尚未在 Android tree 编译或部署，也未
  接入 TLS/NCM。
- 正式 USB 方案仍缺目标 ROM 的 policy/neverallow 编译、真实域切换、proxy 域、
  可刷 session-gate 内核和 NCM 实机验证。

入口文档：[MemBridge](tools/membridge/README.md)、
[TLS/NCM](tools/membridge/tlsproxy/README.md)、
[v2 进程隔离](tools/membridge/v2/README.md)。

## 历史 SUSFS 阶段

stage0-stage7 是 2026-06-30 至 2026-07-01 的分阶段验证过程，已经被后续
stage9 clean 基线取代，不再代表当前手机状态。历史配置、测试方法和回滚说明仍
保留在 [K80P 内核开发手册](docs/K80P-内核开发手册.md)；2026-07-01 的性能数据
是独立快照，见 [K80P 性能优化记录](docs/K80P-性能优化记录.md)。

## 重要文档

- [K80P 内核开发手册](docs/K80P-内核开发手册.md)
- [K80P 性能优化记录](docs/K80P-性能优化记录.md)
- [MemBridge 接入层](tools/membridge/README.md)
- [MemBridge v2 进程隔离](tools/membridge/v2/README.md)
- [MemBridge Android 系统集成输入](tools/membridge/android/system/README.md)
- 当前工作交接：[docs/work-progress.md](docs/work-progress.md)
- 关键 SHA256 清单（不覆盖全部历史镜像）：`build\boot-images\SHA256SUMS.txt`
- 过时文档归档：`docs\archive\obsolete\`

## 目录结构

```text
D:\Neno-Ksu-GKI\
├── README.md
├── docs\
│   ├── K80P-内核开发手册.md
│   ├── K80P-性能优化记录.md
│   ├── work-progress.md
│   └── archive\obsolete\        # 过时文档，只留历史参考
├── build\
│   ├── boot-images\
│   │   ├── current\             # 最小稳定回滚 boot
│   │   ├── candidates\          # 候选与已验证开发基线
│   │   ├── fallback\            # 原始/无 SUSFS 可回退 boot
│   │   └── obsolete\            # 失败/过时 boot
│   ├── logs\                    # logcat / dmesg / 构建记录
│   └── packages\                # 构建压缩包/下载包
├── patches\                     # 补丁/配置片段
├── src\                         # 外部源码或 fork 入口
├── tools\                       # 工具；MemBridge 位于 tools\membridge
├── rom\                         # ROM / 线刷包
└── backup\                      # 救砖/备份文件
```

## 常用命令

刷候选版前必须确认机型：

```powershell
D:\K80P\tools\platform-tools\adb.exe reboot bootloader
D:\K80P\tools\platform-tools\fastboot.exe getvar product
```

必须看到：

```text
product: miro
```

刷入最后验证的 stage9 clean 开发基线：

```powershell
D:\K80P\tools\platform-tools\fastboot.exe flash boot D:\Neno-Ksu-GKI\build\boot-images\candidates\boot-sukisu-gki-susfs-stage9-clean-ksu88-memrw-batch-20260714.img
D:\K80P\tools\platform-tools\fastboot.exe reboot
```

回滚稳定版：

```powershell
D:\K80P\tools\platform-tools\fastboot.exe flash boot D:\Neno-Ksu-GKI\build\boot-images\current\boot-sukisu-gki-susfs-minimal-rfkill-ksu40819.img
D:\K80P\tools\platform-tools\fastboot.exe reboot
```

历史 stage7 本地编译示例（不等同于 stage9 或 session-gate 正式构建）：

```bash
wsl -d Ubuntu-D
cd /home/hxie7/code/miro-sukisu/android15-6.6-2025-03-workspace
tools/bazel build //common:kernel_aarch64_dist \
  --defconfig_fragment=//common:susfs_stage7_full_hide_symbols_debug_defconfig \
  --jobs=2
```

编译完成后释放 WSL 内存：

```powershell
wsl -d Ubuntu-D -- bash -lc "cd /home/hxie7/code/miro-sukisu/android15-6.6-2025-03-workspace && tools/bazel shutdown || true && sync"
wsl --terminate Ubuntu-D
```

## 当前原则

1. 稳定版 boot 永远不覆盖。
2. 新功能必须单独命名 boot 文件。
3. 一次只推进一个阶段。
4. 先稳定，再性能优化。
5. 出问题先看第一个 kernel error（内核错误），不要乱修。
