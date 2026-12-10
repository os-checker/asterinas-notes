# Asterinas Dynamic Debug 设计提案

- 状态：待讨论的设计提案
- 基线：Asterinas upstream `main`，`7e0f2a14f`（2026-12-09 核对）
- 相关议题：[#2941]、[#4122]
- 实施路线：[路线图][roadmap]
- English version: [design-proposal-EN.md][english]

## 概要

本提案为 Asterinas 增加可在运行时按调用点筛选的 Debug 日志。第一阶段以静态目录和原子 gate 建立可用的控制语义；待 [#4122] 的通用 runtime patch 机制合入并通过安全验证后，将 x86_64 热路径替换为静态分支。这两个阶段共享目录、选择器和策略，因此能测量替换前后的真实收益。设计尚待维护者讨论。

## 问题与主线现状

[#2941] 描述了全局开启 Debug 后，systemd 等后台进程的大量 syscall 日志淹没目标程序日志的问题。编译期裁剪需要重编译，无法用于运行中逐步缩小诊断范围。该议题也提出两个架构问题：OSTD 与 kernel 各负责什么，以及 Linux 的 module/function/file 选择器如何映射到 Rust 路径与组件。

以下以 upstream `main` 为准；这些主线能力构成新设计的接入点：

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

主线的 `debug!` 只是转发给通用 `log!`；逐点筛选要求改变 Debug 与其他级别的宏展开路径，而不能仅在 logger 后端补过滤：

| 调用形式 | 拟议展开路径 | 兼容要求 |
|---|---|---|
| `debug!("value={value}")` | 生成 Debug 站点描述符，在构造 `format_args!` 前检查逐点 gate | 保留既有格式参数和隐式捕获写法；启用条件改为站点策略与硬上限共同决定 |
| `log!(Level::Debug, "value={value}")` | 与 `debug!` 进入同一逐点路径，不能绕过目录 | `log!` 的 level 当前须为编译期常量；按常量值而非仅按输入 token 拼写识别 Debug，或明确限制支持的形式并审计全部调用者 |
| `info!`、`warn!` 等非 Debug 调用 | 继续使用编译期上限与全局级别，不生成可控制的 Debug 站点 | 不改变其他级别的启用条件与参数求值时机 |

Linux 提供相近的分工：启用 Dynamic Debug 的构建中，`pr_debug()` 展开为描述符、`DYNAMIC_DEBUG_BRANCH()` 和 `__dynamic_pr_debug()`；`pr_info()` 直接展开为 `printk(KERN_INFO ...)`。前者通过 gate 后最终仍调用 `printk`，区别在调用点元数据与进入输出路径前的控制，而非完全独立的输出后端。未启用 Dynamic Debug 时，`pr_debug()` 又会依 `DEBUG` 构建配置退化为普通 `printk(KERN_DEBUG ...)` 或不输出。

上述是宏展开的设计要求，并非主线现有实现。一种可行的实现是在 `log!` 内按编译期 level 值选择 Debug 站点路径与普通全局路径，而不是仅为字面 `Level::Debug` 增加一条 `macro_rules!` 匹配臂；如果这种实现会让非 Debug 调用也产生静态描述符，目录必须只暴露 Debug 站点，并测量额外体积。未来若加入 `class` 或显式函数标签，`debug!` 可能需要额外的元数据参数，例如拟议的 `debug!(class: "fs", "...")`；对应的 `log!(Level::Debug, ...)` 也必须有一致的入口，或明确规定扩展仅能经 `debug!` 使用。Rust 没有稳定的通用 `function_name!`，不能悄悄把 module path 当作函数名。格式表达式仍只在通过 gate 后构造，保证禁用时不求值。链接段还须审计最终 ELF 的对齐、边界、泛型单态化、内联与 LTO：一个逻辑站点若对应多个执行 slot，更新必须覆盖全部。

### 控制接口

#### 控制文件和目录

首期拟在 `/proc/dynamic_debug/control` 提供虚拟控制文件，无需先实现完整 debugfs。读取时按当前静态站点与策略生成目录，包含未执行的调用点；写入时解析命令并更新匹配站点，不保存命令文本，也不保存历史日志。建议每行展示站点 ID、源码位置、完整 Rust module path、策略态和有效态。ID 仅在本次启动有效；逐段读取应遵守文件偏移并控制内存占用。例如，目录可以呈现为以下形式（字段与转义仍待确定）：

```text
# id file:line module policy effective
42 kernel/core/src/fs/foo.rs:160 aster_core::fs::foo Inherit off
```

此处 `off` 是当前有效状态；若全局级别改为 Debug，同一行的策略仍为 `Inherit`，有效状态会变为 `on`。未来的 debugfs 路径可以接到同一后端，不应把目录塞进普通 sysfs 属性。

#### 命令语法和选择器

首期每次写入只接受一条命令，形式为 `选择器 值 动作`。选择器决定匹配哪些 Debug 站点，动作决定其策略；目录遍历仅发生在配置时，不发生在日志热路径。与[Linux 参考][linux-dyndbg]的查询语言对照如下：

| 选择器 | Linux 的匹配方式 | Asterinas 首期设计 | 示例 |
|---|---|---|---|
| `module` | 按内核模块名匹配，可用 `*`、`?` | 匹配完整 Rust module path；支持精确值或末尾 `*` 前缀匹配。crate、module path 与 component 不假定一一对应 | `module aster_core::fs::*` |
| `file` | 源码树路径或 basename；支持通配，也可带函数或行号后缀 | 源码路径或 basename 精确匹配；源码路径支持末尾 `*` 前缀匹配 | `file inode.rs` |
| `line` | 单行、闭区间及开放区间 | 首期仅十进制单行；范围留作扩展 | `line 1603` |
| `func` | 函数名及通配 | 暂不支持；Rust 没有稳定的通用 `function_name!` | — |
| `format` | 静态格式模板的字面子串，不匹配运行时格式化结果 | 暂不支持；需要先安全提取静态模板 | — |
| `class` | 模块预先定义的类别名 | 暂不支持；若引入须定义组件/类别映射 | — |

Linux 允许多个选择器隐式取交集，也允许无选择器匹配全部，或在一次写入中用分号、换行分隔多条命令。首期 Asterinas 均不接受；组合条件、行号范围、一般 glob 和批量写入须在扩展时定义语法与错误行为。非法关键词、动作或编码应返回 `EINVAL`；无匹配是返回 `ENOENT` 还是沿用 Linux 的零匹配成功语义，须在 ABI 冻结前决定。

#### 动作和状态

Asterinas 要区分“明确关闭”和“遵循全局阈值”，因此每个站点保留三态策略。控制文件中的动作定义为：

| 写入动作 | Asterinas 策略 | 全局 `Info` 时 | 全局 `Debug` 时 | Linux 对应语义 |
|---|---|---|---|---|
| `+p` | `ForceOn`，强制启用该 Debug 站点 | 输出 | 输出 | 设置 `p` 打印位，保留其他 flags |
| `-p` | `ForceOff`，强制关闭该 Debug 站点 | 不输出 | 不输出 | 清除 `p` 打印位，保留其他 flags |
| `inherit` | `Inherit`，撤销逐站点覆盖 | 不输出 | 输出 | **没有等价的 Linux flags 命令** |
| `=_` | 首期不接受 | — | — | 清空全部 flags，包括 `p`，因此不打印；不会恢复继承 |

上表假设编译期包含 Debug 且全局级别不为 `Off`；`Off` 始终禁止输出。Linux 的 `=p` 是将 flags 赋值为只含 `p`，也不表示恢复默认。Linux 当前支持的 `p/t/m/f/s/l/d` 位全部列在 `-ptmfsld` 中时，它与 `=_` 得到相同的零 flags 状态；`=_` 直接赋值为空集合，更不依赖逐一列出 flags。Linux 没有“函数站点继承模块开关”的持久规则：命令按顺序直接改写匹配站点。对于普通未分类站点，先执行 `module a +p`，再执行 `module a func foo =_`，`foo` 内的匹配站点关闭，模块其他站点维持开启；再执行 `module a +p` 则这些站点重新开启。若省略 `module a`，`func foo =_` 还可能匹配其他模块中的同名函数。Linux 的 class 站点有独立选择约束，不能把 `module a +p` 理解为无条件覆盖所有 class 站点。

Asterinas 提案的 `Inherit` 则会在全局级别变为 Debug 时重新启用站点。用 `inherit` 而非复用 `=_`，可避免同一命令在两套系统中产生相反结果。目录应分别展示策略态和当前有效态，不能仅用 `=p`/`=_` 表达三态。

```sh
# 提议接口；upstream main 尚无此文件，模块路径以实际目录为准。
cat /proc/dynamic_debug/control
echo 'module aster_core::fs::* +p' > /proc/dynamic_debug/control
echo 'module aster_core::fs::* inherit' > /proc/dynamic_debug/control
```

写入须有长度上限、UTF-8/转义规则和明确 errno；只允许具有初始 user namespace `SYS_ADMIN` 的主体修改，文件模式也限制写权限。用户输入不得包含代码地址或补丁字节。

#### 策略与现有日志 API 的边界

每个 Debug 站点有 `Inherit`、`ForceOn`、`ForceOff` 三态。`Inherit` 遵循全局阈值，`ForceOn` 可在 `loglevel=info` 时开启选定站点，`ForceOff` 可在全局 Debug 时关闭噪声站点。编译期上限与全局 `Off` 始终为硬限制；非 Debug 日志仍遵循原全局阈值。重启后站点恢复继承，早期目录未就绪时沿用主线的全局过滤路径。

`log_enabled!` 保持全局级别查询的原契约；需要判断某个 Debug 站点是否启用时，使用单独的站点 gate。第三方 `log` crate 首期继续使用全局过滤，其宏无法保证在参数求值前经过第一方站点 gate。全局级别变化须与逐点策略协调，避免 OSTD 与第三方 `log` 的级别失配。

### `#4122` 与执行后端的分阶段关系

[#4122] 提议 OSTD 的通用代码补丁设施，不负责日志目录或查询策略。Dynamic Debug 按以下顺序落地，以便验证功能并衡量优化收益：

1. **先合入原子后端。** 每个站点以原子状态控制 Debug 输出；验证控制接口、选择器、权限及禁用时不求值参数。记录关闭热路径成本、目录体积和批量配置延迟，作为性能基线。
2. **独立合入 [#4122]。** OSTD 完成通用 runtime patch，并验证多 CPU 同步、异常上下文及代码页权限；Dynamic Debug 的用户接口此时不变。
3. **再替换 x86_64 gate。** 用每站点静态分支取代原子读取，保留目录、策略和控制语义；其他架构继续使用原子 gate。在相同工作负载下比较关闭路径、切换延迟与代码体积，再决定是否采用该优化。

以下展示调用侧 API 的预期变化，均为示意而非主线已有接口；描述符和策略保持不变，静态分支由每个站点单独拥有：

```rust
// 第一阶段：宏展开后，先检查编译期上限，再查询站点的原子 gate。
if STATIC_MAX_LEVEL.is_enabled(Level::Debug) && SITE.atomic_enabled() {
    write_record(/* 此处才构造 format_args! */);
}
// 配置侧：SITE.set_policy(policy) 更新原子状态。

// 第三阶段：相同宏位置改用站点独有的静态分支。
if STATIC_MAX_LEVEL.is_enabled(Level::Debug) && SITE.branch().is_enabled_unlikely() {
    write_record(/* 此处才构造 format_args! */);
}
// 配置侧：把所有变化站点的 set_enabled_patch()/set_disabled_patch()
// 构造成一批 CodePatch，再调用 code_patch::apply_patches(...)。
```

`define_static_branch!`、`set_enabled_patch`、`set_disabled_patch`、`apply_patches` 是 [#4122] 的候选 API，集成时以实际合入接口为准。每站点需要独立的 key；共享一个 key 会错误地联动多个日志点。有效分支状态由全局级别与站点策略计算而来；静态分支阶段的全局级别更新也必须重新计算并批量应用受影响站点。关闭时的实际机器码布局须通过反汇编确认，不能假定 NOP 必然等同某种跳转。

### 更新与并发

**为什么要协调。** 一条选择器可能命中成千上万个站点；同时，其他 CPU 正在执行日志宏，另一位管理员可能写入相反命令，全局 `set_max_level` 也可能变化。若解析到一半就修改状态，非法命令会留下部分结果；若逐站点执行 runtime patch，会反复暂停其他 CPU。主线 `set_max_level` 还同步 OSTD 与第三方 `log` crate，已注明并发调用会令两者失配。故配置路径需要串行化，日志热路径则不应获取该锁。

**Linux 的做法。** `lib/dynamic_debug.c` 用 `ddebug_lock` 保护目录遍历及规则更新，读取目录也通过 seq-file 迭代器持锁；每个描述符的 flags/static key 决定执行。Linux 的多条命令按顺序执行，不提供整批跨站点回滚。这说明可以允许读者短暂看到更新中的状态，但接口不能声称原子事务。

**Asterinas 的方案。** 配置路径按以下顺序执行，日志热路径不获取配置锁：

1.  **准备变更：** 在 task context 下检查权限和完整输入，解析、匹配并生成计划。语法错误或零匹配在修改前返回；重复设置应幂等。
2.  **串行提交：** 持配置锁重新核对全局级别和策略版本。原子后端逐站点写入，读者可能看到新旧混合，不承诺整组同时切换。静态分支后端先构造并验证整批 `CodePatch`，仅调用一次 `apply_patches`，成功后再发布策略及目录状态。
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
| 目录 | `__dyndbg` 含模块、函数、文件、行、格式串和 flags/class，支持未执行点与可加载模块 | 静态表先记录 Rust module path、文件、行、级别和策略；函数、class、动态模块不在首期 |
| 路径 | procfs 控制文件；挂载 debugfs 时另有 debugfs 别名 | 首期提供 procfs；debugfs 可后续映射同一后端 |
| 查询 | selector 取交集，支持 `*`/`?`、范围、空 selector 和多条命令 | 首期单条、单 selector；其他语法需要明确扩展 |
| 状态 | `+p`/`-p` 设置/清除 print 位，`=p` 赋值为仅 print，`=_` 清空 flags | `+p`/`-p` 强制开关；`inherit` 恢复继承；不接受 Linux 的 `=_` |
| 全局级别 | dyndbg 选调用点；console loglevel 影响控制台可见性 | 显式站点可在 `loglevel=info` 时输出 Debug；全局 `Off` 是硬总开关 |
| 热路径 | 有 jump label 时使用 static key，否则检查 flags | 先用原子 gate；[#4122] 合入并验收后可替换 x86_64 为静态分支 |

Linux 脚本即使只用 procfs 与 `module/file/line +p/-p`，也必须检查 Rust 路径、目录列格式和权限。依赖 `=p`、`=_`、复杂 glob、批量命令、函数或 class 的脚本不能直接复用。Linux `=_` 清空 flags 并禁用打印；Asterinas 的 `inherit` 撤销覆盖后可能随全局 Debug 级别重新输出。两者既不同义，也都不应被笼统称为“恢复默认”。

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

1. 同一 boot 内可枚举未执行站点，并按文件、行、模块精确启停；`loglevel=info` 时只有选中的 Debug 点输出，默认行为保持兼容。
2. 关闭点不求值有副作用的参数；覆盖 `debug!`、直接 `log!(Level::Debug, ...)`、通过编译期常量指定 Debug、非 Debug 宏、宏卫生、隐式格式捕获、泛型/内联/LTO、早期启动及 bridge 语义。
3. SMP 并发日志与重复配置不死锁；错误命令和失败 patch 不报告虚假成功；权限与偏移读取正确。
4. 测量 x86_64 release 反汇编、热路径、二进制/目录体积及批量切换延迟；其他架构原子后端功能一致。
5. 原生改码通过安全评审后才启用；文档说明接口、限制及典型诊断操作。

## 待决问题

- 是否接受调用点状态覆盖全局 Debug 阈值，以及 `Off` 作为硬总开关？
- 是否按先合入原子后端、再由 [#4122] 替换的顺序推进？OSTD 日志目录注册 API 如何最小化？
- Linux 兼容入口及 selector 名称、glob 是否需要严格兼容？`inherit` 是否适合作为撤销覆盖命令？组件映射由谁维护？
- 安全的 NMI/#MC 可达性约束与 W^X 何时成为 native backend 的合入门槛？
- `log_enabled!` 与第三方 bridge 的进一步统一是否纳入下一阶段？

## 依据与参考

- [#2941] 提出全局 Debug 日志淹没目标日志的问题，并询问 OSTD/kernel 职责及 Linux selector 到 Rust 的映射；该 issue 已关闭，本文不将其视为获批设计。
- [#4122] 提议 OSTD/x86 的启动期及运行时代码修改机制；本设计只依赖其未来经安全评审的实现。
- [路线图][roadmap] 跟踪实施阶段；[Linux 参考][linux-dyndbg] 与 [DebugFS 参考][debugfs] 提供详细背景，[代码修改背景][alternatives] 解释 static branch 与 alternatives 的关系。
- 源码核对：Asterinas upstream `main` 的 `ostd/src/log/{macros,logger,bridge}.rs`、`kernel/core/comps/logger`；Linux `include/linux/dynamic_debug.h`、`lib/dynamic_debug.c`、`Documentation/admin-guide/dynamic-debug-howto.rst`。本地源码状态可能随独立仓库更新变化。

[#2941]: https://github.com/asterinas/asterinas/issues/2941
[#4122]: https://github.com/asterinas/asterinas/issues/4122
[roadmap]: roadmap.md
[linux-dyndbg]: appendix/linux-dynamic-debug.md
[debugfs]: appendix/debugfs.md
[alternatives]: alternatives.md
[english]: design-proposal-EN.md
