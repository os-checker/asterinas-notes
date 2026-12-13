# Linux Dynamic Debug

## 目标和范围

Linux Dynamic Debug 让内核可以在运行时启用或禁用已编译进内核的调试打印调用点，以便在无需重编译的情况下收集更细的诊断信息。它主要控制 `pr_debug()`、`dev_dbg()`、`print_hex_dump_debug()` 和 `print_hex_dump_bytes()` 等调用点；不是任意 `printk()` 的通用过滤器，也不保证开启后消息一定显示在当前控制台。内核日志级别、console 配置和日志读取方式仍会影响可见性。

这四种调用都是 Dynamic Debug 的一等形式，但用途和调用点元数据不同：

| 调用形式 | 用途 | 调用示例 | 示例输出 | 控制特点 |
|---|---|---|---|---|
| `pr_debug(fmt, ...)` | 普通文本调试消息；不绑定具体设备，格式串可带运行时参数。 | `pr_debug("rx len=%u\n", len);` | `rx len=64` | 按文件、函数、行号、格式串等选择调用点。 |
| `dev_dbg(dev, fmt, ...)` | 设备驱动的文本调试消息；带 `struct device` 上下文，适合设备相关日志。 | `dev_dbg(dev, "link up\n");` | `<device>: link up` | 作为动态设备调试调用点控制；查询语法相同，设备上下文不是额外的选择器。 |
| `print_hex_dump_debug(prefix, prefix_type, rowsize, groupsize, buf, len, ascii)` | 将内存按十六进制逐行转储；可设置每行字节数、分组宽度、地址/偏移前缀和 ASCII 栏。 | `print_hex_dump_debug("rx: ", DUMP_PREFIX_OFFSET, 16, 1, buf, len, true);` | `rx: 00000000: 01 02 03 04 ... \|....\|` | 按调用点启停；目录格式信息取自常量 `prefix`，动态前缀时记为 `hexdump`。此类站点只有 `p` flag 有效。 |
| `print_hex_dump_bytes(prefix, prefix_type, buf, len)` | `print_hex_dump_debug()` 的简写：固定每行 16 字节、每组 1 字节，并显示 ASCII 栏。 | `print_hex_dump_bytes("rx: ", DUMP_PREFIX_OFFSET, buf, len);` | `rx: 00000000: 01 02 03 04 ... \|....\|` | 也可按调用点启停；同样只有 `p` flag 有效。 |

表中省略了 printk 时间戳、级别和设备驱动名等外层前缀；转储示例为示意，实际空格对齐取决于行宽和数据长度。

前两者主要输出人为编写的文本消息；后两者面向原始字节数据，自动生成十六进制转储。从 Dynamic Debug 的控制对象看，`pr_debug()`、`dev_dbg()` 和 `print_hex_dump_debug()` 是分别支持的调用路径，不是彼此层层封装的关系，也不会都转调 `pr_debug()`。

核心思想是构建期为可控调用点生成描述符并收集成目录，运行时查询这些描述符并改变其标志。描述符记录源码文件、行号、函数、模块、格式字符串及 flags 等信息；查询针对目录中的调用点，而不是先生成消息再由日志接收端丢弃。关闭调用点时，宏路径检查其状态，避免执行实际打印调用及其参数求值。这一能力以编译配置为前提：`CONFIG_DYNAMIC_DEBUG` 建立完整目录，`CONFIG_DYNAMIC_DEBUG_CORE` 可只提供机制而不全局建立目录，并可由模块选择启用。

## 控制入口

### `dynamic_debug/control` 文件

主控制文件为 `/proc/dynamic_debug/control`。若启用了并挂载 DebugFS，也可通过 `/sys/kernel/debug/dynamic_debug/control` 访问同一组调用点。两者都是内核提供语义的虚拟文件，不是保存文本内容的普通文件：写入内容会被当作控制命令解析，读取时则由内核根据当前注册的调用点目录和 flags 动态生成状态视图。因此写入命令不会原样存下来供读取；读取结果也不是历史日志，而是包含尚未执行过的静态调用点在内的当前目录。

例如，内核内部按模块组织调用点表：

```text
ddebug_tables
├── 表：内建代码 → [run_init]
├── 表：e1000e    → [e1000e_open]
└── 表：ext4      → [ext4_fill_super]
```

运行 `cat /proc/dynamic_debug/control` 时，内核遍历这些表及其描述符，逐行格式化输出，例如：

```text
init/main.c:100 [main]run_init =_ "starting init"
drivers/net/e1000e/netdev.c:200 [e1000e]e1000e_open =_ "opening adapter"
fs/ext4/super.c:300 [ext4]ext4_fill_super =_ "mount options: %s"
```

向文件写入命令则会扫描并更新匹配站点；例如：

```sh
echo 'module e1000e +p' > /proc/dynamic_debug/control
```

内核把它解析为“对 `e1000e` 模块的调用点添加 `p` flag”，启用该模块的 Dynamic Debug 打印。之后再次读取 control 文件，会看到对应站点的 flags 变为 `=p`，而不是读回刚才写入的命令。按模块分表也使查询可以先跳过模块名不匹配的表；实际执行某条 `pr_debug()` 时只检查该站点自己的开关，不会遍历整个目录。

### 语法形式

命令可由空格或 tab 分隔，单次 write 可含多条以分号或换行分隔的命令。语法是零个或多个“选择器 + 参数”对，后接一个 flags 操作；选择器对之间隐式做 AND，没有 `AND` 关键字。例如 `func svc_process line 1600-1620 +p` 的结构是：选择器 `func` 的参数为 `svc_process`，选择器 `line` 的参数为 `1600-1620`，最后的 `+p` 是 flags 操作。一个调用点必须同时满足“函数名匹配”和“行号在范围内”才会被启用。写成 `func svc_process AND line 1600-1620 +p` 会把 `AND` 当作下一个选择器关键字，因其未知而解析失败。若要表达 OR，可写成两条命令，例如 `func svc_process +p; line 1600-1620 +p`。

命令的基本形式为：

```text
command ::= (match-spec)* flags-spec
match-spec ::= func string | file string | module string |
               format string | class string | line line-range
line-range ::= lineno | -lineno | lineno- | lineno-lineno
lineno ::= unsigned integer
```

### 选择器

选择器参数的含义和匹配规则如下：

| 选择器 | 参数语法与匹配方式 | 示例 |
|---|---|---|
| `func` | 函数名字符串；支持 `*`（零个或多个字符）、`?`（一个字符）通配。 | `func svc_process`、`func *recv*` |
| `file` | 相对源码树路径或 basename；支持 `*`、`?`。也可在文件名后用冒号附加函数名或行号范围。 | `file drivers/usb/*`、`file inode.c:start_*`、`file inode.c:1-100` |
| `module`（也可写 `mod`） | 模块名，按 `lsmod` 显示的名称匹配（不带目录和 `.ko`，连字符转换为下划线）；支持 `*`、`?`。 | `module nfsd`、`module drm*` |
| `line` | 无空格的单行号或行号范围。`1603` 精确匹配；`1600-1620` 两端包含；`-1605` 表示文件开头至 1605；`1600-` 表示 1600 至文件末尾。 | `line 1603`、`line 1600-1620`、`line -1605` |
| `format` | 匹配调用点的**静态格式字符串**中的字面子串，不是格式化后的输出值；可用单引号或双引号包住含空格参数，空白也可写成 C 八进制转义（空格为 `\040`）。普通子串可出现在格式串任意位置；前缀 `^` 表示必须从格式串开头匹配。 | `format "link is down"`、`format "%s: link is down"`、`format ^"nfsd:"` |
| `class` | 精确匹配模块预先声明的动态调试类别名；只匹配带有该 class 标记的调用点。类别名不支持通配符。 | `class DRM_UT_KMS` |

对 `format` 的重要限制是：匹配对象是源码中传给 `pr_debug()` 等宏的**格式模板**，不是 `%` 参数替换后的运行时消息。例如调用点 `pr_debug("rx len=%u from %pM\n", len, addr)` 可用 `format "rx len=%u from %pM"` 找到；用 `format "rx len=128"` 找不到它，因为 `128` 是运行时参数值，不在静态模板里。比较不同格式化模板时，格式说明符本身也能作为子串：`format "%d"` 可匹配含有 `%d` 的模板，`format "%x"` 匹配十六进制格式模板，`format "%pM"` 匹配使用 MAC 地址指针格式的模板。它们启用后输出形态不同（有符号十进制、十六进制、格式化 MAC 地址），但 Dynamic Debug 不会解释或匹配这些参数的实际值。只按常见说明符筛选通常较宽泛，最好同时用 `file`、`func` 或更具辨识度的文本缩小范围。

### class 定义

`class` 不是 Dynamic Debug 从函数名、文件名或日志文本自动推断出来的标签。要让 `class NAME` 命令命中调用点，源码需要完成两件事：

1. **声明类别名映射**：模块用 `DECLARE_DYNDBG_CLASSMAP()` 列出可识别的 class 名称，并给出类别映射类型和起始 ID。
2. **让调用点携带类别 ID**：用带类别参数的调试宏或封装生成调用点描述符。普通 `pr_debug()` 默认使用 `_DPRINTK_CLASS_DFLT`，不会因为内容看起来像某类日志就自动归类。

DRM 是典型例子。它先定义 `DRM_UT_KMS` 等类别枚举，并在 DRM 核心中声明名称映射（实际源码还列出其他类别）：

```c
/* drivers/gpu/drm/drm_print.c，简化摘录 */
DECLARE_DYNDBG_CLASSMAP(drm_debug_classes,
                        DD_CLASS_TYPE_DISJOINT_BITS, 0,
                        "DRM_UT_CORE",
                        "DRM_UT_DRIVER",
                        "DRM_UT_KMS",
                        "DRM_UT_PRIME");
```

随后 DRM 的 `drm_dbg_kms()` 封装将 `DRM_UT_KMS` 类别传入带 class 的 Dynamic Debug 调用路径；例如 DRM 源码可以这样记录 modesetting 相关信息：

```c
drm_dbg_kms(dev, "mode set requested\n");
```

该封装生成的调用点描述符带有对应 class ID。于是控制命令按这个元数据选中整组调用点：

```sh
echo 'class DRM_UT_KMS +p' > /proc/dynamic_debug/control
```

查询只会匹配声明过该 class map、且调用点确实携带该类别 ID 的站点。类别名必须与模块声明的名称一致，不支持通配符；未分类的普通 `pr_debug()` 不会命中 `class DRM_UT_KMS`。因此，class 是源码显式维护的、可跨文件和函数组织日志调用点的逻辑标签。

### flags 操作

flags 操作符决定如何修改匹配调用点的 flags：

| 操作符 | 作用 | 示例 |
|---|---|---|
| `+` | 添加指定 flags，保留其他已有 flags。 | `+p` 启用打印；`+mf` 添加模块名和函数名前缀。 |
| `-` | 移除指定 flags，保留其他已有 flags。 | `-p` 禁用打印；`-fsl` 移除函数名、源文件名和行号前缀。 |
| `=` | 将 flags 整体设为指定集合，清除未列出的 flags。 | `=p` 只启用打印；`=_` 清除全部 flags。 |

可用 flag 如下：

| Flag | 作用 |
|---|---|
| `p` | 启用该调用点的打印。 |
| `_` | 不启用任何 flag；常用于 `=_` 清除全部 flags。 |
| `t` | 在消息前缀中包含线程 ID；中断上下文显示 `<intr>`。 |
| `m` | 在消息前缀中包含模块名。 |
| `f` | 在消息前缀中包含函数名。 |
| `s` | 在消息前缀中包含源文件名。 |
| `l` | 在消息前缀中包含行号。 |
| `d` | 为该调用点附加调用栈。 |

对 `print_hex_dump_debug()` 和 `print_hex_dump_bytes()`，只有 `p` 有效，其他前缀 flags 会被忽略。

### 命令示例

省略选择器即可批量控制默认类别的全部站点。Linux 的 `ddebug_change()` 在没有 `class` 条件时要求 `class_id == _DPRINTK_CLASS_DFLT`，显式分类的站点需要另外指定类别。打印位决定是否生成消息，控制台能否显示仍取决于 printk 的输出设置。

```sh
# 查看可控调用点
cat /proc/dynamic_debug/control

# 开启、关闭默认类别的全部站点
echo "+p" > /proc/dynamic_debug/control
echo "-p" > /proc/dynamic_debug/control

# 启用某文件的所有 pr_debug 调用点
echo 'file drivers/usb/* +p' > /proc/dynamic_debug/control

# 启用指定函数中某行范围的调用点
# 两个选择条件隐式 AND：站点必须同时满足函数名和行号范围
echo 'func svc_process line 1600-1620 +p' > /proc/dynamic_debug/control

# 格式模板里包含此固定文本的调用点；引号保护空格
echo 'format "link is down" +p' > /proc/dynamic_debug/control

# 启用声明了该类别的 DRM 调试调用点
echo 'class DRM_UT_KMS +p' > /proc/dynamic_debug/control

# 两条命令用分号分隔，表示 OR（满足任一命令即可启用）
echo 'func svc_process +p; line 1600-1620 +p' > /proc/dynamic_debug/control

# 关闭一个模块的动态调试输出
echo 'module nfsd -p' > /proc/dynamic_debug/control
```

语法或 flag 错误会返回写入错误，并向 console/syslog 报告解析问题；调试时可通过 `dynamic_debug.verbose` 增加处理过程信息。命令通常需要 root 权限。

## 启动期与模块

用户空间和 debugfs 尚不可用时，可通过内核命令行 `dyndbg="QUERY"` 在早期初始化阶段启用内建代码的调用点；`module.dyndbg="QUERY"` 可为指定模块提供查询，模块稍后加载时再应用。模块还可通过 modprobe 配置或命令行参数接收 `dyndbg` 查询，多个来源按处理顺序应用，后续设置可以覆盖先前设置。这样可以在设备初始化等早期阶段采集日志。

动态调试是否实际有用也取决于调用点在构建时是否可控。若 `CONFIG_DYNAMIC_DEBUG` 未全局开启，通常的 debug 打印仍按 `DEBUG` 等编译设置展开；`CONFIG_DYNAMIC_DEBUG_CORE` 可配合模块构建选项选择性保留动态调试支持。被编译期裁剪掉的代码无法由运行时命令恢复。

## 机制边界和设计要点

- 控制粒度是静态打印调用点，匹配维度由描述符元数据决定；不是按进程、请求或任意运行时上下文筛选。
- 启用一个调用点只是允许该处输出，消息仍经过 printk/设备日志路径和内核日志级别等后续处理。
- 调用点目录和控制命令属于内核调试能力；描述符、匹配语义和 flags 不是通用文件系统职责。
- Dynamic Debug 可由 procfs 控制，也可在 debugfs 中提供别名入口。DebugFS 本身是非稳定 ABI 的通用调试文件系统，二者概念和职责应分开。
- 对 Asterinas 的借鉴是“静态站点目录 + 选择器 + 控制端点”这一结构。Linux 的 C 函数名、模块名、宏展开和 printk 标志不应直接照搬为 Rust/Asterinas ABI；尤其 Rust module path、组件边界及静态分支后端需要单独定义。

## 技术难点

支撑高效 Dynamic Debug 的技术难点：每个调用点都需要可枚举、可独立控制，但绝大多数调用点在正常运行时关闭，关闭路径不能因此长期承担明显成本。Linux 的设计把较复杂的工作放到构建期和控制操作路径，尽量让关闭时的执行路径短。

### 关闭路径开销

若每次执行 `pr_debug()` 都读取调用点标志并做条件判断，日志即便关闭也会增加数据加载和分支成本；而调用点可能处在高频路径。启用 `CONFIG_JUMP_LABEL` 时，Dynamic Debug 将调用点与 static key 关联：支持 jump label 的架构可在运行时把默认关闭的分支改写成 NOP，启用时再改成跳转进入打印路径。若未启用 jump label，则使用读取 flags 的普通条件分支作为 fallback。因此关闭开销取决于配置和架构，不能不加限定地宣称零开销。

这是一项性能与复杂度的交换：站点状态变更不再只是写一个布尔值，而要通过 jump-label/text-patching 基础设施安全更新指令。动态修改代码需要考虑指令边界、并发执行 CPU 的同步、模块卸载及体系结构差异。Dynamic Debug 借用通用 static key/jump label 机制来承担这些底层工作，而不是自行实现热补丁。

### 调用点目录与模块生命周期

按模块、文件、函数、行号、格式串和 class 查询，要求每个站点在执行前就有元数据。Linux 宏为调用点生成 `_ddebug` 描述符，包含 `modname`、`function`、`filename`、`format`、`lineno`、flags 等字段，并放入专用 ELF section；运行时把该 section 当作调用点目录。这样可以列出从未执行过的站点，也避免从历史日志或运行时栈回推调用点。

代价是描述符和字符串增加内核及模块的只读数据体积。内建代码和可加载模块又有不同的注册、卸载时序：模块加载时要将其站点纳入查询，卸载时必须移除目录和相关状态，避免引用已释放的数据或代码。宏展开、同一源码行的多个站点、编译链接优化与 section 布局也需要由构建机制可靠处理。

### 禁用时不求值参数

关闭站点不仅要避免最终调用 printk，还要避免求值打印参数。比如参数表达式里可能有函数调用、昂贵计算或副作用；如果先构造格式化结果再过滤，节省不了这些成本，也会改变程序行为。Dynamic Debug 的宏在格式化/调用打印函数之前检查站点分支，使关闭路径跳过整个打印表达式；格式模板则作为静态元数据保存供目录展示和 `format` 查询。

### 控制更新的并发与批量性

控制文件写入要经过命令解析、站点匹配、flags 修改以及必要的静态分支更新。需要处理无效语法、未知选择器、空匹配和权限错误；还要与其他控制写入、日志执行、模块加载/卸载并发协调。对于大量站点，更新指令分支的成本可能显著高于解析本身，因此实现要控制更新范围并使用通用 jump-label 基础设施的批量/同步能力，不能让站点遍历和 patching 进入每次日志调用的热路径。

### 启用后的成本和输出链路

启用后参数求值、格式化、设备前缀生成以及 printk 缓冲区写入都会发生。大量日志会占用 CPU 和有限的内核日志缓冲区，并可能影响被观测系统的时序；Dynamic Debug 负责选择调用点，不负责保证日志可见或长期保存。消息还受 printk 日志级别、console 和用户态读取策略影响。性能敏感或时序敏感的问题，通常需要评估 ftrace/tracefs 等追踪工具，而不是无差别启用大量打印点。

概括起来，主要工程难点是同时满足：目录完整且生命周期正确、关闭路径足够轻、参数不提前求值、运行时更新安全，并让启用后的日志量保持可控。Linux 通过静态元数据、宏门控和 static key/jump label 将这些职责分层；不同配置下的实际开销仍应以目标架构的生成代码和测量结果为准。

## 实现方式

Linux Dynamic Debug 的实现可以看成一条从“宏展开时登记站点”到“运行时按查询修改站点状态”，再到“启用后进入 printk”的流水线。主要代码位于 `include/linux/dynamic_debug.h`、`include/linux/printk.h` 和 `lib/dynamic_debug.c`；可加载模块的目录提取和通知接入在 `kernel/module/main.c`、`include/linux/module.h`。

### 总体思路：把工作放在合适的阶段

Linux 没有用单一机制解决所有难点，而是把成本分摊到构建、控制和打印三个阶段：构建期为调用点生成可枚举的静态描述符；控制路径解析查询、扫描目录并更新站点状态；运行时热路径只做轻量开关判断，命中后才执行参数求值和 printk。主要难点与对应处理如下：

| 技术难点 | Linux 的处理方式 | 代价或边界 |
|---|---|---|
| 关闭站点时尽量少付开销 | 每站点分支由 static key/jump label 控制；支持时关闭点可落为 NOP，未支持时退回 flags 条件分支。 | 描述符和静态 key 增加镜像/模块体积；启停需要改写分支，操作成本较高。 |
| 站点需可查询且能覆盖未执行代码 | 宏生成 `_ddebug` 元数据并放入 `__dyndbg` ELF section；启动时建立按模块组织的目录。 | 保存元数据占空间，链接布局与模块 section 生命周期必须正确。 |
| 禁用时不求值打印参数 | 宏将完整打印调用（含参数表达式）置于站点分支内部。 | 需要由宏展开保证门控发生在参数求值之前。 |
| 查询更新与模块卸载并发 | 全局 `ddebug_lock` 协调目录遍历、状态变更和模块表增删；jump label 子系统负责静态分支更新。 | 控制操作可能扫描大量站点；同步只约束控制/目录操作，不意味着跨多个站点的更新是整体原子切换。 |
| 提供多种控制时机和接口 | 运行时 control 文件、内核启动参数、模块参数共用查询执行器；procfs 与 debugfs 入口共用同一站点表。 | 只能控制构建时保留且已注册的站点；消息输出仍受 printk 路径和日志策略影响。 |

这套设计把频繁发生的关闭态检查做轻，把少量发生的配置操作做重；它没有消除启用大量日志后的格式化、日志缓冲区写入和时序扰动成本。下面按实现链路展开各环节。

### 关键数据与结构

实现的核心对象分为三层：**调用点描述符**记录每条日志站点的信息与状态；**模块目录表**组织描述符，供枚举和匹配；**查询对象**承载一次控制命令的筛选条件。特殊 ELF section 将编译期静态数据连接到运行时目录。

| 名称 | 定义位置 | 作用 |
|---|---|---|
| `__dyndbg` | `include/linux/dynamic_debug.h` 中的站点宏；内建 section 边界由 linker script 提供 | 存放每个 Dynamic Debug 调用点的 `_ddebug` 描述符。内核通过 `__start___dyndbg` / `__stop___dyndbg` 获取内建站点范围；模块装载器从模块 ELF section 提取对应范围。 |
| `__dyndbg_classes` | `DECLARE_DYNDBG_CLASSMAP()` 宏 | 存放模块声明的 class 名称映射及类型、基准 ID 等信息，使 `class NAME` 能匹配显式分类的调用点。 |
| `struct _ddebug` | `include/linux/dynamic_debug.h` | 一个调用点一份。包含 `modname`、`function`、`filename`、`format`、行号、`class_id` 和 flags；配置 `CONFIG_JUMP_LABEL` 时还嵌有 static key。`p` 位决定是否打印，其他 flags 控制模块名、函数名、文件名、行号、线程号前缀或调用栈。 |
| `struct _ddebug_info` | `include/linux/dynamic_debug.h`，并由 `struct module` 持有 | 描述某个内建或模块 ELF section 的描述符/类别映射指针及数量，是模块加载器与 Dynamic Debug 注册逻辑之间的数据载体。 |
| `struct ddebug_table` | `lib/dynamic_debug.c` | 运行时的模块级目录节点：保存模块名、该模块的描述符数组及数量，并连接其 class maps；多个 table 组成全局 `ddebug_tables` 链表。 |
| `struct ddebug_query` | `lib/dynamic_debug.c` | 一条筛选命令解析后的条件集合，包括文件、模块、函数、格式、class 和起止行号。多个条件在匹配时共同生效。 |
| `struct flag_settings` | `lib/dynamic_debug.c` | 保存 flags 目标值和 mask，表达 `+`、`-`、`=` 三种修改语义，再用于计算站点的新 flags。 |
| `ddebug_lock` | `lib/dynamic_debug.c` | 互斥锁，串行保护目录表增删、目录遍历与查询修改；它不位于每次 `pr_debug()` 的调用热路径。 |

主要函数按职责可以这样定位：

| 函数/宏 | 作用 |
|---|---|
| `DEFINE_DYNAMIC_DEBUG_METADATA_CLS()` | 在调用点生成并初始化 `_ddebug`，放入 `__dyndbg`；无 class 的调用点使用默认 class ID。 |
| `DYNAMIC_DEBUG_BRANCH()` | 运行时调用点开关；使用 static branch 或 flags 条件分支。 |
| `ddebug_add_module()` / `ddebug_remove_module()` | 将内建或模块站点表加入全局目录，或在模块卸载时移除。 |
| `ddebug_parse_query()` / `ddebug_parse_flags()` | 将控制文本转换为选择条件和 flags 操作。 |
| `ddebug_change()` | 遍历匹配表和站点，应用选择器、更新 flags，并在需要时启停对应 static key。 |
| `ddebug_proc_write()` | 接收 control 文件写入，复制用户命令文本并交给查询执行器。 |
| `ddebug_proc_show()` 与 `ddebug_proc_start/next/stop()` | 通过 `seq_file` 遍历并格式化输出当前站点目录。 |
| `__dynamic_pr_debug()` / `__dynamic_dev_dbg()` | 站点启用后格式化可选前缀，并将消息交给 printk 或设备 printk 路径。 |

可将基本关联关系简化为：`__dyndbg` 中的描述符 → 按模块分组的 `ddebug_table` → `ddebug_query` 选择匹配站点 → 修改 `_ddebug.flags` / static key → 站点宏转入 `__dynamic_*_dbg()` 输出。这样查找目录和解释控制命令的成本只在管理路径发生，日志执行路径直接使用调用点自己的描述符和开关。

### 1. 配置决定调试宏如何展开

`include/linux/printk.h` 根据配置定义 `pr_debug()`：

- `CONFIG_DYNAMIC_DEBUG=y` 时，所有受支持的 `pr_debug()` / `dev_dbg()` 等调用点进入 Dynamic Debug 路径。
- 仅启用 `CONFIG_DYNAMIC_DEBUG_CORE` 时，只有以 `DYNAMIC_DEBUG_MODULE` 编译的模块使用该路径。
- 不启用 Dynamic Debug 时，`pr_debug()` 按 `DEBUG` 等编译配置成为普通 `KERN_DEBUG` printk，或成为不输出的 `no_printk()`。

因此运行时控制只能作用于构建时保留的调用点；编译期已经裁掉的调试打印无法在运行时恢复。

### 2. 宏为每个站点生成描述符和分支

Dynamic Debug 宏在每个调用点定义静态 `_ddebug` 描述符，记录 `modname`、`function`、`filename`、`format`、`lineno`、`class_id` 和 `flags`，并放入 ELF 专用 section `__dyndbg`。若使用 class 调试宏，类别映射另放入 `__dyndbg_classes`。内建内核的 linker script 暴露这些 section 的起止符号；模块装载器则从模块 ELF section 提取描述符范围和类别映射。

宏展开同时将真正的打印调用包在 `DYNAMIC_DEBUG_BRANCH()` 检查之内。只有分支启用才调用 `__dynamic_pr_debug()` 等处理函数，因此格式参数在禁用时不求值。若配置了 `CONFIG_JUMP_LABEL`，该检查使用描述符内嵌的 static key；否则退化为读取 flags 的条件分支。启用 `DEBUG` 构建时，描述符初始 `p` flag 和 static key 初态也相应设为开启。

### 3. 启动时建立按模块组织的站点表

`lib/dynamic_debug.c` 的早期初始化从 linker 给出的 `__start___dyndbg` 到 `__stop___dyndbg` 遍历内建描述符，按 `modname` 分组，建立 `ddebug_table` 并挂入全局表。每张表保存模块名、该模块的描述符数组和 class map 列表；查询时先选模块表，再扫描其中的站点。

可加载模块走相似流程：`kernel/module/main.c` 从加载后的 `__dyndbg` / `__dyndbg_classes` section 填充 `struct module` 的 `dyndbg_info`；模块状态到 `MODULE_STATE_COMING` 时由 Dynamic Debug 的 module notifier 注册该表，卸载进入 `MODULE_STATE_GOING` 时将表移除。这样目录不会继续引用已卸载模块的描述符和字符串。`ddebug_lock` 保护表的增删、遍历和站点状态修改。

### 4. 解析查询并更新匹配站点

写 control 文件或处理启动/模块参数时，输入进入共同的查询处理路径。实现将分号或换行分隔的多条命令逐条拆开，再把关键词和值解析成 `ddebug_query`，最后解析 `+`、`-`、`=` 与 flags，形成目标 flag 集合及 mask。每条查询按模块、class、文件、函数、格式子串和行号范围依次筛选；同时存在的条件必须全部匹配。对格式的 `^` 前缀采用开头匹配，其余情况是格式模板子串匹配。

找到站点后，代码计算新 flags。若 `p` 位发生变化且启用了 jump label，就对该站点的 static key 调用 `static_branch_enable()` 或 `static_branch_disable()`；随后更新描述符 flags。其他前缀 flag（模块名、函数名、文件名、行号、线程号、stack dump）保存在描述符中，打印路径据此选择性构造前缀或调用 `dump_stack()`。零匹配、解析错误和可选 verbose 诊断由控制路径报告；它们不进入每次日志调用的快路径。

### 5. control 文件共享目录和查询后端

控制文件的读取由 `seq_file` 实现：迭代全局 `ddebug_table` 和其中的描述符，逐行输出源文件/行号、模块、函数、flags、格式串及可用的 class 名。读取期间持有 `ddebug_lock`，使表遍历与模块表增删、flags 更新协调。

写入由 `ddebug_proc_write()` 接收单次 write 的命令文本（当前实现上限为 4095 字节），复制并补 NUL 终止符，再交给通用查询执行器。`/proc/dynamic_debug/control` 和 debugfs 下的 control 文件分别使用 procfs/debugfs 的 file operations 包装，但共用同一个 seq 读取逻辑、写处理函数和全局站点表；两条路径不是两套状态。

### 6. 启动参数与模块参数复用查询执行器

内建站点表建立后，初始化代码再次解析内核命令行中的 `dyndbg=` 与 `module.dyndbg=` 参数，并把查询交给同一执行器，使早期参数能够匹配目录中的调用点。模块加载参数（例如 `foo.dyndbg=...`）也经模块参数回调剥离模块名前缀后执行查询；没有显式查询值的模块 `dyndbg` 参数按 `+p` 处理。这样启动期、模块加载期和运行时 control 文件共享选择器及 flags 语义。

### 7. 命中站点后进入 printk 输出

`__dynamic_pr_debug()` 将调用点格式串和可变参数封装为 `va_format`，按描述符 flags 生成可选前缀，然后以 `KERN_DEBUG` 调用 `printk()`。`__dynamic_dev_dbg()`、网络设备和 InfiniBand 变体则根据设备上下文走相应的 device printk emit 路径。Dynamic Debug 在这里完成“此处是否打印”和额外前缀选择；日志缓冲区、console 和用户态读取仍由 printk 系统负责。

## `pr_*` 调用点统计

对本机 `~/linux` 源码树进行文本扫描，统计 `include/linux/printk.h` 定义的 `pr_*` 输出宏调用；排除 `pr_fmt()`、预处理指令行（包括宏定义），并扫描 `.c`、`.h`、`.S`、`.s`、`.rs` 文件。统计到 **55,359 处**。这是源码调用点数量，不是运行时打印次数；行内注释等特殊写法可能带来少量误差。`tools/` 是源码树中的用户空间工具目录，不应视为纯内核态代码。

| 宏 | 次数 | 宏 | 次数 | 宏 | 次数 |
|---|---:|---|---:|---|---:|
| `pr_err` | 21,151 | `pr_debug` | 12,467 | `pr_info` | 8,954 |
| `pr_warn` | 6,812 | `pr_cont` | 1,973 | `pr_notice` | 759 |
| `pr_devel` | 536 | `pr_crit` | 450 | `pr_warn_once` | 389 |
| `pr_alert` | 322 | `pr_warn_ratelimited` | 304 | `pr_emerg` | 300 |
| `pr_err_ratelimited` | 278 | `pr_info_ratelimited` | 261 | `pr_err_once` | 131 |
| `pr_info_once` | 112 | `pr_debug_ratelimited` | 73 | `pr_notice_once` | 33 |
| `pr_notice_ratelimited` | 20 | `pr_alert_ratelimited` | 10 | `pr_crit_ratelimited` | 6 |
| `pr_debug_once` | 6 | `pr_crit_once` | 5 | `pr_emerg_ratelimited` | 4 |
| `pr_emerg_once` | 2 | `pr_alert_once` | 1 |  |  |

主要顶层目录的调用数及宏明细如下。每个明细单元列出该目录中出现的所有宏及对应次数；目录总计占全量的比例为近似值。

| 顶层目录 | 调用数（占比） | `pr_*` 明细 |
|---|---:|---|
| `drivers/` | 30,601 (55.3%) | `pr_err` 12,979; `pr_debug` 7,147; `pr_info` 4,873; `pr_warn` 3,333; `pr_cont` 879; `pr_notice` 408; `pr_crit` 223; `pr_err_ratelimited` 137; `pr_devel` 125; `pr_warn_once` 114; `pr_warn_ratelimited` 93; `pr_emerg` 57; `pr_alert` 50; `pr_info_ratelimited` 43; `pr_debug_ratelimited` 39; `pr_info_once` 38; `pr_err_once` 37; `pr_notice_once` 8; `pr_debug_once` 5; `pr_notice_ratelimited` 4; `pr_alert_ratelimited` 4; `pr_crit_ratelimited` 3; `pr_crit_once` 2` |
| `arch/` | 9,854 (17.8%) | `pr_err` 3,039; `pr_info` 2,073; `pr_debug` 1,623; `pr_warn` 1,257; `pr_cont` 682; `pr_devel` 259; `pr_emerg` 200; `pr_notice` 143; `pr_crit` 116; `pr_alert` 98; `pr_warn_once` 97; `pr_err_once` 66; `pr_err_ratelimited` 60; `pr_info_once` 39; `pr_warn_ratelimited` 35; `pr_debug_ratelimited` 23; `pr_info_ratelimited` 20; `pr_notice_once` 9; `pr_notice_ratelimited` 4; `pr_emerg_ratelimited` 4; `pr_crit_ratelimited` 3; `pr_alert_ratelimited` 2; `pr_debug_once` 1; `pr_emerg_once` 1` |
| `tools/` | 4,356 (7.9%) | `pr_err` 1,702; `pr_debug` 1,514; `pr_warn` 665; `pr_info` 473; `pr_debug_ratelimited` 1; `pr_err_once` 1` |
| `net/` | 2,480 (4.5%) | `pr_debug` 1,055; `pr_err` 605; `pr_info` 239; `pr_warn` 193; `pr_info_ratelimited` 165; `pr_warn_ratelimited` 62; `pr_warn_once` 37; `pr_crit` 29; `pr_err_ratelimited` 25; `pr_cont` 20; `pr_notice` 15; `pr_notice_once` 11; `pr_err_once` 8; `pr_debug_ratelimited` 5; `pr_info_once` 4; `pr_emerg` 3; `pr_notice_ratelimited` 3; `pr_devel` 1` |
| `fs/` | 2,402 (4.3%) | `pr_err` 1,075; `pr_debug` 389; `pr_warn` 358; `pr_info` 189; `pr_notice` 101; `pr_warn_ratelimited` 68; `pr_warn_once` 65; `pr_crit` 53; `pr_cont` 46; `pr_info_ratelimited` 25; `pr_err_ratelimited` 14; `pr_emerg` 5; `pr_info_once` 4; `pr_notice_ratelimited` 4; `pr_devel` 2; `pr_err_once` 2; `pr_debug_ratelimited` 1; `pr_crit_once` 1` |
| `kernel/` | 1,964 (3.5%) | `pr_warn` 519; `pr_info` 477; `pr_err` 433; `pr_cont` 159; `pr_alert` 144; `pr_debug` 110; `pr_warn_once` 24; `pr_emerg` 21; `pr_notice` 18; `pr_info_once` 15; `pr_crit` 15; `pr_warn_ratelimited` 12; `pr_err_once` 9; `pr_info_ratelimited` 2; `pr_debug_ratelimited` 2; `pr_notice_once` 2; `pr_devel` 1; `pr_crit_once` 1` |
| `lib/` | 825 (1.5%) | `pr_err` 287; `pr_info` 181; `pr_cont` 120; `pr_warn` 73; `pr_devel` 70; `pr_debug` 69; `pr_notice` 17; `pr_warn_ratelimited` 3; `pr_crit` 2; `pr_err_once` 1; `pr_notice_ratelimited` 1; `pr_alert` 1` |
| `mm/` | 794 (1.4%) | `pr_err` 246; `pr_info` 156; `pr_warn` 144; `pr_debug` 101; `pr_cont` 44; `pr_warn_once` 30; `pr_alert` 22; `pr_emerg` 10; `pr_notice` 10; `pr_warn_ratelimited` 9; `pr_err_ratelimited` 6; `pr_crit` 5; `pr_info_once` 5; `pr_alert_ratelimited` 4; `pr_info_ratelimited` 1; `pr_err_once` 1` |
| `sound/` | 529 (1.0%) | `pr_err` 236; `pr_debug` 208; `pr_info` 30; `pr_err_ratelimited` 28; `pr_warn` 23; `pr_cont` 2; `pr_devel` 2` |
| `security/` | 507 (0.9%) | `pr_err` 259; `pr_info` 107; `pr_warn` 52; `pr_debug` 40; `pr_notice` 11; `pr_warn_ratelimited` 9; `pr_devel` 8; `pr_warn_once` 5; `pr_notice_ratelimited` 4; `pr_err_once` 4; `pr_err_ratelimited` 3; `pr_info_once` 2; `pr_cont` 2; `pr_notice_once` 1` |
| `crypto/` | 443 (0.8%) | `pr_err` 182; `pr_warn` 83; `pr_devel` 62; `pr_debug` 61; `pr_info` 20; `pr_notice` 16; `pr_cont` 12; `pr_warn_once` 2; `pr_warn_ratelimited` 2; `pr_err_ratelimited` 1; `pr_info_once` 1; `pr_notice_once` 1` |
| `block/` | 238 (0.4%) | `pr_debug` 110; `pr_warn` 79; `pr_err` 22; `pr_warn_ratelimited` 8; `pr_info_ratelimited` 5; `pr_warn_once` 4; `pr_crit` 4; `pr_info` 2; `pr_cont` 1; `pr_debug_ratelimited` 1; `pr_info_once` 1; `pr_notice` 1` |
| `samples/` | 125 (0.2%) | `pr_info` 100; `pr_err` 23; `pr_warn` 1; `pr_debug` 1` |
| `include/` | 104 (0.2%) | `pr_debug` 29; `pr_err` 20; `pr_info` 17; `pr_warn` 13; `pr_warn_once` 6; `pr_notice` 6; `pr_alert` 5; `pr_err_ratelimited` 4; `pr_warn_ratelimited` 2; `pr_debug_ratelimited` 1; `pr_err_once` 1` |
| `init/` | 78 (0.1%) | `pr_err` 29; `pr_warn` 14; `pr_info` 11; `pr_debug` 9; `pr_notice` 6; `pr_cont` 5; `pr_emerg` 2; `pr_warn_once` 1; `pr_crit` 1` |
| `rust/` | 23 (<0.1%) | `pr_emerg` 2; `pr_alert` 2; `pr_crit` 2; `pr_err` 2; `pr_warn` 2; `pr_notice` 2; `pr_info` 2; `pr_debug` 1; `pr_cont` 1; `pr_emerg_once` 1; `pr_alert_once` 1; `pr_crit_once` 1; `pr_err_once` 1; `pr_warn_once` 1; `pr_notice_once` 1; `pr_info_once` 1` |
| `certs/` | 17 (<0.1%) | `pr_devel` 6; `pr_err` 5; `pr_notice` 5; `pr_warn` 1` |
| `ipc/` | 7 (<0.1%) | `pr_info_once` 2; `pr_warn` 2; `pr_warn_once` 2; `pr_info` 1` |
| `virt/` | 6 (<0.1%) | `pr_info` 3; `pr_err` 2; `pr_warn_ratelimited` 1` |
| `io_uring/` | 5 (<0.1%) | `pr_err` 4; `pr_warn_once` 1` |
| 其他顶层目录 | 1 (<0.1%) | 该次扫描中零星 1 处调用 |

在整个源码树中，`pr_err` 数量最多，其次是 `pr_debug`、`pr_info` 和 `pr_warn`；四者合计约占 89%。这些是代码中写了多少调用点，不能据此推断运行时输出量；特别是 `pr_debug()` 默认通常关闭，配置 Dynamic Debug 后才可按调用点启用。

## 参考

- Linux `Documentation/admin-guide/dynamic-debug-howto.rst`
- Linux `include/linux/dynamic_debug.h`、`lib/dynamic_debug.c`
- Linux `include/linux/printk.h`
- 相关设计背景：[设计提案][design-proposal]

[design-proposal]: ../design-proposal.md
