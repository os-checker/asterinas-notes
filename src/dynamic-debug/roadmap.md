# Dynamic Debug implementation roadmap

- Status: Proposed / 2026-12-07
- Baseline: `141dcb212`
- Design: [RFC-dynamic-debug.md](RFC-dynamic-debug.md)
- Implementation notes: [Linux Dynamic Debug](appendix/linux-dynamic-debug.md), [DebugFS](appendix/debugfs.md)

## Repository baseline and scope

对照本地 `~/asterinas`（`141dcb212`）和 `~/linux` 的实现后，当前 Asterinas 仍没有 Dynamic Debug 目录、调用点开关或静态代码 patch API。现有日志路径集中在 `ostd/src/log/macros.rs`：`log!` 在构造 `Record`/执行格式化参数前检查编译期 `STATIC_MAX_LEVEL` 和全局 `max_level`；`set_max_level` 与 `log_enabled!` 是全局级别机制，不提供调用点选择。`kernel/core/comps/logger` 是现有后端位置。

Asterinas 已有可复用基础：procfs 使用静态目录表和 `ProcFileOps`，文件支持 offset 读取及 `write_at` 扩展；因此 MVP 可在 procfs 注册受控文件，不需要先实现 DebugFS。尚需在具体文件实现中处理有界命令输入、权限、并发事务和完整目录读取。Linux Dynamic Debug 的控制文件是目录状态视图和命令入口，不是日志缓存；`/proc/dynamic_debug/control` 与挂载后的 debugfs 路径是同一状态的两个入口。首期应先做一个稳定且受权限保护的 procfs 入口，debugfs 别名不是前置条件。

Linux 的实现也说明描述符需覆盖源码文件、行、函数、模块、格式串和 flags，且目录包括尚未触发的站点；selector 条件 AND 组合、多个命令分别应用。Linux 以静态分支减少关闭路径成本，但保留 flags 分支作为无 jump-label 时的路径。Asterinas 的 Rust `Debug` 级别可作为首期范围，Linux 的设备专属宏、hex dump、class、前缀 flags、模块加载参数及完整语法不属于 MVP。

## Work breakdown

主线是解决 [#2941] 的调用点过滤；[#4122] 是可复用底层设施的独立主线。先交付可工作的原子方案，再接入 native patching，使目录、选择器和控制 ABI 不依赖代码 patching。[#4122] 目前是 issue/提案依赖，不应按已存在的 API 估算；只有其安全的 runtime API 落地后，才启动 native 集成。所有 PR 建议按完成条件推进。

| ID | Priority | Work item / proposed PR | Dependencies |
|---|---|---|---|
| D0 | P0 | RFC 讨论、明确 MVP ABI 和安全边界 | — |
| D1 | P0 | OSTD log site 元数据与静态收集 PoC | D0 |
| D2 | P0 | Debug 宏前置过滤、AtomicBool 分支 | D1 |
| D3 | P0 | Kernel policy、selector parser 与控制事务 | D2 |
| D4 | P0 | `/proc/dynamic_debug/control`、权限、端到端验证 | D3 |
| P1 | P0 for native | [#4122] boot patching、slot、链接器 | D0 |
| P2 | P0 for native | [#4122] SMP runtime patching、同步及异常约束 | P1 |
| P3 | P0 for native | [#4122] 公共静态分支 API 与原子 fallback | P2 |
| D5 | P1 | 接入 code_patch、批量变更、native 安全审计 | D3, P3 |
| D6 | P1 | 性能、跨架构回归、文档及日志级别审计 | D4, D5 |
| D7 | P2 | bridge、format/class、启动参数、debugfs 兼容扩展 | D4 |

```mermaid
flowchart TD
  A[D0 RFC / MVP ABI] --> B[D1 site catalog]
  B --> C[D2 atomic macro]
  C --> D[D3 filter policy]
  D --> E[D4 control MVP]
  A --> P1[P1 boot patching]
  P1 --> P2[P2 SMP patching]
  P2 --> P3[P3 public API]
  P3 --> F[D5 native integration]
  D --> F
  E --> G[D6 validation and docs]
  F --> G
  E --> H[D7 extensions]
```

## PR checklist and exit criteria

### D0 — Design decisions

- [ ] 以 RFC 为基础与维护者讨论 [#2941] 两项未决问题（层间职责、选择器映射）；确认是否重开 issue 或新建 follow-up。
- [ ] 确认 `Off`、Inherit/override、默认启动行为、Linux flags 与 Rust 扩展语义；明确 MVP control ABI。
- [ ] 审计 `set_max_level` / `log_enabled!` 调用点及 logging 初始化顺序，确定全局更新协调方案。
- [ ] 确定 [#4122] 合入依赖、NMI/MC 和 W^X 策略；原子后端可先落地的条件。

交付：评审过的设计、可独立 review 的 PR 序列与可量化性能标准。Linux 对照只用于确定兼容边界，不要求首期复制其完整 selector/flags ABI。

### D1 — Static log site catalog

- [ ] `ostd/src/log/` 新增 `log_site`，不可变 metadata、opaque ID、可迭代目录；注册无需先执行日志。
- [ ] 检查 OSTD 现有 linker-table/inventory 能力；核查早期 boot、链接脚本、LTO/GC、泛型重复 slot、相同行多个宏、crate 同名等（当前尚无 log-site 目录）。
- [ ] 保持 `Record` 瞬时对象 API；描述符不存格式化结果或裸地址；确定模板提取限制。
- [ ] 设计针对首期 Debug sites 的编译裁剪 feature；与当前 STATIC_MAX_LEVEL 和第三方 log feature 协调。

交付：小型 PoC 能列出未执行站点并证明最终二进制中的 site/slot 对应关系。

### D2 — Atomic reference implementation

- [ ] 修改 `ostd/src/log/macros.rs` 的 Debug 路径，兼容 `debug!` / `log!`、隐式 format capture 和 prefix。
- [ ] 在格式化之前通过原子分支决定是否输出；默认行为与旧阈值一致，编译被裁剪的 site 不可恢复。
- [ ] 明确 early console、panic、OOM 和 IRQ 路径；禁用分支不加锁、不分配。
- [ ] 针对参数副作用、宏卫生、所有默认级别及 `log_enabled!` 语义写 ktests；验证第三方 bridge 不受影响。

交付：可运行的 per-site gate；未接入用户 API 前可通过内部控制演示。

### D3 — Kernel policy and selectors

- [ ] 在 `kernel/core/comps/logger` 实现安全 Rust `log_filter`/`log_control` 模块，依赖 OSTD 目录和 gate。
- [ ] MVP selector 先支持 file、line/range、module/crate 与 Rust module path；单条命令多条件 AND、glob、列举及显式 `on/off/default`（或等价三态）语义。`format` 子串与 `func` 暂列扩展，除非 D0 证明 Rust 构建可稳定提供对应字段。
- [ ] 配置锁协调全局级别与 site 修改；避免 `set_max_level` 和 bridge 失配。
- [ ] 解析/验证/计划与提交分离，支持批量变更及失败回报；确定不保证跨站点原子瞬间的约束。

交付：无 VFS 依赖的策略 API，可通过 ktests 验证选中范围和状态。

### D4 — User-facing control (functional MVP)

- [ ] 按现有 procfs 静态目录表注册 `/proc/dynamic_debug/control`，使用 `ProcFileOps` 或 per-open file abstraction；在实现前确认检查当前写入者凭据的可用路径及文件 mode。
- [ ] 读取目录支持 offset、EOF、有限内存；写入按单次 write 设上限，完整解析和预验证后再提交，权限检查包含写入时凭据。读视图列出所有已注册站点（包括从未执行的站点），不是历史日志。
- [ ] 增加用户态回归：查询、选择未曾执行站点、开启、关闭、恢复默认、无权访问、非法/超长命令、并发读写及 offset/EOF。
- [ ] 选 syscall 或文件系统日志做真实演示：启动低阈值，只开启目标模块；记录尚不能选择 PID 的限制。

交付：不重启、不重新编译即可控制 Debug sites 的 MVP（允许 atomic 快路径成本）。首期一个 procfs 路径即可；debugfs 是可选别名，不是控制机制本身。

### P1–P3 — [#4122] independent prerequisites

- [ ] P1：x86 linker sections、CodeSlot 校验、boot-only patch，BSP 时序与边界测试。
- [ ] P2：runtime IPI rendezvous、writer 串行、指令流序列化、异常路径排除、无冲突与失败语义；4 CPU QEMU 压力。NMI/#MC、可达回调、IPI 锁及 writer 上下文是安全门槛。
- [ ] P3：公开 `define_static_branch!`、opaque `CodePatch`、`apply_patches`/`PatchError` 及 AtomicBool fallback；四种 init/hint 组合和泛型 consumer 验证。static call 等其他消费者由 [#4122] 独立负责，Dynamic Debug 只要求 branch 子集。
- [ ] 审核 W^X 和 alias 策略，确保 safe kernel 无法任意指定机器码；确认部分失败契约。

交付：真正合入的、安全的跨架构接口；现阶段 issue 提案不等于仓库已有 API。

### D5 — Native integration

- [ ] 替换 D2 gate 后端，确保初始状态、全局 Off、override 与 atomic 版本一致。
- [ ] 验证 macro site 使用 [#4122] 的 branch tag 覆盖所有内联/单态化 slot；无孤立/冲突描述符。
- [ ] 每个命令生成一次批量 patch，跳过 no-op；测试重复配置、失败和并发全局更新。
- [ ] 分析所有可从 NMI/#MC、patcher、IPI parking/trap 调用的日志；若无法保证安全则这些路径保留原子 gate，不启用 native patching。
- [ ] 评估早期 init 过渡以及紧急日志行为，确保配置锁不会进入热路径。

交付：x86_64 动态筛选使用静态分支；其他架构功能一致，安全审计通过。

### D6 — Quality and level semantics

- [ ] 在 Docker 项目环境按 x86_64、riscv64、loongarch64 可用矩阵运行编译、ktest、lint 及用户态回归。
- [ ] 对比旧宏、atomic gate、native branch，测禁用和开启成本、二进制/元数据开销、1/100/1000 site 更新延迟、SMP/虚拟化尾延迟；保存 release 反汇编。性能目标由 D0 冻结。
- [ ] 审计高频 info 日志应否降至 Debug、Notice 与 Info 分界、第三方 Trace→Debug 映射；避免大规模无关重分类，一次处理一个子系统。
- [ ] 在 Asterinas Book 添加使用说明、选择器、ABI、默认策略、权限、示例、与 Linux 差异和日志级别指南。

交付：能够合入并维护的完整第一期实现。

### D7 — Optional follow-ups

- [ ] format 模板匹配与函数名获取（验证编译方案或显式命名标注）；crate/component 映射与兼容规则。
- [ ] 第三方 log bridge 的 target 过滤，明确未求值保证与静态目录能力的差别；必要时细化全局级别映射。
- [ ] 若 debugfs 独立支持落地，添加标准 control 路径别名，复用 parser、策略和权限。
- [ ] 若实际需求是按进程/PID 过滤，单独讨论 task-context 信息、IRQ 上下文与性能代价。
- [ ] 只有基准支持时再做 riscv64/loongarch64 等 native backend、目录压缩、快速 patch protocol；由 [#4122] 或后续通用设施负责。

## Phases

### 短期：MVP（D0–D4）

目标是交付可运行的原子后端 Dynamic Debug：可枚举所有已编译站点（包含未执行站点），通过最小 selector 选择并启停 Debug 调用点，并从 `/proc/dynamic_debug/control` 受控访问。D0 冻结语义和 ABI；D1/D2 建立站点目录及宏 gate；D3/D4 完成策略、命令接口、权限与端到端验证。该阶段不依赖代码 patching，也不要求 debugfs。

### 中期：native 后端与质量闭环（P1–P3、D5–D6）

目标是在 atomic MVP 可用后，基于独立的 [#4122] 工作交付安全的静态分支后端，并完成性能、跨架构和文档闭环。P1–P3 先提供 boot/runtime patching 与公共 API；D5 才将 Dynamic Debug 接入 native branch。若 [#4122] 尚未满足 runtime 安全门槛，中期仍可先完成 D6 中与 atomic 后端相关的测量、回归和文档，native 集成保持待定。

### 长期：扩展能力（D7）

按实际需求逐项增加 format/class 选择、函数名或 component 映射、第三方 bridge 过滤、启动参数、debugfs 兼容入口、PID 过滤及其他架构优化。扩展应复用 MVP 的目录、parser、策略和权限模型；需要独立 ABI 或上下文语义的项目另行设计。

## Immediate next actions

1. 用 RFC 在 [#2941] 明确 MVP 的站点字段、默认状态、selector 子集、恢复语义及权限；把 [#4122] 作为 native 后端依赖跟踪。
2. 实施 D1 小型原型：两个 crate、多处宏展开、未执行站点、泛型/LTO 元数据保留；验证宏调用点标识不会因内联/单态化产生不可枚举或重复控制问题。
3. 用 D2 原子 gate 演示全局级别允许 Debug 时选择性输出，并验证全局级别仍可关闭输出；量化旧宏与 gate 成本。
4. D3/D4 复用 logger 和 procfs 的现有结构，先交付 AtomicBool MVP；按 [#4122] 实际合入状态再决定 D5 排期。

## Sources

[#2941]: https://github.com/asterinas/asterinas/issues/2941
[#4122]: https://github.com/asterinas/asterinas/issues/4122

- [#2941: Introducing Dynamic Debug Framework to Asterinas][#2941]
- [#4122: Unified x86 alternatives for boot and runtime patching][#4122]
- [RFC](RFC-dynamic-debug.md)（含现状、历史对话来源限制及开放问题）
