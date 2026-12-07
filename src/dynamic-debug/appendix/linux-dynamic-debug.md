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

主控制文件为 `/proc/dynamic_debug/control`。若启用了并挂载 DebugFS，通常也可通过 `/sys/kernel/debug/dynamic_debug/control` 操作同一组控制点。`cat` 可查看目录及当前 flags；向文件写入命令可改变匹配调用点的状态。读取目录能看到尚未执行过的静态调用点，因此它不同于从历史日志反推。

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

```sh
# 查看可控调用点
cat /proc/dynamic_debug/control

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
- 相关设计背景：[RFC](../rfc.md)
