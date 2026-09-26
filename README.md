# Neno K80 Pro GKI 内核研究工作区

本仓库保存 Redmi K80 Pro（miro）的研究文档、补丁及主机端工具。
完整内核依赖树、设备备份、构建产物、原始运行证据和本机配置留在本地，不随 Git 提交。

## 文档入口

- [工作区布局、版本控制边界与离线测试](docs/WORKSPACE_LAYOUT.md)
- [Kernel Build Record](docs/KERNEL_BUILD_RECORD.md)：带日期的构建与设备状态记录，执行内核任务前先读。
- [版本谱系与模块兼容性](docs/KERNEL_VERSION_AND_MODULE_COMPATIBILITY_20260918.md)
- [项目证据与冲突裁决](docs/PROJECT_RECORD_CONSOLIDATED_20260918.md)
- [R0 physical pagewalk 操作入口](docs/PAGEWALK_PHYSICAL_README_20260921.md)
- [Pagewalk 能力与使用](docs/PAGEWALK_CAPABILITIES_AND_USAGE_20260924.md)
- [SoftAP / LAN 运维](docs/membridge-softap-operations.md)
- [从零开始的 K80 Pro 内核折腾之旅](docs/从零开始的K80Pro内核折腾之旅.md)：历史记录。

版本和设备状态必须绑定各自日期及产物上下文；公开源码、诊断 Image、模块兼容性和设备 boot 不得混为同一条谱系。
历史 NCM 文档和带 RETIRED 标记的工具仅作参考，不是当前正常连接入口。

## 目录

| 路径 | 内容 | Git 边界 |
|---|---|---|
| docs/ | 研究说明、版本边界、操作记录 | 正文纳入；回滚副本和原始审计目录排除 |
| patches/ | 有日期的补丁与配置片段 | 文本纳入；归档包排除 |
| tools/ | HWBP、MemBridge、UHID、ZCR521、OTA 工具及测试 | 源码纳入；外部 checkout 和产物排除 |
| scripts/ | 本地产物验证脚本 | 脚本纳入；依赖的 payload/metadata 不在 Git 中 |
| src/、common/、source-rebuild/、prebuilts/ | 独立源码树和依赖 | 本地保留 |
| build/、payload/、metadata/、deliverables/ | 构建、恢复和交付产物 | 本地保留 |
| findings/、reports/ | 原始运行证据和派生材料 | 本地保留 |

## 使用边界

普通 clone 提供文档和工具源码，不等于完整内核构建输入或可刷写交付包。
构建、刷写和设备验收使用对应操作记录及本地产物；离线测试命令见工作区布局文档。
正常连接采用动态发现的 SoftAP 或显式配置的 LAN；ADB 仅用于明确的开发/救援，USB NCM 已退役。
私钥、配对材料、本机服务凭据和回滚副本不得提交。
