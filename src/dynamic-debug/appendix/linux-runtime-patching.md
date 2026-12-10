# Linux Runtime Patching 与相关机制

## 范围与关系

Runtime patching（运行时补丁）泛指内核运行后改变执行路径的技术，包括改写指令或更新调用目标、状态数据。它不是单一 API，也不等同于 livepatch。

| 机制 | 改变什么 | 典型目的 |
|---|---|---|
| Alternatives | 指令序列 | 按 CPU 特性选择实现 |
| Static key / static branch / jump label | 条件分支点 | 低成本启停可选路径 |
| Static call | 调用目标 | 快速替换热路径被调函数 |
| Dynamic ftrace | 函数入口插桩 | 动态启停函数跟踪 |
| Kprobes | 指令探测点 | 动态观测内核行为 |
| Livepatch | 函数实现/重定向 | 运行中修复内核函数 |

它们可能复用架构提供的安全文本修改原语（例如 x86 的 `text_poke`），但各自具有不同的元数据、更新规则和同步要求。下文示例展示典型 API，用于说明机制；具体配置、初始化、错误处理和生命周期管理需结合实际调用点补全。

## 指令修改的共同基础

### 问题背景

内核代码通常位于只读可执行映射。运行中改写指令会遇到写权限、并发 CPU 正在执行旧指令、指令边界和指令缓存一致性等问题。

### 设计思路

指令修改通常分成三个环节：

- **定位修改点。** 汇编宏、编译器插桩或注册 API 记录指令地址及元数据，例如 alternatives 的特性位、jump label 的目标地址。
- **决定新指令。** 上层机制依据 CPU 特性或开关状态生成替代字节，并遵守指令长度、对齐与重定位约束。
- **安全写入。** 架构代码取得写入映射，协调并发 CPU，写入指令并完成必要的取指同步。

不同架构的代表性实现如下。表中列的是本地 Linux 源码树中的接口和主要手段；同一架构也可能针对启动期、模块加载期、单指令更新和多指令更新使用不同路径。

| 架构 | 代表性接口 | 写入与同步方式 |
|---|---|---|
| x86 | `text_poke()`、`text_poke_early()` | 运行期 `text_poke()` 经临时映射写代码，要求持有 `text_mutex`，并限制为可原子写入且适当对齐的修改；早期路径在代码尚不会被并发执行等前提下可用 `text_poke_early()`。 |
| arm64 | `aarch64_insn_patch_text()`、`aarch64_insn_patch_text_nosync()` | 通过临时写映射写入 4 字节对齐的 A64 指令，清理/失效指令缓存；同步版本用 `stop_machine_cpuslocked()` 协调在线 CPU。 |
| RISC-V | `patch_text()`、`patch_text_nosync()` | 通过临时写映射复制指令并刷新指令缓存；同步版本用 `stop_machine_cpuslocked()`，由参与 CPU 等待写入完成并执行本地取指缓存刷新。 |

以 x86 的运行期 `text_poke()` 为例，内部的 `__text_poke()` 找到目标代码所在页，为同一物理页建立临时可写映射，在关闭本地中断的临界区复制新字节，然后撤销映射、处理 TLB 并验证写入结果。`text_poke()` 自身要求调用者持有 `text_mutex`；临时映射解决写权限问题，但不会替调用者解决任意长度指令被并发执行的问题。启动早期的 `text_poke_early()` 则依赖不同的并发前提。对应源码入口分别是 `arch/x86/kernel/alternative.c`、`arch/arm64/kernel/patching.c` 和 `arch/riscv/kernel/patch.c`。

### 难点与风险

主要风险集中在三个约束：

- **原子性。** 正在执行的 CPU 不能取到半条新旧混杂的指令；单次写入可否保证这一点取决于架构、长度和对齐。
- **可见性。** 数据写入完成后，其他 CPU 还须通过架构要求的指令缓存或流水线同步看到新代码。
- **生命周期。** 更新时不能同时释放目标模块代码；锁、停机和模块引用需要由对应机制协调。

### 使用示例

以 x86 当前源码中的接口为例，签名为 `void *text_poke(void *addr, const void *opcode, size_t len)`。`addr` 指向待修改的内核指令地址，`opcode` 指向装有**新机器码字节**的缓冲区，`len` 是要复制的字节数；返回值是目标地址。调用者还必须持有 `text_mutex`，并满足原子写入、对齐、单页范围及模块生命周期要求。下面的片段仅说明参数如何对应，不是可直接放入驱动的调用代码：

```c
/* x86 内核内部示意：patch_site 已验证为单字节可替换位置 */
static void patch_one_byte(void *patch_site)
{
    const u8 nop = 0x90; /* x86 单字节 NOP */

    mutex_lock(&text_mutex);
    text_poke(patch_site, &nop, sizeof(nop));
    mutex_unlock(&text_mutex);
}
```

## Alternatives

### 问题背景

每次执行时检查 CPU 特性会增加热路径成本；某些处理器还需要专用指令或 workaround。

### 设计思路

`ALTERNATIVE(oldinstr, newinstr, feature)` 在汇编阶段同时产生三类内容：

- **原位置代码。** `oldinstr` 位于正式执行位置；宏会按需要填充 NOP，为候选指令预留足够空间。
- **替代代码与描述符。** `newinstr` 放在 `.altinstr_replacement`，`.altinstructions` 描述符记录原位置、替代位置、CPU 特性及两段指令长度。
- **应用补丁。** 启动期 `apply_alternatives()` 遍历描述符；若 CPU 具有所需特性，就处理必要的指令重定位，并把候选字节复制回原位置。模块加载也会应用模块自己的替代项。

### 难点与风险

需要特别注意：

- **指令约束。** 候选代码的长度与相对地址引用必须能在原位置正确运行；替换函数会处理部分相对地址，但宏使用者仍须遵守约束。
- **特性选择。** 特性位选错可能执行不受支持的指令，或跳过必要的兼容路径。
- **更新时机。** 这是以启动或装载时选择为主的机制，不适合当作高频运行时开关。

### 使用示例

x86 的 32 位 `mb()` 提供具体例子。内存屏障用来约束跨 CPU 或设备可见的内存操作次序；默认路径用带 `lock` 前缀的指令兼容较旧 CPU，有 `X86_FEATURE_XMM2` 的 CPU 则可使用 `mfence`。以下片段摘取了 `arch/x86/include/asm/barrier.h` 的关键调用：

```c
/* CONFIG_X86_32 分支 */
#define mb() asm volatile(ALTERNATIVE("lock addl $0,-4(%%esp)",
                                      "mfence", X86_FEATURE_XMM2) \
                          ::: "memory", "cc")
```

在没有该特性时，原位置保留 `lock addl`；检测到该特性时，替代为 `mfence`。这里的条件是 CPU 指令能力，不是用户在运行时切换的布尔开关。

## Static key、static branch 与 jump label

### 问题背景

某些功能大多数时间关闭，却在极热路径上被频繁检查。普通布尔变量会带来加载和条件分支成本。

### 设计思路

这三个术语对应不同层次：

- **状态。** Static key 保存开关状态；`DEFINE_STATIC_KEY_FALSE` 声明初始关闭的 key。
- **使用点。** `static_branch_unlikely()` / `static_branch_likely()` 在热路径生成 static branch。支持 jump label 时，编译器还在 `__jump_table` 记录站点、目标地址和所属 key。
- **更新。** `static_branch_enable()` 等接口改变 key，jump label 遍历关联站点并由架构实现将 NOP 与跳转互换。没有 jump label 支持时回退到普通状态判断。

### 难点与风险

需要关注两个代价：

- **更新成本。** 启停会更新 key 关联的所有分支点，适合“状态改变少、读取很多”的情况；引用计数型接口须配对使用。
- **布局选择。** `likely` / `unlikely` 应与常态一致，否则会损害代码布局及热路径性能。

### 使用示例

下面的示例在初始化时发现可选功能后启用 key，此后频繁调用的 `hot_path()` 才进入 `optional_work()`。这展示了更新少、读取多的使用方式：

```c
static DEFINE_STATIC_KEY_FALSE(feature_key);

void hot_path(void)
{
    if (static_branch_unlikely(&feature_key))
        optional_work();
}

void feature_init(bool available)
{
    if (available)
        static_branch_enable(&feature_key);
}
```

实际用例可参考 x86 perf 的 `perf_is_hybrid`，声明于 `arch/x86/events/core.c`，在检测到 hybrid CPU 后启用。

## Static calls

### 问题背景

某个接口的目标在初始化时确定，但调用发生在热路径。函数指针间接调用可能比直接调用更贵。

### 设计思路

它把“调用目标”作为可更新状态：

- **声明与记录。** `DEFINE_STATIC_CALL()` 建立 key 和默认目标；支持直接 patch 的架构还记录相关调用点。
- **调用与更新。** 调用者用 `static_call()`；更新者用 `static_call_update()` 将 key 指向新目标。
- **执行路径。** 架构可把调用点直接改成指向新目标的调用指令，或经 trampoline 转发；回退实现可能使用函数指针。具体成本随配置变化。

### 难点与风险

主要约束是新旧目标函数签名一致，且被调函数在仍可能执行时不能卸载；调用点更新也需要架构安全 patching。它适合目标偶尔变化、调用频繁的场景。

### 使用示例

以下代码在初始化时选择实现，以后调用点使用选定目标：

```c
static int default_read(void) { return 0; }
static int device_read(void) { return 1; }

DEFINE_STATIC_CALL(read_value, default_read);

int read_value_fast(void)
{
    return static_call(read_value)();
}

void select_device(bool present)
{
    if (present)
        static_call_update(read_value, device_read);
}
```

x86 perf 的 PMU 操作入口是实际用例，见 `arch/x86/events/core.c` 和 `arch/x86/events/amd/core.c`。

## Dynamic ftrace

### 问题背景

函数跟踪若总在入口执行完整跟踪逻辑，会给未启用跟踪的系统增加开销；用户也需要在运行时选择跟踪函数。

### 设计思路

Dynamic ftrace 分成插桩、记录和启用三个环节：

- **插桩。** 编译阶段在可跟踪的函数入口保留可识别的调用位置。
- **记录。** 内核启动时收集函数入口地址，并将不需要的跟踪调用改为 no-op。
- **启用。** 注册 `ftrace_ops` 并设置过滤范围后，ftrace 只在需要跟踪的入口安装调用指令，命中时调用相应回调。

### 难点与风险

主要风险包括：

- **回调上下文。** 回调可能运行在不能睡眠的路径，不能随意调用阻塞操作。
- **跟踪范围与递归。** 过滤器过宽会增加开销；回调若再次触发自身可能递归。
- **生命周期。** 退出前必须注销 ops；指令修改和注销同步由 ftrace 框架及架构层处理。

### 使用示例

例如要观察 `kernel_clone` 的函数入口，可通过 tracefs 选择 function tracer 和过滤函数：

```sh
cd /sys/kernel/tracing
echo kernel_clone > set_ftrace_filter
echo function > current_tracer
cat trace
echo nop > current_tracer
```

这里 `set_ftrace_filter` 限定函数，`current_tracer` 启停跟踪；用户不直接调用架构文本修改原语。内核模块若需自定义处理，则通过 `ftrace_ops`、`ftrace_set_filter()` 和 `register_ftrace_function()` 注册回调，并在退出时 `unregister_ftrace_function()`。

## Kprobes

### 问题背景

开发者有时需要观测没有静态 tracepoint 的内核指令位置，又不希望为每次观测重新编译内核。

### 设计思路

探针的工作过程包括：

- **定位与安装。** `register_kprobe()` 根据符号名或地址定位指令，保存原指令并安装断点。
- **命中与执行。** 命中时转入 `pre_handler`，随后按架构规则执行原指令并可调用后置处理程序。
- **可选优化。** 满足条件时可将断点探针优化成跳转到 out-of-line 执行副本，减少每次命中的异常开销。

### 难点与风险

主要约束包括探针黑名单、异常或不可睡眠上下文、递归和处理程序成本。目标符号也可能随版本改变；注册必须检查返回值，退出时须注销已安装的探针。

### 使用示例

以下片段参照 `samples/kprobes/kprobe_example.c`：在 `kernel_clone` 入口安装探针，命中时记录探针地址。

```c
static int __kprobes before_clone(struct kprobe *p, struct pt_regs *regs)
{
    pr_info("kernel_clone at %pS\n", p->addr);
    return 0;
}

static struct kprobe kp = {
    .symbol_name = "kernel_clone",
    .pre_handler = before_clone,
};

static int __init probe_init(void)
{
    return register_kprobe(&kp);
}

static void __exit probe_exit(void)
{
    unregister_kprobe(&kp);
}
```

片段省略了模块声明及日志抑制；在频繁命中的函数上直接打印会带来显著开销。

## Livepatch

### 问题背景

某些内核缺陷需要在不重启机器的情况下替换函数实现，尤其是在重启代价很高的生产环境。

### 设计思路

Livepatch 的流程包括：

- **描述替换。** `klp_func` 将旧函数名映射到补丁模块中的新函数，`klp_object` 和 `klp_patch` 将映射组织为一个补丁。
- **启用重定向。** `klp_enable_patch()` 注册补丁；内核可利用 ftrace 将函数入口导向新实现。
- **完成迁移。** 一致性模型等待任务安全切换，避免任务在不合适的栈状态下混用新旧代码。

### 难点与风险

主要风险有两类：任务可能仍持有旧函数栈帧；新旧代码可能对共享数据结构有不同假设。因此补丁需评估状态迁移、调用链与回滚行为，并遵守 livepatch 的一致性过程。

### 使用示例

`samples/livepatch/livepatch-sample.c` 给出可观察的例子：替换 `/proc/cmdline` 的显示函数。下面保留核心映射与启用调用，省略模块元数据：

```c
static int livepatch_cmdline_proc_show(struct seq_file *m, void *v)
{
    seq_puts(m, "this has been live patched\n");
    return 0;
}

static struct klp_func funcs[] = {
    { .old_name = "cmdline_proc_show",
      .new_func = livepatch_cmdline_proc_show },
    { }
};
static struct klp_object objs[] = {
    { .funcs = funcs }, /* name 为 NULL，表示 vmlinux */
    { }
};
static struct klp_patch patch = {
    .mod = THIS_MODULE,
    .objs = objs,
};

static int __init livepatch_init(void)
{
    return klp_enable_patch(&patch);
}
```

模块加载前后读取 `/proc/cmdline`，可看到旧函数输出与替代函数输出的区别；完整代码和退出语义见上述 sample。

## 与 Dynamic Debug 的区别

Dynamic Debug 主要切换 `pr_debug()`、`dev_dbg()` 等调用点描述符的 flags，关闭时跳过打印路径；它通常不是逐点修改机器指令的 runtime text patching。某处实现即使使用 static key 优化，也不意味着 Dynamic Debug 与 jump label 是同一机制。

## 源码阅读入口

- Static keys / jump labels：`include/linux/jump_label.h`、`kernel/jump_label.c`、`arch/*/kernel/jump_label.c`。
- Static calls：`include/linux/static_call.h`、`kernel/static_call.c`、`arch/*/include/asm/static_call.h`。
- Ftrace：`include/linux/ftrace.h`、`kernel/trace/` 和架构实现。
- Kprobes：`include/linux/kprobes.h`、`kernel/kprobes.c`、`samples/kprobes/`。
- Livepatch：`kernel/livepatch/`、`Documentation/livepatch/`、`samples/livepatch/`。
- Alternatives 和文本修改：架构 alternatives 实现；x86 可从 `arch/x86/include/asm/alternative.h`、`arch/x86/kernel/alternative.c` 入手。
