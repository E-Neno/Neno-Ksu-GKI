# HWBP 读取后端交接 — Codex 修订后的 Flash 施工入口

## 状态

**可以按明确契约开展受控实现，但尚未验证候选编译、A2 调用点预算或目标内核兼容性。** 不再使用“三轮审计全部通过”“只换一行原语”的表述。

本文件只是索引和施工顺序；发生细节差异时，以边界的硬约束及下列设计正本为准，不读取旧作者答复猜测未定规则。

## 只读入口

1. 约束：`D:/Neno-Ksu-GKI/docs/hwbp-read-backend-boundaries-20260916.md`
2. 完整契约：`D:/Neno-Ksu-GKI/docs/hwbp-pagewalk-read-mode-plan-v2-20260916.md`（Codex 修订版）
3. 可直接交给 Flash 的任务：`D:/Neno-Ksu-GKI/docs/hwbp-read-backend-flash-prompt.md`
4. 修订记录：`D:/Neno-Ksu-GKI/reports/hwbp-pagewalk-audit-20260916/plan-revision/changes.md`

v1、作者答复、旧的会话级暴露面分析均是历史材料，不再承担现行实现依据。不得把其中的“不要重开”“已经批准”当作免检指令。

## 固定选择

- 每批 mm 引用，优先复用 `hwbp_get_process_mm()` 的现有 target 绑定与安全获取；不新增 session->mm，不改 lease/renew，不加 exit grace。
- 每批 current 凭证授权，保留 target_open、ioctl capability、逐 item session 和返回前检查。
- mode 0 原路径、FOLL_FORCE、错误归一化、请求字节和全部已有语义不变。
- mode 1 要求绑定 target，只读已驻留的 VM_READ 普通匿名/file-backed 页；不使用 FOLL_FORCE，不 fault、不增配页表、不拆大页、不回退远程读。
- 新增后端位于现有入口，无新增内核可调用函数/导出/全局状态；不另做符号隐藏或改名。
- A2 以同配置机器码的可达调用位置比较验收。预算未证明就不能标 PASS，不能删除检查来凑数。
- 网络 v2 头仍为 16 字节，item 仍为 12 字节；复用偏移 10 的 BE16 保留位携带 mode，不添加字节；未知位拒绝，能力缺失不降级。
- QUERY feature 预留 bit 13，网络 capability 预留 bit 16；真实构建头文件必须先验证无冲突。
- mode 1 的 item 错误精确传递；mode 0 的归一化不动。无缺页不能只看目标 minflt/majflt。

## 施工顺序

P0 冻结源文件/构建/worker 来源及 baseline 调用点 → P1 建立兼容性与负向测试 → P2 内核最小改动与编译/链接/A1-A2 检查 → P3 有完整源码才做 worker/gateway/client 透传 → P4 运行可用测试并交回审核包。

规划时活动 worker/protocol 预期文件缺失。不得把 removal worktree 或历史 .work 静默当活动源码。找不到完整同源构建输入时，将缺失部分标 BLOCKED，仍可完成独立测试与内核可实施部分，但不称端到端完成。

不连接设备、不刷写、不加载模块、不发布。最终是否通过由 Codex 查看实际 diff、日志、测试和构建证据后判定，不由实施模型自行签字。

## 交回路径

`D:/Neno-Ksu-GKI/reports/hwbp-pagewalk-audit-20260916/flash-implementation/`

至少包含：baseline manifest、修改文件列表与 diff、build/test 原始日志和返回码、ABI golden、A2 调用点清单、引用与锁清理表、A1–A5 状态矩阵、未完成/未验证项，以及供 Codex 接手的 `HANDOFF.md`。
