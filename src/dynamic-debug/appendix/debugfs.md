# Linux DebugFS 总结

## 定位

DebugFS 是 Linux 内核开发者向用户空间临时暴露调试信息和调试操作的轻量接口。它是一个虚拟文件系统，通常挂载在 `/sys/kernel/debug`：

```sh
mount -t debugfs none /sys/kernel/debug
```

它与其他内核文件系统的分工不同：`/proc` 主要呈现进程和内核状态，`sysfs` 面向设备/内核对象并遵循较严格的属性模型（通常一个文件一个值）；DebugFS 不规定统一的数据模型，驱动和子系统可按调试需要建立目录、文件以及读写行为。

**DebugFS 不承诺稳定的用户 ABI。** 文件名、格式和语义可随内核版本改变，因此不应让生产用户空间程序依赖它。现实中已有接口可能被工具使用，维护者仍应谨慎设计，避免无谓破坏。它是通用调试接口，不是日志系统，也不负责筛选某条日志调用点。

## 编程模型

代码包含 `<linux/debugfs.h>`，创建目录，再在其中创建文件。最通用的接口是 `debugfs_create_file()`：驱动提供权限位、私有数据和 `file_operations`，用读写回调定义文件行为。内核也提供创建整数、布尔值、原子值、数组、二进制 blob、寄存器转储和 seq_file 等常用对象的辅助函数。模块还可以创建自己的目录树与符号链接。

入口通常通过 `CONFIG_DEBUG_FS` 控制；未启用时，创建接口会报告设备不可用（文档所述为 `ERR_PTR(-ENODEV)`），调用方应正确处理创建失败。debugfs API 对模块导出为 GPL-only。

挂载根目录默认仅 root 可访问；挂载时可以使用 `uid`、`gid`、`mode` 调整权限。每个节点的访问权限还由创建时设置的 mode 控制。权限设置并不能替代对写回调的安全审查：写入调试文件可能改变硬件、内核状态或触发操作。

## `fs/debugfs` 实现设计

本节依据本机 `~/linux/fs/debugfs/` 的实现，主要涉及 `inode.c`、`file.c`、`internal.h` 和 `Makefile`。整体结构是一个精简的内存型伪文件系统：DebugFS 提供 VFS 节点、dentry/inode 管理、权限和 file-operation 分发；实际文件内容和读写行为由注册该节点的子系统回调负责。它没有一套通用的数据存储层。

### 文件系统注册与挂载

`Makefile` 将实现拆为 `inode.o` 和 `file.o`，仅在 `CONFIG_DEBUG_FS` 下编译。初始化时，`inode.c` 注册名为 `debugfs` 的 `file_system_type`，并在 sysfs 的 kernel 对象下创建 `/sys/kernel/debug` 挂载点。启动参数 `debugfs=off` 可关闭该功能；配置启用时默认注册。debugfs 使用单一 superblock（`get_tree_single()`），首次创建节点时通过 `simple_pin_fs()` 保持文件系统挂载实例存在，删除节点时相应释放引用。

挂载参数由 fs_context 解析，支持 `uid`、`gid`、`mode` 和 `source`。默认根目录 mode 为 `0700`；挂载/重新配置时可调整根 inode 的属主和权限。实现还在 kernel lockdown 状态下限制修改 debugfs 节点的 mode/uid/gid，并在打开文件时对可能写入、ioctl、mmap 等可改变状态的接口执行 lockdown 检查。

### 节点与 inode 表示

`debugfs_create_dir()`、文件创建接口、符号链接和 automount 接口最终在同一棵 dentry 树下创建节点。实现使用通用 `simple_*` VFS 辅助函数处理查找、创建、移除和匿名 superblock 的常见工作；创建时分配专用 inode，并将调用方传入的 `data` 放入 `inode->i_private`，供文件操作回调取得对象上下文。

`debugfs_inode_info` 嵌入 VFS inode，并额外保存真实 `file_operations` 或较轻量的 `debugfs_short_fops`、辅助数据以及 automount 回调。inode 的操作表由节点类型决定：普通文件、目录和符号链接分别使用对应 inode operations；目录查找委托 `simple_lookup`，符号链接通过 `simple_get_link` 解析。DebugFS 也允许创建自动挂载点，路径遍历进入该节点时才调用注册的 automount 函数。

创建接口返回 `dentry`，错误以 `ERR_PTR` 表示；debugfs 不可用时，创建路径会失败。DebugFS 通常是驱动的可选诊断功能，调用方应能在节点创建失败时继续正常工作。调用方负责记录成功创建的节点，并在对象销毁或模块卸载时移除。

### 接入 VFS 的完整路径

DebugFS 并不绕过 VFS，也不是用户态直接调用驱动回调。它先把自身注册成 VFS 可识别的文件系统类型，再创建常驻的 superblock 和根 dentry；驱动通过 DebugFS API 把自己的目录/文件节点挂入这棵 dentry 树。用户态访问时，路径查找和权限检查由 VFS 按常规流程完成，找到 DebugFS inode 后再调用其 inode/file operations。

```text
mount -t debugfs → VFS 找到 debugfs 的 file_system_type
                 → 建立/复用 DebugFS superblock 和根 dentry

debugfs_create_file() → 创建 dentry + inode
                      → inode 保存私有数据和驱动 fops
                      → inode 的 fops 指向 DebugFS proxy

open/read/write       → VFS 路径查找与权限检查
                      → DebugFS proxy 做生命周期/安全检查
                      → 转发到驱动提供的 fops
                      → 驱动回调生成或消费数据
```

因此 VFS 负责统一的挂载、路径解析、文件描述符和系统调用分发；DebugFS 负责把调试节点接入这些 VFS 抽象并安全转发操作；驱动负责节点的数据语义和实际读写。节点通常是内存中的伪文件，不对应磁盘数据块；一次读取实际执行内核回调，输出可能是实时状态而非预先存放的文件内容。

### 文件操作代理与生命周期保护

安全版 `debugfs_create_file()` 不会直接把调用方的 `file_operations` 装到 inode 上，而是先安装 DebugFS 自己的 proxy fops。打开文件时，proxy 检查节点是否已移除、执行 lockdown 检查、持有模块 fops 引用，再将对应回调转发给真正的 fops。后续 read/write/llseek/poll/ioctl 等操作也由 proxy 包装。

为防止节点被移除时回调仍在访问驱动私有数据，`file.c` 为每个文件的操作维护 active-user 引用计数。一次代理操作先调用 `debugfs_file_get()` 增加活动引用，完成后调用 `debugfs_file_put()` 释放；`debugfs_remove()` 递归删除目录树时等待活动操作排空，再允许调用方释放关联数据。对于可能阻塞的操作，还提供 cancellation 注册机制：移除节点时可以调用已注册的取消回调，避免删除过程无限等待硬件或异步任务。

历史兼容接口 `debugfs_create_file_unsafe()` 不由核心保护 open 之后的回调与移除竞态；使用者需在回调中自行配对 `debugfs_file_get()` / `debugfs_file_put()`。名字中的 `unsafe` 指这个生命周期保护责任，不表示可以忽略通常的内存安全、锁或输入校验要求。现代实现还提供 full/short 两类文件操作接口，分别适配完整 VFS `file_operations` 和更简单的读写回调集合。

### 值属性辅助接口

`file.c` 将整数、布尔值、原子值、数组等便捷接口实现为一组通用 fops 和属性读写函数，再复用文件节点创建逻辑。例如 `debugfs_create_u32()` 根据 mode 选择可读写、只读或只写的回调，并将变量指针作为私有数据；读取时格式化为文本，写入时解析文本并更新变量。它们是对“单个值文件”模式的便捷封装，不是 DebugFS 的强制数据模型。

这些简化 helper 常使用 unsafe 创建路径，因为其回调只访问调用方提供的简单值指针；调用方仍须保证该指针在文件存在期间有效，并处理与其他内核代码并发读写造成的数据竞争。需要复杂状态、对象引用或可阻塞操作时，应使用完整自定义 fops，并正确采用生命周期保护。

### 设计上的主要取舍

- **复用 VFS/simple helpers**：DebugFS 专注于把节点接入 VFS，并将行为交给组件回调，保持核心层小而通用。
- **默认根目录收紧访问**：默认 `0700`，同时允许管理员用 mount options 调整根目录属主和权限；每个子节点还可设置自身 mode。
- **移除与回调并发安全**：proxy fops、活动引用、等待排空和可选 cancellation 避免对象已释放后仍执行回调。
- **开发者负责语义和对象有效期**：核心不会替驱动序列化内部状态，也无法推断 `i_private` 对象的锁和生命周期。
- **可选能力而非功能依赖**：debugfs 未启用、未初始化或节点创建失败时，设备/内核的正常功能不应因此失败。

## 生命周期和使用约束

DebugFS 不会自动替创建者回收目录项。模块卸载或设备销毁时必须移除自己建立的节点，否则回调可能引用已释放的数据，造成悬空指针和内核故障。`debugfs_remove()` 会递归移除指定节点下的内容；旧的 `debugfs_remove_recursive()` 已是弃用别名。创建失败、重复初始化和部分创建成功后的清理也应纳入生命周期设计。

辅助函数虽简化了常见文件，但数据并非天然安全或一致：维护者需要处理并发访问、对象存活期、锁、用户输入校验、部分读写和错误返回。对于需要长期稳定、跨版本兼容的配置或状态接口，应评估 sysfs、procfs 或正式 ioctl/netlink ABI 等更合适的机制，而不是因为 DebugFS 实现方便就把它当成产品接口。

## 与 Dynamic Debug 的关系

Dynamic Debug 是日志调用点的目录与运行时控制机制；DebugFS 是可供内核组件发布任意调试文件的虚拟文件系统。Linux 的 Dynamic Debug 可以把控制文件放在 debugfs 的 `dynamic_debug/control`，但通常也提供 `/proc/dynamic_debug/control`。因此 debugfs 是 Dynamic Debug 的一种承载入口，不是 Dynamic Debug 的核心机制；即使没有挂载 debugfs，只要 proc 控制入口可用，仍可控制动态调试日志。

这两个路径操作同一份 Dynamic Debug 状态，不是两套控制机制。`/proc/dynamic_debug/control` 通常无需额外挂载调试文件系统；`/sys/kernel/debug/dynamic_debug/control` 则要求 debugfs 启用并挂载。两者权限取决于系统权限策略、挂载选项和文件权限，不能简单认为“debugfs 永远只有 root 可访问”或“放到 procfs 就不需要受限权限”。Dynamic Debug 控制全局内核日志点，通常仍应作为特权操作管理。

### DebugFS 控制文件的常见用途

DebugFS 适合呈现结构复杂、主要供开发诊断使用、没有必要承诺稳定 ABI 的内核状态和操作。例如网卡驱动可能提供：

```text
/sys/kernel/debug/my_netdev/
├── ring_state          # RX/TX 队列指针、待处理描述符等
├── registers           # 设备寄存器转储
├── last_error          # 最近错误和内部诊断信息
└── inject_rx_timeout   # 写入后触发一次错误路径测试
```

其他常见用途包括查看驱动统计、错误记录、寄存器或较大的二进制/文本转储，读写仅用于调试的设置，以及错误注入或故障模拟。日志适合记录离散事件；DebugFS 更适合让诊断者主动读取当前状态或请求一次特定转储/操作。可写调试文件可能改变硬件或内核状态，仍须进行权限控制、输入校验和并发/生命周期处理。

“开发者定义接口”的意思是：DebugFS 不强制每个文件采用统一对象模型或格式。驱动作者可以用文件名、文本/二进制格式和读写语义表达本组件的内部状态。例如 `ring_state` 可输出多行队列数据，`inject_rx_timeout` 可通过写入触发操作；另一个驱动可以有完全不同的文件布局。相对地，sysfs 倾向以设备/内核对象及简单属性组织数据，一个属性文件表达一个值，并要求接口具有更明确的用户空间语义。若用户态程序需要长期依赖某项状态或控制，应设计正式且兼容的 ABI，而非仅因 DebugFS 方便就把它放在那里。

### 与 printk、Dynamic Debug、ftrace 的边界

| 机制 | 负责什么 | 典型问题 |
|---|---|---|
| `printk` / `pr_info` 等 | 将消息写入内核日志缓冲区；用户态可通过 `dmesg`、`/dev/kmsg` 等读取 | “内核输出了哪些消息？” |
| Dynamic Debug（dyndbg） | 运行时启用/禁用源码中已有的 `pr_debug()`、`dev_dbg()` 等调用点 | “让某模块/文件/函数里哪些预置调试语句执行？” |
| ftrace | 记录函数调用、tracepoint 等运行时轨迹，供分析顺序、时序和耗时 | “实际调用了哪些函数/事件，顺序和耗时如何？” |
| DebugFS | 为内核组件提供任意形态的调试文件，可读状态、转储数据或执行调试操作 | “当前内部状态是什么，能否导出完整转储或触发诊断操作？” |

启用 dyndbg 后，打印出的消息仍进入 printk 日志路径；dyndbg 控制文件本身不是日志数据读取接口。DebugFS 也不是日志系统，尽管某个子系统可以选择通过 DebugFS 导出调试数据。ftrace 则有独立的 trace buffer 和控制接口，不等同于 printk 日志。

### tracefs：专用于 tracing 的文件系统

ftrace 最初将 tracing 接口放在 DebugFS 的 `tracing/` 子目录。随着 tracing 成熟，内核在 Linux 4.1（2015 年）加入独立的 tracefs，通常位于 `/sys/kernel/tracing`。拆分主要有两个原因：系统可以启用 tracing 而不必同时启用/挂载包含其他调试接口的 DebugFS；trace instances 需要创建、删除目录，tracefs 能提供 tracing 所需的文件系统行为，而旧 DebugFS 接口并不适合承担这些操作。

为兼容旧工具，内核曾在访问 `/sys/kernel/debug/tracing` 时自动把 tracefs 挂载到该位置。因此旧路径看起来像是 DebugFS 的一部分，实际 tracing 接口由 tracefs 提供。内核从 2025 年开始弃用这一自动兼容路径，并计划于 2030 年移除；新工具应使用 `/sys/kernel/tracing`。访问旧路径时出现“Automounting of tracing to debugfs is deprecated”提示，表示触发了旧路径自动挂载。

## 使用场景选择

- 需要在源码中增加一条可筛选的调试日志：用 `pr_debug()` / `dev_dbg()` 配合 Dynamic Debug。
- 需要保存并读取高频函数/事件轨迹、分析调用顺序或延迟：用 ftrace/tracefs。
- 需要查看驱动当前内部数据、寄存器、队列、统计或导出大块转储，或触发专用诊断操作：可用 DebugFS。
- 需要稳定供用户空间产品使用的设备属性或控制：使用适当的正式 ABI（常见为 sysfs 属性），不要依赖 DebugFS 的非稳定接口承诺。

Dynamic Debug 的双入口也有明确历史：它最初只使用 DebugFS。2020 年，考虑到不少生产系统关闭 DebugFS，却仍需要运行时调试，内核增加 `/proc/dynamic_debug/control`。最终补丁版本选择同时创建 procfs 和 debugfs 入口以保留旧路径。因此今天 debugfs 入口对 dyndbg 并非技术必需；procfs 可用时即可进行控制，debugfs 路径主要承担兼容和已有工作流入口的作用。

对 Asterinas 设计的启示：若目标只是提供 Dynamic Debug 控制，不必先实现完整 DebugFS。可先以已有或更小范围的受控接口承载目录和命令；若未来要给多个子系统提供临时、非稳定的调试视图，再把 DebugFS 作为独立文件系统能力讨论。任何入口都要明确权限、对象生命周期和用户态 ABI 稳定性。

## 参考

- Linux `Documentation/filesystems/debugfs.rst`
- Linux `Documentation/admin-guide/dynamic-debug-howto.rst`
- Linux `include/linux/debugfs.h`、`fs/debugfs/`
- Linux `Documentation/trace/ftrace.rst`、`fs/tracefs/`
- [Dynamic Debug 增加 procfs 入口的补丁讨论](https://lists.openwall.net/linux-kernel/2020/02/09/66)
- [tracefs 引入补丁讨论](https://lkml.rescloud.iu.edu/hypermail/linux/kernel/1501.3/01233.html)
- [弃用 tracefs 在 DebugFS 下自动挂载的补丁说明](https://lkml.iu.edu/hypermail/linux/kernel/2507.2/08701.html)
