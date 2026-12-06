# Dynamic Debug implementation roadmap

- Status: Proposed / 2026-12-06
- Baseline: `141dcb212`
- Design: [RFC-dynamic-debug.md](RFC-dynamic-debug.md)

## 1. Work breakdown

主线是解决 #2941 的调用点过滤；#4122 是可复用底层设施的独立主线。先完成原子语义验证，再接入 native patching，避免一次 PR 同时引入不成熟的 text patcher、日志注册机制、用户 ABI。所有 PR 建议按完成条件推进。

| ID | Priority | Work item / proposed PR | Dependencies | Estimate |
|---|---|---|---|---|
| D0 | P0 | RFC 讨论、明确 ABI 和安全边界 | — | 2–3 天 |
| D1 | P0 | OSTD log site 元数据与静态收集 PoC | D0 | 3–5 天 |
| D2 | P0 | Debug 宏前置过滤、AtomicBool 分支 | D1 | 3–5 天 |
| D3 | P0 | Kernel policy、selector parser 与控制事务 | D2 | 3–5 天 |
| D4 | P0 | 用户态 control 接口、权限、端到端验证 | D3 | 3–5 天 |
| P1 | P0 for native | #4122 boot patching、slot、链接器 | D0 | 独立估算 |
| P2 | P0 for native | #4122 SMP runtime patching、同步及异常约束 | P1 | 独立估算 |
| P3 | P0 for native | #4122 公共静态分支 API 与原子 fallback | P2 | 独立估算 |
| D5 | P1 | 接入 code_patch、批量变更、native 安全审计 | D3, P3 | 5–8 天 |
| D6 | P1 | 性能、跨架构回归、文档及日志级别审计 | D4, D5 | 4–7 天 |
| D7 | P2 | bridge、format/func/component、debugfs 兼容扩展 | D4 | 另行排期 |

```mermaid
flowchart TD
  A[D0 RFC] --> B[D1 site catalog]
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

## 2. PR checklist and exit criteria

### D0 — Design decisions

- [ ] 以 RFC 为基础与维护者讨论 #2941 两项未决问题（层间职责、选择器映射）；确认是否重开 issue 或新建 follow-up。
- [ ] 确认 `Off`、Inherit/override、默认启动行为、Linux flags 与 Rust 扩展语义；明确 MVP control ABI。
- [ ] 审计 `set_max_level` / `log_enabled!` 调用点及 logging 初始化顺序，确定全局更新协调方案。
- [ ] 确定 #4122 合入依赖、NMI/MC 和 W^X 策略；原子后端可先落地的条件。

交付：评审过的设计、可独立 review 的 PR 序列与可量化性能标准。

### D1 — Static log site catalog

- [ ] `ostd/src/log/` 新增 `log_site`，不可变 metadata、opaque ID、可迭代目录；注册无需先执行日志。
- [ ] 比较 inventory 与 OSTD 安全 linker-table wrapper；核查早期 boot、链接脚本、LTO/GC、泛型重复 slot、相同行多个宏、crate 同名等。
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
- [ ] 支持 file、line、module Rust path，AND 组合、glob、三态控制与列举；测试非法输入和零匹配。
- [ ] 配置锁协调全局级别与 site 修改；避免 `set_max_level` 和 bridge 失配。
- [ ] 解析/验证/计划与提交分离，支持批量变更及失败回报；确定不保证跨站点原子瞬间的约束。

交付：无 VFS 依赖的策略 API，可通过 ktests 验证选中范围和状态。

### D4 — User-facing control (functional MVP)

- [ ] 调研 `kernel/core/src/fs/fs_impls/procfs` 节点注册与权限模型，优先实现 `/proc/dynamic_debug/control`；确定是否使用现有伪文件抽象。
- [ ] 读取目录支持 offset、EOF、有限内存；写入只接受有界合法命令，权限检查包含写入时凭据。
- [ ] 增加用户态回归：查询、选择未曾执行站点、开启、关闭、恢复、无权访问、非法命令、并发读写。
- [ ] 选 syscall 或文件系统日志做真实演示：启动低阈值，只开启目标模块；记录尚不能选择 PID 的限制。

交付：不重启、不重新编译即可控制 Debug sites 的 MVP（允许 atomic 快路径成本）。

### P1–P3 — #4122 independent prerequisites

- [ ] P1：x86 linker sections、CodeSlot 校验、boot-only patch，BSP 时序与边界测试。
- [ ] P2：runtime IPI rendezvous、writer 串行、指令流序列化、异常路径排除、无冲突与失败语义；4 CPU QEMU 压力。NMI/#MC、可达回调、IPI 锁及 writer 上下文是安全门槛。
- [ ] P3：公开 `define_static_branch!`、opaque `CodePatch`、`apply_patches`/`PatchError` 及 AtomicBool fallback；四种 init/hint 组合和泛型 consumer 验证。static call 等其他消费者由 #4122 独立负责，Dynamic Debug 只要求 branch 子集。
- [ ] 审核 W^X 和 alias 策略，确保 safe kernel 无法任意指定机器码；确认部分失败契约。

交付：真正合入的、安全的跨架构接口；现阶段 issue 提案不等于仓库已有 API。

### D5 — Native integration

- [ ] 替换 D2 gate 后端，确保初始状态、全局 Off、override 与 atomic 版本一致。
- [ ] 验证 macro site 使用 #4122 的 branch tag 覆盖所有内联/单态化 slot；无孤立/冲突描述符。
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
- [ ] 只有基准支持时再做 riscv64/loongarch64 等 native backend、目录压缩、快速 patch protocol；由 #4122 或后续通用设施负责。

## 3. Milestones and effort

按一位熟悉 Rust/内核的开发者估计，工作日，不含维护者评审等待；PR 可交叠，以下区间不是承诺。

| Milestone | Deliverable | Estimate |
|---|---|---|
| M1 | D1–D3 语义 PoC、调用点目录和内核策略 | 约 2–3 周 |
| M2 | D4 用户态可操作的 functional MVP | 累计约 3–4 周 |
| M3 | D5–D6 native 集成与质量闭环（假设 #4122 已准备好） | 累计约 5–8 周 |
| M3 with code patch from scratch | 包含完整底层安全实现、SMP 与审查 | 约 8–12 周以上，需独立复估 |

最早可独立交付的是 D1/D2，而非等待整个 static call、boot alternatives 或多架构 patching 系统完成。若 #4122 延期，先推进 D3/D4 原子方案；native 模式的安全条件未满足时保留 atomic 模式。M2 仍需要维护者接受 atomic MVP 的性能取舍。

## 4. Immediate next actions

1. 用 RFC 在 #2941/#4122 明确接口与合入顺序。
2. 实施 D1 小型原型：两个 crate、多处宏展开、未执行站点、泛型/LTO 元数据保留。
3. 用 D2 原子 gate 演示 `loglevel=info` 下选择性 Debug 输出，并量化基线。
4. 并行跟踪 #4122 的 branch API 与安全门槛，避免复制底层 patching 代码。

## 5. Sources

- [#2941: Introducing Dynamic Debug Framework to Asterinas](https://github.com/asterinas/asterinas/issues/2941)
- [#4122: Unified x86 alternatives for boot and runtime patching](https://github.com/asterinas/asterinas/issues/4122)
- [RFC](RFC-dynamic-debug.md)（含现状、历史对话来源限制及开放问题）
