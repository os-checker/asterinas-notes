# 补测明细

按原镜像首次选中并实际运行的结果计数。001–012 为首批，013–122 为第二批。对照重跑不覆盖原始结果。
[运行步骤](run.md)中的 `codex_case` 接受表中两列作为参数。编号也可用于搜索[原始输出摘录](failures.txt)。
`100` 表示 nextest 报测试失败。退出码 `0` 包含提前返回的 tmux 测试和需要父进程设置环境的辅助入口。
分类描述最先可见的现象，ENOENT 表示目标不存在，EROFS 表示只读文件系统。

## codex-cli

| 编号 | binary-id | test-name | 退出码 | 结果或现象 |
| --- | --- | --- | ---: | --- |
| 010 | `codex-cli::app_server_daemon` | `managed_daemon_restarts_from_deleted_working_directory` | 100 | ENOENT |
| 013 | `codex-cli::app_server_daemon` | `bootstrap_reports_updater_bind_failure` | 100 | ENOENT |
| 014 | `codex-cli::app_server_daemon` | `bootstrap_updater_is_ready_in_deep_codex_home` | 100 | ENOENT |
| 015 | `codex-cli::app_server_daemon` | `explicit_restart_applies_feature_overrides_and_preserves_saved_settings` | 100 | ENOENT |
| 016 | `codex-cli::app_server_daemon` | `managed_identity_survives_locale_and_timezone_changes` | 100 | ENOENT |
| 017 | `codex-cli::app_server_daemon` | `managed_start_keeps_updater_on_marker_mismatch_but_stops_it_for_pin` | 100 | ENOENT |
| 018 | `codex-cli::app_server_daemon` | `managed_start_succeeds_when_updater_record_is_invalid` | 100 | ENOENT |
| 019 | `codex-cli::app_server_daemon` | `managed_starts_ensure_one_updater_and_recover_a_missing_one` | 100 | ENOENT |
| 020 | `codex-cli::app_server_daemon` | `manual_update_rejects_an_unowned_installation` | 100 | ENOENT |
| 021 | `codex-cli::app_server_daemon` | `package_ownership_check_does_not_start_an_updater` | 100 | ENOENT |
| 022 | `codex-cli::app_server_daemon` | `restart_applies_saved_updater_preference` | 100 | ENOENT |
| 023 | `codex-cli::app_server_daemon` | `unmanaged_app_server_does_not_launch_updater` | 100 | ENOENT |
| 024 | `codex-cli::app_server_daemon` | `wall_clock_shift_keeps_server_and_updater_managed` | 100 | ENOENT |
| 025 | `codex-cli::app_server_daemon_package` | `packaged_daemon_bootstrap_seeds_local_package` | 100 | ENOENT |
| 026 | `codex-cli::app_server_daemon_package` | `packaged_daemon_explicit_replacement_migrates_running_legacy` | 100 | ENOENT |
| 027 | `codex-cli::app_server_daemon_package` | `packaged_daemon_restart_seeds_local_package` | 100 | ENOENT |
| 028 | `codex-cli::app_server_daemon_package` | `packaged_daemon_start_and_explicit_replacement` | 100 | ENOENT |
| 029 | `codex-cli::daemon_startup` | `agents_defers_launch_directory_trust_until_starting_a_task` | 0 | 通过 |
| 030 | `codex-cli::doctor_enterprise_network` | `network_only_config_failure_human_output` | 100 | EROFS |
| 031 | `codex-cli::doctor_enterprise_network` | `network_only_human_output` | 100 | EROFS |
| 032 | `codex-cli::doctor_path_safety` | `doctor_redacts_failed_database_paths_in_json` | 100 | ENOENT |
| 033 | `codex-cli::doctor_path_safety` | `doctor_reports_configured_filesystem_paths` | 100 | ENOENT |
| 034 | `codex-cli::doctor_path_safety` | `doctor_reports_configured_tui_mode` | 100 | ENOENT |
| 035 | `codex-cli::doctor_path_safety` | `doctor_reports_failed_database_paths` | 100 | ENOENT |
| 036 | `codex-cli::doctor_path_safety` | `doctor_reports_only_safe_config_error_metadata` | 100 | ENOENT |
| 037 | `codex-cli::doctor_path_safety` | `feedback_with_logs_does_not_execute_path_helpers` | 100 | ENOENT |
| 038 | `codex-cli::doctor_path_safety` | `filesystem_probe_does_not_load_configuration` | 100 | ENOENT |
| 039 | `codex-cli::doctor_path_safety` | `interactive_tmux_startup_does_not_execute_workspace_helpers` | 100 | ENOENT |
| 040 | `codex-cli::doctor_path_safety` | `non_interactive_dumb_terminal_preserves_other_doctor_failures` | 100 | ENOENT |
| 041 | `codex-cli::doctor_path_safety` | `startup_and_doctor_do_not_execute_path_helpers` | 100 | ENOENT |
| 042 | `codex-cli::exec_server` | `local_exec_server_flushes_telemetry_on_stdio_disconnect` | 100 | ENOENT |
| 043 | `codex-cli::exec_server` | `remote_exec_server_gracefully_stops_when_parent_stdin_closes` | 100 | ENOENT |
| 044 | `codex-cli::features` | `mcp_list_reports_invalid_keybinding_reason` | 0 | 通过 |
| 045 | `codex-cli::features` | `remote_start_rejects_add_dir_before_connecting` | 0 | 通过 |
| 046 | `codex-cli::marketplace_add` | `marketplace_add_git_source_cleans_staging_after_failures` | 100 | ENOENT |
| 047 | `codex-cli::marketplace_upgrade` | `marketplace_upgrade_json_prints_upgrade_outcome` | 100 | ENOENT |
| 048 | `codex-cli::sandbox_cloud_config` | `sandbox_fetches_and_enforces_cloud_managed_permission_profile` | 100 | 命名空间 |
| 049 | `codex-cli::sandbox_cloud_config` | `sandbox_loads_cloud_provider_for_cua_style_invocation` | 100 | 命名空间 |
| 050 | `codex-cli::sandbox_network_proxy` | `sandbox_with_network_proxy_allows_explicit_loopback_access` | 100 | 命名空间 |
| 051 | `codex-cli::sandbox_network_proxy` | `sandbox_with_network_proxy_blocks_direct_loopback_access` | 100 | 命名空间 |
| 052 | `codex-cli::worktree` | `daemon_worktree_start_and_fork_bind_owner_before_turn` | 100 | ENOENT |
| 053 | `codex-cli::worktree` | `interactive_worktree_start_and_fork_bind_owner_before_turn` | 100 | ENOENT |

## codex-exec

| 编号 | binary-id | test-name | 退出码 | 结果或现象 |
| --- | --- | --- | ---: | --- |
| 007 | `codex-exec::all` | `suite::apply_patch::human_output_prints_unchanged_turn_diff_once` | 100 | Git |
| 008 | `codex-exec::all` | `suite::apply_patch::shutdown_flushes_completed_turn_and_file_diff` | 100 | Git |
| 009 | `codex-exec::all` | `suite::worktree::worktree_start_and_fork_use_host_pool_and_preserve_legacy_resume` | 100 | ENOENT |

## codex-linux-sandbox

| 编号 | binary-id | test-name | 退出码 | 结果或现象 |
| --- | --- | --- | ---: | --- |
| 001 | `codex-linux-sandbox` | `proxy_lifecycle::tests::rejects_listener_bound_to_all_interfaces` | 100 | 绑定地址 |
| 002 | `codex-linux-sandbox` | `proxy_lifecycle::tests::transferred_listener_survives_sender_close_and_is_cloexec` | 100 | CLOEXEC |
| 003 | `codex-linux-sandbox::all` | `suite::managed_proxy::proc_mount_denial_preserves_legacy_fallback_and_explicit_pid_inheritance` | 100 | ENOENT |
| 054 | `codex-linux-sandbox::all` | `suite::bwrap_path::child_workdir_does_not_probe_or_launch_writable_parent_bwrap` | 100 | 命名空间 |
| 055 | `codex-linux-sandbox::all` | `suite::bwrap_path::full_disk_write_with_managed_network_does_not_probe_writable_bwrap` | 100 | EROFS |
| 056 | `codex-linux-sandbox::all` | `suite::managed_proxy::approved_command_with_denied_reads_preserves_standard_devices` | 100 | ENOENT |
| 057 | `codex-linux-sandbox::all` | `suite::managed_proxy::cancelling_sandbox_closes_active_proxy_connection` | 100 | ENOENT |
| 058 | `codex-linux-sandbox::all` | `suite::managed_proxy::handoff_client` | 0 | 辅助入口 |
| 059 | `codex-linux-sandbox::all` | `suite::managed_proxy::handoff_isolates_concurrent_endpoints_and_closes_privileged_descriptors` | 100 | ENOENT |
| 060 | `codex-linux-sandbox::all` | `suite::managed_proxy::managed_proxy_bridges_release_command_output_after_exit` | 100 | ENOENT |
| 061 | `codex-linux-sandbox::all` | `suite::managed_proxy::managed_proxy_commands_have_a_seccomp_filtered_namespace_reaper` | 100 | ENOENT |
| 062 | `codex-linux-sandbox::all` | `suite::managed_proxy::managed_proxy_full_filesystem_uses_minimal_dev_nodes` | 100 | ENOENT |
| 063 | `codex-linux-sandbox::all` | `suite::managed_proxy::managed_proxy_mode_denies_af_unix_socket_but_allows_socketpair` | 100 | ENOENT |
| 064 | `codex-linux-sandbox::all` | `suite::managed_proxy::managed_proxy_mode_fails_closed_without_proxy_env` | 100 | ENOENT |
| 065 | `codex-linux-sandbox::all` | `suite::managed_proxy::managed_proxy_mode_routes_through_bridge_and_blocks_direct_egress` | 100 | ENOENT |
| 066 | `codex-linux-sandbox::all` | `suite::managed_proxy::managed_proxy_readiness_survives_closed_standard_descriptors` | 100 | ENOENT |
| 067 | `codex-linux-sandbox::all` | `suite::managed_proxy::namespace_reaper_collects_orphaned_descendants` | 100 | ENOENT |
| 068 | `codex-linux-sandbox::all` | `suite::managed_proxy::sandboxed_commands_have_a_seccomp_filtered_namespace_reaper` | 100 | ENOENT |
| 069 | `codex-linux-sandbox::all` | `suite::managed_proxy::unix_sockets::managed_proxy_allow_all_unix_sockets_preserves_network_isolation` | 100 | ENOENT |
| 070 | `codex-linux-sandbox::all` | `suite::managed_proxy::unsupported_system_bwrap_falls_back_to_bundled_bwrap` | 100 | ENOENT |
| 071 | `codex-linux-sandbox::all` | `suite::sandbox::bwrap_populates_minimal_dev_nodes` | 100 | ENOENT |
| 072 | `codex-linux-sandbox::all` | `suite::sandbox::bwrap_preserves_writable_dev_shm_bind_mount` | 100 | ENOENT |
| 073 | `codex-linux-sandbox::all` | `suite::sandbox::daemon_sockets_tests::daemon_socket_bind_mount_alias_rejects_sandbox_startup` | 100 | ENOENT |
| 074 | `codex-linux-sandbox::all` | `suite::sandbox::daemon_sockets_tests::daemon_sockets_are_hidden_with_network_and_tmp_write_grants` | 100 | ENOENT |
| 075 | `codex-linux-sandbox::all` | `suite::sandbox::daemon_sockets_tests::private_tmp_client` | 0 | 辅助入口 |
| 076 | `codex-linux-sandbox::all` | `suite::sandbox::daemon_sockets_tests::private_tmp_fixture` | 0 | 辅助入口 |
| 077 | `codex-linux-sandbox::all` | `suite::sandbox::daemon_sockets_tests::private_tmp_mount_preserves_daemon_socket_isolation` | 100 | ENOENT |
| 078 | `codex-linux-sandbox::all` | `suite::sandbox::denied_files_tests::sandbox_starts_with_multiple_denied_files::exact_paths` | 100 | ENOENT |
| 079 | `codex-linux-sandbox::all` | `suite::sandbox::denied_files_tests::sandbox_starts_with_multiple_denied_files::globs` | 100 | ENOENT |
| 080 | `codex-linux-sandbox::all` | `suite::sandbox::denied_files_tests::sandbox_starts_with_multiple_denied_files::globs_with_native_fallback` | 100 | ENOENT |
| 081 | `codex-linux-sandbox::all` | `suite::sandbox::denied_files_tests::sandbox_starts_with_multiple_denied_files::globs_with_protected_rg` | 100 | ENOENT |
| 082 | `codex-linux-sandbox::all` | `suite::sandbox::nested_metadata_tests::sandbox_starts_with_nested_writable_metadata::home_cwd` | 100 | ENOENT |
| 083 | `codex-linux-sandbox::all` | `suite::sandbox::nested_metadata_tests::sandbox_starts_with_nested_writable_metadata::symlink_home_cwd` | 100 | ENOENT |
| 084 | `codex-linux-sandbox::all` | `suite::sandbox::nested_metadata_tests::sandbox_starts_with_nested_writable_metadata::symlink_visualization_cwd` | 100 | ENOENT |
| 085 | `codex-linux-sandbox::all` | `suite::sandbox::nested_metadata_tests::sandbox_starts_with_nested_writable_metadata::visualization_cwd` | 100 | ENOENT |
| 086 | `codex-linux-sandbox::all` | `suite::sandbox::nested_metadata_tests::workspace_write_protects_resolved_gitdir_in_another_writable_root::alias_outside_writable_roots` | 100 | ENOENT |
| 087 | `codex-linux-sandbox::all` | `suite::sandbox::nested_metadata_tests::workspace_write_protects_resolved_gitdir_in_another_writable_root::direct` | 100 | ENOENT |
| 088 | `codex-linux-sandbox::all` | `suite::sandbox::root_metadata_tests::root_metadata_symlinks_cannot_reopen_approved_denials` | 100 | ENOENT |
| 089 | `codex-linux-sandbox::all` | `suite::sandbox::sandbox_blocks_codex_symlink_replacement_attack` | 100 | ENOENT |
| 090 | `codex-linux-sandbox::all` | `suite::sandbox::sandbox_blocks_curl` | 100 | ENOENT |
| 091 | `codex-linux-sandbox::all` | `suite::sandbox::sandbox_blocks_dev_tcp_redirection` | 100 | ENOENT |
| 092 | `codex-linux-sandbox::all` | `suite::sandbox::sandbox_blocks_explicit_split_policy_carveouts_under_bwrap` | 100 | ENOENT |
| 093 | `codex-linux-sandbox::all` | `suite::sandbox::sandbox_blocks_getent` | 100 | ENOENT |
| 094 | `codex-linux-sandbox::all` | `suite::sandbox::sandbox_blocks_metadata_writes_inside_writable_root::_aws_config_expects` | 100 | ENOENT |
| 095 | `codex-linux-sandbox::all` | `suite::sandbox::sandbox_blocks_metadata_writes_inside_writable_root::_codex_config_toml_expects` | 100 | ENOENT |
| 096 | `codex-linux-sandbox::all` | `suite::sandbox::sandbox_blocks_metadata_writes_inside_writable_root::_git_config_expects` | 100 | ENOENT |
| 097 | `codex-linux-sandbox::all` | `suite::sandbox::sandbox_blocks_nc` | 100 | ENOENT |
| 098 | `codex-linux-sandbox::all` | `suite::sandbox::sandbox_blocks_ping` | 100 | ENOENT |
| 099 | `codex-linux-sandbox::all` | `suite::sandbox::sandbox_blocks_root_read_carveouts_under_bwrap` | 100 | ENOENT |
| 100 | `codex-linux-sandbox::all` | `suite::sandbox::sandbox_blocks_ssh` | 100 | ENOENT |
| 101 | `codex-linux-sandbox::all` | `suite::sandbox::sandbox_blocks_wget` | 100 | ENOENT |
| 102 | `codex-linux-sandbox::all` | `suite::sandbox::sandbox_ignores_missing_writable_roots_under_bwrap` | 100 | ENOENT |
| 103 | `codex-linux-sandbox::all` | `suite::sandbox::sandbox_inner_stage_rejects_retained_capabilities` | 100 | ENOENT |
| 104 | `codex-linux-sandbox::all` | `suite::sandbox::sandbox_keeps_parent_repo_discovery_while_blocking_child_metadata` | 100 | ENOENT |
| 105 | `codex-linux-sandbox::all` | `suite::sandbox::sandbox_reenables_writable_subpaths_under_unreadable_parents` | 100 | ENOENT |
| 106 | `codex-linux-sandbox::all` | `suite::sandbox::sandbox_rejects_symlinked_synthetic_mount_registry` | 100 | ENOENT |
| 107 | `codex-linux-sandbox::all` | `suite::sandbox::sandbox_reports_codex_symlink_build_failure_without_panicking` | 100 | ENOENT |
| 108 | `codex-linux-sandbox::all` | `suite::sandbox::sandbox_starts_with_denied_tmp_without_exposing_registry` | 100 | ENOENT |
| 109 | `codex-linux-sandbox::all` | `suite::sandbox::sandboxed_command_has_no_effective_or_permitted_capabilities` | 100 | ENOENT |
| 110 | `codex-linux-sandbox::all` | `suite::sandbox::test_dev_null_write` | 100 | ENOENT |
| 111 | `codex-linux-sandbox::all` | `suite::sandbox::test_no_new_privs_is_enabled` | 100 | ENOENT |
| 112 | `codex-linux-sandbox::all` | `suite::sandbox::test_root_read` | 100 | ENOENT |
| 113 | `codex-linux-sandbox::all` | `suite::sandbox::test_timeout` | 100 | ENOENT |
| 114 | `codex-linux-sandbox::all` | `suite::sandbox::test_writable_root` | 100 | ENOENT |

## codex-tui

| 编号 | binary-id | test-name | 退出码 | 结果或现象 |
| --- | --- | --- | ---: | --- |
| 004 | `codex-tui` | `tui::panic_tests::caught_panic_rehides_cursor_before_repainting_and_restores_its_shape` | 100 | 终端输入 |
| 005 | `codex-tui::all` | `suite::resize_reflow::tmux_repeated_resizes_do_not_push_composer_down` | 0 | 缺 tmux |
| 006 | `codex-tui::manager_dependency_regression` | `tui_runtime_source_does_not_depend_on_manager_escape_hatches` | 0 | 通过 |
| 115 | `codex-tui::all` | `suite::daemon_compatibility::incompatible_daemon_can_run_embedded_for_explicit_features` | 100 | EROFS |
| 116 | `codex-tui::all` | `suite::focus_palette::auto_daemon_start_failure_exits_with_manual_fallback_hint` | 0 | 通过 |
| 117 | `codex-tui::all` | `suite::focus_palette::external_editor::external_editors_keep_the_screen_and_return_the_draft` | 0 | 通过 |
| 118 | `codex-tui::all` | `suite::provider_defaults::history_lookup_uses_server_provider_with_local_and_embedded_servers` | 0 | 通过 |
| 119 | `codex-tui::all` | `suite::resize_reflow::tmux_scrolled_composer_resize_preserves_visible_draft_text` | 0 | 缺 tmux |
| 120 | `codex-tui::all` | `suite::resize_reflow::tmux_split_preserves_fresh_session_composer_row_after_resize_reflow` | 0 | 缺 tmux |
| 121 | `codex-tui::all` | `suite::resize_reflow::tmux_width_resize_restore_keeps_visible_content_anchored` | 0 | 缺 tmux |
| 122 | `codex-tui::all` | `suite::worktree_stack::picker_side_worktree_fork_and_cd_run_on_the_production_stack` | 100 | ENOENT |

## codex-app-server

| 编号 | binary-id | test-name | 退出码 | 结果或现象 |
| --- | --- | --- | ---: | --- |
| 011 | `codex-app-server::all` | `suite::v2::account::enterprise_tests::enterprise_login_attempt_lifecycle` | 100 | 线程栈 |
| 012 | `codex-app-server::all` | `suite::v2::connection_handling_stdio::stdio_sigterm_exits_with_open_pipes` | 100 | SIGTERM |
