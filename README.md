# Neno K80 Pro GKI 内核构建项目

## 文档
📖 [从零开始的K80Pro内核折腾之旅](docs/从零开始的K80Pro内核折腾之旅.md) — 写给两周前啥也不会的自己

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
├── README.md
├── docs/
│   └── 从零开始的K80Pro内核折腾之旅.md
├── src/
│   └── GKI_KernelSU_SUSFS/    # GitHub fork（不追踪，单独 git）
├── build/
│   ├── boot-images/           # 编译产物（不追踪大文件）
│   └── logs/
├── patches/
├── tools/                     # adb/fastboot（不追踪）
├── rom/                       # ROM 包（不追踪）
└── backup/
```

## 构建

### GitHub Actions（推荐）
Fork: https://github.com/E-Neno/GKI_KernelSU_SUSFS
Actions → Kernel Build → Run → android15/6.6/77

### 本地 WSL
```bash
cd ~/code/miro-sukisu/android15-6.6-2025-03-workspace
python3 build/kernel/kleaf/bazel.py . run --config=local //common:kernel_aarch64_dist -- --dist_dir=dist
```

## 刷机
```bash
adb reboot bootloader
fastboot flash boot build/boot-images/xxx.img
fastboot reboot
```

## 链接
| 项目 | 地址 |
|------|------|
| GitHub fork | https://github.com/E-Neno/GKI_KernelSU_SUSFS |
| SUSFS 补丁 | https://github.com/ShirkNeko/susfs4ksu |
| SukiSU | https://github.com/ShirkNeko/SukiSU-Ultra |
| GKI 构建系统 | https://github.com/ShirkNeko/GKI_KernelSU_SUSFS |
