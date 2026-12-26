# 首批 12 个用例与上游分类

本页保留首批记录。合并后续批次的统计见[运行概览](../codex-testing.md)，新增现象见[原始诊断](diagnostics.md)。

## 按 #4355 分类排查

[上游跟踪表 #4355](https://github.com/asterinas/asterinas/issues/4355) 将用户影响（Importance）和修复复杂度（Complexity）分开。
高影响包括内核崩溃、数据丢失或整类应用受阻，中影响包括语义偏差、性能退化且存在绕过办法，低影响包括局部接口或错误码差异。
下表按子系统归纳上游记录，等级沿用其用户影响列。链接指向相关报告或修复，不能据此认定当前镜像仍有同一问题。

| 子系统 | 高 | 中 | 低 |
| --- | --- | --- | --- |
| 沙箱与进程 | [用户命名空间 #4362](https://github.com/asterinas/asterinas/issues/4362)、[seccomp #3863](https://github.com/asterinas/asterinas/issues/3863)、[命名空间入口 #4610](https://github.com/asterinas/asterinas/issues/4610) | [孤儿进程组停止信号 #4447](https://github.com/asterinas/asterinas/issues/4447) | [execve 目录错误码 #4354](https://github.com/asterinas/asterinas/issues/4354) |
| 网络与内存 | [通配地址 bind #264](https://github.com/asterinas/asterinas/issues/264)、[UDP 关闭竞态 #4225](https://github.com/asterinas/asterinas/pull/4225)、[持锁缺页 #4434](https://github.com/asterinas/asterinas/issues/4434) | [IP_PKTINFO #4358](https://github.com/asterinas/asterinas/issues/4358) | [SO_PROTOCOL #4359](https://github.com/asterinas/asterinas/issues/4359)、[MSG_DONTWAIT #4545](https://github.com/asterinas/asterinas/issues/4545)、[SO_REUSEADDR #4607](https://github.com/asterinas/asterinas/issues/4607) |
| 文件系统 | [ext2 脏页回写 #3828](https://github.com/asterinas/asterinas/issues/3828) | [追加模式截断 #4357](https://github.com/asterinas/asterinas/issues/4357)、[非 UTF-8 文件名 #1097](https://github.com/asterinas/asterinas/issues/1097)、[建文件慢 #4400](https://github.com/asterinas/asterinas/issues/4400) | [目录删除后的 getcwd #4356](https://github.com/asterinas/asterinas/issues/4356) |
| 终端与 procfs | — | [tcflush #4368](https://github.com/asterinas/asterinas/issues/4368)、[statm #4361](https://github.com/asterinas/asterinas/issues/4361) | [overflowuid/gid #4183](https://github.com/asterinas/asterinas/pull/4183)、[boot_id #4328](https://github.com/asterinas/asterinas/pull/4328)、[线程 children #4421](https://github.com/asterinas/asterinas/issues/4421) |

## 首批补测结果

下面按执行顺序列出 9 个被清单注释的集成测试和 3 个未纳入清单的 lib 测试。
编号对应下一节可直接粘贴到客机的命令。对照重跑不重复计数。

| 编号 | 分类与用例 | 观察结果 |
| --- | --- | --- |
| 01 | 网络 · 通配地址 | **失败**。绑定 IPv4 `0.0.0.0:0` 返回 `EADDRNOTAVAIL`（99），未进入后续拒绝监听器的断言。与 #264 现象一致，未测 IPv6。 |
| 02 | 网络 · 监听描述符传递 | **失败**。[接收端断言](https://github.com/openai/codex/blob/rust-v0.166.0/codex-rs/linux-sandbox/src/proxy_lifecycle_tests.rs#L37)地址一致，实际标志为 `0x0`，预期 `CLOEXEC`。#4355 将此测试关联到 SO_PROTOCOL，本次失败点不同。 |
| 03 | 沙箱 · PID 命名空间 | **失败**。首次在启动子进程时遇到 `ENOENT`。补齐编译路径后，读取 `/proc/self/ns/pid` 仍返回 `ENOENT`，对应 #4610。 |
| 04 | TUI · PTY 输入 | **失败**。父测试启动的 [caught_panic_pty_child](https://github.com/openai/codex/blob/rust-v0.166.0/codex-rs/tui/src/tui_panic_tests.rs#L173) 在展开栈后仍能读到终端输入，与 #4368 描述一致。 |
| 05 | TUI · tmux 调整窗口 | **提前返回**。默认 ignored，单独选择报 `no tests to run`。加 `--run-ignored all` 后 nextest 报 PASS，但 stderr 明确打印 `skipping resize smoke because tmux is unavailable`。 |
| 06 | TUI · 源码依赖约束 | **通过**。检查运行时代码对 manager 的依赖，不能据此推断终端交互正常。 |
| 07 | Exec · 人类可读的 diff | **失败**。无法启动 `git init --quiet`，错误码 2。 |
| 08 | Exec · 退出时刷新 diff | **失败**。`initialize test git repository` 返回 `ENOENT`。 |
| 09 | Exec · worktree | **失败**。仅报告 `ENOENT`。[用例准备阶段](https://github.com/openai/codex/blob/rust-v0.166.0/codex-rs/exec/tests/suite/worktree.rs#L58-L74) 需要 Git，尚未确认具体失败调用。 |
| 10 | CLI · 删除工作目录后重启 daemon | **失败**。仅报告 `ENOENT`，补齐编译路径仍失败。不能据此归因于 #4356。 |
| 11 | App Server · 企业登录 | **失败**。子进程出现用户态栈溢出。增大线程栈后，wiremock 的 Mock #9 预期匹配一次，实际为零。未复现上游的内核 panic，也未证明与 #4607 有关。 |
| 12 | App Server · 保持管道打开并发送 SIGTERM | **失败**。约 10.3 秒后报 `app-server did not exit after SIGTERM`。上游关联 #4545，本次未跟踪系统调用，阻塞原因待确认。 |

## 逐例复现

先在客机中定义 [codex_case](run.md) 函数，再逐行执行。01、02、04 是 lib 测试，其他为集成测试。

```bash
codex_case codex-linux-sandbox proxy_lifecycle::tests::rejects_listener_bound_to_all_interfaces  # 01
codex_case codex-linux-sandbox proxy_lifecycle::tests::transferred_listener_survives_sender_close_and_is_cloexec  # 02
codex_case codex-linux-sandbox::all suite::managed_proxy::proc_mount_denial_preserves_legacy_fallback_and_explicit_pid_inheritance  # 03
codex_case codex-tui tui::panic_tests::caught_panic_rehides_cursor_before_repainting_and_restores_its_shape  # 04
codex_case codex-tui::all suite::resize_reflow::tmux_repeated_resizes_do_not_push_composer_down  # 05
codex_case codex-tui::manager_dependency_regression tui_runtime_source_does_not_depend_on_manager_escape_hatches  # 06
codex_case codex-exec::all suite::apply_patch::human_output_prints_unchanged_turn_diff_once  # 07
codex_case codex-exec::all suite::apply_patch::shutdown_flushes_completed_turn_and_file_diff  # 08
codex_case codex-exec::all suite::worktree::worktree_start_and_fork_use_host_pool_and_preserve_legacy_resume  # 09
codex_case codex-cli::app_server_daemon managed_daemon_restarts_from_deleted_working_directory  # 10
codex_case codex-app-server::all suite::v2::account::enterprise_tests::enterprise_login_attempt_lifecycle  # 11
codex_case codex-app-server::all suite::v2::connection_handling_stdio::stdio_sigterm_exits_with_open_pipes  # 12
```

## 两组对照实验

**03 的两次 ENOENT。** [managed_proxy.rs](https://github.com/openai/codex/blob/rust-v0.166.0/codex-rs/linux-sandbox/tests/suite/managed_proxy.rs#L183)
用 `env!("CARGO_BIN_EXE_codex-linux-sandbox")` 取得编译时绝对路径。归档里有这个程序，
但 nextest 的路径映射不会重写二进制内嵌的字符串。首次失败在第 157 行，尚未读取 PID 命名空间。
在本次快照客机中做如下对照，其他机器要先确认实际编译路径：

```bash
ls -l "$a/debug/codex-linux-sandbox"
ls -l /proc/self/ns
mkdir -p /asterinas/target/codex
ln -sT "$a" /asterinas/target/codex/target
codex_case codex-linux-sandbox::all suite::managed_proxy::proc_mount_denial_preserves_legacy_fallback_and_explicit_pid_inheritance
```

此时失败位置移到[第 343 行](https://github.com/openai/codex/blob/rust-v0.166.0/codex-rs/linux-sandbox/tests/suite/managed_proxy.rs#L343)。
客机的 `/proc/self/ns` 只有 cgroup、ipc、mnt、user、uts，缺少 pid、pid_for_children、net、time、time_for_children。
另外检查到 `/proc/self/statm` 和 `/proc/sys/kernel/random/boot_id` 不存在，
而 `/proc/sys/kernel/overflowuid` 和 `overflowgid` 均存在。文件存在性检查不代表对应 Codex 用例已通过。

**11 的线程栈。** 重新启动干净的快照客机，定义运行章节的函数后，仅改变 Rust 线程栈设置：

```bash
RUST_MIN_STACK=16777216 codex_case codex-app-server::all suite::v2::account::enterprise_tests::enterprise_login_attempt_lifecycle
```

默认日志中的 `fatal runtime error: stack overflow, aborting` 消失，但请求匹配仍失败。
排查时应分别保存 nextest 输出和内核串口日志，避免把测试进程退出当成内核崩溃。
