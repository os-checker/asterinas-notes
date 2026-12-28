# 跟踪表之外的原始诊断

2026-12-26 核对 [Asterinas #4355](https://github.com/asterinas/asterinas/issues/4355) 正文和评论。
这里的“未列入”只表示跟踪表没有单列这个失败原因，不能排除其他 issue 已有讨论。
按**失败位置和症状**比对，不能只按用例名去重。编号对应[补测明细](cases.md)。

- [原始输出摘录](failures.txt)保留 108 个失败和 4 个 tmux 提前返回用例的测试输出。
- [对照输出摘录](controls.txt)保留 56 次路径对照、6 次组合对照和 1 次可写目录对照。
  文本去掉终端控制序列、重复摘要和行尾空白，保留测试名、错误码、源文件位置与断言。下文另附首批对照的关键行。

## 可独立复现的系统调用差异

**002 · 收到的监听描述符缺少 FD_CLOEXEC。** 跟踪表将
[这个用例](https://github.com/openai/codex/blob/rust-v0.166.0/codex-rs/linux-sandbox/src/proxy_lifecycle_tests.rs#L27-L49)
关联到 [SO_PROTOCOL #4359](https://github.com/asterinas/asterinas/issues/4359)。
本次程序已通过接收阶段，失败在第 37 行的描述符标志比较。
[接收代码](https://github.com/openai/codex/blob/rust-v0.166.0/codex-rs/linux-sandbox/src/proxy_lifecycle.rs#L63-L68)
向 recvmsg 传入了 `CMSG_CLOEXEC`。

```text
    Diff < left / right > :
     (
         127.0.0.1:32768,
         FdFlags(
    <        0x0,
    >        CLOEXEC,
         ),
     )
```

在 Linux 宿主机和 Asterinas 客机分别运行同一段代码。通过 Unix 域套接字传递 TCP 监听描述符，
只改变 recvmsg 的 flags，随后用 fcntl 读取接收端标志。这里的 `0x40000000` 为 Linux 的 `MSG_CMSG_CLOEXEC`。

```python
import array
import fcntl
import os
import socket

for flags in [0, 0x40000000]:
    a, b = socket.socketpair()
    with a, b, socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        sock.listen()
        rights = array.array("i", [sock.fileno()])
        a.sendmsg([b"x"], [(socket.SOL_SOCKET, socket.SCM_RIGHTS, rights)])
        data, anc, _, _ = b.recvmsg(1, socket.CMSG_SPACE(4), flags)
        fd = array.array("i", anc[0][2])[0]
        print("recvmsg flags=%#x F_GETFD=%d" % (flags, fcntl.fcntl(fd, fcntl.F_GETFD)))
        os.close(fd)
```

Linux 输出：

```text
recvmsg flags=0x0 F_GETFD=0
recvmsg flags=0x40000000 F_GETFD=1
```

Asterinas 输出：

```text
recvmsg flags=0x0 F_GETFD=0
recvmsg flags=0x40000000 F_GETFD=0
```

这组结果可以独立提交给上游。它验证了接收端标志差异，尚未定位具体内核实现。

## 同一个用例出现了另一种失败

**011 · 企业登录子进程栈溢出。** #4355 记录的是持锁缺页引发的内核 panic 和 SO_REUSEADDR。
原镜像这次在 `app-server/tests/suite/v2/account_enterprise_tests.rs:200:9` 报出：

```text
    thread 'suite::v2::account::enterprise_tests::enterprise_login_attempt_lifecycle' (404) has overflowed its stack
    fatal runtime error: stack overflow, aborting
```

仅将 `RUST_MIN_STACK` 设为 16777216 后，子进程在 wiremock 的请求验证处失败：

```text
    Verifications failed:
    - Mock #9.
        Expected range of matching incoming requests: == 1
        Number of matched incoming requests: 0
```

这说明增大线程栈后能走得更远。尚不能确定栈需求来自测试、工具链还是客机，也不能仅凭未命中断言推断网络故障。
[首批对照命令](initial.md)可分别复现。两次均未观察到内核 panic。

## 镜像和测试环境

### 二进制内嵌路径失效

**003 · 两个不同的 ENOENT。** 原始错误在 `managed_proxy.rs:157`，此时尚未访问命名空间：

```text
    sandbox command should execute: Os { code: 2, kind: NotFound, message: "No such file or directory" }
```

补上 `/asterinas/target/codex/target` 指向归档 target 的软链接后，才到达 #4355 已列的
[缺少 PID 命名空间入口 #4610](https://github.com/asterinas/asterinas/issues/4610)：

```text
    read caller PID namespace: Os { code: 2, kind: NotFound, message: "No such file or directory" }
```

第二批中另有 56 个沙箱用例报 ENOENT。只补上述路径后逐项重跑，详见对照文本的 `linked`：

| 重跑结果 | 项数 | 解读 |
| --- | ---: | --- |
| FAIL，含创建命名空间失败 | 21 | 与 #4362 的症状相关 |
| FAIL，仍含 No such file | 3 | 需要继续确定缺失对象 |
| FAIL，其他错误 | 16 | 包括代理连接超时、状态字段缺失和断言失败 |
| PASS，但包含创建命名空间失败 | 7 | 拒绝类测试可能因更早的错误而满足退出码检查 |
| PASS，明确打印 skipping | 3 | 缺少前置条件 |
| PASS，未见上述两类提示 | 6 | 尚未逐条确认测试意图 |

例如 098 的 `sandbox_blocks_ping` 即使返回 PASS，日志也显示 bwrap 在创建命名空间时已失败。
这不能证明 ping 按预期策略被阻止。对照中还观察到以下现象，暂不归为独立内核缺陷：

```text
    sandbox should establish its proxy connection: Elapsed(())
    test process status should expose its seccomp filter count
    bubblewrap is unavailable: no system bwrap was found on PATH and no bundled codex-resources/bwrap binary was found next to the Codex executable
```

客机交互 shell 的 `command -v bwrap` 和 `bwrap --version` 分别返回
`/run/current-system/sw/bin/bwrap` 和 `bubblewrap 0.11.2`。需单独检查测试子进程的 PATH 和程序探测条件。
`grep -E "Seccomp|NoNewPrivs|CapEff" /proc/self/status` 只返回 CapEff 行。缺少计数字段与 #4355 所列 seccomp 能力有关，但两者要分别验证。

### 只读源码和快照内容

**030、031、055、115** 均出现 `ReadOnlyFilesystem`（30）。055 在源码目录内创建临时目录失败。
只把 `--workspace-remap` 切到[可写副本](run.md)后，055 通过，见对照文本的 `write`。

另三项在写入 `.snap.new` 前先出现了快照差异。030 和 031 的实际版本号与预期不同：

```text
        1       │-Codex Doctor v0.0.0
              1 │+Codex Doctor v0.166.0
```

115 的终端警告缺少后半句：

```text
        1       │-⚠ Running without the shared background server: This session requires api_key_model_discovery to be enabled.
              1 │+⚠ Running without the shared background server: This session requires
```

即使同时补软链接并映射可写源码（`follow`），这三项仍向 `/nix/store/…` 写快照，返回 EROFS。
需要分别检查测试期望与快照输出位置，避免把只读错误当作唯一原因。

### 缺少工具和未定因错误

**007、008** 在初始化 Git 仓库时失败。客机 `command -v git` 没有找到程序。

```text
    Failed to spawn cd "/tmp/.tmpRFi8np" && "git" "init" "--quiet": No such file or directory (os error 2)
    Error: initialize test git repository
```

**005、119–121** 虽然返回 PASS，但都没有执行窗口调整。005 的成功输出对照如下：

```text
    skipping resize smoke because tmux is unavailable
```

**058、075、076** 分别依赖 `CODEX_TEST_HANDOFF_LABEL`、`CODEX_TEST_DAEMON_SOCKET` 和 `CODEX_TEST_PRIVATE_TMP`。
直接调用时没有父测试准备的上下文，代码允许提前返回。参见
[handoff_client](https://github.com/openai/codex/blob/rust-v0.166.0/codex-rs/linux-sandbox/tests/suite/managed_proxy.rs)
和 [private_tmp 系列](https://github.com/openai/codex/blob/rust-v0.166.0/codex-rs/linux-sandbox/tests/suite/daemon_sockets_tests.rs)。

**其余 ENOENT 不宜批量归因。** 原镜像有 92 项首先表现为 ENOENT（不含 007、008）。
其中 57 项来自沙箱，另 35 项来自 CLI、Exec 和 TUI。比如 010 在补路径后仍只给出以下信息：

```text
    Error: No such file or directory (os error 2)
```

应先捕获失败调用和目标路径，再判断是否属于已报告的 getcwd、procfs 或外部工具问题。
001 的通配地址绑定、004 的 PTY 输入以及 012 的 SIGTERM 超时等已有相关记录，参见[首批结果](initial.md)。
