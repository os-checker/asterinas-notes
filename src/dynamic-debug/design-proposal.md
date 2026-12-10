# Asterinas Dynamic Debug 设计提案

- 状态：待讨论的设计提案
- 设计基线：本地 Asterinas `main`（`82be03a4d`）
- 原型参考：本地 `dynamic-debug`（基于 `3e4de2230` 的站点标志位版本）
- 相关议题：[#2941]、[#4122]
- 实施路线：[路线图][roadmap]
- English version: [design-proposal-EN.md][english]

## 概要

本提案为 Asterinas 增加可在运行时按调用点筛选的 Debug 日志。第一阶段以静态目录和原子 gate 建立可用的控制语义；待 [#4122] 的通用 runtime patch 机制合入并通过安全验证后，将 x86_64 热路径替换为静态分支。这两个阶段共享目录、选择器和标志操作，因此能测量替换前后的真实收益。设计尚待维护者讨论。

## 问题与主线现状

[#2941] 描述了全局开启 Debug 后，systemd 等后台进程的大量 syscall 日志淹没目标程序日志的问题。编译期裁剪需要重编译，无法用于运行中逐步缩小诊断范围。该议题也提出两个架构问题：OSTD 与 kernel 各负责什么，以及 Linux 的 module/function/file 选择器如何映射到 Rust 路径与组件。

例如，开发者只想弄清一次 `accept` 为什么失败。主线的 `kernel/core/src/syscall/accept.rs` 已经有记录 socket fd 和地址参数的 `debug!`，但把全局级别从 Info 调成 Debug 会同时打开其他系统调用的日志。保持 Info 则连这条诊断信息也看不到。提案允许开发者先维持全局 Info，只启用 `accept.rs` 的站点，重现一次问题后关闭这些站点。这个选择针对**内核源码中的日志位置**。其他进程经过同一个站点时也会输出。

这里的**调用点**是源码中一次日志宏的展开位置。例如，`accept.rs` 里记录 fd 的 `debug!` 和同一文件里记录 flags 的 `debug!` 是两个调用点。要在重现之前选中它们，系统必须能列出从未执行过的站点。主线的 `Record` 要等到日志准备输出时才创建，因此设计需要在编译时登记一份站点目录。

这些主线能力构成新设计的接入点。

| 位置 | 主线行为 | 对设计的影响 |
|---|---|---|
| `ostd/src/log/macros.rs` | `debug!` 委托给 `log!`；`log_enabled!` 先检查 `STATIC_MAX_LEVEL` 和原子全局 `max_level()`，通过后才构造含格式参数的 `Record` | 可在参数求值前加入逐站点 gate；当前没有静态调用点目录 |
| `ostd/src/log/logger.rs` | `Record` 携带 level、prefix、module path、file、line；`set_max_level` 同步 OSTD 和第三方 `log` 的全局级别，并要求顺序调用 | 瞬时 `Record` 不能列举未执行站点；新增控制路径须协调全局级别更新 |
| `ostd/src/log/bridge.rs` | 第三方 `log` crate 的 Trace 映射为 OSTD Debug，桥接仍依赖全局级别 | 第一方逐点控制不会自动覆盖第三方日志；第一方没有独立 Trace 级别 |
| `kernel/core/comps/logger` | 内核 logger 接收并输出已经构造的 `Record` | 在后端过滤已晚于格式参数求值 |
| `kernel/core/src/fs/fs_impls/procfs` | 主线已有 procfs 文件框架，但没有 `dynamic_debug/control` | 可承载拟议控制文件；目录与规则机制仍需新增 |

OSTD 第一方使用从 Emerg 到 Debug 的八级 syslog 严重性。主线尚无逐点状态，也无法在运行时仅开启选定的 Debug 调用点。

## 目标与范围

- 按调用点、文件、行号、Rust module path/组件启停 Debug 日志；提供可查询目录。
- 禁用路径不求值日志参数，不分配、不加锁、不遍历规则；x86_64 目标是由静态分支承担筛选，无额外数据加载或间接调用。用生成代码与基准验证，避免宣称绝对零开销。
- 保留旧启动行为和编译期裁剪；其他架构允许原子 fallback。
- 支持有权限的用户态运行时控制；并发更新安全、错误可解释。
- 首期不要求完整 debugfs、动态模块加载、任意级别按调用点过滤、跨架构 native text patching、static call、ftrace/eBPF，以及按 PID/进程过滤（后者是独立需求，文件过滤无法选择某一进程）。

## 设计概览

本设计沿[路线图][roadmap]分三阶段推进。表中编号表示工作项，不表示当前 upstream `main` 已具备相应能力；第二阶段可以与第一阶段并行开发，但第三阶段必须等待两者完成。

| 阶段 | 路线图工作项 | 交付与依赖 | 用户可见行为 |
|---|---|---|---|
| 1. 建立 Dynamic Debug | D0–D4：约定接口、登记调用点、实现原子 gate、策略和 procfs 控制文件 | 不依赖运行时改码；先验证禁用时参数不求值、权限、并发和目录完整性，记录原子热路径基线 | 可读取未执行站点，并在运行时按站点开关第一方 Debug 日志 |
| 2. 独立提供代码补丁 | [#4122] 的 P1–P3：启动期 slot、SMP runtime patch、安全静态分支 API | OSTD 验证指令修改、CPU 同步及异常上下文；可并行开发，不改变第一阶段控制文件 | Dynamic Debug 仍通过原子 gate 工作 |
| 3. 接入并衡量静态分支 | D5–D6：批量 patch、x86_64 后端替换、安全与性能验收 | 同时依赖第一阶段的稳定策略/目录与第二阶段的安全 API；在相同负载下比较原子与静态分支 | 控制语义保持不变，x86_64 关闭热路径改用静态分支；其他架构仍可用原子后端 |

贯穿三个阶段的职责边界和数据流保持稳定：

-  **日志执行路径：** OSTD 的 Debug 宏生成静态站点元数据；调用时先检查站点 gate，只有启用才构造 `Record` 并交给现有 logger。第一阶段 gate 读原子状态，第三阶段在 x86_64 可换为静态分支；非 Debug 宏仍走原全局过滤。
-  **配置路径：** kernel 通过 procfs/VFS 接收受权命令，解析选择器并计算站点策略，再调用 OSTD 提供的安全 gate 更新接口。目录、选择器和文件语义不随 gate 后端替换而改变。OSTD 负责静态注册与未来的 unsafe 指令补丁实现，kernel 保持 `deny(unsafe_code)`。

以下各节依次定义站点与宏、控制接口、后端替换，以及更新和安全约束。详细工作拆分与验收记录仍由[路线图][roadmap]维护。

### 调用点目录

第一阶段让每次 Debug 宏展开生成静态描述符，至少记录完整 Rust module path、源码路径、行号、级别和 gate。目录在启动时即可枚举未执行的站点。站点 ID 只保证本次启动内唯一，可取目录序号；同一 `file:line` 可能因宏展开或不同 crate 碰撞，不可作唯一键，也不应向用户态暴露代码地址。候选扩展字段为 column、prefix 和可提取的原始 format literal。不要把 `format_args!` 或运行时参数存入静态表。

主线的 `debug!` 只是转发给通用 `log!`；逐点筛选要求改变 Debug 与其他级别的宏展开路径，因为 logger 后端收到记录时，格式参数已经求值：

| 调用形式 | 拟议展开路径 | 兼容要求 |
|---|---|---|
| `debug!("value={value}")` | 生成 Debug 站点描述符，在构造 `format_args!` 前检查逐点 gate | 保留既有格式参数和隐式捕获写法；启用条件改为本站点的打印位与编译期上限共同决定 |
| `log!(Level::Debug, "value={value}")` | 与 `debug!` 进入同一逐点路径，不能绕过目录 | `log!` 的 level 当前须为编译期常量；按常量值而非仅按输入 token 拼写识别 Debug，或明确限制支持的形式并审计全部调用者 |
| `info!`、`warn!` 等非 Debug 调用 | 继续使用编译期上限与全局级别，不生成可控制的 Debug 站点 | 不改变其他级别的启用条件与参数求值时机 |

Linux 提供相近的分工：启用 Dynamic Debug 的构建中，`pr_debug()` 展开为描述符、`DYNAMIC_DEBUG_BRANCH()` 和 `__dynamic_pr_debug()`；`pr_info()` 直接展开为 `printk(KERN_INFO ...)`。前者通过 gate 后最终仍调用 `printk`，区别在调用点元数据与进入输出路径前的控制，而非完全独立的输出后端。未启用 Dynamic Debug 时，`pr_debug()` 又会依 `DEBUG` 构建配置退化为普通 `printk(KERN_DEBUG ...)` 或不输出。

上述是宏展开的设计要求，并非主线现有实现。一种可行的实现是在 `log!` 内按编译期 level 值选择 Debug 站点路径与普通全局路径，而不是仅为字面 `Level::Debug` 增加一条 `macro_rules!` 匹配臂；如果这种实现会让非 Debug 调用也产生静态描述符，目录必须只暴露 Debug 站点，并测量额外体积。未来若加入 `class` 或显式函数标签，`debug!` 可能需要额外的元数据参数，例如拟议的 `debug!(class: "fs", "...")`；对应的 `log!(Level::Debug, ...)` 也必须有一致的入口，或明确规定扩展仅能经 `debug!` 使用。Rust 没有稳定的通用 `function_name!`，不能悄悄把 module path 当作函数名。格式表达式仍只在通过 gate 后构造，保证禁用时不求值。链接段还须审计最终 ELF 的对齐、边界、泛型单态化、内联与 LTO：一个逻辑站点若对应多个执行 slot，更新必须覆盖全部。

### 从宏展开到日志输出

下面摘编自 MVP 的 `ostd/src/log/macros.rs`。以 `debug!("sockfd = {sockfd}")` 为例，`debug!` 转发给 `log!`。宏在调用点定义静态对象 `__SITE`，所以即使这条日志一次也没打印过，它仍有一份可枚举的描述符。

```rust
const __LEVEL: $crate::log::Level = $level;
#[used]
#[unsafe(link_section = ".log_sites")]
static __SITE: $crate::log::LogSite = $crate::log::LogSite::new(
    module_path!(), file!(), line!(), __LEVEL,
);

if __SITE.enabled() {
    $crate::log::__write_log_record(&$crate::log::Record::new(
        __LEVEL, __log_prefix!(), format_args!($($arg)+),
        module_path!(), file!(), line!(),
    ));
}
```

`module_path!()`、`file!()` 和 `line!()` 取的是日志调用点的模块、文件和行号。`#[used]` 让编译器保留这份静态对象，`link_section` 让对象进入 `.log_sites`。执行日志时，`enabled()` 先读取站点状态。只有它返回 true 才构造 `format_args!`。因此，如果日志写成 `debug!("peer = {:?}", inspect_peer())`，关闭站点时也会跳过 `inspect_peer()`。

内核需要知道这些对象收集到哪里。下面是 MVP 的 x86_64 OSDK 链接器脚本中相应的一段。

```ld
.log_sites : AT(ADDR(.log_sites) - KERNEL_VMA) {
    __log_sites_start = .;
    KEEP(*(SORT(.log_sites)))
    __log_sites_end = .;
} : data
```

`KEEP` 让链接器保留收集到的输入段，两个符号标出目录的范围。这个段放在可写数据区域，因为每条 `LogSite` 中含有运行时会修改的原子状态。OSTD 的 `sites()` 用边界建立 `&'static [LogSite]`，procfs 只通过这个接口遍历。形成切片之前，需要验证边界对齐、记录连续以及长度计算符合 Rust 的指针和切片安全约束。MVP 的 `site.rs` 使用 `offset_from` 计算长度，正式实现仍需论证链接器边界是否满足该操作的前提。跨 crate 宏展开也需核对 `#[unsafe(link_section)]` 与 kernel 的 `deny(unsafe_code)` 是否兼容。

MVP 在通用 `log!` 内为所有日志级别登记对象，再用 `is_debug()` 筛选目录和配置对象。这样便于验证直接用常量级别调用 `log!` 的场景，但也让其他级别经过站点判断，并可能保留编译期已经禁止输出的描述符。正式实现要按照上面的宏兼容要求验证非 Debug 路径和最终 ELF 目录。

### 控制接口

#### 控制文件和目录

首期拟在 `/proc/dynamic_debug/control` 提供虚拟控制文件，无需先实现完整 debugfs。读取时按当前静态站点及其开关生成目录，包含未执行的调用点；写入时依次执行命令并更新各自匹配的站点，不保存命令文本，也不保存历史日志。建议每行展示站点 ID、源码位置、完整 Rust module path 和启停状态。ID 仅在本次启动有效；逐段读取应遵守文件偏移并控制内存占用。例如，目录可以呈现为以下形式（字段与转义仍待确定）：

```text
# id file:line module flags
42 kernel/core/src/syscall/accept.rs:19 aster_core::syscall::accept =_
```

目录行中的序号和模块路径以实际构建为准。目录用 `=flags` 显示站点当前的完整标志集合，例如 `=p` 表示仅设置了打印位，`=_` 表示集合为空。未来的 debugfs 路径可以接到同一后端。

#### 命令语法和选择器

一条命令的形式是 `选择器 值 动作`。选择器决定这条命令匹配哪些 Debug 站点，目录遍历发生在配置路径。一次写入可以包含多条命令，以换行或分号分隔。命令内的 ASCII 空白分隔字段。空命令会被跳过，从以 `#` 开头的字段到该命令结束视为注释。 [Linux 参考][linux-dyndbg]

| 选择器 | Linux 的匹配方式 | Asterinas 首期设计 | 示例 |
|---|---|---|---|
| `module` | 按内核模块名匹配，可用 `*`、`?` | 匹配完整 Rust module path；支持精确值或末尾 `*` 前缀匹配。crate、module path 与 component 不假定一一对应 | `module aster_core::fs::*` |
| `file` | 源码树路径或 basename；支持通配，也可带函数或行号后缀 | 源码路径或 basename 精确匹配；源码路径支持末尾 `*` 前缀匹配 | `file inode.rs` |
| `line` | 单行、闭区间及开放区间 | 首期仅十进制单行；范围留作扩展 | `line 1603` |
| `func` | 函数名及通配 | 暂不支持；Rust 没有稳定的通用 `function_name!` | — |
| `format` | 静态格式模板的字面子串，不匹配运行时格式化结果 | 暂不支持；需要先安全提取静态模板 | — |
| `class` | 模块预先定义的类别名 | 暂不支持；若引入须定义组件/类别映射 | — |

Linux 还允许多个选择器隐式取交集，以及用空选择器匹配全部。Asterinas 首期每条命令要求恰好一个选择器。组合条件、行号范围和一般 glob 留作后续扩展。非法关键词、动作或编码返回 `EINVAL`。语法正确但匹配零个站点时，命令成功且没有任何状态变化。

#### 启停站点和设置全局级别

每个站点用 `AtomicU8` 保存一组标志位。执行 Debug 日志时只检查 `p`（print）位。其余六位沿用 Linux 的含义：`t` 表示线程 ID，`m` 表示模块名，`f` 表示函数名，`s` 表示源文件名，`l` 表示行号，`d` 表示栈回溯。首版接受、保存和显示这六个位，但它们暂时不改变日志输出。

| 动作 | 对匹配站点的作用 | 例子 |
|---|---|---|
| `+标志` | 添加这些位，保留其余位。 | 只有 `m` 时写入 `+p`，结果为 `=pm`。 |
| `-标志` | 清除这些位，保留其余位。 | 写入 `-p`，`=pm` 变成 `=m`。 |
| `=标志` | 把整组位替换为指定集合。 | 写入 `=p` 只留下 `p`，写入 `=_` 清空全部位。 |

`_` 表示空集合，因此 `+_` 和 `-_` 都不改变状态。模块、文件和行号只决定本次命令更新哪些站点。假如先用 `module … +p` 开启模块，再用 `file … -p` 关闭其中一个文件，重跑模块命令会重新打开该文件。这些命令都直接更新站点，无需维护额外的模块策略。

启动时，内核根据全局日志级别初始化各站点的打印位。随后每次调用 `set_max_level()` 都重设所有 Debug 站点的 `p` 位，保留其他标志。全局 `Off` 或编译期排除 Debug 时，试图设置 `p` 的命令返回 `EINVAL`。清位和只修改其他标志的命令仍可执行。

以 `accept.rs` 为例，在全局 Info 且编译时保留 Debug 的内核中，可以先确认目标文件在目录里，只开启该文件，重现后再关闭。

```sh
control=/proc/dynamic_debug/control
grep -F 'accept.rs:' "$control"
printf '%s\n' 'file accept.rs +p' > "$control"
grep -F 'accept.rs:' "$control"
# 此时重现一次 accept 失败并查看内核日志。
printf '%s\n' 'file accept.rs -p' > "$control"
```

如果初始没有其他标志，第一次写入后会显示 `=p`，第二次写入后显示 `=_`。若已有其他标志，`-p` 会保留它们。目录里有同名文件时，可以使用完整源码路径。

上限按**整个 `write()`** 的字节数计算，最多 4095 字节，包含分隔符和空白。超过上限返回 `E2BIG`，整批都不执行。空写入返回 0。写入偏移不参与解析，每次写入独立处理，不缓存跨写入的半条命令。除文件权限外，内核要求写入者在初始用户命名空间具有 `SYS_ADMIN`。非 Debug 日志、`log_enabled!()` 和第三方 `log` bridge 仍使用全局级别。因此只启用 `accept.rs` 时，`log_enabled!(Level::Debug)` 仍可能返回 false，它回答的是全局查询。

#### 按顺序处理一次写入

例如一次写入 `module aster_core::syscall::* +p; typo x +p; file accept.rs -p`。内核先开启匹配的模块站点，第二条因选择器非法而失败，第三条仍会关闭匹配的 `accept.rs` 站点。最终 `write()` 返回 `EINVAL`，但第一条和第三条的变更都已经生效。如果有多个错误，返回最后一个错误。全部处理成功时返回本次写入的字节数。

`ControlOps::write_at()` 先验证权限和整批长度，然后把输入交给 `execute_commands()`。它按换行或分号切分，每次调用 `parse_command()` 解析一条，再由 `select_sites()` 找到匹配项。下面摘编自单条命令的更新路径。

```rust
let selected = select_sites(catalog, command.selector);
if !selected.is_empty() && !update_debug_flags(&selected, command.clear, command.set) {
    return Err(errno!(EINVAL, "Debug logging is disabled by the log level"));
}
Ok(())
```

例如 `module aster_core::syscall::accept +p` 会精确匹配这个 Rust 模块路径。写成 `module aster_core::syscall::* +p` 时，末尾的 `*` 表示按前缀匹配，命令会为所有匹配的 Debug 站点设置 `p`。

OSTD 在同一把配置锁下处理这次写入和全局级别变更。验证通过后，用 `site.flags().difference(clear) | set` 计算各站点的新标志，再写入 `AtomicU8`。宏执行时，`LogSite::enabled()` 的核心判断如下。

```rust
STATIC_MAX_LEVEL.is_enabled(self.level)
    && if self.is_debug() {
        self.flags().contains(DebugFlags::PRINT)
    } else {
        max_level().is_enabled(self.level)
    }
```

对编译期已知的 Debug 调用，热路径读取本站点的标志并判断 `p` 位，无需再读取全局级别。切换到静态分支后，配置路径比较每个站点更新前后的 `p` 位，只为打印状态改变的站点生成 NOP 或跳转补丁。仅改变格式标志时，无需改写指令。

### `#4122` 与执行后端的分阶段关系

[#4122] 提议 OSTD 的通用代码补丁设施，不负责日志目录或查询策略。Dynamic Debug 按以下顺序落地，以便验证功能并衡量优化收益：

1. **先合入原子后端。** 每个站点以原子状态控制 Debug 输出；验证控制接口、选择器、权限及禁用时不求值参数。记录关闭热路径成本、目录体积和批量配置延迟，作为性能基线。
2. **独立合入 [#4122]。** OSTD 完成通用 runtime patch，并验证多 CPU 同步、异常上下文及代码页权限；Dynamic Debug 的用户接口此时不变。
3. **再替换 x86_64 gate。** 用每站点静态分支取代原子读取，保留目录、标志和控制语义；其他架构继续使用原子 gate。在相同工作负载下比较关闭路径、切换延迟与代码体积，再决定是否采用该优化。

以下展示调用侧 API 的预期变化，均为示意而非主线已有接口；描述符和二元启停语义保持不变，静态分支由每个站点单独拥有：

```rust
// 第一阶段：宏展开后，先检查编译期上限，再查询站点的原子 gate。
if STATIC_MAX_LEVEL.is_enabled(Level::Debug) && SITE.enabled() {
    write_record(/* 此处才构造 format_args! */);
}
// 配置侧：update_debug_flags(&selected, clear, set) 更新匹配站点。

// 第三阶段：相同宏位置改用站点独有的静态分支。
if STATIC_MAX_LEVEL.is_enabled(Level::Debug) && SITE.branch().is_enabled_unlikely() {
    write_record(/* 此处才构造 format_args! */);
}
// 配置侧：把所有变化站点的 set_enabled_patch()/set_disabled_patch()
// 构造成一批 CodePatch，再调用 code_patch::apply_patches(...)。
```

`define_static_branch!`、`set_enabled_patch`、`set_disabled_patch`、`apply_patches` 是 [#4122] 的候选 API，集成时以实际合入接口为准。每站点需要独立的 key；共享一个 key 会错误地联动多个日志点。静态分支阶段的全局级别更新也必须生成一批补丁，将所有 Debug 站点重设为新级别对应的值。关闭时的实际机器码布局须通过反汇编确认，不能假定 NOP 必然等同某种跳转。

### 更新与并发

**为什么要协调。** 一个选择器可能命中成千上万个站点；同时，其他 CPU 正在执行日志宏，另一位管理员可能写入相反命令，全局 `set_max_level` 也可能变化。例如，一位管理员启用整个 syscall 模块，另一位同时关闭 `accept.rs`。若两个命令各自逐站点写入，`accept.rs` 内的最终状态可能取决于两次遍历碰到每个站点的先后。配置锁让两条命令按整条命令排序。若逐站点执行 runtime patch，还会反复暂停其他 CPU。主线 `set_max_level` 还同步 OSTD 与第三方 `log` crate，已注明并发调用会令两者失配。故配置路径需要串行化，日志热路径则不应获取该锁。

**Linux 的做法。** `lib/dynamic_debug.c` 用 `ddebug_lock` 保护目录遍历及规则更新，读取目录也通过 seq-file 迭代器持锁；每个描述符的 flags/static key 决定执行。Linux 的多条命令按顺序执行，记录最后一个错误，成功命令的改动立即生效。这说明可以允许读者短暂看到更新中的状态，但接口不能声称原子事务。

**Asterinas 的方案。** 配置路径按以下顺序执行，日志热路径不获取配置锁：

1.  **准备变更：** 在普通任务上下文检查权限和整批长度。按顺序解析每条命令及其匹配站点。单条命令非法时跳过该条并记录错误，无匹配按成功处理。
2.  **串行提交：** 持配置锁确认命令是否试图在全局 `Off` 时设置打印位。原子后端逐站点写入，读者可能看到新旧混合，不承诺整组同时切换。静态分支后端先构造并验证整批 `CodePatch`，仅调用一次 `apply_patches`，成功后再发布目录中的开关状态。
3.  **处理失败与全局更新：** 若 patcher 可能部分应用，须回滚或可靠重同步；状态不一致时禁止继续配置。全局级别变更走同一协调路径，并在返回前同步第三方 bridge。

已越过 gate 的日志可能在禁用后输出，这是允许的竞态，不代表配置失败。

### 安全边界

**为什么要考虑运行时改码。** 原子 gate 只修改数据，其他 CPU 最多读到旧或新状态；静态分支会改写正在运行的指令。写者锁仅保护其他写者，不能阻止 CPU 取到一半旧、一半新的指令。普通中断可被关中断或 IPI 停车约束，但 NMI（不可屏蔽中断）和 #MC（机器检查）不遵循普通关中断路径；日志宏可能经 panic、异常、公共 helper 或回调从这些上下文间接到达。这是要审计 *可达调用点* 的原因，而非只检查 NMI handler 文件中有没有 `debug!`。

**Linux 的做法与界限。** Linux 的 Dynamic Debug 通过每站点 static key/jump label 控制执行；x86 text patching 使用专门的指令修改与 CPU 同步协议，而不是仅在写者外面加互斥锁。Linux 的具体协议依赖其架构实现，不能直接推导 Asterinas 的五字节 slot 已对 NMI/#MC 安全。

**Asterinas 的方案。** 第一阶段使用原子 gate，暂不改写指令。启用静态分支前须满足以下条件：

-  **证明补丁操作安全：** [#4122] 的 OSTD patcher 验证 slot 边界、目标、重叠、代码页写权限及在线 CPU 同步，并明确处理中断、NMI/#MC 和正在执行 slot 的 CPU。unsafe 与 W^X/可写别名均封装在 OSTD。
-  **审计调用路径：** 检查 panic、异常及 patcher/停车/trap 路径的传递调用图。无法证明从危险上下文不可达的日志点继续使用原子 gate，或暂缓原生后端。patcher 不得递归日志，也不得等待被停车 CPU 持有的锁。
-  **约束控制接口：** 限制全局状态修改权限，考虑源码路径泄漏与敏感 Debug 内容；日志参数不得承担程序正确性所需的副作用。

## Linux 兼容性与差异

这里的兼容只承诺借鉴 Linux 的入口与部分命令习惯，不承诺其完整文本 ABI。比较依据本地 Linux `Documentation/admin-guide/dynamic-debug-howto.rst`、`include/linux/dynamic_debug.h` 与 `lib/dynamic_debug.c`；详见[Linux 参考][linux-dyndbg]。

| 方面 | Linux | Asterinas 提案 |
|---|---|---|
| 调用点与输出 | `pr_debug()`、`dev_dbg()` 等生成 `_ddebug`，启用后进入 printk | 第一方 OSTD Debug 宏生成描述符，输出仍走现有 logger；第三方 `log` 保持全局过滤 |
| 目录 | `__dyndbg` 含模块、函数、文件、行、格式串和 flags/class，支持未执行点与可加载模块 | 静态表先记录 Rust module path、文件、行、级别和开关；函数、class、动态模块不在首期 |
| 路径 | procfs 控制文件；挂载 debugfs 时另有 debugfs 别名 | 首期提供 procfs；debugfs 可后续映射同一后端 |
| 查询 | selector 取交集，支持 `*`/`?`、范围、空 selector 和多条命令 | 每次写入可包含多条命令，每条命令含一个 selector |
| 状态 | `+p`/`-p` 设置/清除 print 位，`=p` 赋值为仅 print，`=_` 清空 flags | 同样支持 `+`、`-`、`=`。首版仅 `p` 影响输出 |
| 全局级别 | dyndbg 选调用点；console loglevel 影响控制台可见性 | 显式站点可在 `loglevel=info` 时输出 Debug；全局 `Off` 是硬总开关 |
| 热路径 | 有 jump label 时使用 static key，否则检查 flags | 先用原子 gate；[#4122] 合入并验收后可替换 x86_64 为静态分支 |

Linux 脚本即使只用 procfs 与 `module/file/line +p/-p`，也必须检查 Rust 路径、目录列格式和权限。依赖实际输出的格式修饰、复杂 glob、组合选择器、函数或 class 的脚本不能直接复用。在 Asterinas 中，`-p` 直接关闭匹配站点。全局级别再次设置时会重设所有 Debug 站点的打印位。

## 备选方案

| 方案 | 取舍 |
|---|---|
| 仅在 logger 后端过滤 | 实现简单，但参数已经求值，也无法从执行记录枚举未执行调用点 |
| 每站点原子状态 | 便于移植与验证，关闭热路径增加原子读取和分支；适合作为第一阶段实现 |
| 静态分支 | 将成本移到配置操作，符合 [#2941] 的性能目标；依赖 [#4122] 的安全实现 |
| 仅用编译期 feature | 可以彻底裁剪，但必须重编译；仍保留为硬上限 |

## 验证与分阶段落地

[路线图][roadmap]负责详细任务跟踪。各阶段的验收重点与上文的后端替换顺序对应：

1.  **原子后端：** 验收静态目录、gate、控制语义、权限和并发，建立性能基线。
2.  **通用 patcher：** 等待 [#4122] 独立完成 runtime patch 的安全验收。
3.  **静态分支：** 替换 x86_64 gate，在相同工作负载下比较关闭热路径、代码和目录体积、批量切换延迟及异常上下文安全性。

没有测量结果前不声称静态分支“零开销”。

### 验证标准

MVP 的 procfs 回归用例通过读取目录和重新读取指定偏移，检查目录能否列举站点。同文件的内核单元测试覆盖批量顺序、继续执行、最后错误、零匹配和 4095 字节边界。procfs C 用例用 `+`、`-` 和 `=` 检查标志的添加、清除和整体替换，用 `=_` 验证整组清空。非法标志、非法选择器、超长命令和无权限写入走拒绝路径。验证输出路径还需要实际触发选中的站点，观察日志与参数求值。

1. 同一 boot 内可枚举未执行站点，并按文件、行、模块精确启停；`loglevel=info` 时只有选中的 Debug 点输出，默认行为保持兼容。
2. 关闭点不求值有副作用的参数；覆盖 `debug!`、直接 `log!(Level::Debug, ...)`、通过编译期常量指定 Debug、非 Debug 宏、宏卫生、隐式格式捕获、泛型/内联/LTO、早期启动及 bridge 语义。
3. SMP 并发日志与重复配置不死锁；错误命令和失败 patch 不报告虚假成功；权限与偏移读取正确。
4. 测量 x86_64 release 反汇编、热路径、二进制/目录体积及批量切换延迟；其他架构原子后端功能一致。
5. 原生改码通过安全评审后才启用；文档说明接口、限制及典型诊断操作。

## 待决问题

- 维护者是否接受全局级别更新重设所有 Debug 站点，以及 `Off` 拒绝逐站点启用的行为？
- 是否按先合入原子后端、再由 [#4122] 替换的顺序推进？OSTD 日志目录注册 API 如何最小化？
- Linux 兼容入口及 selector 名称、glob 是否需要严格兼容？组件映射由谁维护？
- 安全的 NMI/#MC 可达性约束与 W^X 何时成为 native backend 的合入门槛？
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
