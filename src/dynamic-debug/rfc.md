# RFC: Fine-grained Runtime-configurable Kernel Logging (Dynamic Debug)

- Status: Draft / Request for Comments
- Date: 2026-12-06
- Baseline: Asterinas `141dcb212`
- Related: [#2941](https://github.com/asterinas/asterinas/issues/2941), [#4122](https://github.com/asterinas/asterinas/issues/4122)
- Implementation plan: [roadmap-dynamic-debug.md](roadmap-dynamic-debug.md)

## 1. Summary

为 Asterinas 增加运行时可配置的日志调用点过滤能力，使开发者能够在不重启、不重新编译内核的情况下，仅启用感兴趣的 Debug 日志。复用 #4122 提案中的通用静态分支机制降低关闭日志的成本，并保持 framekernel 安全边界。

本文沿用 Dynamic Debug 作为与 Linux 对应的功能名称；对 Asterinas 内部设计，建议使用 `log_site`、`log_filter`、`log_control` 等表达实际职责的名称。本文是待讨论的设计，不代表维护者已接受；#2941 已因长期无活动关闭，重新推进应先获得设计反馈。

## 2. Motivation and current state

#2941 的典型问题是全局开启 Debug 导致 systemd 等后台任务的大量 syscall 日志淹没目标日志。编译期 feature 虽可裁剪，却需要重新构建。#2941 的维护者评论明确提出两个问题：OSTD 与 kernel 的职责如何划分，以及 Linux module/function/file 选择器如何映射到 Rust 路径与组件。

当前代码与 issue 初稿已有差异：

| 位置 | 当前行为 | 影响 |
|---|---|---|
| `ostd/src/log/macros.rs` | `debug!` 委托给 `log!`，先检查 `STATIC_MAX_LEVEL` 与 `max_level()`，才构造 `Record` | 现有前置过滤是最佳接入点 |
| `ostd/src/log/logger.rs` | `Record` 包含 level、prefix、args、module_path、file、line；运行时最大级别为原子变量 | Record 是瞬时对象，不能充当调用点目录 |
| `ostd/src/log/bridge.rs` | 第三方 `log` crate 桥接；Trace 映射为 Debug，且同步全局上限 | 第三方宏无法直接获得 OSTD 静态分支 |
| `kernel/core/comps/logger` | 安全 Rust logger，当前输出带时间戳的串口日志 | 接收端过滤已晚于参数求值 |
| `kernel/core/comps/cmdline` | 使用 inventory 收集启动参数 | 可参考注册机制，但须核查早期初始化时序 |
| `kernel/core/src/fs/fs_impls` | 已有 sysfs/procfs 等；未发现 debugfs 实现 | 不应假设 Linux control 文件已存在 |

OSTD 当前为 syslog 八级严重性（Emerg 至 Debug）；不存在独立的第一方 Trace 级别。#2941 提出的 info/debug/trace 整理应修订为适配当前体系的日志语义审计。

## 3. Goals and non-goals

- 按调用点、文件、行号、Rust module path/组件启停 Debug 日志；提供可查询目录。
- 禁用路径不求值日志参数，不分配、不加锁、不遍历规则；x86_64 目标是由静态分支承担筛选，无额外数据加载或间接调用。用生成代码与基准验证，避免宣称绝对零开销。
- 保留旧启动行为和编译期裁剪；其他架构允许原子 fallback。
- 支持有权限的用户态运行时控制；并发更新安全、错误可解释。
- 首期不要求完整 debugfs、动态模块加载、任意级别按调用点过滤、跨架构 native text patching、static call、ftrace/eBPF，以及按 PID/进程过滤（后者是独立需求，文件过滤无法选择某一进程）。

## 4. Design overview

```mermaid
flowchart TD
  A[Debug macro in OSTD] --> B[Log site descriptor and branch]
  B -->|enabled| C[Record and logger backend]
  D[Kernel control endpoint] --> E[Parser and selector engine]
  E --> F[Catalog and policy]
  F --> G[OSTD code_patch API]
  G --> B
```

OSTD 已拥有第一方宏和早期日志，因此必须提供日志调用点描述、静态注册及执行路径的基础机制；不能反向依赖 kernel。OSTD `code_patch` 负责通用代码修改与同步，不理解日志规则。kernel logger component 负责目录视图、选择器、默认策略、控制事务；核心 VFS 层负责权限和文件语义。适配层通过安全 API 遍历和操作描述符。任何 unsafe linker section 和指令操作留在 OSTD，kernel 保持 `deny(unsafe_code)`。

### 4.1 Log site

每次 Debug 宏展开生成一个静态描述符与可独立控制的分支。建议字段：`module_path`、`file`、`line`、`column`、`level`、`prefix`、可用时的原始 format literal，以及 opaque branch handle。ID 在单次启动内唯一，可用目录序号；不能仅用 file:line 当唯一键（同一行、宏扩展、不同 crate 均可能碰撞）。不得向用户态暴露地址。泛型多次单态化、内联、LTO 可能产生多个执行 slot，一个逻辑 site 应控制全部相关 slot；用最终 ELF 验证不丢失注册、不产生孤立 slot。先验证现有 inventory 方案的可用时点；若不能覆盖 OSTD early boot，选 OSTD 封装的静态 linker table。目录必须能覆盖未实际执行过的调用点。

宏需支持现有 `debug!`、`log!(Level::Debug, ...)` 和隐式格式捕获；不要依赖把 `format_args!` 存入静态表。格式匹配仅使用可取得的模板，不求值参数；无法提取模板的语法标记为不可匹配。Rust 没有稳定的通用 `function_name!`；MVP 不伪造函数名，先支持模块路径，后续讨论显式标注或编译期工具。

### 4.2 Filtering semantics

建议设定三态：`Inherit`、`ForceOn`、`ForceOff`。编译期上限是硬限制，已裁剪日志不可恢复；全局 `Off` 保持紧急总开关；其余情况下，Debug 调用点默认继承原全局阈值，显式规则覆盖 Debug 的默认选择，可在 `loglevel=info` 时只开启指定站点。非 Debug 日志维持原阈值。全局阈值变化仅重算 Inherit 站点（全局 Off 影响全部），保留显式策略；重启恢复默认。启动早期尚未启用目录时保留旧宏路径语义，明确从何时开始允许 control。

为使关闭路径无额外全局原子加载，正常运行阶段将全局阈值和 per-site 策略折叠为一个有效分支。全局级别变更与控制命令共享串行化协调，重新计算有效状态、批量应用 patch；不能继续让 `set_max_level` 在任何上下文无协调地修改全局状态。应先审计调用者、保留兼容入口或明确引入新的 task-context 控制入口，处理桥接级别同步。早期过渡及失败状态需定义；不能隐式改变 `log_enabled!` 对原全局查询的契约：新增 site-aware 查询仅在需要时使用。

第三方 `log` crate 保持现有全局行为作为 MVP；第二期可在 bridge 按 target/module/file/line 过滤（无静态目录保证、不能避免第三方参数求值），独立标明能力差异。不可为了 bridge 提高全局上限而无意放出全部 Debug/Trace。

### 4.3 Static branch integration

以 #4122 的 `define_static_branch!`、`set_enabled_patch` / `set_disabled_patch`、`apply_patches`、`PatchError` 为候选接口，最终以实际合入 API 为准。每个 site 对应可独立设置的 bool，无需 reference-counted static key；不应要求 static call。先实现语义一致的 AtomicBool 后端，随后替换为 OSTD code_patch 后端。代码示意（非已存在 API）：

```rust
// Macro expansion: schematic only
if STATIC_MAX_LEVEL.is_enabled(Level::Debug) && SITE.is_enabled() {
    write_record(/* format_args! evaluated here */);
}
```

x86_64 关闭分支应直接跳过或以 NOP 落入跳过布局，具体取决于分支 hint 和机器码布局；验证实际反汇编，不把 NOP 当成必然跳转。非 x86_64 采用 #4122 的原子 fallback；仅在实测有必要时升级 native backend。

### 4.4 User interface

建议采用 Linux 风格子集，同时以 Rust 路径表示模块：

```sh
# Proposed interface, not available yet
cat /proc/dynamic_debug/control
echo 'module aster_core::fs::* +p' > /proc/dynamic_debug/control
echo 'file foo.rs line 20-40 -p' > /proc/dynamic_debug/control
echo 'module aster_core::fs::* =_' > /proc/dynamic_debug/control
```

上述为示意；实际模块名从目录读取。候选路径 `/proc/dynamic_debug/control`（Linux 也提供此入口），在 debugfs 支持后再提供 `/sys/kernel/debug/dynamic_debug/control` 同一后端。不要在 sysfs 普通属性中硬塞巨大可枚举目录。`module` 匹配完整 Rust module path（明确 glob 语义）；`file` 匹配源码路径或 basename；`line` 支持单行/闭区间；`format` 子串、`func` 与明确的 `component` 映射作为扩展。区别 crate/component 与 Rust module，不假设一一对应。多个 selector 是 AND；`+p` 强制启用、`-p` 强制禁用；`=_` 是提议的继承扩展，须明确与 Linux 的 flags 赋值语义区别，避免把 Linux `=p` 误称恢复默认。无 selector 明确表示全部；首期单条写入，限制长度，拒绝非法语法/未知选择器/不支持 flag；零匹配返回明确错误（兼容性需评审）。目录展示有效状态和继承/override 状态、源码信息；支持分段读与 offset，限制内存占用。路径、转义、errno、权限均作为待冻结 ABI。

### 4.5 Update and concurrency

用户写入 → 校验权限/上下文 → 完整解析 → 在 task-context 配置锁下查询静态目录、生成变更计划 → 调用批量 `apply_patches` → 成功后提交策略并发布目录状态。只更新变化站点，避免 N 次 SMP rendezvous。若 backend 不保证预验证失败时无副作用，必须先明确错误与恢复协议；如发生不可恢复的部分应用，报告失败并阻止继续配置或可靠重同步，不能宣称事务完成。原子 fallback 允许读者在批量更新中看到新旧混合，不承诺跨站点瞬时原子性；已越过分支的日志可能在禁用之后输出。

### 4.6 Safety

#4122 的 x86 runtime 方案为 5-byte slot 写入、IPI park 和指令流同步。写者锁不能阻止其他 CPU 执行撕裂指令；需验证 slot 边界、目标、类型、重叠、CPU online 集合及所有 CPU 同步。尤其 NMI/#MC 不受 CLI 和普通 IPI parking 保护；日志宏可从任意上下文调用，不能仅假定 NMI handler 在 OSTD 就足够安全：审计其传递调用图（panic、异常、公共 helper 及回调），禁止到达可 patch 日志；如果无法机械保证，则这些站点使用原子 fallback 或暂缓硬件 patch。patcher/parking/trap 路径自身同理，不得递归 logging 或依赖被 park CPU 持有的锁。所有 unsafe 及 W^X/可写 alias 细节由 OSTD 管理。控制文件必须限制有权修改全局内核状态的主体，并考虑目录泄漏构建路径和日志敏感内容；输出有界，禁止输入直接构造地址或字节。不得将 Debug 日志作为控制程序副作用所必需的逻辑。

## 5. Alternatives

| Approach | Trade-off |
|---|---|
| Backend-only filtering | 最简单，但已构造参数，未执行的 site 无法直接列举 |
| Per-site AtomicBool | 容易实现和移植，关闭路径增加 load/branch；适合验证 MVP |
| Static branch | 将成本移至控制操作，符合 #2941 性能目标；依赖 #4122 安全成熟度 |
| Build features only | 可完全裁剪，但不能运行时控制；保留作为独立编译上限 |

## 6. Acceptance criteria

1. 同一 boot 中可枚举未执行 site，并按 file/line/module 精确开启和关闭；`loglevel=info` 仅指定 Debug 输出，默认行为保持兼容。
2. 禁用时不求值带副作用的参数；验证 macro hygiene、隐式格式捕获、泛型/内联/LTO、early boot、bridge 行为。
3. SMP 并发日志和重复配置不死锁；错误输入及失败 patch 不产生虚假成功；权限与读取 offset 正确。
4. x86_64 release 反汇编和禁用热路径性能达到已商定预算；报告二进制/目录大小与批量变更延迟；riscv64/loongarch64 原子 fallback 功能一致。
5. 安全评审通过后才启用 native patching；文档说明控制路径、限制、日志级别及典型诊断示例。

## 7. Open questions for maintainers

- 是否接受调用点状态覆盖全局 Debug 阈值，以及 `Off` 作为硬总开关？
- 是否允许先合入原子后端，后续替换 #4122？OSTD 日志目录注册 API 如何最小化？
- Linux 兼容入口及 selector 名称、glob、reset 语法是否需要严格兼容？组件映射由谁维护？
- 安全的 NMI/#MC 可达性约束与 W^X 何时成为 native backend 的合入门槛？
- `log_enabled!` 与第三方 bridge 的进一步统一是否纳入下一阶段？

## 8. References and provenance

- [Issue #2941 and maintainer discussion](https://github.com/asterinas/asterinas/issues/2941)
- [Issue #4122: Unified x86 alternatives for boot and runtime patching](https://github.com/asterinas/asterinas/issues/4122)
- [Linux Dynamic Debug HOWTO](https://docs.kernel.org/admin-guide/dynamic-debug-howto.html)
- 本地源码 `141dcb212`；同目录 `alternativs.md` 提供代码 patching 背景。
- [此前分享对话](https://chatgpt.com/share/6b151101-1b2c-83ec-98ea-fae453a9c391)：未能直接打开完整 transcript；已依据可检索的历史讨论恢复命名、阶段顺序和估时，细节以两个 issue 与本地源码为准。
