# App Server 线程生命周期补测

2026-12-27，在同一份 Asterinas NixOS 快照镜像中，逐项运行 18 个新的 `codex-app-server::all` 用例。
thread start、resume、fork 和 list 各组均有覆盖。18 项的 nextest 结果全部是 PASS，未观察到内核 panic。
这只是各组的定向抽样，其他用例仍需单独验证。

## 逐例结果

| 测试名 | 耗时 | 结果 |
| --- | ---: | --- |
| `suite::v2::thread_start::thread_start_accepts_absolute_runtime_workspace_roots` | 0.513s | PASS |
| `suite::v2::thread_start::thread_start_ephemeral_remains_pathless` | 0.237s | PASS |
| `suite::v2::thread_start::thread_start_history_mode_accepts_legacy_and_paginated` | 0.245s | PASS |
| `suite::v2::thread_resume::cold_paginated_resume_restores_usage_without_loading_turns` | 0.552s | PASS |
| `suite::v2::thread_resume::cold_resume_restores_profile_selected_by_settings_update` | 0.582s | PASS |
| `suite::v2::thread_fork::inheriting_fork_requires_loaded_parent` | 0.199s | PASS |
| `suite::v2::thread_fork::thread_fork_creates_new_thread_and_emits_started` | 0.261s | PASS |
| `suite::v2::thread_list::thread_list_basic_empty` | 0.207s | PASS |
| `suite::v2::thread_list::thread_list_created_at_tie_breaks_by_uuid` | 0.224s | PASS |
| `suite::v2::thread_start::thread_start_creates_thread_and_emits_started` | 0.483s | PASS |
| `suite::v2::thread_start::thread_start_rejects_relative_environment_cwd_as_invalid_request` | 0.209s | PASS |
| `suite::v2::thread_start::thread_start_respects_project_config_from_cwd` | 0.241s | PASS |
| `suite::v2::thread_resume::cold_resume_with_removed_permission_profile_uses_configured_default` | 0.898s | PASS |
| `suite::v2::thread_resume::paginated_thread_resume_restores_persisted_approval_policy` | 0.509s | PASS |
| `suite::v2::thread_fork::inheriting_fork_rejects_configuration_overrides` | 0.205s | PASS |
| `suite::v2::thread_fork::thread_fork_can_load_source_by_path` | 0.274s | PASS |
| `suite::v2::thread_list::thread_list_default_sorts_by_created_at` | 0.225s | PASS |
| `suite::v2::thread_list::thread_list_enforces_max_limit` | 0.432s | PASS |

## 原始摘要与对照

下面的附件保留每轮的测试名、nextest Summary 与脚本输出。第二轮脚本中有一个不存在于归档的选择器，
在四项通过后触发 `AssertionError`。该错误发生在宿主机的选择器检查中，没有运行客机测试。
第三轮再次运行了其中一个已通过的用例，合计 19 次成功调用、18 个不同用例。计数按不同用例。
三个批次用了同一临时详细日志路径，前两轮详细终端日志被后续批次覆盖。各轮保存的摘要仍可核对测试名、耗时和结果。
缺失的详细输出没有被重建。

- [第一轮摘要](thread-batch-1.txt)
- [第二轮摘要](thread-batch-2.txt)
- [第三轮摘要](thread-batch-3.txt)

运行方式见[单例筛选](run.md)。本轮未改动 Asterinas 或 Codex 源码。
