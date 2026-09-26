# 工作区布局与版本控制边界

整理日期：2026-09-26。

## 整理原则

本次仅调整 Git 管理边界、文档入口和文本行尾规则；不移动或删除研究文件，不修改内核源码、补丁内容、设备状态或构建产物。
旧路径和带日期的证据引用继续可用；Kernel Build Record 仍是内核工程正本。

## 纳入版本控制

- docs/ 的研究正文和操作记录；历史记录按文件日期理解，不自动提升为当前状态。
- patches/ 的文本补丁、diff 和 defconfig。
- tools/ 的项目源码、构建包装器及离线测试 fixture。
- scripts/ 的验证脚本；依赖的本地产物不会随 Git 自动下载。
- .gitignore 与 .gitattributes：shell/Python/JavaScript/Go/C/Markdown 使用 LF，PowerShell/VBS 使用 CRLF，补丁保留原始字节。

## 仅在本地保留

- 独立 checkout、下载内容、工具链、完整 kernel tree 和生成目录。
- boot/Image/vmlinux/module、恢复包、设备备份、payload/ 和 metadata/。
- findings/、reports/、deliverables/ 及 docs/audit-* 的原始证据和派生工作目录。
- .work、.pre-*、.bak 等回滚副本；这些不是可直接丢弃的文件。
- 本机 AGENTS.md、CODEGRAPH.md、MCP/editor 配置、数据库快照、日志、网络捕获和私钥。

Git ignore 不是备份机制。本地内容仍需独立备份，不会进入普通 clone。
需要共享的新增产物应先确认来源、必要性、体积及凭据边界，再明确调整规则，不以 git add -f 整批提交证据目录。

## 离线验证

依赖：Node.js、Python 3 标准库，以及满足 tools/membridge/tlsproxy/go.mod 的 Go 工具链。
在仓库根目录执行：

~~~powershell
node --test tools/zcr521-bridge.test.mjs tools/zcr521-mcp-handshake.test.mjs tools/zcr521-connection-stability.test.mjs
python -m unittest discover -s tools/membridge -p "test_*.py"
python -m unittest discover -s tools/uhidbridge/host -p "test_*.py"
Push-Location tools/membridge/tlsproxy
try { go test ./... } finally { Pop-Location }
~~~

以上测试使用本机 fixture，不要求连接手机。DSH 集成测试单独依赖本机安装的 DSH profile。
scripts/verify.sh 验证指定历史本地产物，不是普通 clone 可直接运行的完整构建验收。
设备和内核验收以各自记录及本地产物为准，不由离线单元测试代替。

## 提交约束

1. 检查暂存清单，排除嵌套仓库、大文件、本机配置和回滚副本。
2. 检查常见凭据模式；区分 fixture 的伪造标记和真实凭据，不在日志输出命中值。
3. 在独立副本执行离线测试和语法检查，不启动手机服务或重建内核。
4. 普通 fast-forward push，不 force push、不重写既有历史。

本次整理前的 HEAD、Git 状态、候选清单、编辑前备份及检查日志留在 .git/workspace-hygiene/ 的带日期目录，不上传远端。
