# Dynamic Debug 实施路线图

设计讨论见 [#4465]，代码由 [#2] 和 [#3] 跟踪。以下状态对应 `dynamic-debug` 分支的 [`daf30b923`][revision]。设计仍待评审，原型尚未合入上游。完整接口见[中文提案][design-proposal]和[英文提案][english]。

## 当前实现与验证

- **站点与日志级别。** OSTD 为编译期保留的 `debug!` 登记静态站点，启动时按全局级别初始化。非 Off 级别间切换保留选择，Off 清空所有站点并拒绝开启匹配项（`EPERM`）。通用 `log!`、`log_enabled!` 和第三方 bridge 仍按全局级别过滤。
- **命令。** `/proc/dynamic_debug/control` 接受任意顺序的 `module`、`file` 和 `line` 条件，每种最多一次，取交集。直接写入 `+p` 开启全部已登记站点，写入 `-p` 关闭全部站点。仅支持 `+p`、`-p`、`=p`、`=_`。每次写入最多 4095 字节，按命令串行更新，部分失败保留成功结果。
- **后端。** 普通站点读取原子打印位。x86_64 的 `chdir` 模块有两个专用实验槽，尚未接入 [#4122] 的通用补丁设施。OSDK 在 release 构建检查槽位和跳转目标。

| x86_64 定向验证 | 结果 |
|---|---|
| 普通内核与编译期裁剪 | release 构建验证两个改码槽。临时将编译期上限设为 Info 后，站点目录和改码表均为空 |
| 双 vCPU 回归 | 8 组共 39 项断言通过，覆盖全量开启、关闭及整张目录回读。第 30 行启用后输出 `raw_fd`，第 15 行保持关闭，关闭后第二次调用不再输出 |
| 临时探针 | 参数在关闭时不求值，切换非 Off 级别保留选择，Off 清空且拒绝开启 |
| 执行与切换 | 在 `3f04acf62` 完成关闭路径复测及 1、2 个 vCPU 上单站点和 32 站点切换实验，含重复写入对照，详见[实现与实验记录][implementation] |

全量命令版本重跑了 x86_64 双核控制回归。编译期裁剪、临时探针及性能数据沿用 `3f04acf62` 的记录，未重跑其他架构或 Rust 内核单元测试。下列历史验证属于各自版本，不能作为当前版本的通过记录。

## 批量写入版本的历史验证

在 `kernel-dev` 中用 x86_64 QEMU/KVM 定向运行 `dynamic_debug.rs` 的八项内核单元测试，全部通过。测试覆盖命令解析、非法输入、站点筛选、批量顺序、`=p` 替换、部分失败、空批次与注释，以及写入长度边界。

x86_64、aarch64 和 riscv64 分别使用本架构重新编译的 C 测试和对应 initramfs 启动。三个架构的 Dynamic Debug 定向回归各通过 23 项断言，guest 测试程序均退出 0。另一个临时 C 探针通过实际 procfs 写入验证了换行和分号分隔、同一文件描述符反复写入，以及某条命令返回错误时仍保留前后的成功更新。三个架构的探针均退出 0。下节记录上一版站点标志位实现的历史验证。

## 站点标志位版本的历史验证

在 `kernel-dev` 容器内执行 `make check`，并重新编译 x86_64、aarch64 和 riscv64 的 `dynamic_debug.c`。将各架构的新测试程序放入已有的同架构 initramfs，经启动包装脚本只运行这组回归。

| 检查 | 结果 |
|---|---|
| `make check` | 通过。先按容器的 `clang-format` 修正 C 测试文件的格式，再重新执行。 |
| x86_64 QEMU/KVM | 通过，guest 测试程序退出状态为 0。镜像没有系统动态加载器，测试程序使用静态链接。 |
| aarch64 QEMU | 通过，guest 测试程序退出状态为 0。 |
| riscv64 QEMU | 通过，guest 测试程序退出状态为 0。 |
| loongarch64 | 内核编译及链接通过，产物确认为 LoongArch ELF。使用最小 initramfs 完成构建，未运行用户态回归。 |

三个架构的定向回归各通过 23 项断言，覆盖目录和偏移读取、标志添加与删除、`=p`、`=_`、未知标志、超长命令和权限。首次运行时，测试程序读取标志列的宽度为 7，无法完整读回前导 `=` 加七个标志字符。将宽度改为 8 并为字符串结尾留出空间后，全标志组合通过。未执行完整用户态回归。

## 初版实现的历史验证

下列结果针对 PR #3 的初版。初版的控制用例覆盖三态接口，不能作为当前站点标志位版本的启动和回归结果。

| 阶段 | 已实现并验证 | 尚未完成的阶段要求 |
|---|---|---|
| D0 设计约定 | 定义当前单一 selector 命令及 `+p`、`-p`、`=_` 动作；明确 `log_enabled!` 和第三方 bridge 仍为全局语义 | 维护者尚未确认站点身份、全局 `Off`、权限策略、层间职责和原子后端先行方案 |
| D1 站点目录 | OSTD 登记源码元数据及原子状态；C 用例能读取目录中未执行过的站点；目录不保存格式化参数 | 尚未审计最终 ELF 的对齐、身份、泛型、LTO 和多 crate 行为；未测量目录体积 |
| D2 原子 gate | `debug!` 路径在构造格式化参数前通过站点 gate | 尚无专门测试证明禁用时参数副作用不执行；early boot、IRQ、panic 路径尚未专项审计 |
| D3 策略和 selector | 支持 module、file、line 单一条件，以及继承、强制启用、强制禁用 | 策略尚未从 procfs 拆出；无 AND 组合、行号范围、写入串行化和事务计划 |
| D4 控制入口 | procfs 控制文件、有界命令、偏移读取、写入时 `SYS_ADMIN` 检查；C 测试覆盖站点读取、状态切换、非法和超长命令、偏移读取及非特权写入 | 尚未覆盖 EOF、并发访问、真实 Debug 输出筛选和禁用参数副作用 |

### 架构验证记录

| 架构 | 内核编译与链接 | QEMU 启动 | `dynamic_debug.c` |
|---|---|---|---|
| x86_64 | 通过 | 通过 | 通过；regression 测试汇总无失败，进程退出状态为 0 |
| aarch64 | 通过 | 启动冒烟测试通过；另一次 QEMU 运行执行原生 AArch64 测试程序 | 通过；regression 测试汇总无失败，进程退出状态为 0 |
| riscv64 | 通过，产物确认为 RISC-V ELF | 使用原生 initramfs 启动通过 | 通过；使用原生 RISC-V 测试程序，regression 测试汇总无失败，进程退出状态为 0 |
| loongarch64 | 通过 | 未完成可用用户态环境下的启动验收 | 未运行 |

loongarch64 的仓库 CI 工作流目前只运行 lint 和内核编译；项目 Makefile 为该架构生成空的 initramfs 占位文件。因此没有声称 loongarch64 已完整启动或通过 C 用户态测试。此前使用不匹配架构镜像得到的 riscv64 `ENOEXEC` 结果已被原生镜像启动与 C 测试通过的结果取代。

已执行的检查包括：`kernel-dev` 容器内 `make check`；四种架构的内核构建；x86_64、aarch64、riscv64 上的定向 QEMU C 测试；aarch64 和 riscv64 的启动冒烟测试。未运行完整回归套件。loongarch64 的完整启动和 C 测试仍待合适的用户态镜像支持。

## 编号约定

- `D` 表示 Dynamic Debug 自身的工作项（Dynamic Debug），例如 D0–D7；D0–D4 覆盖原子后端 MVP，D5–D6 覆盖原生后端集成与质量闭环，D7 表示可选扩展。
- `P` 表示为原生代码补丁（patching）准备的独立前置工作，对应 [#4122] 的 P1–P3。Linux 中相近的低层机制称为 **jump label patching**；其上层接口通常称为 **static keys/static branches**。这里的 P 不是优先级。

## 工作拆分

主线目标是解决 [#2941] 提出的调用点过滤需求。原子后端先建立目录、策略和控制接口；后续再考虑接入 [#4122] 的通用代码修改设施。目录和控制 ABI 不应依赖原生代码补丁。只有 `#4122` 的 runtime API、安全约束和失败语义实际落地后，才启动 Dynamic Debug 的原生后端集成。

| 编号 | 工作项 | 依赖 | 当前状态 |
|---|---|---|---|
| D0 | 讨论 RFC，冻结 MVP ABI 和安全边界 | 无 | 部分完成；实现了原型语义，维护者决策未完成 |
| D1 | OSTD 日志站点元数据和静态目录 | D0 | 原型已实现；最终 ELF 审计未完成 |
| D2 | Debug 宏前置过滤和原子分支 | D1 | 临时探针通过，待补持久回归 |
| D3 | 内核策略、selector parser 和更新事务 | D2 | 组合条件和串行更新已实现，待拆分解析逻辑并补并发测试 |
| D4 | procfs 控制文件、权限和端到端验证 | D3 | 当前 x86_64 回归通过，待验证其他架构 |
| P1 | 启动期代码补丁、slot 和链接器支持 | D0 | 由 `#4122` 独立跟踪，当前不视为已具备 |
| P2 | SMP runtime patch、安全同步及异常约束 | P1 | 由 `#4122` 独立跟踪，尚未完成 |
| P3 | 安全静态分支 API 和原子 fallback | P2 | 由 `#4122` 独立跟踪，尚未完成 |
| D5 | 接入 `code_patch`，批量更新并完成安全审计 | D3、P3 | 专用原型已验证，通用接口待接入 |
| D6 | 性能、跨架构回归、文档和日志级别审计 | D4、D5 | 已有关闭和切换测量，待补代表性负载 |
| D7 | bridge、format/class、启动参数及 DebugFS 扩展 | D4 | 未开始 |

```mermaid
flowchart TD
  A[D0 设计约定] --> B[D1 站点目录]
  B --> C[D2 原子 gate]
  C --> D[D3 策略和选择器]
  D --> E[D4 procfs 控制与验收]
  A --> P1[P1 启动期代码补丁]
  P1 --> P2[P2 SMP runtime patch]
  P2 --> P3[P3 静态分支 API]
  P3 --> F[D5 原生后端集成]
  D --> F
  E --> G[D6 质量与文档]
  F --> G
  E --> H[D7 可选扩展]
```

## 阶段清单与退出条件

### D0：冻结设计约定

- [ ] 与维护者讨论 [#2941] 提出的 OSTD/kernel 职责边界及 Linux selector 到 Rust 路径的映射。
- [x] 定义组合条件、无条件命令和打印位操作。
- [ ] 由维护者确认全局 `Off` 的拒绝语义、启动初期行为、站点 ID 稳定范围和写入权限。
- [x] 保留 `log_enabled!` 的全局级别查询语义，并明确第三方 `log` bridge 首期不做站点过滤。
- [ ] 审计 `set_max_level` 调用者和日志初始化顺序，验证全局级别重设与启动初始化的顺序。
- [ ] 确认 [#4122] 的依赖边界、NMI/#MC 和 W^X 安全策略，以及原子后端先行的维护者意见。

**交付：** 维护者评审通过的设计、ABI、PR 拆分和可量化的性能目标。

### D1：OSTD 静态日志站点目录

- [x] 在 `ostd/src/log/` 增加 `LogSite` 描述和可迭代的链接器站点段；站点包含模块路径、文件、行号和原子状态。
- [x] 站点注册不依赖日志调用实际执行；C 回归用例能读取未执行站点。
- [x] 目录不保存 `Record`、格式化结果、参数或裸地址。
- [ ] 验证所有目标架构链接脚本中的段位置、对齐、边界和 `KEEP` 行为。
- [ ] 检查泛型展开、内联、LTO、链接时垃圾回收、多 crate 同名和同一行多宏等情况，审计最终 ELF 中目录与执行 slot 的对应关系。
- [ ] 测量目录空间；评估只为 Debug 调用点登记的实现方式，并和 `STATIC_MAX_LEVEL`、第三方 log feature 协调。

**交付：** 可枚举未执行站点，并在最终链接产物中证明站点记录没有丢失或冲突。

### D2：原子参考后端和宏 gate

- [x] `debug!` 通过站点 gate 后构造 `format_args!`，其他级别宏继续委托给通用 `log!`。
- [ ] 将参数副作用探针转为持久回归，覆盖隐式 format capture、prefix、宏卫生和泛型调用。
- [x] 在 x86_64 验证编译期裁剪、非 Off 级别切换与 Off 清空语义。
- [ ] 审计 early console、panic、OOM、IRQ 等上下文；关闭路径不得加锁或分配。
- [ ] 验证第三方 `log` bridge 兼容性，并确认 `log_enabled!` 不会被误改成站点查询。

**交付：** 各架构均可工作的 per-site 原子开关，且禁用时不求值日志参数。

### D3：内核策略和 selector

- [x] 支持按模块路径、文件和单行取交集，无条件时选中全部站点。
- [ ] 将策略、parser 和更新计划从 procfs 文件实现中移到 logger policy 模块，不依赖 VFS。
- [x] 支持文件名和完整路径精确匹配，以及完整路径和模块路径的前缀匹配。
- [x] 将解析、匹配与提交分离。单条非法命令不修改站点，零匹配是成功的空操作。批量命令可部分成功，并返回最后一个错误。
- [x] 在同一把 OSTD 配置锁下串行化站点写入和全局 `set_max_level`。多站点更新期间，日志读者可看到新旧状态混合。
- [x] 在 `dynamic_debug.rs` 中覆盖选择范围、零匹配、批量顺序、失败后继续以及返回最后一个错误。
- [ ] 补充全局级别变化与控制命令交错执行的测试。

**交付：** 无 VFS 依赖的策略 API，支持可验证的选择计划和明确更新语义。

### D4：用户态控制接口和 MVP 验收

- [x] 在 procfs 静态目录中注册 `/proc/dynamic_debug/control`。
- [x] 将整次写入限制为 4095 字节，按命令检查 UTF-8 和语法，并检查写入时的 `SYS_ADMIN` 能力。
- [x] 使用 `VmPrinter::new_skip` 支持偏移读取，列出 Debug 站点及其完整标志集合。
- [x] 添加 `test/initramfs/src/regression/fs/procfs/dynamic_debug.c`，覆盖读取站点、添加/清除/替换标志、用 `=_` 清空、无效/超长命令、偏移读取及非特权写入。
- [x] 在 x86_64、aarch64、riscv64 上重新运行标志位版本的定向控制回归。
- [ ] 验证 EOF 行为、并发读写和写入竞争。
- [x] 在 x86_64 验证关闭站点时参数副作用确实不执行，并演示在全局阈值低于 Debug 时只输出选中的站点。
- [ ] 在 loongarch64 提供可运行用户态测试的镜像方案后，补上该架构的启动及 C 测试。

**交付：** 有权限的用户能在同一次启动期间枚举和控制已编译 Debug 站点，无需重新编译或重启；错误和权限行为有回归测试覆盖。

### P1–P3：`#4122` 原生代码补丁前置工作

- [ ] P1：实现并验证启动期 patch；定义 `CodeSlot`、目标合法性、链接器段和 BSP 初始化时序。
- [ ] P2：实现 runtime IPI rendezvous、写者串行、指令流同步、CPU online 集合处理和失败语义；覆盖 4 CPU QEMU 压力场景。
- [ ] 明确 NMI/#MC 不受普通中断屏蔽和 IPI parking 保护；排除可达 patcher、parking、trap 路径的日志，或为这些调用点保留原子后端。
- [ ] P3：提供安全的公共静态分支 API、opaque patch handle、批量应用接口和原子 fallback；验证初始化与分支 hint 组合、泛型 consumer 和部分失败契约。
- [ ] 审核 W^X、可写 alias 及 safe kernel 无法任意指定机器码等安全边界。

**交付：** 实际合入且完成安全审查的跨架构 patch API。`#4122` 提案本身不算完成。

### D5：接入原生静态分支

- [ ] 只有 P1–P3 的 runtime 安全门槛通过后，才把 D2 原子 gate 替换为原生分支后端。
- [ ] 验证宏站点与内联/单态化 slot 的映射，不得存在孤立或冲突的目录项。
- [ ] 将命令和全局 Off引起的 `p` 位变化转成一批静态分支补丁，跳过打印状态无变化的站点；测试重复写入、失败恢复和并发全局级别更新。
- [ ] 审计 NMI/#MC、patcher、IPI parking/trap 和紧急日志路径，无法证明安全时保留原子 gate。
- [ ] 验证早期初始化过渡与紧急日志行为，确保配置锁不进入日志热路径。

**交付：** 在安全审计通过的架构上使用原生静态分支；其他架构保持语义一致的原子后端。

### D6：质量、性能和日志级别闭环

- [x] 在 x86_64、aarch64、riscv64 上验证标志位版本的 Dynamic Debug C 控制用例。
- [x] 验证标志位版本在四种架构上的内核链接，以及 x86_64、aarch64、riscv64 的启动。
- [ ] 在 loongarch64 用户态镜像条件具备后补全启动与 C 回归验证。
- [ ] 按目标架构运行相关 ktest、lint 和用户态回归；只记录实际可用环境中的结果。
- [x] 保存关闭路径、1 和 32 站点切换及重复写入的结果。
- [ ] 测量启用后的日志开销、目录大小、更大批次的更新延迟及多核虚拟机中的尾延迟。
- [ ] 评估 Info、Notice、Debug 日志级别及第三方 Trace→Debug 映射，避免无关的大规模重分类。
- [ ] 在 Asterinas Book 编写使用说明、命令 ABI、权限、示例、默认策略和 Linux 差异。

**交付：** 性能和正确性有数据支撑、跨架构状态清楚、文档完整的可维护实现。

### D7：可选扩展

- [ ] 仅在元数据来源稳定后考虑 format、class、function selector；Rust 当前不能稳定自动提供函数名。
- [ ] 考虑第三方 `log` bridge 的 target 过滤，并清楚说明无法保证参数不求值及静态目录完整性。
- [ ] 在 DebugFS 独立支持落地后，增加复用同一策略的兼容入口。
- [ ] 按实际需求单独讨论 PID/进程过滤、task context、IRQ 上下文和额外性能成本。
- [ ] 只有基准证明有收益时，再增加其他架构的 native backend、目录压缩或快速 patch protocol。

## 阶段目标

### 短期：原子后端 MVP（D0–D4）

目标是实现运行时可控制的原子后端：枚举已编译站点（包括未执行站点），按组合条件开关 Debug 调用点，并通过 `/proc/dynamic_debug/control` 受控访问。PR #3 已覆盖 D1/D2/D4 的一部分，以及 D0/D3 的原型约定；它尚未完成完整 D0–D4 退出条件。优先补齐 EOF、并发更新、策略拆分和最终 ELF 目录审计。


<details>
<summary>历史版本的各架构端到端验证命令</summary>

以下命令在已运行的 `kernel-dev` 容器内执行。定向验证时，`/init` 仍是 init 进程，会先挂载 `/proc` 等文件系统，再通过 `script -c` 执行传入命令。由于此启动路径会把直接传入的 ELF 当作 shell 脚本解释，需要用一个 shell 包装脚本启动测试二进制。C 程序内部由 regression 框架自动执行各个 `FN_TEST`，打印每个测试的汇总，并在存在失败时以非零状态退出。各架构的 C 程序必须使用对应架构的用户态工具链编译；测试 initramfs 中还要包含该架构的用户态运行库。

常规全量 regression 流程使用 `make run_kernel AUTO_TEST=regression`，它通过 `/test/run_regression_test.sh` 调用各目录的 `run_test.sh`。下面的定向命令只运行 Dynamic Debug C 测试，不代表全量 regression 流程。

**内核构建与启动冒烟测试：**

```sh
cd /asterinas
make kernel TARGET_ARCH=x86_64 INITRAMFS=on
make run_kernel TARGET_ARCH=x86_64 INITRAMFS=on AUTO_TEST=boot

make kernel TARGET_ARCH=aarch64
make run_kernel TARGET_ARCH=aarch64 AUTO_TEST=boot

make kernel TARGET_ARCH=riscv64
make run_kernel TARGET_ARCH=riscv64 AUTO_TEST=boot
```

**运行 Dynamic Debug C 回归用例：**

先用 `make initramfs TARGET_ARCH=<架构> ENABLE_REGRESSION_TEST=true` 构建带 regression 程序的 initramfs。Dynamic Debug 测试二进制会安装在 `/test/fs/procfs/dynamic_debug`。C 程序来自 `test/initramfs/src/regression/fs/procfs/dynamic_debug.c`；生成的 initramfs 必须与内核架构一致，并包含对应架构的用户态运行库。

下面以 x86_64 为例，基于构建生成的 initramfs 添加启动包装脚本。测试二进制已经在镜像中，无需再手动复制。验证 aarch64 或 riscv64 时，将 `TARGET_ARCH` 改为对应架构，并使用该架构的内核和镜像。

```sh
cd /asterinas
make initramfs TARGET_ARCH=x86_64 ENABLE_REGRESSION_TEST=true

BASE_INITRAMFS=/asterinas/test/initramfs/build/initramfs.cpio.gz
IMAGE_ROOT=$(mktemp -d)

gzip -dc "$BASE_INITRAMFS" | (cd "$IMAGE_ROOT" && cpio -id --quiet)
cat > "$IMAGE_ROOT/test/run_dynamic_debug.sh" <<'SCRIPT'
#!/bin/sh
exec /test/fs/procfs/dynamic_debug
SCRIPT
chmod +x "$IMAGE_ROOT/test/run_dynamic_debug.sh"
(cd "$IMAGE_ROOT" && find . -print0 | cpio --null -o -H newc --quiet) \
  | gzip -1 > /tmp/dynamic-debug-initramfs.cpio.gz
```

打包完成后，将下面相应 QEMU 命令里的 initramfs 路径设为生成的镜像。随后运行相应命令：

```sh
# x86_64：/tmp/dynamic-debug-initramfs.cpio.gz 是加入启动包装脚本的 initramfs。
cd /asterinas/kernel
cargo osdk run \
  --kcmd-args="loglevel=error" \
  --kcmd-args="earlycon" \
  --kcmd-args="console=hvc0" \
  --init-args="/test/run_dynamic_debug.sh" \
  --boot-method="grub-rescue-iso" \
  --grub-boot-protocol=multiboot2 \
  --qemu-args="-accel kvm" \
  --initramfs=/tmp/dynamic-debug-initramfs.cpio.gz

# aarch64：使用原生 AArch64 C 程序和 aarch64 initramfs。
cd /asterinas/kernel
OSDK_TARGET_ARCH=aarch64 cargo osdk run \
  --scheme aarch64 \
  --kcmd-args="loglevel=error" \
  --kcmd-args="earlycon" \
  --kcmd-args="console=hvc0" \
  --init-args="/test/run_dynamic_debug.sh" \
  --initramfs=/tmp/dynamic-debug-aarch64.cpio.gz

# riscv64：使用原生 RISC-V C 程序和 riscv64 initramfs。
cd /asterinas/kernel
OSDK_TARGET_ARCH=riscv64 cargo osdk run \
  --scheme riscv \
  --kcmd-args="loglevel=error" \
  --kcmd-args="earlycon" \
  --kcmd-args="console=hvc0" \
  --init-args="/test/run_dynamic_debug.sh" \
  --initramfs=/tmp/dynamic-debug-riscv64.cpio.gz
```

上述 `/tmp/*.cpio.gz` 是本次验证临时组装的镜像路径；重新测试时，需要按注释准备对应架构的测试程序和 initramfs。loongarch64 目前没有可用的用户态测试镜像，因此本节不提供其 C 用例端到端命令。

</details>

### 中期：原生后端和质量闭环（P1–P3、D5–D6）

在独立的 `#4122` 工作完成启动期/runtime patch、安全 API 与审计后，再开展 D5。原子 MVP 可继续用于 D6 中与原子后端有关的测试和测量；尚未满足 runtime 安全条件时，将专用改码路径限制在实验站点。

### 长期：可选能力（D7）

按实际需求扩展行号范围、format/class、函数名或组件映射、第三方 bridge 过滤、启动参数、DebugFS 入口、PID 过滤和其他架构优化。扩展复用 MVP 的目录、parser、策略和权限模型；需要新 ABI 或上下文语义的能力另行设计。

## 下一步

1. 在 [#4465] 讨论运行时全局级别切换、Rust 选择器和 OSTD 的接口边界。
2. 将临时探针转换为可重复的定向回归，覆盖参数副作用、选择性输出和 Off。补充 EOF、并发读写和其他架构验证。
3. 将解析和匹配逻辑从 procfs 拆出，审计最终 ELF 的目录布局和内联场景。
4. 跟进 [#4122] 的失败恢复与多核同步保证，再评估扩大静态分支覆盖范围。

## 参考资料

- [#2941：Asterinas Dynamic Debug 需求][#2941]
- [#4122：启动期与运行时代码补丁提案][#4122]
- [Asterinas 跟踪事项 #2][#2]
- [初始实现 PR #3][#3]
- 同目录 [设计提案][design-proposal]：现状、设计边界和开放问题
- 同目录 [Linux Dynamic Debug 参考][linux-dynamic-debug] 与 [DebugFS 参考][debugfs]


[design-proposal]: design-proposal.md
[linux-dynamic-debug]: appendix/linux-dynamic-debug.md
[debugfs]: appendix/debugfs.md
[#2941]: https://github.com/asterinas/asterinas/issues/2941
[#4122]: https://github.com/asterinas/asterinas/issues/4122
[#2]: https://github.com/os-checker/asterinas/issues/2
[#3]: https://github.com/os-checker/asterinas/pull/3

[#4465]: https://github.com/asterinas/asterinas/issues/4465
[revision]: https://github.com/os-checker/asterinas/commit/daf30b923c0fcfa5f7a6c47be2d50b15f694d350
[english]: design-proposal-EN.md
[implementation]: implementation.md
