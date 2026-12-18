# Asterinas debugfs 设计提案

建议为 Asterinas 增加可独立挂载的 `debugfs`。内核子系统在启动时注册目录、文件权限和读写回调，管理员按需挂载。首个使用者是 [Dynamic Debug][#4465]，它通过两个文件系统提供同一套日志开关。

本文以 [#4479] 的 [原型提交][base] 为基线。该版本已有 procfs 控制文件，尚无 debugfs。希望评审者重点关注首版的注册接口，以及将调试节点的生命周期限定为内核整个运行期是否合适。

## 从排查一次 fchdir 失败开始

应用调用 `fchdir` 失败时，开发者想知道内核实际收到了哪个文件描述符。原型在 `sys_fchdir` 入口用 `debug!` 记录 `raw_fd`。通过 procfs 可以单独开启这条日志，但使用 Linux 常见路径 `/sys/kernel/debug/dynamic_debug/control` 的脚本还找不到它。其他子系统也缺少可以直接注册调试文件的公共接口。

假设 procfs 和 sysfs 已挂载，下面是建议支持的操作。先从目录确认当前构建中 `sys_fchdir` 对应的行号，示例采用第 30 行。

```sh
mount -t debugfs none /sys/kernel/debug
dbg=/sys/kernel/debug/dynamic_debug/control
proc=/proc/dynamic_debug/control
grep 'chdir.rs:' "$dbg"

site='file chdir.rs line 30'
echo "$site =psl" > "$dbg"
grep 'chdir.rs:30 ' "$proc"
# 复现 fchdir 失败，在内核日志中查看 raw_fd。
echo "$site -p" > "$proc"
grep 'chdir.rs:30 ' "$dbg"
umount /sys/kernel/debug
```

第一次回读应看到 `=psl`，表示打印消息并附带源码路径和行号。第二次应看到 `=sl`，表示停止打印并保留格式。两次写入之间，所有进程经过该站点都会触发日志。日志仍由内核 logger 输出，读取控制文件只会列出站点状态。

## 一份状态，两个入口

[Linux Dynamic Debug][linux-dd] 分别注册 procfs 和 debugfs 文件，复用同一组读写函数。Asterinas 可以沿用这个分工。两个入口有各自的 inode、权限和打开文件偏移，读写最终访问同一份 OSTD 站点目录。

| 时机 | 负责的组件 | 对示例的影响 |
|---|---|---|
| 内核初始化 | sysfs 提供空挂载点，debugfs 注册文件系统类型，Dynamic Debug 注册目录 | 即使暂不挂载，procfs 也能控制第 30 行 |
| 挂载和查找 | VFS 在挂载点接入 debugfs 的根目录，按路径查找文件 | `control` 对应注册时提供的读写回调 |
| 写入 | VFS 检查访问权限，Dynamic Debug 检查能力、解析命令并选择站点 | OSTD 在配置锁下更新第 30 行 |
| 执行和回读 | 日志调用点检查站点开关，两个入口读取相同的标志 | 从 procfs 可以看到 debugfs 刚写入的 `=psl` |
| 卸载 | VFS 移除这次挂载，内核保留注册树和站点 | 重挂后可见卸载期间通过 procfs 做的修改 |

卸载不会停止已开启的日志。若要结束排查，应先显式关闭相应站点。

## 文件系统如何接入 VFS

沿用 Asterinas [configfs][configfs] 的做法，在 sysfs 的 `/sys/kernel` 下注册空节点 `debug`，将 `debugfs` 作为单独的文件系统类型注册。管理员也可以选择其他挂载点。所有挂载共享一个文件系统实例和一棵目录树。这样不需要在每次挂载时重新执行子系统初始化，也避免重复注册。

目录树复用 `aster-systree`。一个子系统对应根下的一个目录，目录中的普通文件对应命名属性。[SysTreeInodeTy][inode] 已提供目录查找、遍历和 inode 元数据。debugfs 单独实现文件的 `read_at` 和 `write_at`，将偏移和用户缓冲区交给回调，保留原始内核错误码。这样可以支持超过一页的站点目录和带有多条命令的写入。

直接在 sysfs 下放一个同名文件也能让脚本打开路径，但无法独立挂载、控制整棵调试树的可见性或区分文件系统类型。将文件链接到 procfs 又会让调试接口依赖调用者所在挂载命名空间中的 `/proc`。

## 子系统如何注册

首版使用静态文件表，一次注册整个目录。下面省略了错误处理之外的初始化代码。

```rust
debugfs::register_dir(
    "dynamic_debug",
    &[debugfs::DebugFile {
        name: "control",
        perms: SysPerms::DEFAULT_RW_ATTR_PERMS,
        read_fn: read_control,
        write_fn: write_control,
    }],
)?;
```

每个回调接收字节偏移和 `VmWriter` 或 `VmReader`，返回实际传输的字节数或内核错误。目录在文件表构造成功后才接入根节点。重复注册同名目录应失败，原有目录继续可用。用户空间不能创建调试节点。

首版只在启动期间注册。文件表和回调具有静态生命周期，打开文件期间不会发生节点注销。这个限制适合始终存在的日志站点。若将来支持热插拔设备，需要另外定义移除节点后已有文件描述符的行为，以及在途回调如何持有设备引用。

## 权限与命令语义

debugfs 根目录归 root 所有，权限为 `0700`，子目录为 `0755`，示例中的控制文件为 `0644`。路径访问仍受父目录权限限制。procfs 保持原有权限。两个入口在每次写入时都检查初始用户命名空间中的 `SYS_ADMIN`，防止仅凭已打开的文件描述符修改内核日志配置。

命令语义归 Dynamic Debug 所有。两个入口共用以下规则。

- **读取。** 每行列出编号、文件和行号、Rust 模块路径及标志。支持从指定偏移继续读。并发更新期间，多次读取不保证构成同一时刻的快照。
- **选择。** `module`、`file`、`line` 每种最多出现一次，取交集。省略条件时作用于全部站点。单独写入 `+p` 会开启所有已登记站点。
- **更新。** 每条命令以一个动作结束，`+` 添加、`-` 删除、`=` 替换标志。`p` 控制打印，`m/f/s/l/t/d` 分别选择模块、函数、路径、行号、线程及栈回溯。全局 Off 清除打印位，尝试开启匹配站点返回 `EPERM`。
- **批量写入。** 每次写入独立处理，最多 4095 字节，超限返回 `E2BIG`。用换行或分号分隔命令。非法命令返回 `EINVAL`，后续命令继续执行，最终报告最后一个错误。单条命令在配置锁下更新，另一入口的写者可以在两条命令之间插入更新。

## 兼容范围与验证

首版对齐 [Linux debugfs][linux-fs] 的文件系统类型、常用挂载路径及按文件分发读写的模型。暂不提供挂载选项 `uid`、`gid`、`mode`，也不支持动态删除、嵌套注册和标量辅助接口。调试文件的具体内容由各子系统定义。

验收时在独立 guest 中运行上面的示例，再让两个入口分别执行相同的 Dynamic Debug 回归。验证目录遍历、偏移读取、非法输入、超长写入和非特权访问。卸载期间通过 procfs 改变标志，重新挂载后核对变化。最后从串口检查开启、关闭和再次开启时实际产生的 `raw_fd` 消息，避免只验证目录显示。

在 `make run_kernel AUTO_TEST=regression` 中，guest 和宿主分别负责以下检查。

1. **guest 先测 procfs。** `fs/run_test.sh` 运行 `./procfs/dynamic_debug`。权限用例先打开控制文件，再降权并尝试写入，验证回调会拒绝通过继承的描述符修改配置。
2. **guest 再测 debugfs。** `fs/debugfs/dynamic_debug.sh` 验证挂载权限、双向读写和重挂，然后设置 `TEST_DEBUGFS=1` 复用同一份 C 用例。脚本退出时卸载 debugfs。
3. **宿主检查实际输出。** guest 回归成功后，Makefile 执行 `python3 test/check_dynamic_debug.py qemu.log --backend both`。两轮分别使用 98101 至 98107 和 98201 至 98207，因而可以共用一份日志。每轮第四次调用必须静默，其他六条消息的顺序和字段必须匹配。任一轮缺失、重复或输出不符都使任务失败。

[#4465]: https://github.com/asterinas/asterinas/issues/4465
[#4479]: https://github.com/asterinas/asterinas/pull/4479
[base]: https://github.com/os-checker/asterinas/tree/9d54e6c0f046322724a31064f7ceacefd3efcd2f
[configfs]: https://github.com/os-checker/asterinas/tree/9d54e6c0f046322724a31064f7ceacefd3efcd2f/kernel/core/src/fs/fs_impls/configfs
[inode]: https://github.com/os-checker/asterinas/blob/9d54e6c0f046322724a31064f7ceacefd3efcd2f/kernel/core/src/fs/utils/systree_inode.rs
[linux-dd]: https://github.com/torvalds/linux/blob/master/lib/dynamic_debug.c
[linux-fs]: https://docs.kernel.org/filesystems/debugfs.html
