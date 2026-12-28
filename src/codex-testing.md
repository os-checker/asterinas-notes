# 在 Asterinas 上测试 Codex

2026-12-26 至 27 日在 x86_64 上复跑 [Asterinas PR #4484](https://github.com/asterinas/asterinas/pull/4484)。
**按二进制和用例名去重，共执行 8,957 项，nextest 报 8,146 项通过、809 项失败，另有 1 项超时和 1 项信号退出。**
其中 285 项来自 PR 的基线，另外 8,672 项来自定向补测。
基线全部通过，但前两批补测的 14 个 PASS 中有 4 个明确跳过了 tmux 操作，另有 3 个是辅助入口。
因此不能仅凭 PASS 数量推断所有相关功能正常。

环境为 [Asterinas 565f8b6](https://github.com/asterinas/asterinas/tree/565f8b6ab79770b6fd66866fd32b4276b1c193c8)、
[Codex rust-v0.166.0](https://github.com/openai/codex/tree/rust-v0.166.0/codex-rs)、
Rust 1.95.0、cargo-nextest 0.9.136。Linux 容器负责构建，测试进程运行在 QEMU/KVM 的 Asterinas NixOS 客机中，4 vCPU、16 GiB 内存、40 GiB 磁盘。

## 哪些问题值得补充到上游

对照 [#4355](https://github.com/asterinas/asterinas/issues/4355)，最清楚的新证据是
**接收文件描述符时指定了 `MSG_CMSG_CLOEXEC`，接收端仍未设置 `FD_CLOEXEC`**。
同一个测试已在上游出现，但跟踪表写的是另一个选项 `SO_PROTOCOL`。
[原始诊断](codex-testing/diagnostics.md)提供了不依赖 Codex 的 Linux 与 Asterinas 对照程序。该问题已提交 [#4625](https://github.com/asterinas/asterinas/issues/4625)。

其他值得分别跟进的现象包括 SIGTERM 退出超时、用户态栈溢出、测试程序的绝对路径失效、只读源码目录及快照内容差异。
先消除镜像依赖问题，再评价内核兼容性。前两批的 108 个失败中，92 个首先表现为路径不存在，另有 2 个明确在初始化 Git 仓库时失败。
这些计数按首个错误归类，同一用例绕过首个错误后可能出现另一个问题。

## 整体执行情况

| 包与类型 | 归档 | 基线 | 补测 | PASS | FAIL | 未执行 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| codex-cli 集成 | 214 | 172 | 42 | 175 | 39 | 0 |
| codex-exec 集成 | 91 | 88 | 3 | 88 | 3 | 0 |
| codex-tui 集成 | 28 | 18 | 10 | 26 | 2 | 0 |
| codex-linux-sandbox 集成 | 69 | 7 | 62 | 10 | 59 | 0 |
| codex-app-server 集成 | 1,679 | 0 | 1,679 | 1,538 | 139 | 0 |
| **集成小计** | **2,081** | **285** | **1,796** | **1,837** | **242** | **0** |
| lib 单元测试 | 6,572 | 0 | 6,572 | 6,006 | 566 | 0 |
| bin 单元测试 | 304 | 0 | 304 | 303 | 1 | 0 |
| **合计** | **8,957** | **285** | **8,672** | **8,146** | **809** | **0** |

前四个包的集成测试均已逐项调用。App Server 归档中的 1,679 项均已启动；其中 1 项超时、1 项信号退出，后者重跑通过。表中 PASS 和 FAIL 分别为首次退出码 0 和 100，另两项单独列出。
本机执行了 8,957 个不同用例（包含 1 项超时和 1 项信号退出），约占归档的 100%。归档之外的工作区测试尚未全部运行。
数字表示执行范围，不是代码覆盖率。PR 估算整个 Codex 工作区约 23,000 项，本机归档只包含五个包。

### 如何读这些数字

- PR 描述写了 286 项。固定提交的清单和保存的客机 PASS 日志逐行匹配，共 285 个不同用例。
- 首批补测 12 项，nextest 返回 2 个 PASS 和 10 个 FAIL。第二批补测 110 项，返回 12 个 PASS 和 98 个 FAIL。
  第三批只补测 App Server，29 个 PASS、15 个 FAIL。第四、五批抽测线程生命周期，分别新增 18、21 个 PASS。之后逐项运行剩余 1,594 项。
  同一用例在修改路径、线程栈或源码目录后重跑的结果单列，不计入主表。
- 归档包括 14 个 ignored 用例（test 9、lib 4、bin 1）。补测通过精确筛选和 `--run-ignored all` 显式选中目标。
  没选中的用例在单次输出中也会显示 skipped，不能把各轮 skipped 相加。
- 前两批补测中的 7 个常规 PASS 为 006、CLI 的 3 项和 TUI 的 3 项，详见[逐例结果](codex-testing/cases.md)。
  基线按保存的 nextest 报告计数，未逐项审计是否有内部提前返回。

## 复现与证据

- [构建、复跑与单例筛选](codex-testing/run.md)包含镜像准备、客机命令和基线日志核对方法。
- [首批 12 个用例与上游分类](codex-testing/initial.md)按 #4355 整理子系统、用户影响和对照实验。
- [补测明细](codex-testing/cases.md)列出前两批 122 个选择器、退出码和首个可见错误。
- [跟踪表之外的原始诊断](codex-testing/diagnostics.md)区分已复现差异、环境问题和未定因现象。
- [App Server 定向补测](codex-testing/app-server.md)列出新增 44 项的结果和跨系统线程栈对照。
- [线程生命周期补测](codex-testing/thread-lifecycle.md)记录新增 18 项、各批摘要和日志保留情况。
- [App Server 剩余用例运行记录](codex-testing/remaining.md)包含 1,594 项逐项退出码、失败输出和三次客机 panic 的记录。
- [bin 单元测试](codex-testing/bin-unit.md)记录 304 项运行结果和普通用户权限对照。
- [lib 单元测试](codex-testing/lib-unit.md)记录 6,572 项结果、失败清单及线程栈对照。
