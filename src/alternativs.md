# 会话记录：从 `/etc/alternatives` 到内核代码 patching

- 日期：2026-12-02
- 仓库：`/home/zjp/asterinas`（`main` @ `141dcb21`，与 GitHub `asterinas/asterinas` 的 `main` 一致）
- 说明：按提问顺序整理。答案内容基本原样保留，只把"上一条"之类的指代替换成明确引用，并去掉了对话填充词。实验命令与输出见附录 A，GitHub 检索记录见附录 B。

## 目录

1. Linux alternatives 系统的设计
2. 确认范围：`/etc/alternatives` 机制
3. 为什么叫 alternatives，核心功能是什么
4. Asterinas 项目中有 alternatives 代码或设计吗
5. Dynamic debug 算广义 alternatives 吗
6. 实质：符号表 + 晚绑定
7. 内核态和用户态的 alternatives 是两回事
8. 内核态 alternatives 的核心技术：动态指令替换？
9. static key 和 static call
10. rel32
11. `jmp rel32` 是原生指令吗
12. 跳转指令大多是相对偏移
- 附录 A：本机验证 `update-alternatives` 的实验
- 附录 B：Asterinas 仓库与 GitHub 检索记录

---

## 1. Linux alternatives 系统的设计

**问：** linux 的 alternative 设计

**答：** 按"Debian/RHEL 的 `alternatives` 机制"来回答。下面的事实都是在本机（Ubuntu，`update-alternatives 1.23.7`）和临时目录里实测过的。

### 1.1 要解决的问题

多个包可以提供同一功能的程序（`editor` / `java` / `cc` / `awk` / `iptables` …），系统需要一个稳定的**通用名**作为默认入口，同时允许管理员切换实现，并且切换 man page 等配套文件时要一起动。

### 1.2 核心设计：两级符号链接

```
/usr/bin/editor  ──►  /etc/alternatives/editor  ──►  /usr/bin/vim.basic
   通用名              中转目录                      真实文件
```

本机实例：

```
/usr/bin/cc      -> /etc/alternatives/cc      -> /usr/bin/gcc
/etc/alternatives/editor -> /usr/local/bin/nvim/bin/nvim   # 手动注册的高优先级项
```

多一级间接的理由：`/usr/bin/editor` 这一级在所有机器上都一样，可以放进只读共享的 `/usr`；管理员的本机偏好只落在 `/etc/alternatives/`，符合 FHS"机器本地配置放 `/etc`"的约定。顺带还能用来判断链接是否归 alternatives 管理——通用名不指向 `/etc/alternatives/<name>` 就视为"外来文件"，不碰。

### 1.3 数据模型：link group

- **master link + slave links = link group**。切换 master 时 slaves（通常是各语言的 man page）一起切。
- 每个 **alternative** = `path` + `priority` + 每个 slave 对应的文件。
- 两种**模式**：`auto`（选最高 priority）/ `manual`（尊重管理员选择）。
- **持久化**：admindir 下每组一个文本文件（Debian：`/var/lib/dpkg/alternatives/<name>`；RHEL/SUSE：`/var/lib/alternatives/`）：

```
auto|manual            # 模式
<master link>          # 通用名链接
<slave 名>             # master 的每个 slave 占两行：名、链接
<slave link>
...
                       # 空行分隔
<alternative path>
<priority>
<slave 对应文件，每个 slave 一行；空行 = 该项不提供此 slave>
...
                       # 空行分隔，下一项
```

两个值得注意的设计点：

1. **manual 模式下"当前选的是谁"不写在 admin 文件里**。实测 `--set` 后 admin 文件只有首行从 `auto` 变成 `manual`，当前选择完全由 `/etc/alternatives/<name>` 这个符号链接本身承载——链接就是状态。
2. **空行语义**：本机 `editor` 组里 `/bin/ed`（priority `-100`）后面跟了 10 个空行，表示"如果选了 ed，就把这 10 个 `editor.*.1.gz` 链接删掉"，因为 ed 不提供翻译版 man page。

### 1.4 操作与行为（实测）

| 操作 | 行为 |
|---|---|
| `--install link name path priority [--slave …]` | 注册一项；组不存在则新建为 auto；auto 下新项优先级更高才切换；**manual 下不动** |
| `--set name path` / `--auto name` | 切到 manual / 切回 auto |
| `--config` / `--display` | 交互菜单 / 人读列表 |
| `--query` / `--get-selections` + `--set-selections` | RFC822 风格机器可读输出；批量迁移到另一台机器 |
| `--remove name path` | 删一项；若删的正是 manual 选中的，自动回落 auto 并重选最高优先级；删光则整组消失 |

防御性约束：

- 通用名处若已是**普通文件**：只警告 `not replacing … with a link`，不覆盖（需 `--force`），但 alternative 仍注册。
- alternative 的真实文件**不存在**：直接报错，退出码 2。
- 每次调用及结果都追加到 `/var/log/alternatives.log`。
- 由维护脚本驱动：`postinst` 注册、`prerm/postrm` 删除；man page 明确说**升级时不应调用**，否则可能丢 manual 状态或在同优先级项之间 flip-flop。

### 1.5 各发行版的差异

| | Debian/Ubuntu | RHEL/Fedora/SUSE | NixOS |
|---|---|---|---|
| 工具 | `update-alternatives`（dpkg） | `alternatives`（原 chkconfig 包），`update-alternatives` 是别名 | 没有 |
| admindir | `/var/lib/dpkg/alternatives` | `/var/lib/alternatives` | — |
| 特色 | `--query`、`--set-selections`、`--all` | `--family`（如 `java-1.8.0`，用于 JDK 多版本） | 构建期 `buildEnv` + `meta.priority` 解决冲突，切换 = 换 generation |

Gentoo 用 `eselect`、Arch 用 `archlinux-java` 这类各自的脚本，没有统一机制。

### 1.6 设计评价

优点：无守护进程、纯文件系统状态、任何 shell 直接可用、FHS 友好、足够简单。

缺点：

- **slave 膨胀**：本机 69 个 link group 对应 189 个链接，每种语言的 man page 都得列为 slave。
- **依赖包维护者合作**：谁在通用名处放真文件就破坏了约定；优先级是维护者的主观数字，同优先级时行为不稳定。
- **状态分裂**：manual 选择存在符号链接里，删掉 `/etc/alternatives/x` 就丢失。
- **非事务性**：升级中途的状态不一致；对只读 `/usr`、immutable 系统和 Nix store 模型都不友好——这也是 NixOS 不用它的原因（和 Asterinas 的 NixOS 发行版直接相关）。

---

## 2. 确认范围：`/etc/alternatives` 机制

**问：** 主要是指 `/etc/alternatives` 机制？

**答：** 是的。这个机制在 Debian 里叫 **alternatives system**，由 `update-alternatives`（RHEL 上叫 `alternatives`）管理，`/etc/alternatives` 只是其中的"中转目录"一层。完整由三部分组成：

| 部分 | 路径 | 作用 |
|---|---|---|
| 通用名链接 | `/usr/bin/editor` 等用户实际调用的名字 | 永远指向 `/etc/alternatives/<name>`，静态不变 |
| alternatives 目录 | `/etc/alternatives/` | 指向当前选中的真实文件；**管理员的切换只改这一层** |
| 管理目录 | `/var/lib/dpkg/alternatives/`（RHEL `/var/lib/alternatives/`） | 记录每个组有哪些候选、优先级、auto/manual 模式 |

第 1 节讲的数据模型、优先级、master/slave、`--install`/`--set` 等都是围绕 `/etc/alternatives` 这一层符号链接展开的。

---

## 3. 为什么叫 alternatives，核心功能是什么

**问：** 为什么叫 alternatives ? 它的核心功能是什么？

**答：**

### 3.1 为什么叫 alternatives

名字来自它的基本抽象。对一个**通用名**（generic name，如 `/usr/bin/editor`），系统里可以同时装多个功能相同、可互换的实现（`/bin/ed`、`/usr/bin/vim.basic`、`/bin/nano`）。man page 把每个这样的真实文件定义为一个 **alternative**——"a specific file in the filesystem, which may be made accessible via a generic name"，也就是这个通用名的**候选实现**。管理这些候选的机制就叫 alternatives system，命令 `update-alternatives` 字面意思就是"更新候选（的链接）"。

所以这里的 alternative 不是"替代品 / plan B"，而是"可互换的候选项"。

### 3.2 核心功能

一句话：**在文件系统层面把"名字"和"实现"解耦**——让 `/usr/bin/editor` 这种通用名成为稳定的契约，背后指向哪个实现可以按策略切换。

它解决的是 man page 开头描述的那个矛盾：装多个 editor 是为了给用户选择权，但程序需要调用编辑器时（`crontab -e`、`git commit`）并没有指定偏好，该调用谁？拆开看是三件事：

1. **统一的通用名**：程序只依赖 `editor` / `java` / `cc` 这类名字，不绑定具体实现，多个实现可并存。
2. **自动决定默认值**：多个实现并存时按 priority 选最高的（auto 模式），无需管理员干预。
3. **允许管理员钉住选择**：manual 模式下，包的安装/升级/删除都不改动管理员的选择，直到该选择本身被移除。

master/slave 是从第 1 点派生的：配套文件（man page 等）必须和选中的实现保持一致，所以作为一组一起切。

### 3.3 本质

它是一个**无守护进程、基于符号链接的"provider 选择"机制**，相当于文件系统层面的晚绑定：解析由内核跟随符号链接完成，零运行时开销，对所有程序透明，`readlink` 就能读到当前选择。两个类比：

- Debian 的虚包（`awk`、`editor`、`c-compiler`）是包管理器层面的同一思想，alternatives 是它在路径层面的落地；
- NixOS 的 `buildEnv` + `meta.priority` 用的是同样的符号链接间接，只是选择在构建期做而不是在 `/etc` 里。

---

## 4. Asterinas 项目中有 alternatives 代码或设计吗

**问：** 现在 asterinas 项目（包括 https://github.com/asterinas/asterinas ）有 alternatives 代码或设计吗？

**答：** **结论：没有。** `/etc/alternatives` 这套机制在 asterinas 里既没有代码，也没有设计文档或相关讨论。查证范围如下（细节见附录 B）：

| 范围 | 结果 |
|---|---|
| 本地仓库（HEAD `141dcb21`，与 GitHub `main` 完全一致） | 全文搜 `update-alternatives`、`/etc/alternatives`、`dpkg/alternatives`、"alternatives system/directory/link"：**0 命中**。"alternative" 一词只出现在无关的散文里（README 的 "Linux alternative"、RFC 模板的 "Alternatives" 节、代码注释里的 "Alternatively"、"fd is an alternative to find"） |
| GitHub 代码搜索（`asterinas/asterinas`） | 0 命中；整个 org 只有 `zzjh-wang-aojie/syzkaller-pkvm` 的 Dockerfile 里有，和内核无关 |
| Issues / PRs / Discussions | 精确短语搜索唯一命中 #1430，是 "### Possible Alternatives" 小标题的误报；Discussions 0 |
| 发行版配置 `distro/etc_nixos/` | 没有任何通用名、priority、冲突处理相关内容 |

**为什么没有，以及现状：**

- **发行版层面**：Asterinas 发行版基于 NixOS，天然不用 alternatives。同名文件的冲突由 nixpkgs 的 `buildEnv` + `meta.priority` 在**构建期**解决（优先级相同则直接报错），选择写在 `configuration.nix` 里，靠 `nixos-rebuild switch` 生效，没有运行时切换。
- **内核层面**：不需要任何 alternatives 专用代码。这套机制只依赖通用的 VFS 原语——`symlink`/`readlink`/`rename`，内核都已具备（路径解析器、FUSE 的 symlink/readlink 等）。`update-alternatives` 本身只是 dpkg 里的一个用户态 C 程序，Asterinas 也没有打包 dpkg。

**一个同名但不同物的提示**：有一个 open issue **#4122 "Unified x86 alternatives for boot and runtime patching"**，这是 Linux *内核*意义上的 `alternatives`——按 CPU 特性在启动时修补指令序列（提案叫 `ostd::code_patch`，提供 `define_static_branch!`/`define_static_call!`，对应 Linux 的 `alternatives` + `static_call`）。目前只是设计提案，树里还没有对应代码（`alt_instr`、`apply_alternatives`、`static_call` 均无命中）。它和 `/etc/alternatives` 毫无关系。

---

## 5. Dynamic debug 算广义 alternatives 吗

**问：** #4122 也提到 linux 的 Dynamic debug ，那么这算是广义的 alternatives 吗？

**答：** 算，但要分清"机制"和"消费者"两个层次。#4122 的 "Linux implementation" 一节本身就是按这个家族来组织的。

### 5.1 Linux 内核里 "alternatives" 的狭义与广义

- **狭义**：`ALTERNATIVE()` 宏 + `.altinstructions` 段 + 启动时的 `apply_alternatives()`。编译期把原始指令和替换指令都编进去，启动时按 CPUID feature 位（或软件 capability 位，比如缓解措施策略）选一个写进 `.text`。这是 #4122 说的 "Boot alternatives"，启动前决定、之后不变。
- **广义**：所有"链接后、运行时改写内核代码以在多个候选实现间选择"的机制，即 runtime code patching。它们共享两块基础设施：`text_poke*()`（x86 上用 INT3 断点 + IPI 同步做安全的 5 字节原地改写）和 objtool 在构建期对 `.altinstructions` / `__jump_table` / `.static_call_sites` 这些重定位段的校验。

共同本质就是 "alternatives" 一词的本义——**几个可互换的指令序列候选，编译期全部编入，启动或运行时再选**。区别只在于谁来选、何时选、选完能不能改：

| 机制 | 选择依据 | 何时决定 | 之后可变 |
|---|---|---|---|
| Boot alternatives（含 paravirt 修补） | CPU / hypervisor 特性位 | 启动（SMP 前）、模块加载 | 否 |
| Static key（jump label） | 运行时策略，布尔开关 | 任意时刻 | 是 |
| Static call | 运行时策略，在函数实现间选 | 任意时刻 | 是 |
| Dynamic ftrace | 函数过滤集合 + tracer 回调 | 任意时刻 | 是 |
| Dynamic debug | 日志控制面（模块/文件/行） | 任意时刻 | 是，但借用 static key |

### 5.2 Dynamic debug 在家族里的位置

它**不是**一种独立的 patching 机制，而是 static key 的一个**前端**：

- 每个 `pr_debug()` / `dev_dbg()` 调用点在 `CONFIG_JUMP_LABEL` 下展开为一个 per-site 的 static key 门控（`DYNAMIC_DEBUG_BRANCH`），关闭时是 5 字节 NOP，开启时改成 JMP；没有 jump label 时退化为普通的 flags 检查，功能不变、只是没有零开销。
- 它自己增加的只有"控制面"：`_ddebug` 描述符表（文件、行号、格式串、模块、flags）和查询接口（debugfs 的 `dynamic_debug/control`、`dyndbg=` 启动参数、`file X line 1-100 +p` 这种语法），用来决定**哪些** site 的 key 要翻转。
- 所以 dynamic debug = static key + 目录/控制面。它的 "alternatives" 属性来自 static key，而不是自身。

### 5.3 #4122 的映射关系

提案的 `ostd::code_patch` 对应 Linux 的 `text_poke` + jump label + static call 基础设施（x86_64 用 5 字节 patching，其他架构用原子操作兜底）；CPU 缓解措施那类启动期替换保留为 `pub(crate)` 的 boot-only sequence，对应狭义 alternatives；列出的四个内核层消费者正好对应广义家族的四个成员——dynamic debug 用 per-site branch key + 只读目录，feature 开关用共享 key，tracepoint/probe 用 branch key 配 static call，函数 tracing 用 per-function key 配 shared call key。目前它还只是提案（0 条评论，PR plan 未落地）。

### 5.4 和 Asterinas 现状的对照

现在的 `ostd::log` 是两级过滤：编译期 `STATIC_MAX_LEVEL`（让被过滤的日志变成 dead code）+ 运行期 `DYNAMIC_MAX_LEVEL: AtomicU8`（从 cmdline 的 `log_level` 设置，见 `ostd/src/log/logger.rs:161`）。这是**全局级别**的运行时开关，每个日志点都要做一次原子加载比较——相当于 Linux 的 `console_loglevel`，而不是 per-site 的 dynamic debug。要拿到 per-site 的零开销开关，就得靠 #4122 的 static branch。

---

## 6. 实质：符号表 + 晚绑定

**问：** 这个机制的实质是规定一些符号表（静态固定，或者动态确定），采用重定向机制，从而切换背后的实现

**答：** 基本准确，而且这个概括比 "alternatives" 这个名字更接近本质——它描述的其实是**晚绑定的链接（late linking）**：把"名字 → 实现"的绑定从编译期推迟到更晚的阶段。PLT/GOT 就是这个模式的原型：`.static_call_sites` 相当于重定位记录，trampoline 相当于 PLT 表项；`/etc/alternatives` 相当于文件系统层的 GOT，符号链接就是重定位。

不过有两处值得再精确：

**1. 内核那一族里，"表"是静态的，"绑定"才是动态的。**
`.altinstructions`、`__jump_table`、`.static_call_sites`、`__mcount_loc`、`_ddebug` 全部在链接期固定（只有加载模块时追加）；运行时变化的是"每个间接点当前绑定到哪个候选"——CPUID 判定、key 的布尔值、trampoline 的目标。`/etc/alternatives` 则相反：表本身（admindir）随包的安装/卸载动态增删。所以"静态固定或动态确定"其实是两个维度：**表可变性 × 绑定时机**。按绑定时机排一条光谱：

Nix `buildEnv`（构建期，全静态）→ 动态链接器 PLT/GOT（加载期 + 惰性）→ boot alternatives（启动期，一次性）→ static key / static call / dynamic debug（运行期，可反复）→ `/etc/alternatives`（管理期，可反复）。

**2. "重定向"是类比而不是机制；内核那族真正的目标是去掉热路径的间接。**
运行时并没有 linker 意义上的重定位（只有 alternatives 复制替换指令时要修 RIP 相对操作数、patch `rel32` 要算相对位移这些边角）。各机制的"生效方式"分别是：符号链接、NOP↔JMP、`call rel32` 目标、指针存储。更关键的是：普通函数指针表 / vtable 早就提供了"符号表 + 重定向"，内核为什么还要 patching？因为它们本质是**可改写的 flag 检查和可改写的间接调用**——切换能力是手段，切换后热路径零开销才是目的。`/etc/alternatives` 没有这个诉求，它的目标是管理性的（选择 + 组内一致性）。

所以更完整的实质是四个要素：

| 要素 | 含义 | alternatives | boot alternatives | static key | static call | dynamic debug |
|---|---|---|---|---|---|---|
| 间接点 | 调用者使用的名字/位置 | `/usr/bin/editor` | 原始指令槽 | 5 字节分支槽 | trampoline / 调用点 | 同 static key |
| 绑定表 | 间接点 ↔ 候选 + 元数据 | admindir（动态） | `.altinstructions`（静态） | `__jump_table`（静态） | `.static_call_sites`（静态） | `_ddebug` 目录（静态）+ flags（动态） |
| 解析器 + 策略 | 何时、按什么规则选 | `update-alternatives`：priority / manual | `apply_alternatives()`：特性位 | `static_key_enable()`：策略布尔 | `static_call_update()`：函数选择 | `ddebug_change()`：文件/行过滤 → 翻转 key |
| 生效方式 | 选择如何写回间接点 | 换符号链接 | 拷贝替换指令 + 修相对操作数 | NOP↔JMP | 改 `rel32` / 指针 | 借用 static key |

一句话：**静态声明间接点和候选，把绑定推迟到某个时刻由策略决定，再用各层自己的手段写回间接点**。"能切换"靠前两者；内核那族的额外价值在于"写回后热路径没有间接开销"。

---

## 7. 内核态和用户态的 alternatives 是两回事

**问：** 所以 alternatives 在内核态和用户态是完全不同的东西

**答：** 对，两者只共用了一个英文单词，是各自独立命名的两套东西：

| | 内核态 alternatives | 用户态 alternatives（`/etc/alternatives`） |
|---|---|---|
| 出处 | `ALTERNATIVE()` 宏、`arch/x86/kernel/alternative.c` | Debian `update-alternatives`、RHEL `alternatives` |
| 操作对象 | 指令：某个指令槽 / 分支槽里的机器码 | 路径：符号链接指向的文件 |
| 要解决的问题 | 编译期无法得知运行机器的特性或策略，要事后在候选指令序列间选 | 多个包提供同功能程序，要选默认实现并允许管理员切换 |
| 决定者 | 内核启动代码（CPUID、缓解策略）、运行时策略 | 包的维护脚本 + 管理员（priority / manual） |
| 生效手段 | `text_poke`：原地改写字节（NOP↔JMP、`rel32`） | 改符号链接 |
| 追求的目标 | 热路径零开销 | 管理便利、组内一致 |
| 何时变化 | 启动期一次性，或运行期按策略反复 | 包安装/卸载时，或管理员手动 |

唯一的交集是第 6 节说的那个抽象模式——静态声明间接点、把绑定推迟到某个时刻按策略写回。但这个模式太通用了，PLT/GOT、Nix 的 `buildEnv`、vtable 都符合，所以它不构成这两者"相同"的理由。

回到 Asterinas：内核态的那个对应 #4122（还只是提案），用户态的那个因为发行版基于 NixOS 而不存在。在内核仓库里搜 "alternatives" 命中的是前者，在发行版仓库里命中的是后者，不会混淆。

---

## 8. 内核态 alternatives 的核心技术：动态指令替换？

**问：** 内核态 alternatives 的实现核心技术是通过动态指令替换？

**答：** "动态指令替换"是它的**效果**，但把它当成核心技术会漏掉真正的设计要点：Linux 把几乎全部复杂度推到了构建期，让"动态"那一侧退化成一次 `memcpy`。完整的核心技术是三层：

### 8.1 构建期：静态声明（最关键的一层）

- **两份指令都编进内核**：原始指令留在原地执行，替换体放在 `.altinstr_replacement` 段；原始槽用 NOP 预填到足够长度，保证替换体放得下（放不下直接编译报错）。
- **`.altinstructions` 描述符是自相对的**：`instr_offset`、`repl_offset` 都写成"相对于本字段自身地址"的偏移（`.long 771b - .`）。这样整张表不需要任何重定位，KASLR 和模块加载都不会破坏它。
- **代码在打补丁前就是正确的**：原始指令必须是所有 CPU 都能跑的安全版本；`static_branch` 则按初值直接发出 NOP 或 JMP。打补丁只是"切换到另一个变体"，不是"修复"。
- objtool 在构建期校验：长度、不能改变栈帧、不支持的指令形式。

### 8.2 启动期：决策 + 生成字节

遍历表，对每条按 `boot_cpu_has(cpuid)`（可带 `ALT_FLAG_NOT` 取反）决定是否采用替换体；如果替换体是直接 `call`/`jmp`（E8/E9），要把 `rel32` 按新位置重算；替换体比槽短就用 `add_nops` 补 NOP。然后 `text_poke_early()` 直接写字节——此时还没起 SMP，所以就是裸 `memcpy`。

### 8.3 写入期：安全地改正在执行的代码

这一层只在**运行期**才需要（`ALTERNATIVE` 本身是启动期一次性的；static key / static call / ftrace 复用同一个写入引擎）：

- **INT3 三段式（`text_poke_bp`）**：利用 x86 单字节写的原子性保证。

```
写 INT3 → IPI 同步 → 写后 4 字节 → IPI 同步 → 用新指令首字节替换 INT3 → IPI 同步
```

  同步期间若有 CPU 撞上 INT3，`poke_int3_handler` 把旧指令拷到 per-CPU 缓冲区并让该 CPU 在那里执行旧指令再跳回——保证每个 CPU 要么跑旧版、要么跑新版，绝不混跑。
- **可写别名**：内核 .text 是 RX 的，`__text_poke` 通过 fixmap 临时映射同一物理页为可写再写。
- **指令缓存**：x86 的 i-cache 与 store 一致，不用显式刷新；ARM64/RISC-V 打补丁后必须做 icache 维护，这是非 x86 实现的主要差异。

### 8.4 一个术语上的澄清

"动态"指的是**决定在编译之后做**（取决于机器特性或策略），不是"运行中改变"。`ALTERNATIVE` 严格来说是启动期一次性替换；真正可反复切换的是 static key / static call，它们只是复用了上面的写入引擎。

### 8.5 对应到 #4122

Asterinas 的提案正好按这三层切：`define_static_branch!`/`define_static_call!` 负责构建期声明（x86_64 上统一用 5 字节槽）；启动序列在 SMP 前单趟打完；运行期用 IPI 集合点让其他 CPU 停车再写（相当于 `stop_machine` 的简化版，INT3 三段式列为 future work）；当前内核镜像是 RWX 所以直接写，W^X 之后才需要可写别名；非 x86 架构不做 patching，退化成原子读写。

---

## 9. static key 和 static call

**问：** static key 和 static call 是什么

**答：** 一句话：**static key 是可改写的布尔开关，static call 是可改写的函数指针**。它们是内核里"运行时选择实现"的两个基础原语——前者管"要不要做"，后者管"做哪个"——共享同一套基础设施（自相对的链接期表 + `text_poke_bp` 写入引擎）。

### 9.1 Static key（jump label）

**问题**：热路径上常有几乎从不改变的开关：

```c
if (unlikely(packet_debug))     /* 全局变量 */
        dump_packet(skb);
```

即使加了 `unlikely`，每次执行都要加载变量、测试、分支。对每个包、每次上下文切换、每个系统调用都走一遍的路径，这是实打实的开销。

**机制**：把这个检查编译成一个 5 字节槽，关闭时是 NOP，开启时是 `JMP rel32`，翻转 key 时**改代码**而不是改变量：

```c
DEFINE_STATIC_KEY_FALSE(packet_debug);

void receive_packet(struct sk_buff *skb)
{
        if (static_branch_unlikely(&packet_debug))   /* 关闭时直落，零开销 */
                dump_packet(skb);
        process_packet(skb);
}

static_key_enable(&packet_debug);     /* 把站点从 NOP 改成 JMP */
static_key_disable(&packet_debug);    /* 改回 NOP */
```

- 编译器在每个站点旁发一条 `__jump_table` 记录 `(站点, 跳转目标, key)`，全部自相对、无需重定位——和 `.altinstructions` 同样的技巧。
- **极性编码在 key 指针里**：`static_branch_unlikely` 记 `key`，`static_branch_likely` 记 `key+1`。`static_branch_likely` 的语义是"key 开启时直落"，同一个 key 两种用法互不干扰。
- 站点总是先发成 NOP，`jump_label_init()` 在启动时按 `DEFINE_STATIC_KEY_TRUE/FALSE` 的初值统一打一遍。
- `enabled` 是引用计数：跨越 0 的翻转才真正打补丁，多个用户各自 enable/disable，最后一个 disable 才改代码。
- 翻转 = `jump_label_update()` → `text_poke_bp_batch()`（INT3 + IPI），需要进程上下文，所以适合"设一次、读百万次"的开关。
- 没有 `CONFIG_JUMP_LABEL` 时退化为 `atomic_read(&key->enabled)`，功能不变只是变慢。

典型用户：tracepoint（每个事件一个 key）、dynamic debug（每个日志点一个 key）、perf 的调度事件开关、nohz、CPU 缓解措施开关。

### 9.2 Static call

**问题**：热路径上的函数指针调用。间接分支本身预测就贵，Spectre 之后 retpoline / IBT / CFI 又雪上加霜；而典型的 vtable（比如 `kvm_x86_ops`）其实是启动时选一次、之后很少变的。

**机制**：把间接调用变成**直接调用**，同时保留改目标的能力：

```c
DEFINE_STATIC_CALL(checksum, checksum_generic);   /* 默认实现 */

u32 csum(const void *p, size_t n)
{
        return static_call(checksum, p, n);       /* 编译成 call rel32，不是间接调用 */
}

/* 初始化时 */
if (boot_cpu_has(X86_FEATURE_AVX2))
        static_call_update(checksum, checksum_avx2);   /* 改 call 的 rel32 目标 */
```

三个部分：

- **key**：`struct static_call_key { void *func; sites; }`，`func` 是当前目标。
- **trampoline**：`__SCT__checksum: jmp checksum_generic`（`jmp rel32`），一个真实的、可被直接 call 的符号。
- **调用点**：编译器发 `call __SCT__checksum`，并在 `.static_call_sites` 记一条 `(站点, key, trampoline)`。

两种模式：

| 模式 | 调用路径 | 更新成本 |
|---|---|---|
| out-of-line | `call trampoline` → `jmp target`（两次跳转） | 改一处 trampoline 的 `rel32`，与站点数无关 |
| inline（`CONFIG_HAVE_STATIC_CALL_INLINE`） | 启动时把每个站点的 `rel32` 直接改成 `call target`（一次直接调用） | 逐站点 patch，站点越多越贵 |

变体：

- `DEFINE_STATIC_CALL_NULL(name, proto)`：目标为 NULL 时调用点变 NOP，设置目标后变回 `call`——这就是 `static_call_cond`，"条件调用"。
- `DEFINE_STATIC_CALL_RET0`：目标为 NULL 时调用点变成"返回 0"而不是 NOP。

典型用户：KVM 的 `kvm_x86_ops`（每个 op 一个 static call，可选 op 用 NULL 变体）、`preempt=` 动态切换（none/voluntary/full 三选一）、tracepoint 单 probe 的快速路径。

### 9.3 三者对比

| | `ALTERNATIVE()` | static key | static call |
|---|---|---|---|
| 切换的是 | 一段指令的字节 | 一个布尔（NOP ↔ JMP） | 一个函数目标 |
| 决定时机 | 启动，一次性 | 运行时，可反复 | 运行时，可反复 |
| 关闭态成本 | 无（已替换成最优指令） | 5 字节 NOP | NOP（NULL 变体）或一次直接调用 |
| 候选数 | 由特性位选 1/N | 2 | 任意 |
| 翻转成本 | 无需翻转 | 一次批量 INT3 patch | 改 trampoline 或逐站点 patch |

static call 的"任意候选"意味着它覆盖了 static key 的功能：布尔开关可以看成"NOP 或某个函数"的二选一 static call。两者都保留是因为布尔场景下 static key 更直接，且不需要一个 trampoline 符号。

### 9.4 对应到 #4122

`define_static_branch!` 对应 static key（提案里统一用 5 字节槽、`enable_patch()`/`disable_patch()` 产出 `CodePatch` 再批量 `apply_patches`）；`define_static_call!` 对应 out-of-line 模式的 static call（经过共享 trampoline 的 `CALL trampoline → JMP target_shim`，inline 模式列为 future work）；四个消费者正好是上面三种原语的组合：dynamic debug 和 feature 开关只用 branch，tracepoint 用 branch 配 call（即 `static_call_cond`），函数 tracing 用 per-function branch 配 shared call。非 x86 架构不做 patching，`is_enabled()` 和 `call()` 退化成原子读和真正的间接调用——等价于 Linux 没有 `CONFIG_JUMP_LABEL` 时的回退路径。

---

## 10. rel32

**问：** 什么是 rel32

**答：** `rel32` 是 x86 控制转移指令里的 **32 位有符号相对位移**：目标地址不是绝对值，而是相对于**本指令之后那条指令的地址**（即当前 RIP 加上本指令长度）的偏移。

```
目标地址 = 本指令地址 + 指令长度 + rel32
```

### 10.1 编码

| 指令 | 编码 | 长度 |
|---|---|---|
| `jmp rel32` | `E9 cd cd cd cd` | 5 字节 |
| `call rel32` | `E8 cd cd cd cd` | 5 字节 |
| `jcc rel32`（条件跳转） | `0F 8x cd cd cd cd` | 6 字节 |
| `jmp rel8`（短跳转） | `EB cb` | 2 字节 |

例子：地址 `0xffffffff81000000` 处的 `E9 00 01 00 00`，目标 = `0xffffffff81000005 + 0x100` = `0xffffffff81000105`。

### 10.2 为什么要相对于下一条指令

这样同一段字节序列放在哪里都能正确工作——只要目标与它的距离不变。这是位置无关代码的基础，也是 `.altinstructions`、`__jump_table` 里"自相对偏移"（`.long 771b - .`）的基础：表项和被指的东西一起移动，KASLR 和模块重定位都不会破坏它们。

### 10.3 范围：±2 GB

有符号 32 位能表示 −2³¹ 到 2³¹−1，所以直接 call/jmp 的目标必须在 ±2 GB 以内。后果：

- x86-64 的模块被放在内核文本 ±2 GB 的区域，模块内的直接调用才能链接到内核符号。
- static call 的 trampoline 必须和调用点在同一 2 GB 范围，所以它被放在专门的 `.static_call_tramp_key` 段而不是随便哪里。
- x86-64 **没有绝对 64 位的直接 call**，`call rel32` 是唯一的直接调用形式；想跳到任意地址只能 `call *%rax` 间接调用——这正是 static call 要消灭的东西。

### 10.4 和数据寻址的对应

内存操作数的 `[rip + disp32]`（如 `lea foo(%rip), %rax`）是同一思想的数据版：Intel 手册把它叫 `disp32`，控制转移的叫 `rel32`，都是 32 位有符号、都以"下一条指令的地址"为基准。

### 10.5 和前面讨论的关系

- **槽为什么是 5 字节**：`E8/E9` + `rel32` 正好 1 字节 opcode + 4 字节位移；关闭态用的 `NOP5`（`0F 1F 44 00 00`）也占 5 字节，两者可以互相覆盖。
- **INT3 技巧的依据**：先把 1 字节 opcode 换成 `CC`，剩下 4 字节位移就不再是任何指令的一部分——但 CPU 会把它们当成 INT3 之后的"下一条指令"去解码，所以处理程序必须把中断的 CPU 引到旧指令的副本上执行，再跳回 `addr + 5`，绝不让它碰到那 4 个字节。
- **alternatives 复制 E8/E9 时要重算**：替换体从 `.altinstr_replacement` 搬到原始槽后，"下一条指令的地址"变了，`rel32` 必须修正：`new_rel32 = old_rel32 + (替换体地址 − 原始槽地址)`。

### 10.6 其他架构

ARM64 / RISC-V 的指令定长 4 字节，直接分支的位移只有 26 位（±128 MB），所以它们的 jump label 站点是 4 字节的 `nop`/`b`，而不是 x86 的 5 字节——这是 #4122 说"x86_64 用 5 字节槽、其他架构退化成原子操作"的原因之一。

---

## 11. `jmp rel32` 是原生指令吗

**问：** jmp rel32 是一个原生指令吗？

**答：** 是，`JMP rel32` 是 x86 指令集里一条原生指令（Intel SDM Vol. 2A "JMP—Jump"，opcode `E9`）：1 字节 opcode + 4 字节有符号位移，CPU 解码后直接计算 `RIP = RIP + 5 + sign_extend(rel32)`。它不是汇编器或链接器拼出来的东西。

### 11.1 64 位模式下 `JMP` 的全部原生形式

| 形式 | 编码 | 说明 |
|---|---|---|
| `jmp rel8` | `EB cb` | 短跳转，±127 字节 |
| `jmp rel32` | `E9 cd` | **唯一的直接近跳转**，±2 GB |
| `jmp r/m64` | `FF /4` | 间接跳转：`jmp *%rax`、`jmp *(%rdi)` |
| `jmp m16:64` | `FF /5` | 远跳转（间接） |
| `jmp ptr16:32` | `EA` | 64 位模式**无效** |

### 11.2 哪些不是原生的

x86-64 **没有**"跳到 64 位绝对地址"或"调用 64 位绝对地址"的指令。写 `jmp 0xdeadbeefcafebabe` 汇编器会拒绝，或合成两条指令：

```
movabs $0xdeadbeefcafebabe, %rax    /* 48 B8 ... 8 字节立即数 */
jmp    *%rax                        /* FF E0  —— 变成了间接跳转 */
```

`call` 同理（`movabs` + `call *%rax`）。这就是前面说的：直接调用只有 `rel32` 一种，想要任意地址就得间接——static call 要消灭的正是这个间接形式。

### 11.3 汇编器如何选编码

汇编里的 `jmp label` 由汇编器按距离选：±127 字节内用 `EB`（2 字节），否则 `E9`（5 字节）。内核的 jump label 站点固定写成 5 字节 `E9`，不允许汇编器"优化"成短跳转，因为 slot 大小是写入协议的前提。

### 11.4 和 patching 的两个衔接点

- **`NOP5` 也是真实指令**：`0F 1F 44 00 00` 是 `nop 0(%rax,%rax,1)`，一条 5 字节的 hint-NOP（`0F 1F /0`，不访问内存）。它和 `E9 rel32` 同为 5 字节的真实指令，所以互相覆盖后指令流始终合法——不像 ARM64 的 `NOP` 只有 4 字节。
- **直接跳转对前端很便宜**：目标由 RIP 加位移算出，不需要访存，分支预测器只需预测"是否跳"（无条件跳转必跳）。新一些的 Intel CPU 还有 "JMP eraser"（CPUID.7.0.EDX bit 13）在取指阶段识别无条件直接跳转，直接省掉 fall-through 的取指——这让 out-of-line static call 多出的那次 trampoline 跳转几乎没有代价。

---

## 12. 跳转指令大多是相对偏移

**问：** 那大多数跳转指令都是相对偏移吧

**答：** 对，而且不只是 x86：**所有现代指令集里，直接（目标写在指令码里的）跳转/调用全部是 PC 相对的**；绝对地址只出现在间接转移中（目标来自寄存器、内存或系统寄存器）。

### 12.1 x86-64 的全部直接转移形式

| 指令 | 编码 | 位移 | 范围 |
|---|---|---|---|
| `jmp rel8` / `jmp rel32` | `EB cb` / `E9 cd` | 8 / 32 位 | ±127 B / ±2 GB |
| `jcc rel8` / `jcc rel32` | `7x cb` / `0F 8x cd` | 8 / 32 位 | ±127 B / ±2 GB |
| `call rel32` | `E8 cd` | 32 位 | ±2 GB（**没有 rel8 形式**） |
| `loop` / `jrcxz` | `E0–E2 cb` / `E3 cb` | 8 位 | ±127 B |

64 位模式下没有任何绝对直接跳转（`EA ptr16:32` 远跳转已无效）。绝对地址只经这些途径进入 RIP：

- 间接形式 `jmp/call r/m64`（`FF /4`、`FF /2`）：函数指针、vtable、switch 跳转表；
- `ret`：从栈上读 8 字节绝对返回地址——按动态执行次数算，它和 `call` 一样多，是最常见的"间接跳转"；
- `int`/异常（IDT 门）、`syscall`/`sysret`（MSR）、`iret`。

所以更精确的说法是：**直接 = 相对，间接 = 绝对**。静态看，编译出来的跳转和调用几乎全是直接相对的；间接转移主要就是 `ret`。

### 12.2 为什么都用相对

- **位置无关**：同一段字节放到任何地址都成立，ASLR、共享库、KASLR 都不需要为模块内直接转移做重定位——内核里只有数据里的绝对地址才需要 `relocs`。
- **省编码**：短位移 1 字节，大多数 `if` 和循环都在 ±127 内；若用 8 字节绝对地址，代码会膨胀很多。
- **架构传统**：x86 从 16 位时代起就是相对转移，延续至今。

### 12.3 对 patching 的影响

- `call` 永远是 5 字节（`E8` 没有 rel8 形式），所以 ftrace 能在每个函数入口统一塞 5 字节槽，jump label / static call 的"5 字节"也是直接借这个事实。
- 直接转移的目标距离写在指令里，改目标只需原地改 4 字节位移，不需要任何重定位表——`static_call_update` 就是算 `target − (site + 5)` 写进去。
- 位移宽度决定了范围：x86 ±2 GB，所以模块必须放在内核 ±2 GB 内。

### 12.4 其他指令集的对比

| ISA | 直接跳转位移 | 条件分支位移 | 长距离怎么办 |
|---|---|---|---|
| x86-64 | 32 位（±2 GB） | 8 / 32 位 | 基本够用 |
| ARM64 | `B`/`BL` 26 位（±128 MB） | 19 位（±1 MB） | 链接器插入 veneer 中转 |
| RISC-V | `JAL` 21 位（±1 MB） | 13 位（±4 KB） | `AUIPC + JALR` 两条，或链接器松弛 |
| LoongArch | `B`/`BL` 26 位（±128 MB） | 16 位（±128 KB） | 类似 ARM64 |

同样全是相对的。RISC-V 因为条件分支只有 ±4 KB，直接调用的形式不固定（一条或两条），这也是它上面做 ftrace / jump label 比较别扭的原因之一。

---

## 附录 A：本机验证 `update-alternatives` 的实验

环境：Ubuntu，`update-alternatives version 1.23.7`。所有操作在临时的 `--altdir`/`--admindir` 下进行，不触碰系统状态。

### A.1 本机现状

```
$ ls -la /usr/bin/editor /etc/alternatives/editor /usr/bin/cc /etc/alternatives/cc
lrwxrwxrwx 1 root root  12 Feb 23  2026 /etc/alternatives/cc -> /usr/bin/gcc
lrwxrwxrwx 1 root root  28 Jun 25 13:20 /etc/alternatives/editor -> /usr/local/bin/nvim/bin/nvim
lrwxrwxrwx 1 root root  20 Feb 23  2026 /usr/bin/cc -> /etc/alternatives/cc
lrwxrwxrwx 1 root root  24 Apr 14  2026 /usr/bin/editor -> /etc/alternatives/editor

$ cat /var/lib/dpkg/alternatives/editor   （节选）
auto
/usr/bin/editor
editor.1.gz
/usr/share/man/man1/editor.1.gz
editor.da.1.gz
/usr/share/man/da/man1/editor.1.gz
...
editor.tr.1.gz
/usr/share/man/tr/man1/editor.1.gz

/bin/ed
-100
/usr/share/man/man1/ed.1.gz
（之后是 8 个空行 + 1 个分隔空行）

$ update-alternatives --display editor   （节选）
editor - auto mode
  link best version is /usr/local/bin/nvim/bin/nvim
  link currently points to /usr/local/bin/nvim/bin/nvim
  link editor is /usr/bin/editor
  slave editor.1.gz is /usr/share/man/man1/editor.1.gz
  ...
/bin/ed - priority -100
  slave editor.1.gz: /usr/share/man/man1/ed.1.gz
/bin/nano - priority 40
  slave editor.1.gz: /usr/share/man/man1/nano.1.gz
/usr/bin/vim.basic - priority 30
  ...

$ ls /var/lib/dpkg/alternatives | wc -l    → 69
$ ls /etc/alternatives | wc -l             → 189
```

### A.2 实验脚本

```bash
d=$(mktemp -d); mkdir -p $d/alt $d/adm $d/bin $d/man
touch $d/bin/one $d/bin/two $d/man/one.1 $d/man/two.1
UA="update-alternatives --altdir $d/alt --admindir $d/adm --log $d/log"

# 1. install one (prio 10) with slave
$UA --install $d/bin/tool tool $d/bin/one 10 --slave $d/man/tool.1 tool.1 $d/man/one.1
# 2. install two (prio 20)
$UA --install $d/bin/tool tool $d/bin/two 20 --slave $d/man/tool.1 tool.1 $d/man/two.1
# 3. admin file (auto)
cat $d/adm/tool
# 4. --set to one => manual
$UA --set tool $d/bin/one; cat $d/adm/tool
# 5. manual: install three with prio 99
touch $d/bin/three; $UA --install $d/bin/tool tool $d/bin/three 99; readlink $d/alt/tool
# 6. master link is a regular file (no --force)
mkdir -p $d/bin2; echo real > $d/bin2/tool
$UA --install $d/bin2/tool tool2 $d/bin/one 10; cat $d/bin2/tool
# 7. nonexistent alternative path
$UA --install $d/bin/tool3 tool3 $d/bin/nope 10; echo "rc=$?"
# 8. remove the manually-selected one
$UA --remove tool $d/bin/one; readlink $d/alt/tool; head -1 $d/adm/tool
# 9. --query
$UA --query tool
# 10. log
cat $d/log
rm -rf $d
```

### A.3 关键输出

```
=== 1. install one (prio 10) with slave ===
update-alternatives: using .../bin/one to provide .../bin/tool (tool) in auto mode
rc=0
.../alt/tool -> .../bin/one
.../bin/tool -> .../alt/tool

=== 2. install two (prio 20) ===
update-alternatives: using .../bin/two to provide .../bin/tool (tool) in auto mode
rc=0
.../alt/tool           <- /usr/bin/tool 经两级链接
.../bin/two            <- /etc/alternatives/tool 指向 two
.../alt/tool.1         <- slave 也同步切换

=== 3. admin file (auto) ===
auto$
.../bin/tool$
tool.1$
.../man/tool.1$
$
.../bin/one$
10$
.../man/one.1$
.../bin/two$
20$
.../man/two.1$
$

=== 4. --set to one => manual ===
update-alternatives: using .../bin/one to provide .../bin/tool (tool) in manual mode
rc=0
.../bin/one
--- admin file (manual) ---      <- 只有首行从 auto 变成 manual，当前选择不在文件里
manual
.../bin/tool
tool.1
.../man/tool.1

.../bin/one
10
.../man/one.1
.../bin/two
20
.../man/two.1

=== 5. manual: install three with prio 99 ===
rc=0
.../bin/one                      <- manual 模式下高优先级新项不触发切换

=== 6. master link is a regular file (no --force) ===
update-alternatives: using .../bin/one to provide .../bin2/tool (tool2) in auto mode
update-alternatives: warning: not replacing .../bin2/tool with a link
rc=0
real                             <- 普通文件未被覆盖，但 alternative 仍已注册

=== 7. nonexistent alternative path ===
update-alternatives: error: alternative path .../bin/nope does not exist
rc=2

=== 8. remove the manually-selected one ===
update-alternatives: removing manually selected alternative - switching tool to auto mode
update-alternatives: using .../bin/three to provide .../bin/tool (tool) in auto mode
rc=0
.../bin/three
auto

=== 9. --query ===
Name: tool
Link: .../bin/tool
Slaves:
 tool.1 .../man/tool.1
Status: auto
Best: .../bin/three
Value: .../bin/three

Alternative: .../bin/three
Priority: 99
Slaves:

Alternative: .../bin/two
Priority: 20
Slaves:
 tool.1 .../man/two.1

=== 10. log ===（每次调用记录命令行与结果，节选）
update-alternatives 2026-12-02 16:26:48: run with --altdir ... --install .../bin/tool tool .../bin/one 10 --slave ...
update-alternatives 2026-12-02 16:26:48: link group tool updated to point to .../bin/one
...
update-alternatives 2026-12-02 16:26:48: run with ... --set tool .../bin/one
update-alternatives 2026-12-02 16:26:48: status of link group .../bin/tool set to manual
update-alternatives 2026-12-02 16:26:48: link group tool updated to point to .../bin/one
...
update-alternatives 2026-12-02 16:26:48: run with ... --remove tool .../bin/one
update-alternatives 2026-12-02 16:26:48: status of link group .../bin/tool set to auto
update-alternatives 2026-12-02 16:26:48: link group tool updated to point to .../bin/three
```

### A.4 man page（`update-alternatives(1)`）中引用的要点

- DESCRIPTION：通用名不直接指向选中的 alternative，而是指向 alternatives 目录里的名字，再由它指向真实文件——"so that the system administrator's changes can be confined within the /etc directory"。
- 维护脚本约定：`postinst`（configure）安装，`prerm`/`postrm`（remove）删除；"In most (if not all) cases no other maintainer script actions should call update-alternatives, in particular neither of upgrade nor disappear, as any other such action can lose the manual state of an alternative, or make the alternative temporarily flip-flop, or completely switch when several of them have the same priority."
- `--force`："Allow replacing or dropping any real file that is installed where an alternative link has to be installed or removed."
- 默认目录：`/etc/alternatives/`（`--altdir`）、`/var/lib/dpkg/alternatives/`（`--admindir`）；`--root`/`DPKG_ROOT`、`--log` 默认 `/var/log/alternatives.log`。
- QUERY FORMAT：RFC822 风格，首节字段 `Name`/`Link`/`Slaves`/`Status`/`Best`/`Value`，之后每个 alternative 一节（`Alternative`/`Priority`/`Slaves`）。

---

## 附录 B：Asterinas 仓库与 GitHub 检索记录

### B.1 本地仓库

```
$ git rev-parse HEAD                      → 141dcb21256cd237e7a91a4eb5a69b09d923c0d0
$ gh api repos/asterinas/asterinas/commits/main --jq .sha
                                          → 141dcb21256cd237e7a91a4eb5a69b09d923c0d0   （本地与远端一致）

$ rg -n -i --glob '!target' --glob '!*.lock' \
    -e 'update-alternatives' -e '/etc/alternatives' \
    -e 'alternatives (system|directory|link)' -e 'dpkg/alternatives' .
                                          → 无命中（rc=1）

$ rg -n -i -e 'priority' -e 'buildEnv' -e 'hiPrio' -e 'lowPrio' -e 'collision' \
    -e 'usr/bin/editor' -e 'alternatives' distro/ --glob '*.nix'
                                          → 无命中

$ rg -n -i -e 'alt_instr' -e 'altinstr' -e 'apply_alternatives' \
    -e 'static_call' -e 'alternative' ostd/src kernel/ --glob '*.rs'
                                          → 只有 4 处散文注释（"Alternatively"、"an alternative to"）
```

`distro/` 结构：`aster_nixos_installer/`、`cachix/`、`etc_nixos/{configuration.nix,modules/{container,core,systemd}.nix,modules/xfce,overlays/{desktop,fastfetch,hello-asterinas,jtreg,nixos-rebuild-ng,podman,switch-to-configuration-ng,systemd}}`、`iso_image/`、`nixpkgs.nix`。

OSTD 日志现状（`ostd/src/log/`）：`macros.rs:76` "Checks both the compile-time `STATIC_MAX_LEVEL` and the runtime …"；`logger.rs:161` `static DYNAMIC_MAX_LEVEL: AtomicU8`（默认 `Off`）；`mod.rs:126` 从 `EarlyCmdline::log_level` 设置运行时最大级别。

### B.2 GitHub（`gh` CLI）

| 查询 | 结果 |
|---|---|
| `gh search issues --repo asterinas/asterinas "alternatives"` | 30 条（上限），全部是 "alternative" 一词的无关用法；其中 **#4122 "Unified x86 alternatives for boot and runtime patching"**（open）是 Linux 内核意义上的 alternatives |
| `gh search prs … "update-alternatives"` / `"/etc/alternatives"` | 大量误报（GitHub 把带连字符/斜杠的词拆开，`update`/`etc` + `alternatives` 分别匹配） |
| 精确短语 `"update-alternatives" in:body,title` | 0 |
| 精确短语 `"etc/alternatives" in:body,title` | 1 → #1430 "Multi-user support"，正文只有 "### Possible Alternatives" 小标题，误报 |
| 精确短语 `"alternatives system" in:body,title` | 1 → 同上 #1430，误报 |
| 精确短语 `"alternatives directory" in:body,title` | 0 |
| Discussions 搜索 `repo:asterinas/asterinas alternatives`（GraphQL） | count=0 |
| `gh search code --repo asterinas/asterinas '"update-alternatives"'` / `'"etc/alternatives"'` | 0 / 0 |
| `gh search code --owner asterinas "update-alternatives"` / `"/etc/alternatives"` | 仅 `asterinas/zzjh-wang-aojie/syzkaller-pkvm/tools/docker/{env,syzbot}/Dockerfile` 与 `syz-cluster/workflow/fuzz-step/Dockerfile`，与内核无关 |

### B.3 Issue #4122 概要

- 标题：Unified x86 alternatives for boot and runtime patching；状态 open；正文 744 行；0 条评论。
- 提案名：`ostd::code_patch`（`ostd/src/code_patch/`，x86_64 后端 `ostd/src/arch/x86/code_patch/`，其他架构用原子操作）。
- 公共 API：`ostd::define_static_branch!`、`ostd::define_static_call!`、不透明值类型 `CodePatch`、`code_patch::apply_patches`（接受 `impl AsRef<[CodePatch]>`，支持批量）、`PatchError`。
- 章节结构：Motivation → Linux implementation（Boot alternatives；Jump labels；Static calls；Dynamic ftrace；Runtime text patching and IPI synchronization：`stop_machine()` 与三段式 INT3 `text_poke_bp`/`text_poke_bp_batch`）→ Proposed design（`CodeSlot` 与链接段；宏导出内容；`CodePatch` 与 `apply_patches`；x86_64 上的槽布局与 `is_enabled()` 优化；`.S` 汇编中的启动序列 `define_boot_sequence!`；四个内核层消费者：1. Dynamic debug log catalogs（per-site branch key）、2. Reference-counted feature switches（共享 key）、3. Tracepoints and skippable probes（branch key + static call）、4. Function tracing（per-function key + shared call key）；运行期 IPI 同步；非 x86_64 回退与多架构路线）→ PR plan → Future work（INT3 运行期 patching、严格 W^X、inline static call）。
- 动态 debug 消费者示例：`LogSite { module, line, enable: fn() -> CodePatch, disable: fn() -> CodePatch }` 组成只读 `LOG_CATALOG`，`enable_module_debug()` 按模块过滤后一次性 `apply_patches`；热路径 `if PATCH_VFS_READ_LOG.is_enabled() { log_debug!(...) }`，关闭时为 5 字节 NOP 且不求值格式化参数。
- 关于 Dynamic debug 的原话："Dynamic debug uses static keys when `CONFIG_JUMP_LABEL` is enabled and ordinary flag checks otherwise. Its own descriptors retain file names, line numbers, format strings, and other information needed to select log statements."
