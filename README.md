# Neno K80 Pro GKI 内核构建项目

## 文档
完整文档见 → [D:\Neno-phone-root-doc](../Neno-phone-root-doc/)

## 设备
| 项 | 值 |
|----|-----|
| 设备 | Redmi K80 Pro (miro) |
| SoC | Snapdragon 8 Elite (SM8750) |
| 系统 | HyperOS 3.0 (Android 16) |
| GKI 内核 | 6.6.77-android15-8 |
| Root | SukiSU (GKI) |

## 目录结构

```
D:\Neno-Ksu-GKI\
├── src/                    # 内核源码（WSL 内，此目录为符号链接或说明）
├── build/
│   ├── boot-images/        # 编译产物 boot.img
│   └── logs/               # 编译日志
├── patches/                # SUSFS / SukiSU 补丁
├── docs/                   # 补充文档（主体在 D:\Neno-phone-root-doc\）
├── tools/                  # adb/fastboot/9008 驱动
├── rom/                    # ROM 包
├── backup/                 # 原版 boot / 引导文件
└── README.md
```

## 构建方式

### GitHub Actions（云端编译，不吃本地内存）
- Fork: https://github.com/E-Neno/GKI_KernelSU_SUSFS
- 补丁源: https://github.com/ShirkNeko/susfs4ksu (gki-android15-6.6)
- 触发: Actions → Kernel Build → Run workflow → android15/6.6/77

### 本地 WSL（有缓存时 ~6 分钟）
```bash
wsl -d Ubuntu-D
cd ~/code/miro-sukisu/android15-6.6-2025-03-workspace
python3 build/kernel/kleaf/bazel.py . run --config=local //common:kernel_aarch64_dist -- --dist_dir=dist
```

## 刷机
```bash
adb reboot bootloader
fastboot flash boot build/boot-images/xxx.img
fastboot reboot
```

## 关键链接
| 项目 | 地址 |
|------|------|
| 完整文档 | D:\Neno-phone-root-doc\ |
| GitHub fork | https://github.com/E-Neno/GKI_KernelSU_SUSFS |
| SUSFS 补丁 | https://github.com/ShirkNeko/susfs4ksu |
| SukiSU | https://github.com/ShirkNeko/SukiSU-Ultra |
| GKI 构建系统 | https://github.com/ShirkNeko/GKI_KernelSU_SUSFS |
