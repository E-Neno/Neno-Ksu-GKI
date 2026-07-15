# 过时文档：K80 Pro Root 与内核构建：从零到精通

> 状态：此文档仅保留历史参考，里面关于 SUSFS/VFS 导致 WiFi/蓝牙/数据失效的判断已经被后续实测推翻。当前权威文档请看：
>
> `D:\Neno-Ksu-GKI\docs\K80P-内核开发手册.md`
>
> 已确认的新结论：WiFi/蓝牙失效的直接原因是 vendor `cfg80211.ko` 需要 `rfkill_*` 符号，而内核配置为 `CONFIG_RFKILL=m` 且 vendor 没有 `rfkill.ko`。当前稳定修复是 `CONFIG_RFKILL=y`，并把 `net/rfkill/rfkill.ko` 从 `common/modules.bzl` 的模块输出清单移除。

> 写给两周前啥也不会的自己，也写给每一个想折腾 K80 Pro 内核的人。

---

## 第一章：为什么要折腾

2026年6月，我拿到了一台 Redmi K80 Pro。

配置很顶：骁龙8 Elite、16GB内存、2K屏幕。但是——

手机厂商给你的一切，都是有条件的。预装的App删不掉，系统的广告关不尽，想装个修改版的应用？抱歉，SafetyNet 检测不过。

**Root，就是拿回属于你的控制权。**

Root 之后能干什么：
- 卸载任何不想用的系统应用
- 修改系统底层参数（触控采样率、CPU调度、内存管理）
- 使用需要Root权限的应用（备份、防火墙、广告拦截）
- 安装Xposed/LSPosed模块，深度定制系统
- 隐藏Root痕迹，通过银行App和游戏的检测

**代价？** 失去保修（可以恢复），变砖风险（有救砖工具），以及——你会忍不住天天折腾。

---

## 第二章：准备工作

### 2.1 你需要什么

| 必需 | 说明 |
|------|------|
| K80 Pro | 已解锁BL（解锁教程见附录） |
| Windows电脑 | 用于编译和刷机 |
| USB数据线 | 原装或质量好的 |
| 耐心 | 第一次搞可能要花一整天 |

| 工具 | 用途 | 下载 |
|------|------|------|
| platform-tools | adb/fastboot命令 | [Google官方](https://developer.android.com/tools/releases/platform-tools) |
| 9008驱动 | 高通紧急下载模式驱动 | 随机附带或网上搜 |
| 踢9008工具 | 让手机进入9008模式 | 淘宝/闲鱼几块钱 |
| SukiSU Manager | Root管理器 | [GitHub](https://github.com/ShirkNeko/SukiSU-Ultra) |

### 2.2 关键概念

**BL锁（Bootloader）**
手机的"门卫"。锁着的时候，你只能用官方系统。解锁后，你可以刷入任何自定义系统/内核。

**GKI（Generic Kernel Image）**
谷歌搞的"通用内核镜像"。以前安卓手机的内核是厂商定制的，改一个字节都可能变砖。GKI让内核标准化了——只要版本对得上，第三方内核可以直接刷。

**KernelSU / SukiSU**
在内核层面实现Root的方式。比Magisk更底层，隐藏能力更强。SukiSU是KernelSU的一个增强版本。

**SUSFS（Systemless Undercover System FS）**
一套内核补丁，让Root痕迹从文件系统层面消失。银行App、游戏反作弊都检测不到。

---

## 第三章：获取Root

### 3.1 解锁BL

K80 Pro 解锁BL有两种方式：

**方式一：官方申请（7天等待）**
1. 设置 → 我的设备 → 全部参数 → 连续点击MIUI版本7次 → 开启开发者选项
2. 设置 → 更多设置 → 开发者选项 → 设备解锁状态 → 绑定账号
3. 等7天
4. 用小米解锁工具解锁

**方式二：9008强解（即时）**
1. 手机关机
2. 用"踢9008工具"让手机进入9008模式（高通紧急下载模式）
3. 连接电脑，运行解锁工具
4. 完成

> ⚠️ 解锁BL会清除手机所有数据！先备份！

### 3.2 刷入SukiSU Root

SukiSU 提供两种模式：

**模块模式（简单，兼容性好）**
1. 下载SukiSU Manager APK，安装
2. 在Manager里下载对应内核版本的模块
3. 通过Magisk/KernelSU刷入

**GKI模式（底层，更干净）**
1. 下载SukiSU提供的GKI内核镜像
2. 通过fastboot刷入boot分区
3. 安装SukiSU Manager管理权限

我们用的是GKI模式。

```bash
# 进入fastboot模式
adb reboot bootloader

# 刷入SukiSU GKI内核
fastboot flash boot sukisu-gki-boot.img

# 重启
fastboot reboot
```

重启后安装SukiSU Manager，授予Root权限。

---

## 第四章：内核编译环境

### 4.1 为什么要自己编译

SukiSU官方提供的GKI内核是通用的。但我们要集成SUSFS（文件系统隐藏），就需要自己编译内核。

### 4.2 环境搭建

**电脑配置**
- 华硕 ROG G713PV
- R9-7845HX / RTX 4060 / 32GB DDR5
- Windows 11 26H2
- WSL Ubuntu-D

**WSL内存问题**
编译内核是内存大户。WSL默认会吃掉所有可用内存。

解决方案：限制WSL内存
```ini
# C:\Users\你的用户名\.wslconfig
[wsl2]
memory=4GB
processors=8
swap=2GB
```

**获取源码**
```bash
# 在WSL中
git clone <内核源码仓库>
cd android15-6.6-2025-03-workspace
```

### 4.3 编译命令

```bash
python3 build/kernel/kleaf/bazel.py . run \
  --config=local \
  //common:kernel_aarch64_dist \
  -- --dist_dir=dist
```

第一次编译约10-15分钟，有缓存后约6分钟。

编译产物在 `dist/boot.img`。

---

## 第五章：SUSFS集成

### 5.1 SUSFS是什么

SUSFS（Systemless Undercover System FS）是一套内核补丁，通过修改VFS（虚拟文件系统）层的钩子，实现：

- 隐藏指定路径（让Root相关文件对普通应用不可见）
- 伪装文件属性（大小、时间戳、权限）
- 隐藏挂载点（让/system的修改不被检测到）
- 伪装内核版本信息

### 5.2 踩过的坑

我们尝试了直接把SUSFS补丁应用到小米官方内核源码上，结果——**WiFi、蓝牙、数据全部失效**。

排查过程：
1. 禁用SUSFS → WiFi还是挂 → 不是SUSFS的问题
2. 注释KSU策略应用 → WiFi还是挂 → 不是KSU策略的问题
3. 完全禁用KSU → WiFi还是挂 → 问题在内核源码修改本身
4. 还原所有SUSFS补丁 → WiFi恢复正常

**根本原因**：SUSFS补丁修改了24个VFS核心文件。虽然代码都在 `#ifdef CONFIG_KSU_SUSFS` 保护下，但编译环境或补丁应用方式可能引入了非预期的修改。

### 5.3 正确的集成方式

使用SukiSU官方的集成方案：

**仓库**：[ShirkNeko/GKI_KernelSU_SUSFS](https://github.com/ShirkNeko/GKI_KernelSU_SUSFS)

这个仓库已经把SukiSU + SUSFS集成到了GKI内核中，并且：
- 所有修改都在 `#ifdef CONFIG_KSU_SUSFS` 保护下
- 提供GitHub Actions自动编译
- 支持多种内核版本

**构建方式**：
1. Fork仓库
2. 添加你的内核版本到构建矩阵
3. 通过GitHub Actions编译（免费，不吃本地内存）
4. 下载boot.img刷入

---

## 第六章：刷机与测试

### 6.1 刷入自编译内核

```bash
# 备份当前boot分区
adb shell su -c "dd if=/dev/block/by-name/boot of=/sdcard/boot-backup.img"
adb pull /sdcard/boot-backup.img .

# 刷入新内核
adb reboot bootloader
fastboot flash boot dist/boot.img
fastboot reboot
```

### 6.2 验证

```bash
# 检查内核版本
adb shell uname -a

# 检查Root
adb shell su -c "id"
# 应该返回 uid=0(root)

# 检查WiFi
# 重启后手动连接WiFi，确认能上网

# 检查SUSFS
adb shell su -c "cat /proc/version"
# 版本号不应包含 "maybe-dirty"
```

### 6.3 变砖急救

如果刷入后无法开机：

```bash
# 进入fastboot
# 关机后 长按 电源+音量下

# 恢复原版boot
fastboot flash boot backup/boot_gki.img
fastboot reboot
```

如果fastboot也进不去，用9008模式救砖。

---

## 附录

### A. 常用命令速查

| 命令 | 用途 |
|------|------|
| `adb devices` | 检查设备连接 |
| `adb reboot bootloader` | 进入fastboot |
| `adb reboot edl` | 进入9008模式 |
| `fastboot flash boot xxx.img` | 刷入boot分区 |
| `fastboot reboot` | 重启 |
| `adb shell su -c "id"` | 检查Root |
| `adb shell uname -a` | 查看内核版本 |

### B. 参考资源

| 项目 | 链接 |
|------|------|
| SukiSU | https://github.com/ShirkNeko/SukiSU-Ultra |
| SUSFS | https://github.com/ShirkNeko/susfs4ksu |
| GKI构建系统 | https://github.com/ShirkNeko/GKI_KernelSU_SUSFS |
| 项目仓库 | https://github.com/E-Neno/Neno-Ksu-GKI |
| 完整文档 | D:\Neno-phone-root-doc\ |

### C. 时间线

| 日期 | 事件 |
|------|------|
| 2026-06-22 | 开始折腾，第一次尝试Root |
| 2026-06-23 | 解锁BL成功，刷入SukiSU |
| 2026-06-24 | 搭建内核编译环境 |
| 2026-06-25 | 第一次编译内核成功 |
| 2026-06-26 | 尝试集成SUSFS，WiFi失效 |
| 2026-06-27 | 反复排查，尝试多种方案 |
| 2026-06-28 | 发现SUSFS补丁是根因，还原后恢复正常 |
| 2026-06-29 | 使用SukiSU官方集成方案，GitHub Actions编译中 |
