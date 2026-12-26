# App Server 定向补测

2026-12-27，沿用 [PR #4484 的本地快照镜像](run.md)，在 4 vCPU、16 GiB 的 Asterinas 客机中逐个运行 44 项。
本轮 29 项通过，15 项失败。选取会话摘要、严格配置、命令执行、文件系统，以及标准错误管道阻塞时的 SIGTERM 处理。
未重复计算[前两项](initial.md)企业登录和保持管道打开时的 SIGTERM 测试。

## 失败能否归因于 Asterinas

**会话摘要的栈溢出也发生在 Linux。** 路径为空的线程存储测试
[get_conversation_summary_by_thread_id_reads_pathless_store_thread](https://github.com/openai/codex/blob/rust-v0.166.0/codex-rs/app-server/tests/suite/conversation_summary.rs#L116)
在两端均以 SIGABRT 退出。两端复用相同 nextest 归档，在 Linux 开发容器中映射到原源码目录，客机映射到镜像内源码。
只调整 Rust 线程栈后，两端均通过。表中保留默认设置的失败结果。
这不能解释[企业登录测试](initial.md)的全部行为，后者增大线程栈后仍有请求未命中。

| 环境 | 默认线程栈 | RUST_MIN_STACK=16777216 |
| --- | --- | --- |
| Linux 容器 | 栈溢出 | PASS |
| Asterinas 客机 | 栈溢出 | PASS |

在客机中先定义[单例运行函数](run.md)，再执行：

```bash
t=suite::conversation_summary::get_conversation_summary_by_thread_id_reads_pathless_store_thread
codex_case codex-app-server::all "$t"
RUST_MIN_STACK=16777216 codex_case codex-app-server::all "$t"
```

**命令执行的 13 个失败集中在 bwrap。** 11 个明确打印 `Creating new namespace failed`，与
[#4362](https://github.com/asterinas/asterinas/issues/4362) 现象一致。另两项限制输出长度，实际只拿到五个字符 `bwrap`，无法仅凭截断内容确认错误原因。
5 项在等待管道、WebSocket、流式输出或 PTY 内容时超时，收集到的输出均有 bwrap 字样。
不能据此断定相应的管道或 PTY 接口本身失效。详见[原始错误行](app-server.txt)。

**阻塞 stderr 时，App Server 收到 SIGTERM 后未按时退出。** 首轮在每个 nextest 命令外加了 50 秒超时。只有
[stdio_sigterm_times_out_with_blocked_stderr](https://github.com/openai/codex/blob/rust-v0.166.0/codex-rs/app-server/tests/suite/v2/connection_handling_stdio_tests.rs#L51-L112)
被外层终止（124）。该测试先让 stderr 堵塞，再发送 SIGTERM，要求退出至少耗时 45 秒，内部等待上限为 55 秒。
同一归档在 Linux 容器中 47.560 秒通过，客机中 57.582 秒后报 `blocked stderr prevented SIGTERM shutdown`。
[#4545](https://github.com/asterinas/asterinas/issues/4545) 已列出该用例；本轮未跟踪系统调用，不能独立确认 MSG_DONTWAIT 的因果关系。
下表使用外层放宽至 120 秒后的有效结果。此前测试 012 则要求打开管道时正常退出，两项的预期不同。

对照客机首次启动时停在 systemd 启动输出，未出现登录提示。重启快照后成功运行，未将启动异常计为测试失败。

## 逐例结果

所有条目的 binary-id 均为 `codex-app-server::all`。退出码为 nextest 的进程退出码。
文件系统 16 项覆盖 FIFO、符号链接、路径检查、监视通知和 Base64 写入，严格配置 3 项均通过。

| 编号 | test-name | 退出码 | 结果或现象 |
| --- | --- | ---: | --- |
| 123 | `suite::conversation_summary::get_conversation_summary_by_relative_rollout_path_resolves_from_codex_home` | 0 | 通过 |
| 124 | `suite::conversation_summary::get_conversation_summary_by_thread_id_reads_pathless_store_thread` | 100 | 栈溢出 |
| 125 | `suite::conversation_summary::get_conversation_summary_by_thread_id_reads_rollout` | 0 | 通过 |
| 126 | `suite::strict_config::ignored_config_fields_emit_startup_and_project_warnings` | 0 | 通过 |
| 127 | `suite::strict_config::managed_auth_requirements_fail_closed_for_standalone_app_server` | 0 | 通过 |
| 128 | `suite::strict_config::strict_config_rejects_unknown_config_fields_for_standalone_app_server` | 0 | 通过 |
| 129 | `suite::v2::command_exec::command_exec_accepts_permission_profile` | 100 | 命名空间 |
| 130 | `suite::v2::command_exec::command_exec_apply_patch_preserves_line_endings_by_default` | 0 | 通过 |
| 131 | `suite::v2::command_exec::command_exec_enforces_managed_deny_read_requirements` | 100 | 命名空间 |
| 132 | `suite::v2::command_exec::command_exec_env_overrides_merge_with_server_environment_and_support_unset` | 100 | 命名空间 |
| 133 | `suite::v2::command_exec::command_exec_non_streaming_respects_output_cap` | 100 | 仅见 bwrap |
| 134 | `suite::v2::command_exec::command_exec_permission_profile_does_not_reuse_default_network_proxy` | 100 | 命名空间 |
| 135 | `suite::v2::command_exec::command_exec_permission_profile_project_roots_use_command_cwd` | 100 | 命名空间 |
| 136 | `suite::v2::command_exec::command_exec_permission_profile_starts_selected_network_proxy` | 100 | 命名空间 |
| 137 | `suite::v2::command_exec::command_exec_pipe_streams_output_and_accepts_write` | 100 | 命名空间 |
| 138 | `suite::v2::command_exec::command_exec_process_ids_are_connection_scoped_and_disconnect_terminates_process` | 100 | 命名空间 |
| 139 | `suite::v2::command_exec::command_exec_rejects_disable_output_cap_with_output_bytes_cap` | 0 | 通过 |
| 140 | `suite::v2::command_exec::command_exec_rejects_disable_timeout_with_timeout_ms` | 0 | 通过 |
| 141 | `suite::v2::command_exec::command_exec_rejects_negative_timeout_ms` | 0 | 通过 |
| 142 | `suite::v2::command_exec::command_exec_rejects_sandbox_policy_with_permission_profile` | 0 | 通过 |
| 143 | `suite::v2::command_exec::command_exec_returns_error_when_local_environment_is_disabled` | 0 | 通过 |
| 144 | `suite::v2::command_exec::command_exec_streaming_does_not_buffer_output` | 100 | 仅见 bwrap |
| 145 | `suite::v2::command_exec::command_exec_tty_implies_streaming_and_reports_pty_output` | 100 | 命名空间 |
| 146 | `suite::v2::command_exec::command_exec_tty_supports_initial_size_and_resize` | 100 | 命名空间 |
| 147 | `suite::v2::command_exec::command_exec_without_process_id_keeps_buffered_compatibility` | 100 | 命名空间 |
| 148 | `suite::v2::command_exec::command_exec_without_process_id_rejects_streaming` | 0 | 通过 |
| 149 | `suite::v2::command_exec::command_exec_without_streams_can_be_terminated` | 0 | 通过 |
| 150 | `suite::v2::connection_handling_stdio::stdio_sigterm_times_out_with_blocked_stderr` | 100 | SIGTERM 超时 |
| 151 | `suite::v2::fs::fs_copy_ignores_unknown_special_files_in_recursive_copy` | 0 | 通过 |
| 152 | `suite::v2::fs::fs_copy_preserves_symlinks_in_recursive_copy` | 0 | 通过 |
| 153 | `suite::v2::fs::fs_copy_rejects_copying_directory_into_descendant` | 0 | 通过 |
| 154 | `suite::v2::fs::fs_copy_rejects_directory_without_recursive` | 0 | 通过 |
| 155 | `suite::v2::fs::fs_copy_rejects_standalone_fifo_source` | 0 | 通过 |
| 156 | `suite::v2::fs::fs_get_metadata_reports_symlink` | 0 | 通过 |
| 157 | `suite::v2::fs::fs_get_metadata_returns_only_used_fields` | 0 | 通过 |
| 158 | `suite::v2::fs::fs_methods_cover_current_fs_utils_surface` | 0 | 通过 |
| 159 | `suite::v2::fs::fs_methods_reject_relative_paths` | 0 | 通过 |
| 160 | `suite::v2::fs::fs_methods_return_error_when_local_environment_is_disabled` | 0 | 通过 |
| 161 | `suite::v2::fs::fs_watch_allows_missing_file_targets` | 0 | 通过 |
| 162 | `suite::v2::fs::fs_watch_directory_reports_changed_child_paths_and_unwatch_stops_notifications` | 0 | 通过 |
| 163 | `suite::v2::fs::fs_watch_file_reports_atomic_replace_events` | 0 | 通过 |
| 164 | `suite::v2::fs::fs_watch_rejects_relative_paths` | 0 | 通过 |
| 165 | `suite::v2::fs::fs_write_file_accepts_base64_bytes` | 0 | 通过 |
| 166 | `suite::v2::fs::fs_write_file_rejects_invalid_base64` | 0 | 通过 |
