# 在 Asterinas 上测试 Codex

2026-12-26 在 x86_64 上复跑 [Asterinas PR #4484](https://github.com/asterinas/asterinas/pull/4484)。
**基线 285 个用例全部通过。另选 12 个基线外用例，1 个通过，10 个失败，1 个因缺少 tmux 提前返回。**
失败中有镜像缺少程序、编译路径失效等环境问题，不能都算作内核缺陷。

环境为 [Asterinas 565f8b6](https://github.com/asterinas/asterinas/tree/565f8b6ab79770b6fd66866fd32b4276b1c193c8)、
[Codex rust-v0.166.0](https://github.com/openai/codex/tree/rust-v0.166.0/codex-rs)、
Rust 1.95.0、cargo-nextest 0.9.136。Linux 容器负责构建，测试进程运行在 QEMU/KVM 的 Asterinas NixOS 客机中，4 vCPU、16 GiB 内存、40 GiB 磁盘。

## 复跑已有镜像

宿主机上已有运行中的 `kernel-dev` 容器，仓库挂在 `/asterinas`。
确认当前提交、镜像及其内置的测试归档匹配后执行：

```bash
docker exec -w /asterinas kernel-dev bash -lc '
  set -e
  test "$(git -c safe.directory=/asterinas rev-parse HEAD)" = 565f8b6ab79770b6fd66866fd32b4276b1c193c8
  test -s target/nixos/asterinas.img
  SMP=4 MEM=16G make run_nixos NIXOS_TEST_SUITE=llm-coding-agents NIXOS_TEST_TIMEOUT=60min
'
```

外层框架只报告一个 `codex_full_suite`。它逐行读取编译进驱动的
[all.txt](https://github.com/asterinas/asterinas/blob/565f8b6ab79770b6fd66866fd32b4276b1c193c8/test/nixos/tests/llm-coding-agents/codex/testcases/all.txt)，
跳过注释和空行，每次只选一个测试。下一次启动会覆盖仓库根目录的 `qemu.log`，应先保存日志。
在宿主机仓库根目录执行以下检查，逐项核对二进制、用例名和顺序：

```bash
python3 - <<'PY'
from pathlib import Path
import re
p = Path('test/nixos/tests/llm-coding-agents/codex/testcases/all.txt')
expected = [tuple(map(str.strip, line.split('|'))) for line in p.read_text().splitlines()
            if line.strip() and not line.lstrip().startswith('#')]
log = re.sub(r'\x1b\[[0-9;?]*[A-Za-z]', '', Path('qemu.log').read_text(errors='replace'))
passed = re.findall(r'PASS +\[ *[.0-9]+s\] (\S+) (\S+)', log)
assert passed == expected and len(set(passed)) == len(expected) > 0
print(len(passed))
PY
```

### 从源码构建

首次在宿主机的 Asterinas 仓库中拉取分支。PR 后续可能更新，复现时以固定提交为准。

```bash
gh pr checkout 4484 -R asterinas/asterinas --branch pr-4484
git rev-parse HEAD
docker exec -it -w /asterinas kernel-dev bash -l
```

以下是容器内的标准构建流程。先构建归档，再生成镜像，否则镜像可能不含 `/opt/codex-tests`。
只调整清单里的开关时可复用已有镜像。

```bash
cd /asterinas
export CARGO_NET_GIT_FETCH_WITH_CLI=true CARGO_NET_RETRY=6
bash test/nixos/tests/llm-coding-agents/codex/build-nextest-archive.sh
ls -lh target/codex/codex-nextest-archive.tar.zst
make nixos NIXOS_TEST_SUITE=llm-coding-agents NIXOS_DISK_SIZE_IN_MB=40960 RELEASE=1
```

本机归档约 1.3 GiB。下载 V8、ICU 的完整 Git 历史很慢，本次用临时 Git 包装脚本按子模块锁定提交浅拉取。
标准安装脚本需要 loop 设备和挂载权限。本机非特权容器报 `losetup: cannot find an unused loop device`，
所以本次没有验证标准安装流程。实际做法是沿用安装器的 `nix-build` 参数构建系统，
用 `nix copy` 复制系统闭包并设置 system profile，再用 `parted` 分出 EFI 和根分区，
用 `mkfs.ext2 -d` 写入根目录。GRUB 首次找不到内核，改用 `grub-mkstandalone` 把内核和 initrd
嵌入 EFI 文件，再用 `mcopy` 放入 FAT 分区后成功启动。测试驱动和 Codex 源码未改动。

## 先分清归档、清单和执行结果

| 集成测试包 | 清单总数 | 基线通过 | 基线未选 |
| --- | ---: | ---: | ---: |
| codex-cli | 214 | 172 | 42 |
| codex-exec | 91 | 88 | 3 |
| codex-tui | 28 | 18 | 10 |
| codex-linux-sandbox | 69 | 7 | 62 |
| codex-app-server | 1,680 | 0 | 1,680 |
| 合计 | 2,082 | 285 | 1,797 |

PR 描述写了 286 个，固定提交的清单和客机日志均为 285 个，占清单的 13.7%。
归档中另有 6,572 个 lib 和 304 个 bin 用例，合计 8,958 个，基线占 3.18%。
这些数量包含 14 个标记为 ignored 的用例（test 9、lib 4、bin 1）。
PR 估算整个 Codex 工作区约有 23,000 个用例，本机只构建了上述五个包。
这些比例表示用例执行范围，不衡量代码覆盖率。

## 在客机里补测单个用例

宿主机执行以下命令，不传测试套件名，直接进入客机。快照模式会在关机时丢弃磁盘写入。

```bash
docker exec -it -w /asterinas kernel-dev bash -lc '
  set -e
  wrapper=$(mktemp)
  trap "unlink $wrapper" EXIT
  printf "%s\n" "#!/bin/sh" "exec qemu-system-x86_64 -snapshot \"\$@\"" > "$wrapper"
  chmod +x "$wrapper"
  QEMU_BIN="$wrapper" SMP=4 MEM=16G make run_nixos
'
```

看到 `root@asterinas` 后，在**客机**执行。下面的 `list` 只枚举测试。
`run` 用精确匹配限制到一个用例，允许显式选中 ignored 测试，并保留成功用例的标准错误输出以识别提前返回。

```bash
a=/opt/codex-tests/archive/target
codex_nextest() {
  local action=$1
  shift
  cargo nextest "$action" --config-file /opt/codex-tests/nextest.toml \
    --binaries-metadata "$a/nextest/binaries-metadata.json" \
    --cargo-metadata "$a/nextest/cargo-metadata.json" \
    --target-dir-remap "$a" --workspace-remap /opt/codex-tests/src/codex-rs "$@"
}
codex_nextest list --message-format json > /tmp/codex-list.json
codex_case() {
  codex_nextest run -E "binary_id(=$1) & test(=$2)" --run-ignored all \
    --no-fail-fast --hide-progress-bar --failure-output immediate --success-output immediate
}
codex_case codex-linux-sandbox proxy_lifecycle::tests::rejects_listener_bound_to_all_interfaces
```

本次自动采集时还在每次 `cargo nextest run` 前加了 `timeout -k 5s 120s`。
完成后在客机执行 `poweroff`。如果内核 panic，客机内的超时命令也无法继续工作，需从宿主机查看 `qemu-serial.log`。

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

### 本机补测结果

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

### 逐例复现

每行独立执行。01、02、04 是 lib 测试，其他为集成测试。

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

### 两组对照实验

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

**11 的线程栈。** 重新启动干净的快照客机，定义上面的函数后，仅改变 Rust 线程栈设置：

```bash
RUST_MIN_STACK=16777216 codex_case codex-app-server::all suite::v2::account::enterprise_tests::enterprise_login_attempt_lifecycle
```

默认日志中的 `fatal runtime error: stack overflow, aborting` 消失，但请求匹配仍失败。
排查时应分别保存 nextest 输出和内核串口日志，避免把测试进程退出当成内核崩溃。

### 下次验证顺序

1. 在 [extra_config.nix](https://github.com/asterinas/asterinas/blob/565f8b6ab79770b6fd66866fd32b4276b1c193c8/test/nixos/tests/llm-coding-agents/extra_config.nix) 中加入 Git、tmux 后重建镜像。此次 `command -v git` 和 `command -v tmux` 都找不到程序。先复测 05、07–09，确认真正进入断言。
2. 修正沙箱可执行文件定位后复测 03。分别记录程序能否启动、命名空间链接能否读取，不要只比较错误码。
3. 对 02 检查描述符传递前后的标志，对 12 跟踪 SIGTERM 后的阻塞位置。只有拿到相应证据，才能判断是否需要新增上游问题。
