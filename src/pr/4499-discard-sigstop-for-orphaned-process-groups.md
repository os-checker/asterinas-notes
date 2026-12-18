# PR #4499：孤儿进程组如何处理停止信号

[PR #4499](https://github.com/asterinas/asterinas/pull/4499) 修复了 [Issue #4447](https://github.com/asterinas/asterinas/issues/4447)。后台 Bash 启动作业控制时可能调用 `kill(0, SIGTTIN)`。如果进程组已经成为孤儿，旧实现仍会让整组停止，等待 Bash 退出的父进程也可能一直等下去。

**孤儿进程组仍然会被 `SIGSTOP` 停止。** 根据 [POSIX 信号默认动作](https://pubs.opengroup.org/onlinepubs/9799919799/functions/V2_chap02.html#tag_16_04_03)，只有当 `SIGTSTP`、`SIGTTIN`、`SIGTTOU` 的默认动作会让孤儿进程组中的进程停止时，内核才应丢弃该信号。若程序为信号安装了处理函数，仍应调用它。

## 怎样判断进程组是否为孤儿

按 [POSIX 对孤儿进程组的定义](https://pubs.opengroup.org/onlinepubs/9799919799/basedefs/V1_chap03.html#tag_03_247)，遍历组内成员时，只要找到一个成员，其父进程与它**同会话、不同组**，就能确定整个组不是孤儿进程组。

[回归测试 `orphaned_pgrp.c`](https://github.com/asterinas/asterinas/blob/c0c11790c254fdd3baa831f22df10aff0e357220/test/initramfs/src/regression/process/signal/orphaned_pgrp.c) 利用两个系统调用构造对照场景。

- 子进程调用 `setsid()`，同时创建新会话和新进程组。它是组内唯一成员，父进程还活着，但留在原会话中，因此新组已经是孤儿进程组。
- 子进程调用 `setpgid(0, 0)`，创建新进程组并留在原会话。父进程在同一会话的另一组，因此新组仍有作业控制关系。

## 怎样观察一次停止，又不让测试挂住

测试先通过 `unblock_signals` 清空继承的信号屏蔽集，避免把信号被阻塞误判为内核正确丢弃了信号。随后由父进程调用 `wait_for_child()`（第 18–30 行）。

1. `waitpid(child, &status, WUNTRACED)` 在子进程退出或停止时返回。若只等待退出，错误停止的子进程可能让测试一直阻塞。
2. 如果 `WIFSTOPPED(status)` 成立，就向实际返回的 PID 发送 `SIGCONT`，再用另一个变量 `final_status` 确认子进程正常退出并回收它。
3. 返回**第一次观察到的 `status`**。即使子进程恢复后以 0 退出，调用者仍能发现它曾经停止，并用 `WSTOPSIG(status)` 检查原因。

这解释了为什么测试里既有 `_ret == 0`，又有 `WIFSTOPPED(_ret)`。前者要求第一次就观察到正常退出且退出码为 0，后者要求先观察到停止。这里的 `_ret` 是测试宏保存的函数返回值。

## 五个用例，八项断言

| 用例 | 构造与预期 | 能发现的错误 |
|---|---|---|
| `orphaned_group`（53–60 行） | 在新会话中分别向本组发送三种作业控制停止信号，默认处理时均正常退出。再为 `SIGTTIN` 安装处理函数，检查 `caught == SIGTTIN`。共四项断言。 | 错误停止孤儿组，或过早丢弃信号导致处理函数无法执行 |
| `unconditional_stop`（62–73 行） | 在新会话中发送 `SIGSTOP`，必须观察到由它引起的停止。 | 把例外扩大到所有停止信号 |
| `non_orphaned_group`（75–95 行） | 子进程另建进程组，孙进程继承该组。孙进程向自己发送 `SIGTTIN`，必须停止。 | 只看接收信号的进程，漏掉其他成员与组外父进程的关系 |
| `orphaned_after_parent_exit`（97–126 行） | 等待跨会话收养完成，再向本组发送 `SIGTTIN`，应正常退出。 | 父进程退出后仍沿用旧的父子关系 |
| `stop_during_reparenting`（128–148 行） | 让同会话收养与孙进程给自己发送 `SIGTTIN` 并发发生，必须观察到停止。 | 重新托管期间错误地把仍有作业控制关系的组判为孤儿组 |

第三个用例特意调用 `kill(getpid(), SIGTTIN)`。孙进程和负责等待、恢复它的子进程在同一组，若调用 `kill(0, SIGTTIN)`，两者都会停止。这个场景也说明了为什么内核需要遍历全组：孙进程的父进程就在组内，只有再检查子进程，才能发现它的父进程在同会话的另一组。

## 最后两个用例为什么预期相反

记测试主进程为 P、子进程为 C、孙进程为 G。P 通过 `prctl(PR_SET_CHILD_SUBREAPER, 1, ...)` 成为子收割进程（subreaper）。C 退出后，P 收养 G，所以 P 可以通过 `wait_for_child(-1)` 观察 G 的状态。此时 C 已被回收，G 是唯一剩下的子进程。

### 跨会话收养：等收养完成再发送信号

C 调用 `setsid()`，随后把 G 放入单独的进程组。下图中箭头表示父子关系。

```text
收养前    P（会话 A，组 1） → C（会话 B，组 2） → G（会话 B，组 3）
收养后    P（会话 A，组 1） ───────────────────→ G（会话 B，组 3）
```

收养前，C 和 G 同会话、不同组。收养后，G 的新父进程 P 位于会话 A，组 3 成为孤儿进程组。

测试用管道 EOF 确定发送时机。G 关闭自己的写端，阻塞在读端。C 退出时关闭它继承的写端。P 等到 C 退出后才关闭最后一个写端。此时 G 的 `read()` 返回 0，才执行 `kill(0, SIGTTIN)`。这样无需用 `sleep()` 猜测重新托管何时完成。

### 同会话收养：允许发送信号与退出并发

C 只调用 `setpgid(0, 0)`，G 继承 C 的进程组。

```text
收养前    P（会话 A，组 1） → C（会话 A，组 2） → G（会话 A，组 2）
收养后    P（会话 A，组 1） ───────────────────→ G（会话 A，组 2）
```

收养前，C 的父进程 P 在组外。收养后，G 的父进程 P 在组外。组 2 始终有成员满足“同会话、不同组”的条件，所以无论哪一方先运行，G 都应该被 `SIGTTIN` 停止。

本例刻意不设管道屏障。它允许信号递送和父进程退出重叠，但调度器也可能让其中一方先完成。重复运行有助于覆盖不同执行顺序，无法保证命中特定竞态。

## 与内核锁的关系

[`Process::stop()`](https://github.com/asterinas/asterinas/blob/c0c11790c254fdd3baa831f22df10aff0e357220/kernel/core/src/process/process/mod.rs#L693-L711) 在记录停止状态后才释放 PID 表锁。

```rust
let stopped = self.status.stop_status().stop(sig_num);
drop(pid_table);
if stopped {
    self.wake_up_parent();
}
```

对于三种作业控制停止信号，PID 表锁覆盖孤儿组判断和停止状态更新。若提前解锁，另一线程可能在两步之间改变进程组关系，使停止决定过期。为使这把锁真正有效，[退出路径](https://github.com/asterinas/asterinas/blob/c0c11790c254fdd3baa831f22df10aff0e357220/kernel/core/src/process/exit.rs) 在重新托管子进程和设置僵尸状态时也获取同一把锁。记录停止状态后即可释放锁，再唤醒父进程。`SIGSTOP` 无需判断孤儿状态，因此跳过这次加锁。

## 验证记录

提交 `c0c11790c` 在 Asterinas x86_64 QEMU/KVM 中分别使用 1 个和 4 个 vCPU 运行该测试，各 20 轮，每轮 8 项断言，全部通过。验证范围限于该回归程序。
