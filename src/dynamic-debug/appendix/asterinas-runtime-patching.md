# Asterinas Runtime Patching

[Dynamic Debug 提案][proposal] 使用 `fchdir` 说明静态分支的用途。当前[实验原型][implementation] 只在 x86_64 的两个系统调用站点使用专用改码路径。下文中的 `ostd::code_patch` 是通用接口提议。

## Asterinas 提案与 Linux 实现

假设收包路径默认关闭调试日志。普通写法需要在每次收包时读取开关，再决定是否输出。Linux 的静态分支把这个决定移到配置更新时。关闭时，CPU 执行一条 NOP 后继续收包。启用时，内核把同一位置的 NOP 换成跳转，之后经过这里的 CPU 就会进入调试代码。Asterinas 在 [#4122] 中提出用相似的方式实现静态分支。

两边面对的是同一组问题。编译时要在机器码里留出一块固定长度的空间，称为 **slot**，并记录它的位置、跳转目标以及所属开关。启用开关时，内核用这些记录找到每个要改的位置，生成等长的新指令。若其他 CPU 仍可能执行到这些位置，改写过程就必须和它们的取指协调。Linux x86 通过临时断点协调这次改写，Asterinas 提案则计划在写入期间通过处理器间中断（IPI）暂停其他 CPU。

[#4122] 拟在 OSTD 内提供 `ostd::code_patch`，将站点定位、补丁构造与验证封装起来，供静态分支、静态调用和启动期指令替换使用。本文核对的 Asterinas `main`（`141dcb212`）尚未实现该接口，所以后文主要跟着 Linux x86 的 `receive_packet` 示例，从 C 宏和站点记录读到实际的指令改写。文中的 Rust 片段展示候选接口和可能的展开方式。

| 要解决的问题 | Linux x86 中可参考的实现 | #4122 提出的做法 |
|---|---|---|
| 按开关启停一段热路径代码 | jump label 根据同一个 static key 更新一组分支站点。 | 静态分支同样关联一个或多个 slot。OSTD 负责定位和改写，引用计数等策略由使用方决定。 |
| 更换热路径的调用目标 | static call 可更新共享 trampoline。支持 inline static call 时，也可直接改写调用点。 | 每个 key 有一个共享 trampoline。更新时改写其中的跳转，使调用到达新目标。 |
| 启动时按 CPU 能力选择指令 | boot alternatives 按特性条件选取候选序列。 | 启动代码选择要应用的 key，每个 slot 有一段预先指定的替代序列，并在其他 CPU 启动前应用。 |

提案也讨论了如何用静态分支和静态调用支持显式插桩。Linux dynamic ftrace 所用的编译器自动插桩、函数入口目录和入口指令切换仍是后续工作。Kprobes 和 livepatch 还涉及探测点处理或任务迁移，属于其他机制。 [Linux Runtime Patching]

## 一个静态分支如何从源码变成运行时补丁

下面用 Linux 的 static key API 定义收包路径里的开关 `rx_debug`。`receive_packet()` 在每次收包时经过这个分支，管理员需要打开调试时才调用 `enable_rx_debug()`。 [Linux Static Keys]

```c
DEFINE_STATIC_KEY_FALSE(rx_debug);

void receive_packet(struct packet *pkt)
{
    if (static_branch_unlikely(&rx_debug))
        dump_packet(pkt);

    process_packet(pkt);
}

void enable_rx_debug(void)
{
    static_branch_enable(&rx_debug);
}
```

对应的机器码可以简化成下面的布局。关闭和开启共用同一份 `dump_packet` 代码，只有 slot 中的五个字节变化。

```text
receive_packet:
  slot:    预留给补丁的五字节机器码，存放 NOP5（关闭）或 JMP debug（开启）
  resume:  调用 process_packet，随后返回

  debug:   调用 dump_packet，随后跳到 resume
```

### 声明默认关闭的 key

`DEFINE_STATIC_KEY_FALSE(rx_debug);` 在文件作用域定义一个名为 `rx_debug` 的对象。把本地 Linux 的 `include/linux/jump_label.h` 中的初始化宏逐层展开，在启用 `CONFIG_JUMP_LABEL` 时，可以写成下面的等价形式。

```c
/* DEFINE_STATIC_KEY_FALSE(rx_debug); 展开后 */
struct static_key_false rx_debug = {
    .key = {
        .enabled = ATOMIC_INIT(0),  /* 当前启用计数为 0，初始关闭。 */
        .type = JUMP_TYPE_FALSE,    /* 值为 0，标记该 key 初始为 false。 */
    },
};
```

`struct static_key_false` 只有一个成员 `struct static_key key`，因此 `&rx_debug` 指向外层对象，`&rx_debug.key` 指向底层 key。它们在两条路径上各有用途。

- **编译分支时。** `static_branch_unlikely(&rx_debug)` 用外层类型选中 `arch_static_branch(&rx_debug.key, false)`。在下文展示的 x86 路径中，这会发出 NOP，并把底层 key 的地址写成站点记录里的相对偏移。外层类型表达初始状态，运行期更新后类型仍然相同。
- **启用分支时。** `static_branch_enable(&rx_debug)` 展开为 `static_key_enable(&rx_debug.key)`。初始化时，Linux 已把该 key 在 `__jump_table` 中的首条记录关联到 key 上。启用时，内核通过这个关联找到对应的 slot 并更新它们。

宏声明本身只生成 key 对象。每个可修改的 slot 和相应记录都由使用这个 key 的分支生成。

### 编译时同时生成 slot 和站点记录

把 `static_branch_unlikely(&rx_debug)` 内联到 `receive_packet` 后，可以用下面的 C 代码表示。这里取 Linux x86 直接发出五字节 NOP 的路径，展开了相关汇编宏。

```c
void receive_packet(struct packet *pkt)
{
    asm goto(
        "1: .byte 0x0f, 0x1f, 0x44, 0x00, 0x00\n\t"
        ".pushsection __jump_table, \"aw\"\n\t"
        ".balign 8\n\t"
        ".long 1b - .\n\t"             /* code: slot */
        ".long %l[debug] - .\n\t"      /* target: debug */
        ".quad %c[key] - .\n\t"       /* key: &rx_debug.key */
        ".popsection\n\t"
        : : [key] "i" (&rx_debug.key) : : debug);

resume:
    process_packet(pkt);
    return;

debug:
    dump_packet(pkt);
    goto resume;
}
```

`1b` 引用前面的汇编标签 `1:`，也就是 NOP 的起始地址。`%l[debug]` 引用 C 标签 `debug`。最后一个操作数列表里的 `debug` 告诉编译器，汇编可能从这里转入调试路径，所以编译器会保留这段代码，并让 `pkt` 在跳转目标处仍可使用。随后三条数据指令把 slot、目标和 key 的相对偏移写进 `__jump_table`。每个字段里的 `.` 是该字段自身的地址，内联产生的每份代码都能记录自己的 slot 和目标。

`: : [key] "i" (&rx_debug.key) : : debug` 中的四个冒号依次引出输出、输入、clobber 和可跳转标签列表。

- **输出为空。** 汇编没有通过寄存器或内存操作数返回 C 值。
- **输入是 `[key] "i" (&rx_debug.key)`。** `[key]` 给输入命名，`"i"` 要求立即数形式，允许汇编器或链接器解析的符号常量。这里传入静态 key 的地址，模板里的 `%c[key]` 将它打印为不带立即数前缀的汇编表达式。
- **clobber 为空。** 这个 slot 的 NOP 和替换后的 JMP 都保留寄存器和条件标志，也不读写数据内存，因此无需声明额外的破坏项。
- **可跳转标签是 `debug`。** GNU C 的 `asm goto` 让编译器考虑顺序出口和这个跳转出口。本例直接用 C 标签表达两条路径，源码层面已经省去了中间的布尔值。编译器仍可决定各代码块的布局，包括是否为某个出口增加跳转。 [GCC Extended Asm]

[#4122] 的 Rust 展开也向编译器声明两个出口。下面聚焦分支部分，站点记录由同一段 `asm!` 发出。

```rust
let enabled = 'branch: {
    unsafe {
        core::arch::asm!(
            "2: .byte 0x0f, 0x1f, 0x44, 0x00, 0x00", // 2: 标记 slot 的起点。预留的五字节默认是 NOP5，启用时原地换成等长的 JMP rel32。
            ".pushsection .code_patch_branches, \"a\", @progbits", // 保存当前段，切到装入内存的站点记录段。
            ".balign 4",                         // 将记录起点对齐到 4 字节，便于按三个 32 位字段读取。
            ".long 2b - .",                      // 记录 slot 的 32 位偏移。2b 指前面的 2:，. 是本字段地址。
            ".long {debug} - .",                 // 记录调试目标相对本字段的偏移，供补丁生成跳转。
            ".long {key} - .",                   // 记录 key 相对本字段的偏移，供更新时匹配同一 key 的站点。
            ".popsection",                       // 返回原代码段，让后续指令接在 NOP 后面。
            debug = label { break 'branch true }, // 向编译器声明跳转出口，命中时让 enabled 取 true。
            key = sym RX_DEBUG,                  // 将静态对象的链接符号填入 {key}，供汇编器生成偏移。
            options(nostack, preserves_flags),    // 告知编译器 NOP 和 JMP 都保留栈及 CPU 标志位。
        );
    }
    false // 默认执行 NOP 后顺序到达这里，跳过日志。
};

if enabled {
    dump_packet(pkt);
}
process_packet(pkt);
```

`.pushsection` 到 `.popsection` 是给汇编器的指令。`.pushsection` 保存当前代码段并切到 `.code_patch_branches`。`"a"` 表示该段运行时会分配内存，`@progbits` 表示段内容有实际字节存入目标文件。`.balign 4` 对齐记录起点，随后三条 `.long` 各写入 4 字节，形成一条 12 字节的站点记录。`.popsection` 恢复原代码段，后续机器指令因此紧接在五字节 NOP 后。CPU 顺序执行代码时会直接越过 NOP 进入下一条指令，站点记录则由补丁代码另行读取。

`.` 是汇编器在**当前段的当前位置**。此时已经切到 `.code_patch_branches`，所以它指向即将写入的字段起点。`.long` 先按这个位置计算表达式，再写入 4 字节，随后当前位置前进 4 字节。如果这条记录链接后从 `0x2000` 开始，三个 `.` 分别对应 `0x2000`、`0x2004` 和 `0x2008`。下面假设 slot、调试目标和 key 也已链接到表中的示例地址。

| 汇编语句 | 目标地址 | 该行的 `.` | 存入字段的有符号偏移 |
|---|---:|---:|---:|
| `.long 2b - .` | `0x1000` | `0x2000` | `0x1000 - 0x2000 = -0x1000` |
| `.long {debug} - .` | `0x1080` | `0x2004` | `0x1080 - 0x2004 = -0x0f84` |
| `.long {key} - .` | `0x3000` | `0x2008` | `0x3000 - 0x2008 = +0x0ff8` |

引用跨段符号时，汇编器会留下重定位信息，由链接器在确定各段的位置后填入最终偏移。内核读取时做逆运算，用**字段地址加上有符号偏移**恢复目标。例如，调试目标是 `0x2004 + (-0x0f84) = 0x1080`。若误用整条记录的起点 `0x2000`，结果就会差 4 字节。这里的偏移用于从记录里找回两个地址。生成 `JMP rel32` 时，才会用调试目标减去 slot 末尾的地址。

`label` 块使寄存器分配和 `Drop` 路径考虑跳转这条边。`sym RX_DEBUG` 引用该宏声明的静态 key，泛型单态化后的代码副本也能用相同的 key 标识。 [Rust 内联汇编]

顺序出口和标签出口分别给出常量 `false` 和 `true`。源码里的 `if enabled` 会在两条路径汇合后选择后续代码。跳转线程化等优化可以沿每条路径追踪已知的值，把顺序出口直接接到 `process_packet`，把标签出口接到 `dump_packet`，从而省掉运行时的布尔测试。**Rust 保证这两个出口的语义，但没有保证消除这次测试。** 即使某个构建保留了布尔值和条件跳转，补丁仍可改变执行走哪条路径。热路径是否只剩一个 slot，需要在目标工具链和构建配置下检查反汇编。 [Rust 内联汇编]

两种语言的接口都要求汇编遵守声明的控制流和寄存器、标志位等约束。汇编器按模板发出 slot 的五个字节，并用实际生成的标签计算记录里的偏移。这样，即使编译器重新安排周围的代码，补丁仍能找到正确的 slot 和目标。寄存器选择、代码块排列以及额外分支的消除由编译器决定。 [GCC Extended Asm] [Rust 内联汇编]

### 启用时查表并生成跳转指令

`static_branch_enable(&rx_debug)` 更新 key 后，jump label 代码会遍历该 key 对应的记录。下面把 `kernel/jump_label.c` 的遍历和 `arch/x86/kernel/jump_label.c` 的指令生成放在一起，只保留从 `NOP5` 启用的路径。假设 `first` 已指向内核镜像中该 key 的首条记录，`stop` 指向表尾，且条目已经过可更新性检查。

```c
/* 运行期示意，省略模块处理、短跳转和批次容量管理。 */
mutex_lock(&text_mutex);

for (entry = first; entry < stop && jump_entry_key(entry) == key; entry++) {
    void *slot = (void *)jump_entry_code(entry);
    void *debug = (void *)jump_entry_target(entry);

    BUG_ON(memcmp(slot, x86_nops[JMP32_INSN_SIZE], JMP32_INSN_SIZE));

    const void *jmp = text_gen_insn(JMP32_INSN_OPCODE, slot, debug);
    smp_text_poke_batch_add(slot, jmp, JMP32_INSN_SIZE, NULL);
}

smp_text_poke_batch_finish();
mutex_unlock(&text_mutex);
```

沿用上面的地址，假设排序后的 Linux `__jump_table` 中，这条记录从 `0x2000` 开始。前两个字段各占 4 字节，key 字段在这个 x86-64 示例里占 8 字节。

| 读取什么 | 用字段地址还原出的值 |
|---|---|
| `jump_entry_key(entry)` | 清除 key 字段低两位的标记后，用 `0x2008 + 0x0ff8 = 0x3000` 得到 `&rx_debug.key`。循环用它判断该表项是否仍属于当前 key。 |
| `jump_entry_code(entry)` | `0x2000 + (-0x1000) = 0x1000`，这是实际要改写的 slot。 |
| `jump_entry_target(entry)` | `0x2004 + (-0x0f84) = 0x1080`，这是跳转要到达的 `debug` 位置。 |

接下来，`memcmp` 逐字节比较 `0x1000` 处的五个字节与 `x86_nops[5]`。此例预期看到 `0f 1f 44 00 00`。其中 `0f 1f` 是多字节 NOP 的操作码，`44` 是 ModR/M 字节，它指定后面有一个 SIB 字节和一个 8 位位移，最后两个 `00` 分别填入这两个位置。这些字节组成**一条**五字节 NOP。虽然反汇编可能显示类似内存操作数的写法，这条 NOP 在执行时不会访问该地址。

`text_gen_insn` 根据恢复出来的两个地址生成新指令。x86 的 `JMP rel32` 用一个字节 `e9` 表示操作码，后跟四个字节的有符号位移。CPU 加位移时，从**紧接这条跳转的指令地址**算起。

```text
slot 起点                  0x1000
下一条指令地址             0x1000 + 5 = 0x1005
跳转目标                   0x1080
rel32 位移                 0x1080 - 0x1005 = 0x0000007b

旧指令                     0f 1f 44 00 00
新指令                     e9 7b 00 00 00
                              └─────────┘
                              rel32 的四个字节，低字节在前
```

因此，CPU 执行新指令时会算出 `0x1005 + 0x7b = 0x1080`。表项里的 `-0x0f84` 是从**目标字段**找回 `debug` 地址的偏移，写入指令里的 `+0x7b` 是从 **JMP 末尾**跳到 `debug` 的位移。另一个内联副本有自己的 slot 和目标地址，也会独立计算。两条指令都占五字节，紧随其后的 `resume` 仍在 `0x1005`。代码先把新字节交给 `smp_text_poke_batch_add()`，再由下面的批量提交阶段完成改写。

### 提交更新时协调其他 CPU

一颗 CPU 已经为 `rx_debug` 算好了跳转指令，准备替换 `0x1000` 处的 NOP。与此同时，另一颗 CPU 可能正在处理网络包，即将执行 `receive_packet()` 里的同一个 slot。

提交补丁前，更新路径需要防止两个写者同时操作补丁队列或改写内核代码。上面的示例用 `mutex_lock(&text_mutex)` 把检查旧指令、入队和提交串行化。Linux x86 在入队函数 `arch_jump_label_transform_queue()` 和提交函数 `arch_jump_label_transform_apply()` 内各自获取这把锁。处理网络包的 CPU 则直接从 slot 取指，整个过程不会经过这把锁。

假设提交时先把首字节从 `0f` 改成 `e9`。如果另一颗 CPU 恰好在这一刻取指，就可能把尚未更新的 `1f 44 00 00` 当成跳转位移，从 `0x1005` 跳到 `0x5424`。原本要跳的是 `0x1080`。要避免这个问题，Linux 需要让其他 CPU 在五个字节改写完之前绕过这条正在变化的指令。

Linux 先用单字节的 `INT3`（`cc`）占住指令入口，再同步各 CPU。同步完成后，到达这个位置的 CPU 会触发断点异常 `#BP`，写者便能在首字节仍为 `cc` 的期间改写后四个字节。异常处理函数需要知道这个断点对应哪条补丁，以及命中时应如何继续执行。因此写者必须**在写入 `cc` 前**让补丁记录对其他 CPU 可见。否则另一颗 CPU 可能先遇到断点，却还查不到对应记录。

下面是 `smp_text_poke_batch_finish()` 对这个五字节站点的简化时序。实际实现按同样的阶段处理整个批次。

```c
/* 单个 slot 的时序摘编。此时已持锁，断点处理所需的记录已发布。 */
const u8 int3 = INT3_INSN_OPCODE;
u8 *site = slot;
const u8 *new = jmp;

text_poke(site, &int3, 1);          /* cc 1f 44 00 00 */
smp_text_poke_sync_each_cpu();

text_poke(site + 1, new + 1, 4);   /* cc 7b 00 00 00 */
smp_text_poke_sync_each_cpu();

text_poke(site, new, 1);           /* e9 7b 00 00 00 */
smp_text_poke_sync_each_cpu();
```

如果处理网络包的 CPU 在改写期间碰到 `INT3`，异常处理函数就从补丁记录查到 `0x1080`，把它设为异常返回后的指令地址。这样，CPU 能继续执行调试路径。最后一轮同步完成后，后续到达 slot 的 CPU 可以直接执行完整的 JMP。写入所需的权限由 `text_poke` 提供，它通过临时可写映射访问代码页，原执行映射保持只读。

Asterinas 提议在改写前用 IPI 让其他 CPU 暂停执行原来的代码，等整批指令改完再恢复。这个过程如何保护五字节 slot，以及它与 Linux 断点方案的取舍，见 [x86_64 运行期写入与同步]。

对 Asterinas 的 safe Rust 调用者，配置侧与 Linux 的 `static_branch_enable` 对应的是构造并提交补丁。下面使用 [#4122] 的候选接口。

```rust
ostd::define_static_branch! {
    static RX_DEBUG = false;
}

fn enable_rx_debug() -> Result<usize, ostd::code_patch::PatchError> {
    let patch = RX_DEBUG.set_enabled_patch();
    ostd::code_patch::apply_patches(patch)
}
```

`set_enabled_patch()` 根据已绑定的 slot 构造更新，`apply_patches()` 才实际修改指令。slot 地址、跳转位移和批量同步都由 OSTD 处理。

## Asterinas 提案如何构造补丁

key 是更新单位，slot 是链接后实际占据的指令位置。分支 key 可以关联零到多个 slot，内联或单态化后的每份代码副本可产生独立 slot。static call key 则只关联一个 trampoline slot，更新成本随 key 数量增长，与该 key 的调用点数量无关。

| 链接器段 | 记录的内容 | 应用方式 |
|---|---|---|
| `.code_patch_branches` | 每站点 12 B，记录 slot、跳转目标和带布局标记的 key 偏移 | 使用 key 地址查询索引，更新关联的所有 5 字节 `NOP5` / `JMP rel32`。 |
| `.code_patch_calls` | 每 key 8 B，记录 trampoline 和 key 的偏移 | 更新共享 trampoline 的 5 字节 `JMP rel32`。目标须符合固定签名，并能生成无需捕获运行时状态的 shim。 |
| `.code_patch_sequences`、`.code_patch_replacements` | 每站点 16 B 的启动期描述符，以及独立存放的替代字节 | BSP 在 AP 启动前写入 1–255 字节的 slot，短替代序列用 NOP 补齐。 |

记录里的偏移相对于字段本身。key 使用非零大小的静态对象地址作为标识，分支 key 的对齐保证偏移的低位可用于编码 `likely` / `unlikely`。初始化布尔值决定启动时的逻辑状态，布局 hint 决定哪个状态走 NOP 顺序路径。Rust 的 `asm!` label 为编译器保留两个可达出口，发行构建再依靠跳转线程优化消掉中间的布尔测试。因此应分别验证四种初始化值与 hint 的组合，以及优化后的实际指令布局。

内核使用方通过 key 或 `StaticBranchHandle` 构造不透明的 `CodePatch`，并把单个或一批补丁交给 `apply_patches`。提案规定合并相同更新、拒绝冲突、跳过未变化的 slot，并返回实际修改的 slot 数。OSTD 负责检查地址、长度、`rel32` 范围以及应用阶段。启动期序列还有一项独立约束：替换前后的寄存器、标志位和内存效果必须符合共同的汇编契约，复制替代字节时也须明确哪些位置相关指令受支持。Linux alternatives 已对部分相对指令做 fixup，提案需要明确自己的支持范围。

提案把地址及位移校验放在补丁构造阶段，但展示的构造方法直接返回 `CodePatch`，公开的 `PatchError` 又包含地址、位移和 slot 类型错误。实现需要明确哪些条件由构建或链接时保证，哪些在运行时返回。运行期入口还须保证 boot-only payload 无法提交，活跃指令的检查和无变化判定应在写者锁下基于当前字节进行。

## x86_64 运行期写入与同步

### 让其他 CPU 先离开待修改的位置

回到 `receive_packet()` 的例子。CPU 0 已经准备好把五字节 NOP 换成 JMP，但 CPU 1 随时可能执行到这个位置。Linux 用 `INT3` 接住恰好在改写期间到达的 CPU。Asterinas 的 [#4122] 则从另一个时机入手：CPU 0 先让其他在线 CPU 暂时离开原来的执行路径，确认它们都进入一段约定好的等待代码，再动手改写。

IPI（处理器间中断）是一个 CPU 通知另一个 CPU 执行中断处理函数的方式。这里说的「停车」，就是让收到 IPI 的 CPU 在那个处理函数里等候放行。一次更新可分成三个步骤。

1. **等其他 CPU 到齐。** CPU 0 在普通任务上下文获得写者锁，再给其他在线 CPU 发送停车 IPI。每颗远端 CPU 进入处理函数后，先报告自己已到达，再等待放行。CPU 0 在等待期间保持本地普通中断开启，以便处理别的 CPU 可能正在等待的请求。写者需要等到本轮所有目标 CPU 都报告到达，才能开始写入。
2. **在等待窗口内完成写入。** CPU 0 暂时屏蔽自己的普通中断，把整批已验证的 slot 改完。远端 CPU 仍在等待函数内，因而不会从原来的收包路径取到改了一半的指令。x86 的普通中断在指令边界交付。只要每个 slot 是一条完整指令、控制流也只从首字节进入，恢复时就不会从五字节 slot 的中间开始执行。
3. **同步取指，再恢复执行。** 写入字节后，CPU 还需要保证后续执行看到新指令。提案用 `CPUID` 序列化指令流。CPU 0 在完成本地同步后发出放行信号，远端 CPU 在从中断处理函数返回前也完成自己的取指同步。写者确认本轮远端同步完成后，再允许下一批更新。

### 为什么首版选择停车

对偶尔启用一次调试日志的场景，一轮停车可以覆盖整批站点。OSTD 只需在确认其他 CPU 已离开原路径后写入，无需让断点处理程序维护补丁查找表并模拟 NOP 或 JMP。这是 [#4122] 首版选择停车的理由。

相应的代价是，远端 CPU 即使正在做与收包无关的工作，也要等到这批写入结束。开始改写前，写者还要等最慢响应的 CPU。在虚拟机里，如果一个目标 vCPU 暂时没有被宿主机调度，这个等待可能更久。Linux 的 `INT3` 做法需要分阶段同步，命中正在修改的 slot 时还有异常处理开销，但其余代码能在同步间隙继续运行。提案因此把断点方案留作后续选项，例如用于补丁切换更频繁的场景。 [#4122]

### 哪些路径仍可能进入待修改代码

假设 CPU 1 已经响应停车 IPI，在中断处理函数里等候。CPU 0 收到确认后开始改写指令。就在写到一半时，CPU 1 收到 **NMI（不可屏蔽中断）**。即使普通中断已经关闭，NMI 仍能打断等待循环，让 CPU 1 进入另一层中断处理。如果处理器报告某些硬件错误，也可能在此时进入 **`#MC`（机器检查异常）**。两种情况都会让 CPU 暂时离开原本约定的等待路径。

接下来要看新进入的处理函数会调用哪些代码。例如，一处 Dynamic Debug 分支藏在共享日志函数里，入口可能是这样的：

```text
停车 IPI 的等待循环
  └─ 发生 #MC，进入机器检查处理函数
       └─ 报告硬件错误
            └─ 调用共享日志函数
                 └─ 执行日志开关所在的 slot
```

假设 CPU 0 正在把这个 slot 从 `0f 1f 44 00 00`（NOP）改成 `e9 7b 00 00 00`（JMP）。如果 CPU 1 此时取到首字节已更新、后四字节仍旧的 `e9 1f 44 00 00`，就可能把旧字节当成跳转位移，跳到错误的地址。CPU 1 在这里只是执行日志代码，未调用任何补丁接口。正在写补丁的 CPU 0 也可能被 NMI 或 `#MC` 打断，沿处理路径执行到自己尚未改完的 slot。

**检查可达性，就是从改写期间仍可能运行的入口出发，沿直接调用和间接回调找出可能执行的 slot。** 除了 NMI 和 `#MC` 入口，还要看它们能否经过 panic 或共享日志函数到达某个站点。IPI 分发、停车等待和补丁写入代码本身也在改写窗口内运行，因此同样需要检查。仅检查异常处理函数里有没有直接写日志宏，会漏掉上面经过共享函数的路径。

[#4122] 的首版停车方案把这些路径可达的 slot 排除在运行期改写之外。对于无法排除异常路径可达性的 Dynamic Debug 站点，可以保留原子布尔开关。更新时只改开关的值，处理函数执行的仍是普通的读取和分支。与此同时，`apply_patches()` 只由普通任务上下文调用，避免异常处理函数重入补丁流程。启动期替换也要检查本地中断和异常路径，因为其他 CPU 尚未启动时，本地处理函数仍可能执行到待替换的代码。

### 现有 OSTD 还需要补上什么

现有 IPI 分发可以把回调交给远端 CPU，但停车回调可能一直等到写者放行。对照 Asterinas `main`（`141dcb212`），`ostd/src/smp.rs` 仍在持有队列锁时运行回调，且回调前会调用 `debug!`。如果停车时一直持有队列锁，其他需要访问该队列的请求可能被卡住。提案的 P2 因此要在执行停车回调前释放队列锁，并检查 IPI 分发经过的日志路径。`PendingIpis::wait()` 现有的等待条件是目标 CPU 的队列不再有待处理 IPI，可能涵盖无关请求。补丁提交还需要明确本轮涉及哪些在线 CPU、怎么确认它们已完成取指同步，以及等待过程中哪些资源必须保持可用。

最后，取指同步解决的是 **CPU 什么时候可以执行这段代码**，写权限解决的是 **写者通过什么映射修改代码所在的页**。本地 `main` 的 `ostd/src/mm/kspace/mod.rs` 仍为 x86 内核镜像建立可读、可写、可执行的映射（RWX），提案首版依赖这一现状。若后续将代码映射收紧为只读可执行（RX），补丁后端还需要像 Linux 一样通过临时可写映射修改同一物理页。撤销临时映射后，还要更新 CPU 缓存的地址转换信息（TLB）。

## Dynamic Debug 接入条件

Dynamic Debug 只需要静态分支。每个源码日志站点拥有自己的 key，目录保存文件、行号、模块等筛选信息以及用于构造补丁的 `StaticBranchHandle`。一个日志站点可关联多个机器码 slot，所以控制命令的命中站点数与 `apply_patches` 返回的实际修改 slot 数可以不同。静态分支仍应放在日志参数构造之前，关闭时跳过格式化和参数求值。

- **批量应用。** 一条配置命令根据筛选结果和全局级别计算各站点的有效状态，构造变更后调用一次 `apply_patches`。配置侧需要串行提交，并以明确的补丁成功或失败语义更新目录状态。已经通过 gate 的日志仍可能在命令返回后输出。
- **跨架构语义。** 提案对尚无原生后端的架构使用 `AtomicBool` 分支和 `AtomicPtr` 调用目标，复用公开 API 和冲突检查。逐个更新的原子对象可被并发读取者观察到新旧混合状态。因此一次提交多项补丁可作为批量接口，跨站点同时可见和回调退出同步需要各自的保证。
- **接入顺序。** 按 [Dynamic Debug Roadmap]，先用原子 gate 交付目录、选择器与控制接口，再在 P1–P3 完成后接入 x86_64 原生分支。P1 验证链接器段、slot 和 BSP 写入，P2 验证 SMP 同步、异常可达性和指令写入，P3 验证安全 API、跨架构回退及使用方语义。接入时比较关闭热路径、代码与目录体积、批量更新延迟，并通过反汇编核实优化后的分支布局。

## 源码阅读入口

- Asterinas `main` 的 `ostd/src/smp.rs` 和 `ostd/src/mm/kspace/mod.rs` 分别展示现有 IPI 分发与内核映射。[#4122] 描述拟增加的机制及分步实现计划。
- 本地 Linux `7.3-rc5` 源码可从 `arch/x86/kernel/alternative.c` 的 `apply_alternatives()` 和 `smp_text_poke_batch_finish()` 继续阅读。x86 使用方入口在同目录的 `jump_label.c`、`static_call.c` 和 `ftrace.c`。

[#4122]: https://github.com/asterinas/asterinas/issues/4122
[Linux Runtime Patching]: linux-runtime-patching.md
[Dynamic Debug Roadmap]: ../roadmap.md
[Linux Static Keys]: https://docs.kernel.org/staging/static-keys.html
[Rust 内联汇编]: https://doc.rust-lang.org/reference/inline-assembly.html
[GCC Extended Asm]: https://gcc.gnu.org/onlinedocs/gcc/Extended-Asm.html
[x86_64 运行期写入与同步]: #x86_64-运行期写入与同步

[proposal]: ../design-proposal.md
[implementation]: ../implementation.md
