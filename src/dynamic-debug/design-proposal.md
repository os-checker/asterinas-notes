# Asterinas Dynamic Debug 设计提案

- 状态：待讨论的设计提案
- 设计基线：本地 Asterinas `main`（`82be03a4d`）
- 原型参考：本地 `dynamic-debug`（基于 `3e4de2230` 的站点标志位版本）
- 相关议题：[#2941]、[#4122]
- 实施路线：[路线图][roadmap]
- English version: [design-proposal-EN.md][english]

## 概要

本提案为 Asterinas 增加可在运行时按调用点筛选的 Debug 日志。第一阶段以静态目录和原子 gate 建立可用的控制语义；待 [#4122] 的通用 runtime patch 机制合入并通过安全验证后，将 x86_64 热路径替换为静态分支。这两个阶段共享目录、选择器和标志操作，因此能测量替换前后的真实收益。设计尚待维护者讨论。

## 背景

排查一次 `accept` 失败时，开发者可能只需要 `accept.rs` 里的几条 Debug 日志。全局开启 Debug 会让其他路径的日志一并涌入，淹没所需信息。Dynamic Debug 让开发者在运行时开启选定的 `debug!` 调用点，复现问题后再关闭。这项控制作用于源码中的调用点，任何进程经过已开启的站点都会触发其日志。

## 目标与范围

- **日志层**由 OSTD 登记 `debug!` 站点并逐点控制输出。先支持原子开关，再评估 x86_64 静态分支优化。
- **接口层**通过 `/proc/dynamic_debug/control` 列出站点，并支持按模块、文件或行号启停，也可一次开关全部站点。

## 设计概览

Dynamic Debug 分成日志层和接口层。日志层由 OSTD 管理调用点、开关状态和日志执行路径。接口层由 kernel 的 procfs/VFS 接收命令，把选择器匹配到 OSTD 目录中的站点，再提交标志更新。首期用原子状态交付这套控制语义。静态分支是日志层的后续优化，使用同一套目录和控制命令，并独立验收安全性及性能。详细阶段安排见[路线图][roadmap]。

### 日志层

#### 站点状态

每次 `debug!` 展开登记一个 `LogSite`，记录 Rust 模块路径、文件、行号和状态。状态保存一组 `DebugFlags`，包括打印开关和输出所需的附加标志。链接器保留 `.log_sites`，OSTD 通过段边界建立目录，因此从未执行的站点也可枚举。目录序号只在本次启动有效，同一 `file:line` 可以对应多个站点。用户接口展示源码位置和标志，代码地址留在 OSTD 内部。链接产物还需要核对段对齐、记录连续性，以及泛型、内联和 LTO 对站点和执行槽的影响。

#### 打印规则

假如全局日志级别是 Info，开发者想开启 `accept.rs` 的 Debug 日志。开关必须放在调用点，因为 logger 收到 `Record` 时，格式参数已经求值。一个启用的 Debug 站点才构造 `format_args!` 和 `Record`，再交给现有 logger。关闭时，像 `debug!("peer = {:?}", inspect_peer())` 这样的调用会跳过 `inspect_peer()`。

首期支持标志控制日志内容。`p` 决定是否生成记录。站点开启后，`m`、`f`、`l`、`t`、`s` 分别请求附加模块名、函数名、源码行号、线程 ID 和源文件名，`d` 请求附加栈回溯。模块、文件和行号来自调用点，线程 ID 和栈回溯在生成记录时取得。函数名需要显式提供或由编译期机制提取，模块路径仍作为模块名显示。只有通过站点开关后，才收集这些附加信息。

通用 `log!` 继续在格式化前检查编译期上限 `STATIC_MAX_LEVEL` 和运行时全局级别。这个规则也适用于直接传入 `Level::Debug` 的调用、`info!` 和 `warn!` 等级别宏。只有调用 `debug!` 才登记可逐点控制的站点。`log_enabled!()` 回答的仍是全局过滤结果，第三方 `log` bridge 也继续使用全局级别。

#### 站点开关与全局日志级别的优先级

`debug!` 是否登记为 Dynamic Debug 站点，由独立的编译期配置决定。已登记的站点默认关闭，运行时由各自的 `p` 位决定是否生成记录。即使 `STATIC_MAX_LEVEL=Info`，也可以用 `+p` 开启已登记的 Debug 站点。改变普通日志的全局级别不影响这些站点。

指定选择器可以开关匹配的站点。省略选择器时，命令匹配全部已登记站点。

```sh
# 启用所有已登记的 Debug 站点。
echo "+p" > /proc/dynamic_debug/control

# 关闭所有已登记的 Debug 站点。
echo "-p" > /proc/dynamic_debug/control
```

批量命令和单点命令修改的是同一份状态，按执行顺序生效。这与 Linux Dynamic Debug 的站点控制和无选择器批量操作一致。 [Linux Dynamic Debug 文档](https://docs.kernel.org/admin-guide/dynamic-debug-howto.html)

#### 首期采用原子状态

首期用 `AtomicU8` 保存每个站点的标志。热路径读取本站点的字节并检查 `p`，仅通过 Dynamic Debug 命令更新这个位。它使目录可见的状态与调用点使用的状态来自同一个字段。

```rust
// LogSite 的读取路径，省略站点注册。
pub fn flags(&self) -> DebugFlags {
    DebugFlags::from_bits_truncate(self.state.load(Ordering::Relaxed))
}

pub fn enabled(&self) -> bool {
    self.flags().contains(DebugFlags::PRINT)
}

// debug! 在调用点展开的打印路径。
if __LOG_SITE.enabled() {
    write_record(/* 在这里构造日志参数、读取所需的附加标志 */);
}
```

配置写者共用一把锁，一条命令对同一批站点的更新与其他 Dynamic Debug 命令串行执行。宏的热路径只读原子状态。并发日志可以在一轮更新中看到部分站点的新值和部分站点的旧值，已通过 gate 的日志也可能在关闭后输出。这个模型只要求数据访问和 logger 本身满足调用上下文的约束。它无需改写指令或停驻其他 CPU，为控制接口、跨架构功能和性能测量提供首期基线。

#### 静态分支及其与 [#4122] 的接口

静态分支把判断从每次经过站点移到配置更新时。以 x86_64 为例，关闭时经过五字节 NOP，开启后同一槽位换成 JMP，跳到编译器已经知道的日志启用出口。宏仍在出口判定之后才构造日志参数。其实际指令布局和记录格式须在最终 ELF 中核对。

[#4122] 提议的是 OSTD 通用代码补丁设施。Dynamic Debug 负责目录、选择器、标志和开关规则，通用设施负责指令补丁及 CPU 同步。集成时，每个逻辑站点有独立的 static key。若同一逻辑站点产生多个执行槽，更新要覆盖该 key 对应的全部槽。例如，下面用 [#4122] 的候选接口表示两个 `debug!` 站点。宏在每个调用点声明一个初始关闭的 key，并把同一 key 的补丁构造入口登记到对应的 `LogSite`。示意代码省略站点登记和日志记录的构造细节。

```rust
// debug! 内部：原 if __LOG_SITE.enabled() {
ostd::define_static_branch! {
    static RX_DEBUG = false;
}
if RX_DEBUG.is_enabled_unlikely() {
    write_record(/* 在这里构造日志参数、读取所需的附加标志 */);
}

// 配置路径：一条命令同时开启 RX 其他站点。
let patches = [
    RX_DEBUG.set_enabled_patch(),
    ... // 其他 DEBUG.set_enabled_patch()
];
ostd::code_patch::apply_patches(patches)?;
// 成功后，更新两个 LogSite 中用于目录回读的 PRINT 位。
```

原子版本通过 `flags().contains(DebugFlags::PRINT)` 决定是否进入打印路径。静态分支版本用 `is_enabled_unlikely()` 在调用点生成关闭时顺序经过的槽位。对于 `-p`，配置侧改用 `set_disabled_patch()` 构造补丁，提交方式相同。两种写法都在通过开关后才构造日志参数；静态分支仍保留 `LogSite` 用于目录查询、配置和附加输出标志。

一次命令可命中多个 key，建议按以下步骤接入。

1. 计算匹配站点更新前后的 `p` 值，原生站点只为变化的 key 准备补丁。仅更新格式标志时，指令保持原样。
2. 在配置锁下将原生站点的补丁合成一批，通过 [#4122] 的安全接口一次提交。匹配所有站点的命令也走同一条批量路径。这样一条命令可以只做一次 CPU 同步。
3. 补丁成功后再发布目录状态。若接口允许部分写入，必须回滚或明确重同步，使目录和实际分支恢复一致，再处理下一次配置更新。

`define_static_branch!`、`set_enabled_patch()`、`set_disabled_patch()` 和 `code_patch::apply_patches()` 是候选接口名，最终按 [#4122] 实际合入的 API 调整。原型的五字节槽位和暂时的模块白名单可用来验证设计。正式接入由 OSTD 的安全接口约束调用者，kernel 只提交站点状态变更。参见[运行时补丁附录][runtime-patching]和[原型的 ELF 与改码流程](implementation.md)。

#### 两种后端的安全边界

原子后端更新数据。其他 CPU 在读取时可以看到旧值或新值，单个站点的读取不会读到一条被部分改写的指令。静态分支更新可执行代码，即使写者已经用互斥锁序列化，其他 CPU 仍可能正在取指或从异常路径进入该站点。因此原生后端需要两层验收。

| 层次 | 静态分支需要验证的条件 |
|---|---|
| OSTD 补丁机制 | 验证槽位、指令边界、目标、重叠和旧指令状态。按架构要求处理代码页写权限、指令可见性和在线 CPU 同步。将 unsafe 和代码页写操作封装在 OSTD。 |
| Dynamic Debug 调用点 | 按实际可达路径审查普通 IRQ、NMI、机器检查、panic 和 patcher 回调。以 IPI 停驻为基础时，补丁期间仍可能执行到的站点保留原子后端。改码和停驻路径须避免递归日志，也须避免等待被停驻 CPU 持有的锁。 |

Linux 的 x86 text patching 可作为安全协议的参考。Asterinas 需要针对 [#4122] 实际实现重新审查哪些异常上下文可以执行被修改的站点，随后再扩大原生后端的覆盖范围。

#### 性能验证

在连续经过 32 个关闭站点的场景中，静态分支耗时约为原子后端的 **五分之一**。宿主用户态微基准测得的配对耗时比中位数为 19.5%，同一 Asterinas 内核中使用真实 `debug!` 站点测得 19.42%。反汇编显示，静态分支组执行连续的五字节 NOP，原子组逐站执行标志加载、位测试和条件跳转。

单站点微基准和完整 `fchdir` 路径的对照均未观测到静态分支加速。前者每次循环只经过一个站点，后者的计时还包括系统调用进出和文件描述符处理。代表性工作负载的吞吐、延迟以及批量改码开销仍待测量。测试方法、反汇编和原始样本见[实现与验证记录](implementation.md)。

### 接口层

#### 控制文件的读写

首期通过 `/proc/dynamic_debug/control` 提供目录和写入入口。它沿用 Linux Dynamic Debug 的控制文件路径及常用命令形式，目录字段采用 Asterinas 的 Rust 站点信息。之后可将 debugfs 别名接到同一控制后端。

读操作按当前目录和标志生成文本，包含尚未执行的站点，支持按文件偏移分段读取和 EOF。建议每行展示以下字段，序号和路径取自实际构建。

```text
# id file:line module flags
42 kernel/core/src/syscall/accept.rs:19 aster_core::syscall::accept =_
```

写操作接收更新命令，内核按选择器找到站点并提交标志变更。目录显示完整标志集合，比如 `=p` 表示只设置打印位，`=_` 表示集合为空。控制文件保存的是站点状态，读取目录无需保留历史命令和日志。

#### 命令格式、选择器与标志

首期一条命令包含一个标志动作和至多一个选择器，字段之间以 ASCII 空白分隔。

```text
[<选择器> <值>] <+|-|=><flags>
```

一次写入可以包含多条命令，用换行或分号（`;`）分隔。支持以 `#` 开头的整行注释，也支持在一条命令末尾用空白加 `#` 写行尾注释。解析器先按分隔符切分，再忽略从 `#` 开头的字段到当前命令片段末尾的内容。

```text
# 打开收包路径，并关闭 accept.rs 中的站点。
module aster_core::net::* +p; file accept.rs -p
line 1603 +p  # 额外打开第 1603 行的站点。
```

| 选择器 | 首期支持 | 后续扩展 |
|---|---|---|
| `module` | 匹配完整 Rust module path，支持精确值或末尾 `*` 前缀匹配，如 `module aster_core::fs::* +p` | 更一般的 glob。crate、Rust 模块和 component 的映射需要单独定义。 |
| `file` | 源码路径或 basename 精确匹配，源码路径支持末尾 `*` | Linux 的一般 glob、函数或行号后缀。 |
| `line` | 十进制单行，如 `line 1603 -p` | 闭区间和开放区间。 |
| `func`、`format`、`class` | 暂不支持 | 分别需要函数元数据、可提取的静态格式模板和类别映射。 |

省略选择器时匹配全部站点。多个选择器取交集以及一般 glob 留作扩展。Linux 语法与首期子集的差异详见下节和 [Linux 参考][linux-dyndbg]。

| 动作 | 对匹配站点的作用 |
|---|---|
| `+flags` | 加上指定的位。例如 `=m` 加 `+p` 得到 `=pm`。 |
| `-flags` | 清除指定的位。例如 `=pm` 加 `-p` 得到 `=m`。 |
| `=flags` | 整体替换。用 `=p` 只保留打印位，用 `=_` 清空。 |

以下是 `ostd/src/log/site.rs` 中的站点标志定义，省略了原型注释。

```rust
bitflags! {
    /// Dynamic Debug flags stored at a log site.
    #[derive(Clone, Copy, Debug, PartialEq, Eq)]
    pub struct DebugFlags: u8 {
        /// Prints the message.
        const PRINT = 1 << 0;
        /// Requests the module name.
        const MODULE = 1 << 1;
        /// Requests the function name.
        const FUNCTION = 1 << 2;
        /// Requests the source line.
        const LINE = 1 << 3;
        /// Requests the thread ID.
        const THREAD = 1 << 4;
        /// Requests the source filename.
        const SOURCE = 1 << 5;
        /// Requests a stack trace.
        const STACK = 1 << 6;
    }
}
```

```sh
control=/proc/dynamic_debug/control
grep -F 'accept.rs:' "$control"
printf '%s\n' 'file accept.rs +p' > "$control"
# 重现问题后，仅清除同一批站点的打印位。
printf '%s\n' 'file accept.rs -p' > "$control"
```

命令直接改匹配站点的标志。例如先用模块命令打开一组站点，再用文件命令关闭其中一部分，重跑先前的模块命令会重新打开这部分。站点无需维护独立的模块策略。

#### 解析、错误与多行处理

一次 `write()` 是一个完整输入。写入开始时检查文件权限和初始用户命名空间的 `SYS_ADMIN`，再检查整批长度并完整复制输入。写入偏移不参与解析，跨写入的片段各自处理。长度上限为 4095 字节，包含分隔符和空白。

| 情况 | 首期结果 |
|---|---|
| 空写入 | 返回 0。 |
| 全部命令成功 | 返回这次写入的字节数。合法选择器匹配零个站点也算成功。 |
| 缺少能力或写权限 | 缺少 `SYS_ADMIN` 返回 `EPERM`，文件权限拒绝由 VFS 返回其错误。整批跳过。 |
| 整批超过 4095 字节或复制失败 | 超长返回 `E2BIG`，用户内存复制故障返回 `EFAULT`。整批跳过。 |
| 单条命令语法错误 | 无效 UTF-8、字段缺失或多余、未知选择器、非法行号、动作或标志返回 `EINVAL`。记录错误后继续下一条。 |

输入按换行或分号切分，再逐条解析。空片段和仅含注释的片段跳过。字段中以 `#` 开头的 token 到该片段结束视为注释。每条合法命令匹配站点后由 OSTD 串行更新。其他配置写者可以在同一次写入的两条命令之间提交自己的更新。

例如一次写入以下三行。

```text
module aster_core::syscall::* +p
typo x +p # This errs.
file accept.rs -p # But continue processing this line.
```

第一行开启匹配的模块站点，第二行因未知选择器返回 `EINVAL`，第三行仍继续关闭匹配的 `accept.rs` 站点。最终 `write()` 返回最后一个失败命令的错误。已成功命令的变更仍然生效。这与 Linux 的按序执行习惯一致。单条命令内部的静态分支改码一致性由日志层的批量补丁协议负责。

## Linux 兼容性与差异

Asterinas 采用与 Linux 相同的站点控制语义。一次写入可以包含多条命令，按顺序执行。选择器决定命令匹配哪些站点，省略选择器时匹配全部。`+`、`-`、`=` 分别添加、清除和替换标志。站点的 `p` 位决定是否生成记录，改变全局日志级别不会改变站点的开关。 [Linux Dynamic Debug 参考][linux-dyndbg]

Asterinas 首期支持 `module`、`file` 和单行 `line` 选择器。依赖组合选择器、复杂 glob、行号范围、函数或 class 的 Linux 脚本需要调整。迁移脚本时也要核对 Rust 路径、目录列格式、权限和附加标志的实际输出格式。

| 方面 | Linux | Asterinas 提案 |
|---|---|---|
| 调用点与输出 | `pr_debug()`、`dev_dbg()` 等生成 `_ddebug`，启用后进入 printk | 第一方 OSTD Debug 宏生成描述符，输出仍走现有 logger；第三方 `log` 保持全局过滤 |
| 目录 | `__dyndbg` 含模块、函数、文件、行、格式串和 flags/class，支持未执行点与可加载模块 | 静态表先记录 Rust module path、文件、行和开关；函数、class、动态模块不在首期 |
| 路径 | procfs 控制文件；挂载 debugfs 时另有 debugfs 别名 | 首期提供 procfs；debugfs 可后续映射同一后端 |
| 热路径 | 有 jump label 时使用 static key，否则检查 flags | 先用原子 gate；[#4122] 合入并验收后可替换 x86_64 为静态分支 |

## 备选方案

| 方案 | 取舍 |
|---|---|
| 仅在 logger 后端过滤 | 实现简单，但参数已经求值，也无法从执行记录枚举未执行调用点 |
| 每站点原子状态 | 便于移植与验证，关闭热路径增加原子读取和分支；适合作为第一阶段实现 |
| 静态分支 | 将成本移到配置操作，符合 [#2941] 的性能目标；依赖 [#4122] 的安全实现 |
| 仅用编译期开关 | 适合控制是否纳入 Dynamic Debug 站点。运行时逐点启停需要站点状态。 |

## 验证与分阶段落地

[路线图][roadmap]负责详细任务跟踪。各阶段的验收重点与上文的后端替换顺序对应：

1.  **原子后端：** 验收静态目录、gate、控制语义、权限和并发，建立性能基线。
2.  **通用 patcher：** 等待 [#4122] 独立完成 runtime patch 的安全验收。
3.  **静态分支：** 替换 x86_64 gate，在相同工作负载下比较关闭热路径、代码和目录体积、批量切换延迟及异常上下文安全性。

没有测量结果前不声称静态分支“零开销”。

## 待决问题

- 是否提供 debugfs 控制文件别名 `/sys/kernel/debug/dynamic_debug/control` ？
  - Linux 的 debugfs 是可选配置，生产环境可能禁用或不挂载它。建议把 `/proc/dynamic_debug/control` 作为常规入口，debugfs 别名按需接入同一后端。
- 是否按先合入原子后端、再由 [#4122] 替换的顺序推进？
- `log_enabled!` 与第三方 bridge 的进一步统一是否纳入下一阶段？

## 依据与参考

- [#2941] 提出全局 Debug 日志淹没目标日志的问题，并询问 OSTD/kernel 职责及 Linux selector 到 Rust 的映射；该 issue 已关闭，本文不将其视为获批设计。
- [#4122] 提议 OSTD/x86 的启动期及运行时代码修改机制；本设计只依赖其未来经安全评审的实现。
- [路线图][roadmap] 跟踪实施阶段。[Linux 参考][linux-dyndbg] 与 [DebugFS 参考][debugfs] 解释控制接口的背景，[运行期代码修改][runtime-patching] 通过一个静态分支演示 Linux 实现和 Asterinas 提案。
- MVP 代码：本地 `dynamic-debug` 的 `ostd/src/log/{macros,site}.rs`、`osdk/src/base_crate/x86_64.ld.template`、`kernel/core/src/fs/fs_impls/procfs/dynamic_debug.rs`。原型回归用例在 `test/initramfs/src/regression/fs/procfs/dynamic_debug.c`。
- 源码核对：Asterinas `main` 的 `ostd/src/log/{macros,logger,bridge}.rs`、`kernel/core/comps/logger`；Linux `include/linux/dynamic_debug.h`、`lib/dynamic_debug.c`、`Documentation/admin-guide/dynamic-debug-howto.rst`。本地源码状态可能随独立仓库更新变化。

[#2941]: https://github.com/asterinas/asterinas/issues/2941
[#4122]: https://github.com/asterinas/asterinas/issues/4122
[roadmap]: roadmap.md
[linux-dyndbg]: appendix/linux-dynamic-debug.md
[debugfs]: appendix/debugfs.md
[runtime-patching]: appendix/asterinas-runtime-patching.md
[english]: design-proposal-EN.md
