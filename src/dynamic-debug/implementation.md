# Asterinas Dynamic Debug 实现与验证

本文记录 [设计提案][proposal] 在 Asterinas [`442cc8b39`][flags] 上的原型。性能数据沿用此前构建，本轮只复测功能。文末的切换实验测量控制命令的延迟。后文保留此前的 ELF 地址、关闭路径吞吐和系统调用对照，便于区分不同版本的实验。

## 注册范围与日志路径

在 `sys_fchdir` 里，`debug!("raw_fd = {}", raw_fd)` 紧挨着系统调用的入口。关闭这条日志时，普通的 Dynamic Debug 路径仍要调用 `LogSite::flags()` 读取原子的 `PRINT` 标志。[#4122] 所讨论的 jump label，可以让这次判断在关闭时变成一条 NOP。启用日志的代价则移到修改配置时，由内核把 NOP 改写成一条跳转。

这次实验从 `aster_core::syscall::chdir` 开始。模块里只有两个 Debug 调用点，`sys_chdir` 记录路径，`sys_fchdir` 记录文件描述符。它们直接位于 syscall handler 中，因此可以围绕任务上下文审查改码期间的可达性。`ostd/src/log/mod.rs` 的 `__native_debug_site()` 用模块名限定范围。共享文件系统辅助函数、其他模块和非 x86_64 架构继续走原子标志路径。把范围扩展到共享代码之前，需要重新沿 NMI、机器检查、panic 和 IPI 回调等调用路径审查站点能否在改码期间执行。相关背景见 [设计提案][proposal]、[Asterinas runtime patching](appendix/asterinas-runtime-patching.md) 和 [Linux runtime patching](appendix/linux-runtime-patching.md)。

入口选在 `debug!` 本身。`debug!("raw_fd = {}", raw_fd)` 展开时会定义 `__SITE`，把模块、文件、行号和原子标志放进 `.log_sites`。例如 `info!("ready")` 通过通用 `log!` 检查全局级别，直接调用 `log!(Level::Debug, "...")` 也是如此。两条路径都在通过各自的过滤后构造格式化参数，再交给同一个 logger。procfs 直接遍历 `debug!` 注册的目录。

### 开启或关闭所有站点

```sh
echo "+p" > /proc/dynamic_debug/control
echo "-p" > /proc/dynamic_debug/control
```

两条命令直接操作所有已登记的 `debug!` 站点，不改变全局日志级别。第二条命令会关闭原先单独开启的站点。处于 Off 时，尝试开启已登记站点返回 `EPERM`。

无选择器命令直接调用 OSTD 的 `update_all_flags()`，省去为整张目录收集站点引用的临时数组。它与全局 Off 共用更新逻辑，在配置锁内一次提交所有需要修改的静态分支，再更新目录。带选择器的命令仍走 `update_flags()`。

### 从控制文件选中一条日志

普通内核的 `chdir.rs` 在第 15 行记录路径，在第 30 行记录文件描述符。先从目录确认位置，再提交组合条件。下面的命令假定两个站点原先都关闭。

```sh
control=/proc/dynamic_debug/control
grep -F 'chdir.rs:' "$control"
echo 'file chdir.rs line 30 +p' > "$control"
grep -F 'chdir.rs:' "$control"
echo 'line 30 file chdir.rs -p' > "$control"
```

`module`、`file`、`line` 各最多出现一次，取交集，省略全部条件时选中所有站点。每条命令以一个动作结尾，用 `+`、`-` 或 `=` 添加、删除或替换标志。未知字母返回 `EINVAL`。一次写入最多 4095 字节，多条命令以换行或分号分隔。出错后继续处理，最后返回最后一次错误。写入需要文件权限和初始用户命名空间的 `SYS_ADMIN`。

编译期上限排除 Debug 时，宏生成长度为零的站点数组，既不占目录空间也不生成改码槽。否则数组包含一个描述符。启动时 OSTD 用同一个布尔值初始化原生分支和目录。之后 `set_max_level()` 在非 Off 级别之间切换时保留选择。Off 关闭全部站点，命中站点的开启命令返回 `EPERM`。离开 Off 后须重新开启。

### 验证实际打印内容

`debug!` 只在定义站点时采集模块、文件和行号。`LogSite::file()` 利用 OSDK 传入的 `OSDK_SOURCE_ROOT` 去掉项目根路径，外部绝对路径只保留文件名。目录、选择器和 `Record` 共用站点信息，无需改动调试符号。默认仅打印消息，原有 logger 继续输出时间戳和级别。

在 x86_64 双 vCPU 的 release 内核上，纯原子版 `32eeb163a` 和静态分支版 `442cc8b39` 都运行了 `test/initramfs/src/regression/fs/procfs/dynamic_debug.c`。10 组共 63 项断言覆盖目录、标志组合、全量切换和错误处理。另在宿主执行 `python3 test/check_dynamic_debug.py <串口日志文件>`，按文件描述符逐条核对以下输出，避免只验证控制文件。两版均通过，双核并发切换探针都输出了 `SMP_JUMP_STRESS_PASS`。

| 文件描述符 | 预期效果 |
|---|---|
| 98101 | `=p` 只打印 `raw_fd = 98101` |
| 98102 | 增加模块前缀 `aster_core::syscall::chdir:` |
| 98103 | 模块后追加 `sys_fchdir:kernel/core/src/syscall/chdir.rs:30:` |
| 98104 | 清除模块和打印位后没有日志 |
| 98105 | 重新开启后打印 `sys_fchdir:kernel/core/src/syscall/chdir.rs:30: raw_fd = 98105` |
| 98106 | `=ptd` 输出线程 ID 和 1 到 12 个栈帧地址 |
| 98107 | `=p` 清除所有附加字段 |

`f` 通过 Rust 类型名推断函数名。`t` 在中断和无用户线程时分别显示 `<intr>` 和 `<kernel>`。`d` 只在开中断的任务上下文中回溯，其他情况下显示 `[stack unavailable]`。本轮串口检查覆盖用户线程路径。

## 原子 gate 与 x86_64 静态分支

原子后端在每次经过站点时读取 `AtomicU8`，检查 `PRINT` 位。配置更新只需写入站点标志。静态分支关闭时跳过原子读取，开启后读取一次标志，同时检查打印位和选择输出字段。仅调整格式不需要改写指令。宏可以用汇编预留空间，但编译器还得知道跳过去之后应该执行哪条 Rust 路径。`ostd/src/log/macros.rs` 中的关键部分是下面这段。外层会在 `enabled` 为真时构造并写入日志记录。

```rust
'branch: {
    unsafe {
        ::core::arch::asm!(
            "2: .byte 0x0f, 0x1f, 0x44, 0, 0",
            ".pushsection .code_patch_branches, \"a\", @progbits",
            ".balign 4",
            ".long 2b - .",
            ".long {on} - .",
            ".long {key} - .",
            ".popsection",
            on = label { break 'branch true },
            key = sym __SITE,
            options(nostack, preserves_flags),
        );
    }
    false
}
```

NOP 顺序落下去时，块求值为 `false`。汇编一旦跳到 `on`，则从同一个块返回 `true`。两条路径都通过 Rust 的 `label` 操作数向编译器声明。三个 `.long` 给链接器留下定位线索，每个字段存的是目标地址减去**该字段自身**的地址。`2b` 指回 NOP 槽，`on` 指向日志启用路径，`key` 则指向这个调用点自己的 `LogSite`。x86_64 链接脚本保留这张表，并导出表和内核正文的边界供运行期代码使用。

## OSDK 最终 ELF 检查

宏里的三个符号经过链接后变成了什么？以下片段取自 2026-12-11 在 `kernel-dev` 中用当时的实现链接的 x86_64 release ELF。产物位于 `target/x86_64-unknown-none/release/asterinas-osdk-bin`，构建时内置检查输出了 `x86 jump-label check: 2 entries verified`。段表只摘录相关三行，十六进制转储保留整张表。

```text
$ readelf -SW "$elf"
  [ 7] .text             PROGBITS        ffffffff8804b000 00c000 465887 00  AX  0   0 16
  [12] .code_patch_branches PROGBITS        ffffffff884b11c4 4721c4 000018 00   A  0   0  4
  [17] .log_sites        PROGBITS        ffffffff885e4000 5a5000 002bc0 00 WAo  0   0  8

$ readelf -x .code_patch_branches "$elf"

Hex dump of section '.code_patch_branches':
  0xffffffff884b11c4 11bae2ff 96bde2ff 5c421300 38c0e2ff ........\B..8...
  0xffffffff884b11d4 a5c2e2ff 78421300                   ....xB..
```

这里的两个段回答的是不同的问题。`.log_sites` 有 `0x2bc0` 字节。用 `nm -S` 按地址筛选这个段，能数到 280 个大小为 `0x28` 的 `__SITE` 符号，正好覆盖整个段。其中大部分站点仍在调用时读原子标志。`.code_patch_branches` 只为允许改写指令的两个站点提供记录，所以 OSDK 报告的是 2 条，而 procfs 枚举的是整个 Debug 目录。

表长 `0x18`，也就是两条各 12 字节的记录。拿第一条来算，开头的 `11 ba e2 ff` 按小端有符号整数读取为 `-1918447`。从字段地址 `0xffffffff884b11c4` 加上这个位移，就找到槽位 `0xffffffff882dcbd5`。后两个字段各自从比前一字段多四字节的地址起算。

| 字段 | 第一条记录中的字节 | 解出的虚拟地址 |
| --- | --- | --- |
| slot | `11 ba e2 ff` | `0xffffffff882dcbd5` |
| target | `96 bd e2 ff` | `0xffffffff882dcf5e` |
| key | `5c 42 13 00` | `0xffffffff885e5428` |

这正是 `osdk/src/commands/build/jump_labels.rs` 在遍历 12 字节记录时做的运算。

```rust
let [slot, target, key] = std::array::from_fn(|field| {
    let offset = field * size_of::<i32>();
    table.address()
        .checked_add((index * RECORD_SIZE + offset) as u64)?
        .checked_add_signed(read_rel32(&record[offset..]) as i64)
});
```

前两个地址落在段表的 `.text` 范围内，key 则在 `.log_sites` 起点之后 `0x1428` 字节。第二条记录同样可以算出槽位 `0xffffffff882dd208`，反汇编把它标为 `sys_chdir+0x158`。`nm -S` 显示第一条的 key 正好落在 `sys_fchdir` 的 `__SITE` 符号起点。第一条槽位对应 `sys_fchdir+0x15`，它周围的实际指令更能说明检查为什么要做到字节和指令两层。

```text
ffffffff882dcbd5:  0f 1f 44 00 00        nopl   0x0(%rax,%rax,1)
ffffffff882dcbda:  4c 8b 62 08           mov    0x8(%rdx),%r12
ffffffff882dcbde:  49 83 7c 24 30 00     cmpq   $0x0,0x30(%r12)
ffffffff882dcbe4:  0f 85 b1 04 00 00     jne    ffffffff882dd09b
…
ffffffff882dcf5e:  48 89 d3              mov    %rdx,%rbx
ffffffff882dcf61:  49 89 fe              mov    %rdi,%r14
```

读到 `0f 1f 44 00 00` 时，可以对照宏确认槽位的五个字节。仅从一个可疑地址起读，恰好读到相同字节也可能是另一条指令的立即数。因此 OSDK 用 `object` 取出 ELF 的段数据，再用 `iced-x86` 从 `.text` 开头逐条解码，核对解码出的指令地址等于 slot、长度为五且指令有效。原先由 Python 和 host `objdump` 完成的构建检查已迁入 OSDK。这里的反汇编只用来展示产物。

这段反汇编还解释了早期检查为什么会误报。槽位后确实有 `cmpq` 和 `jne`，但 `jne` 跳到 `0xffffffff882dd09b`，表里声明的日志启用出口却是 `0xffffffff882dcf5e`。`sys_fchdir` 在日志之后还要按描述符查找文件并处理失败路径。看到附近有条件跳转，无法据此判断编译器是否保留了日志 gate。现有检查聚焦于表结构、段范围和槽位指令。若要证明更广的控制流性质，还需要跟踪分支依赖和值的来源。

检查在 x86_64 **内核**使用 Cargo `release` profile 时执行，位置在链接完成之后、判断能否复用 bundle 之前。`--release` 和 `--profile release` 走同一个入口。没有记录的 ELF 可以通过。已有的 debug 和 release ELF 曾用于直接验证 Rust 检查例程，两者各通过两条记录。合成 ELF 也验证了合法 NOP、合法 JMP 和无站点，以及两种失败输入，即 JMP 目的地址与表不符、槽位字节嵌在其他指令里。debug ELF 的这次直接验证与当前构建入口只在 release 触发是两回事。

## 运行期改码与多核同步

现在可以拿同一条 `sys_fchdir` 记录来推导启用后的字节。x86 的 `JMP rel32` 以指令末尾为起点，所以位移是 `0xffffffff882dcf5e - (0xffffffff882dcbd5 + 5) = 0x384`。`ostd/src/static_key.rs` 的 `Patch::prepare` 把位移写成小端，得到 `e9 84 03 00 00`。这是按 ELF 地址和源码计算出的预期改码结果，上面的磁盘 ELF 仍显示初始 NOP。若输入 ELF 的槽位已经是 JMP，OSDK 会倒过来按这个算法解析目标并与表项比对。

表里还有第三个字段。用户通过 procfs 修改 Debug 站点时，`update_flags()` 在 `LOG_CONFIG_LOCK` 下用 key 地址匹配选中的 `LogSite`，只为打印位发生变化的原生站点准备补丁。这样一次设置可以和普通站点沿用相同的配置接口，只有表中匹配的原生站点需要准备机器码。运行期的 `Patch::prepare()` 检查槽和目标在正文范围内，并核对旧字节为 NOP 或这条记录对应的 JMP；旧字节已经符合设置时可以跳过写入。

五字节写入期间，其他 CPU 也可能正在执行系统调用。任务上下文里的 `update()` 先准备补丁，再通过 IPI 让其他 CPU 进入 `park()`。从源码中的计数和释放顺序可以看出两个等待各有什么用。`park()` 先增加 `PARKED`，再等待 `RELEASE`。发起 CPU 等到计数达到远端 CPU 数量，屏蔽本地 IRQ，完成写入并执行 CPUID，然后发布 `RELEASE`。远端观察到释放后也执行 CPUID，最后减少 `PARKED`。发起方等计数回到零才返回。启动阶段另有 `init_on_bsp()`，这时 AP 尚未启动，系统调用也尚未开放，因此可以直接修改槽位。

`park()` 的等待也改变了 IPI 队列锁的持有范围。旧的 `while let` 在循环外拿锁，远端停在回调里时，其他发送方也无法向该 CPU 入队。现在 `do_inter_processor_call()` 每轮持锁取出一项，然后在锁外执行回调。判空时仍在锁内清除 `HAS_PENDING_IPIS`，因为发送端用同一把锁入队并置位。如果在判空和清除之间先放锁，就可能把发送端为新请求设置的 `true` 覆盖掉。

## 构建与运行验证

### Release ELF 构建

上面的样本通过以下构建流程获得。先在 `kernel-dev` 中构建本地 OSDK，再用它链接 release 内核并运行内置检查。若要离线重读已经生成的文件，`readelf -SW "$elf"`、`readelf -x .code_patch_branches "$elf"` 和 `objdump -d "$elf"` 分别对应上面的段表、表字节和反汇编。

```sh
docker exec kernel-dev bash -lc '
  cd /asterinas/osdk
  OSDK_LOCAL_DEV=1 cargo build --release --offline

  cd /asterinas/kernel
  PATH=/asterinas/osdk/target/release:$PATH \
    cargo osdk build --release --target-arch x86_64
'
```

### 全量命令的定向验证

[`daf30b923`][all-sites] 在 x86_64 release 双 vCPU 内核通过 8 组共 39 项断言。新增用例依次写入带换行的 `-p`、`+p`、`-p`，每次读完整张目录，检查所有行依次为 `=_`、`=p`、`=_`，且站点数量相等并非零。该构建有 280 个站点，其中 2 个使用静态分支。另用 shell 执行上面的两条命令，开启后调用 `fchdir(98763)` 打印了参数，关闭后调用 `fchdir(98764)` 没有打印。

### 组合选择器版本的定向验证

在 [`3f04acf62`][revision] 中，使用 `kernel-dev` 的 x86_64 release 构建验证了以下行为。

- **编译期裁剪。** 临时将 `STATIC_MAX_LEVEL` 设为 Info，OSDK 报告 `no sites`。ELF 中 `.log_sites` 和 `.code_patch_branches` 的起止符号分别重合。恢复 Debug 上限并撤除实验补丁后，OSDK 验证了两个改码槽。
- **控制接口。** 普通双 vCPU 内核通过 7 组 procfs 回归，共 33 项断言。执行 `file chdir.rs line 30 +p` 后第 15 行保持关闭，第 30 行打印 `raw_fd = 98761`。随后用 `line 30 file chdir.rs -p` 关闭，第二次调用没有打印 `raw_fd = 98762`。
- **全局级别。** 开发期间的临时探针验证了 Info → Debug → Info 保留手动选择，Off 清空选择并拒绝开启，返回 Info 后仍关闭。关闭时参数计数器保持不变。在最终的 `AtomicU8` 版本中，探针只打印了预期的三条记录，最后输出 `DD_LEVEL_OK`。普通内核已撤除探针。

### 此前的双核 QEMU 回归

以下是此前在 `kernel-dev` 中用 QEMU/KVM 两个 vCPU 得到的实验记录。这里保留旧版断言数和输出标记。

| 实验 | 记录到的现象 | 对应的实现路径 |
| --- | --- | --- |
| 定向 Dynamic Debug C 回归 | 23 项断言通过，覆盖目录、偏移读取、状态切换、非法命令和非特权写入 | procfs 配置接口和站点状态 |
| 在运行中切换日志 | `+p` 后调用 `chdir("/tmp")`，出现 `path = "/tmp"`；`-p` 后调用 `chdir("/")`，同一 Debug 站点没有输出，最后打印 `JUMP_TEST_PASS` | 已启动内核中的日志启用和恢复路径 |
| 双核并发改码 | 一颗 vCPU 持续执行 `fchdir(-1)`，另一颗执行 64 次启用和 64 次禁用，每次等待远端调用继续运行。记录为 `SMP_JUMP_STRESS_PASS`、`STRESS_STATUS=0` | 系统调用与 IPI 停驻、恢复交错执行 |
| 开机启用后再关闭 | `loglevel=debug` 启动后，目录里两条原生站点都显示 `=p`，随后可以通过 procfs 关闭，记录为 `BOOT_KEY_PASS` | BSP 初始化和后续运行期切换的衔接 |

当时的 QEMU 回归通过 `cargo osdk run --boot-method=grub-rescue-iso --grub-boot-protocol=multiboot2 --qemu-args="-accel kvm -smp 2"` 运行，另传入了带测试入口的 `/tmp/check-jump.cpio.gz`、`--init-args=/check_jump.sh` 和内核参数 `loglevel=error`、`console=hvc0`。这个 initramfs 是实验时制作的临时文件，包含定向回归和日志切换断言。

## 关闭路径的微基准

### 后端实现与测试场景

[微基准源码](implementation/disabled-gate-bench.rs) 从实际实现抽出关闭路径，用 `#[cfg]` 在同一份源码中切换后端。两种后端共享循环、站点位置、冷路径 `emit()` 和计时逻辑。默认构建读取各站点自己的原子字节，加上 `--cfg static_branch` 则为每个站点生成一个五字节 NOP。下面是两个 `gate!` 展开后的核心代码，省略了宏参数和安全说明。

```rust
// 原子后端
if flags[site].load(Ordering::Relaxed) & 1 != 0 {
    emit(site);
}

// 静态分支后端
let enabled = 'branch: {
    unsafe {
        std::arch::asm!(
            ".byte 0x0f, 0x1f, 0x44, 0, 0",
            "/* {on} */",
            on = label { break 'branch true },
            options(nostack, preserves_flags),
        );
    }
    false
};
if enabled {
    emit(site);
}
```

汇编模板中的注释引用了 `on` 操作数，让编译器知道存在启用出口。基准只执行关闭路径，所以生成的槽位始终保持 NOP。内核版本用 `.long {on} - .` 把同一个出口记到改码表，启用时再写入 JMP。原子测试在进入循环前用 `black_box(&FLAGS)` 传入标志数组，保证编译器实际生成读取。两种后端在测试期间都保持关闭。

- **单站点紧循环**（`one`）。每轮经过同一个关闭站点，共 2.5 亿轮。这个场景包含每次经过站点时的循环回边成本。
- **连续 32 个站点**（`many`）。每轮依次经过 32 个独立的关闭站点，源码在循环体内逐个展开，共 4000 万轮、12.8 亿次站点经过。这个场景摊薄循环开销，观察密集关闭站点的吞吐。

### 环境与结果

在 AMD Ryzen 7 7800X3D 宿主机上运行，进程绑到逻辑 CPU 4，使用 `rustc 1.102.0-nightly (5f4effd57 2026-11-13)` 和 `-O`。每个进程先执行相当于正式轮数 10% 的预热，再用 `Instant` 计时。每个场景跑 21 对样本，相邻两轮交替采用「原子、静态分支」和「静态分支、原子」的顺序。每站点用时按总耗时除以经过的站点次数计算，保留了循环开销。

| 场景 | 原子后端中位数（最小–最大），ns/站点 | 静态分支中位数（最小–最大），ns/站点 | 每对样本的静态分支 / 原子比值中位数 |
| --- | ---: | ---: | ---: |
| 单站点 | 0.19875（0.19864–0.22947） | 0.19873（0.19861–0.22886） | 1.000 |
| 连续 32 站点 | 0.10244（0.10240–0.10253） | 0.01996（0.01967–0.02050） | 0.195 |

### 反汇编与结果分析

原子后端的单站点循环实际执行下面这段。低位测试之后的第一个 `jne` 是站点 gate，第二个 `jne` 是循环回边。静态分支同一位置只有 NOP，随后仍有循环的 `dec` 和 `jne`。

```text
# 原子后端
16c00:  0f b6 08        movzbl (%rax),%ecx
16c03:  f6 c1 01        test   $0x1,%cl
16c06:  75 07           jne    16c0f
16c08:  48 ff cf        dec    %rdi
16c0b:  75 f3           jne    16c00

# 静态分支
16be0:  0f 1f 44 00 00  nopl   0x0(%rax,%rax,1)
16be5:  48 ff cf        dec    %rdi
16be8:  75 f6           jne    16be0
```

单站点的两条路径测得约 0.199 ns/站点。标志重复从热缓存读取，站点条件始终为假，处理器可以预测该分支。两条路径又都在每次经过站点后执行循环回边。在这样的短循环里，原子路径多出来的加载、测试和分支没有带来可分辨的总耗时差异。这个解释来自反汇编和测试布局，本次没有采集硬件计数器来判定具体瓶颈。

连续 32 站点时，一次循环回边覆盖 32 个 gate。原子路径重复执行 32 组加载、位测试和条件分支，静态分支的循环体则连续排列 32 条 NOP。移除这些加载和站点条件分支后，测得每站点用时约为原子后端的 19.5%。这里的数值是紧密排列的站点在重复执行中的平均吞吐。一段真实内核路径里的站点通常与其他工作交错，例如 `chdir` 还包含用户路径读取、路径解析和状态修改。实验也没有计入启用后的格式化输出、运行期改码开销或并发配置更新。

### 复现命令

在本文同级的 `implementation/` 目录运行以下命令。若 CPU 4 不在当前进程的亲和性掩码内，换成可用的逻辑 CPU，并让两种后端使用同一个 CPU。

```bash
out=$(mktemp -d)
rustc --edition 2024 -O disabled-gate-bench.rs -o "$out/atomic"
rustc --edition 2024 -O --cfg static_branch disabled-gate-bench.rs -o "$out/static"

(
  set -e
  echo 'sample,backend,scenario,elapsed_s,ns_per_site'
  for scenario in one many; do
    for sample in $(seq 1 21); do
      if ((sample % 2)); then
        order=(atomic static)
      else
        order=(static atomic)
      fi
      for backend in "${order[@]}"; do
        result=$(taskset -c 4 "$out/$backend" "$scenario")
        printf '%s,%s,%s\n' "$sample" "$backend" "$result"
      done
    done
  done
) > "$out/results.csv"
```

`objdump -Cd "$out/atomic"` 和 `objdump -Cd "$out/static"` 中的 `disabled_gate_bench::one`、`disabled_gate_bench::many` 可用来核对编译器生成的循环。统计时先按场景和后端汇总样本，再按 `sample` 配对计算比值。

## Asterinas 内核中的 32 站点对照

### 实验对象

这组实验测量的是 **Asterinas 内核连续经过 32 个独立且关闭的 Dynamic Debug 站点时的吞吐**。`atomic` 和 `branch` 两个模块各调用一次 `sites!()`。这个宏把同一份站点编号 `0, 1, …, 31` 传给 `gate_loop!`，让两组使用相同的循环结构、轮数和日志内容。以下是 [实验补丁](implementation/kernel-gate-bench.patch) 中生成循环的关键代码。

```rust
macro_rules! gate_loop {
    ($($id:literal),+ $(,)?) => {
        #[inline(never)]
        pub(super) fn run(iterations: usize) {
            for _ in 0..iterations {
                $(ostd::debug!("gate benchmark site {}: {}", $id, black_box($id));)+
            }
        }
    };
}
```

这里有两层重复。内层的 `$()` 在**编译期**为 32 个编号各展开一条 `debug!`，每条调用各自注册一个 `.log_sites` 描述符。外层的 `for` 在**运行期**反复执行整个循环体，每轮依次经过这 32 个站点。正式计时的 200 万轮因此对应 6400 万次站点经过。

如果在 `for id in 0..32` 里只写一条 `debug!("site {}", id)`，源码中只有一个宏调用点。即使 `id` 每轮变化，这个写法仍会反复经过同一个 `LogSite`。这里用宏展开出 32 条调用，就是为了测量一串独立关闭站点的吞吐。

两个模块展开出的循环结构相同。各条 `debug!` 看到的 `module_path!()` 分别以 `gate_bench::atomic` 和 `gate_bench::branch` 结尾。对于 `atomic` 模块，`__native_debug_site(module_path!())` 在编译期返回 `false`，所以 `if const` 直接选中 `else { __SITE.first().is_some_and(LogSite::enabled) }`。这就是实验选择原子后端的全部条件。这里的 `false` 是后端选择结果，站点的开关状态仍由运行期的 `PRINT` 位决定。

计时前，guest 脚本通过 procfs 把原子组的 `PRINT` 位清零。计时中每次经过站点，`LogSite::flags()` 仍会读取原子状态并检查该位，随后跳过格式化和日志写出。静态分支组在同一位置经过五字节 NOP。计时器分别运行两个模块的 `run()`，测的是整个循环中批量经过关闭站点的吞吐，包含循环开销。后端选择本身已在编译期完成。

### 比较基线与指标

原子后端是比较基线。[实验补丁](implementation/kernel-gate-bench.patch)修改了 `ostd/src/log/mod.rs` 的模块白名单，只把实验的 `branch` 模块加入原生后端。普通 `chdir` 模块原有的条目也在其中。

```rust
pub const fn __native_debug_site(module: &str) -> bool {
    matches!(
        module.as_bytes(),
        b"aster_core::syscall::chdir" | b"aster_core::syscall::chdir::gate_bench::branch"
    )
}
```

`ostd/src/log/macros.rs` 的 `debug!` 在编译期用调用点的模块路径选后端。下面摘录选择逻辑、静态分支槽位和改码表记录。

```rust
#[cfg(target_arch = "x86_64")]
let enabled = if const {
    $crate::log::__native_debug_site(::core::module_path!())
        && $crate::log::STATIC_MAX_LEVEL.is_enabled($crate::log::Level::Debug)
} {
    'branch: {
        unsafe {
            ::core::arch::asm!(
                "2: .byte 0x0f, 0x1f, 0x44, 0, 0",
                ".pushsection .code_patch_branches, \"a\", @progbits",
                ".balign 4",
                ".long 2b - .",
                ".long {on} - .",
                ".long {key} - .",
                ".popsection",
                on = label { break 'branch true },
                key = sym __SITE,
                options(nostack, preserves_flags),
            );
        }
        false
    }
} else {
    __SITE.first().is_some_and($crate::log::LogSite::enabled)
};
```

`branch` 组在站点关闭时保留这五个 NOP 字节，顺序执行到 `false`。启用时，内核把槽位改成跳向 `on` 的 JMP，由该出口返回 `true`。实验的 `atomic` 模块未命中白名单，走 `else` 路径。`ostd/src/log/site.rs` 中，`enabled()` 直接读取本站点的原子字节，并检查 `PRINT` 位。

```rust
pub fn enabled(&self) -> bool {
    self.state.load(Ordering::Relaxed) & PRINT != 0
}
```

两组都在同一份 x86_64 release ELF 里运行，共用一个 QEMU/KVM 单 vCPU，绑到 AMD Ryzen 7 7800X3D 宿主机的逻辑 CPU 4。在每次启动中交替测量两种后端，确保比较发生在同一次启动内。

指标是 **每经过一个站点平均消耗的 TSC ticks**。计时覆盖整个循环，包含循环回边。批量配置、预热、系统调用进出和打印结果都在计时区间之外。因此这个指标描述一批关闭站点的执行吞吐，后面的单站点 `fchdir` 实验则从系统调用外计时。

### 批量配置、预热与采样

guest 脚本先对每个模块各写一次 `+p` 和 `-p`。每次写入后都回读目录，验证恰好 32 个匹配项且标志全部一致。

```text
GATE_SITES aster_core::syscall::chdir::gate_bench::atomic 32 =p
GATE_SITES aster_core::syscall::chdir::gate_bench::atomic 32 =_
GATE_SITES aster_core::syscall::chdir::gate_bench::branch 32 =p
GATE_SITES aster_core::syscall::chdir::gate_bench::branch 32 =_
```

所有站点关闭后，guest 中的测试程序用一次实验专用调用进入内核计时函数。每次正式计时前，先用同一个循环跑 20 万轮，让循环代码、站点数据和分支预测器进入反复执行后的状态。这段先跑一遍的过程就是**预热**。预热完成后才读取起始计数，每个后端的每个样本都单独预热。

**TSC** 是 x86 的 Time Stamp Counter，即时间戳计数器。在这个 KVM guest 中，它提供一个持续递增的参考计数，每增加一单位就是一个 **TSC tick**。TSC 以参考频率推进，CPU 核心的运行频率可以随负载变化。这里直接比较同一 guest 内的 TSC 差值，保留 ticks 作为单位。

[实验补丁](implementation/kernel-gate-bench.patch)在循环前后调用 `ostd::arch::read_tsc()`。在 x86_64 上，该函数通过 `RDTSC` 读取计数器。下面是采样的核心代码，此处的 `run` 是原子或静态分支组的循环函数。

```rust
run(black_box(ITERATIONS / 10));
let start = ostd::arch::read_tsc();
run(black_box(ITERATIONS));
let ticks = ostd::arch::read_tsc() - start;
```

正式计时跑 200 万轮，每轮经过 32 个站点，所以一条样本的站点数是 6400 万。第一对样本中，原子组计数差为 27,657,378 ticks，换算为 `27,657,378 / 64,000,000 ≈ 0.43215 ticks/站点`。`RDTSC` 调用没有额外加序列化屏障，测量期间也允许中断，因此这里使用长批次的总计数估算吞吐。

### 两次启动与样本汇总

两次启动指用**同一份内核镜像**独立启动 QEMU guest 两次。每次启动都先完成上述批量配置，然后测 21 对样本。一对样本含两个后端各一次正式计时。奇数对先测原子组，偶数对先测静态分支组，以交替安排执行顺序。[原始 TSC 样本](implementation/kernel-gate-samples.csv)记录了启动编号、样本号、后端和计数差，共 84 条记录。

表中的每个后端中位数先把每条样本换算为 ticks/站点，再取中位数。单次启动每个后端用 21 条样本，**合并**行则把两次启动同一后端的样本放在一起，用 42 条样本重新取中位数。最后一列先在同一次启动内按样本号配对，对每一对计算 `静态分支 ticks / 原子 ticks`，再对比值取中位数。合并行使用全部 42 个配对比值。

| 启动 | 原子后端中位数（TSC ticks/站点） | 静态分支中位数（TSC ticks/站点） | 每对样本的静态分支 / 原子比值中位数 |
| --- | ---: | ---: | ---: |
| 第一次 | 0.43285 | 0.08409 | 19.30% |
| 第二次 | 0.43485 | 0.08494 | 19.43% |
| 合并 | 0.43465 | 0.08420 | 19.42% |

合并样本中，原子组每站点最小值到最大值为 0.43168–0.43958 ticks，静态分支组为 0.08272–0.09151 ticks。

### ELF 与实测结果的对应关系

内置 OSDK 检查共验证 34 条改码记录，其中 2 条来自普通的 `chdir` 和 `fchdir` 日志，32 条来自静态分支实验组。将表里的槽位地址映射回两个循环函数，可以看到静态分支组的 32 个槽位在正文中以五字节为步长连续排列，初始字节均为 `0f 1f 44 00 00`。原子组的函数范围里没有改码槽位，反汇编中可找到对 32 个不同站点标志的加载。以下为实验产物中的关闭路径片段。

```text
# atomic::run
ffffffff882e88bd:  0f b6 05 30 38 30 00  movzbl 0x303830(%rip),%eax
ffffffff882e88c4:  a8 01                 test   $0x1,%al
ffffffff882e88c6:  0f 85 d4 02 00 00     jne    ffffffff882e8ba0

# branch::run
ffffffff8810f900:  0f 1f 44 00 00        nopl   0x0(%rax,%rax,1)
ffffffff8810f905:  0f 1f 44 00 00        nopl   0x0(%rax,%rax,1)
ffffffff8810f90a:  0f 1f 44 00 00        nopl   0x0(%rax,%rax,1)
```

这个循环把 32 个关闭的 gate 放在一起，循环回边开销由 32 个站点分摊。静态分支后端去掉了每个站点的标志加载、位测试和条件分支，因此能复现宿主微基准中密集站点的吞吐差异。

### Asterinas 单站点端到端测量

实际的 `sys_fchdir` 每次只经过一个 Debug 站点。此前分别用原子后端和静态分支后端链接了两个 x86_64 release 内核。两个版本都用 `loglevel=error` 启动，并回读 `/proc/dynamic_debug/control` 确认站点关闭。guest 中的测试程序用 `CLOCK_MONOTONIC` 从系统调用外计时，耗时包括进出内核、文件描述符处理，以及成功路径的目录更新。

两个版本都在 QEMU/KVM 单 vCPU 下运行，绑到同一个宿主逻辑 CPU，按静态分支、原子、原子、静态分支的顺序启动。每次启动对每个场景测 15 批，每批 25 万次调用。下表汇总了每种后端的 30 批结果。

| 场景 | 原子后端中位数（范围），ns/次 | 静态分支中位数（范围），ns/次 | 静态分支耗时变化 |
| --- | ---: | ---: | ---: |
| `fchdir(-1)`，返回 `EBADF` | 71.739（71.252–72.716） | 72.274（71.596–73.062） | +0.535 ns（+0.75%） |
| `fchdir(fd)`，有效目录描述符 | 139.738（139.319–141.571） | 139.832（139.332–140.340） | +0.094 ns（+0.07%） |

两种后端的批次范围有重叠。快速失败路径中，原子后端两次启动的中位数也相差约 0.48 ns，接近两种后端之间的 0.54 ns。重新链接还会改变代码布局，因此这组数据无法把微小差值归因于日志 gate，也未观测到静态分支降低端到端耗时。上面的 32 站点实验则在同一 ELF 内密集执行关闭的 gate，只计内核循环。两组数据分别描述系统调用延迟和关闭路径吞吐。

### 复现 32 站点实验

[实验补丁](implementation/kernel-gate-bench.patch)包含两个循环和一个仅供实验启动的 `fchdir(-4022)` 入口。[initramfs 准备脚本](implementation/kernel-gate-initramfs.sh)在已有的 Asterinas x86_64 测试 initramfs 上加入 guest 脚本和触发程序。以下命令在 `kernel-dev` 中运行，假定当前实现的 Asterinas 源码挂载在 `/asterinas`，并将补丁和脚本所在目录设为 `bench_dir`。基础 initramfs 需要有 shell、`awk`、`reboot` 和启动时挂载的 procfs。

```bash
cd /asterinas
git apply --check "$bench_dir/kernel-gate-bench.patch"
git apply "$bench_dir/kernel-gate-bench.patch"
trap 'git -C /asterinas apply -R "$bench_dir/kernel-gate-bench.patch"' EXIT

bash "$bench_dir/kernel-gate-initramfs.sh" /tmp/check-jump.cpio.gz /tmp/kernel-gate-bench.cpio.gz
cd /asterinas/osdk
OSDK_LOCAL_DEV=1 cargo build --release --offline --locked
export PATH=/asterinas/osdk/target/release:$PATH
cd /asterinas/kernel
cargo osdk build --release --target-arch x86_64
taskset -c 4 cargo osdk run --release --target-arch x86_64 \
  --kcmd-args=loglevel=info --kcmd-args=console=hvc0 \
  --init-args=/gate_kernel.sh --initramfs=/tmp/kernel-gate-bench.cpio.gz \
  --boot-method=grub-rescue-iso --grub-boot-protocol=multiboot2 \
  --qemu-args="-accel kvm -smp 1 -no-reboot"
```

guest 输出 `KERNEL_GATE,<样本号>,<后端>,<TSC ticks>`。将每条记录的 ticks 除以 6400 万得到表中的吞吐单位，同一次启动内按样本号配对。实验结束后撤除补丁并重新链接普通内核，恢复原有的两个 jump-label 站点。

## 切换站点的成本

关闭路径的测试回答了每次经过站点能省多少工作。开发者还需要知道，写一次 `+p` 或 `-p` 要等多久，以及同时修改 32 个站点能否分摊多核同步的成本。

### 结果

下表是一次控制文件 `write()` 的 TSC ticks，按每批均值取 21 批的中位数，四舍五入至整数。重复开启和重复关闭表示再次写入相同命令，站点状态保持不变。每行的单位都是每条命令，批量操作没有再除以站点数。

| vCPU | 站点数 | 后端 | 开启 | 重复开启 | 关闭 | 重复关闭 |
|---:|---:|---|---:|---:|---:|---:|
| 1 | 1 | 原子 | 3,600 | 3,546 | 3,553 | 3,565 |
| 1 | 1 | 静态分支 | 8,530 | 3,855 | 8,447 | 3,851 |
| 1 | 32 | 原子 | 7,253 | 7,221 | 7,204 | 7,183 |
| 1 | 32 | 静态分支 | 11,914 | 7,807 | 12,138 | 7,776 |
| 2 | 1 | 原子 | 3,586 | 3,573 | 3,571 | 3,562 |
| 2 | 1 | 静态分支 | 26,095 | 3,939 | 25,779 | 3,943 |
| 2 | 32 | 原子 | 7,429 | 7,443 | 7,414 | 7,372 |
| 2 | 32 | 静态分支 | 29,471 | 7,996 | 29,691 | 7,960 |

- **改码的额外延迟主要出现在真正切换时。** 双 vCPU 下，单个静态分支首次开启和重复开启相差 22,156 ticks。原子组只相差 13 ticks。重复命令仍要经过 procfs、匹配目录、获取配置锁和写回状态，但可跳过指令修改与 CPU 同步。
- **同一条命令中的多个站点可以共用一次同步。** 双 vCPU 下，一次开启 32 个静态分支比开启一个多耗时约 13%。如果拆成 32 条命令，即使放进同一次写入，原型也会逐条提交。这里没有直接测量拆分命令。
- **多核环境会改变取舍。** 单站点开启时，静态分支相对原子的耗时比从单 vCPU 的 2.37 倍上升到双 vCPU 的 7.28 倍。这符合远端 CPU 需要响应 IPI 并停驻的执行路径。两次启动的差异还包含虚拟机调度等影响，不能单独归因于 IPI。

使用同一实验内核另做了一次单 vCPU [关闭路径复测][gate-recheck]。每批经过 6400 万个关闭站点，原子组和静态分支组中位数分别为 0.437 和 0.105 ticks/站点，配对耗时比中位数为 24.1%。上文的 19.42% 属于此前的多轮实验。两次结果都只说明连续经过 32 个关闭站点的吞吐，不足以预测单次 `fchdir` 的收益。

### 如何测量

[测试程序][switch-src] 在同一 x86_64 release 内核中比较两种后端。应用[实验补丁][gate-patch]后，普通 `getcwd.rs:15` 走原子路径，`chdir.rs:39` 走静态分支。后者在未打补丁的源码中位于第 30 行。单站点命令同时指定模块和行号。32 站点组复用上文的两个实验模块，按模块一次选择整组。两种规模的选择器和匹配成本不同。

每个 vCPU 配置启动一次 QEMU/KVM，宿主机为 AMD Ryzen 7 7800X3D。单 vCPU 限制在逻辑 CPU 4，双 vCPU 限制在 CPU 4、5。使用 `loglevel=error` 避免 Info 级别的系统调用日志进入计时。每组在预热一批后采集 21 批，奇偶批交换后端顺序。

1. 打开一次控制文件。每批先确认组内所有站点关闭。
2. 重复 64 轮，每轮依次执行 `+p`、`+p`、`-p`、`-p`。每次用 `LFENCE; RDTSC; LFENCE` 在用户态包围一次 `write()`。检查写入长度，首轮开启后和每批结束后在计时区间外核对站点数及状态。
3. [原始数据][switch-data] 每行记录四类操作各自的累计 ticks。每列除以 `reps` 得到该批每次操作的均值。结果包括系统调用、权限检查、输入复制、命令解析、站点匹配、更新和读时钟的成本，不包括打开文件、目录回读或执行目标日志。

两组共享原型的改码表查询逻辑，原子组也会扫描表，但没有匹配的补丁。重复写入可以估计同一命令无须改码时的开销。单次启动的批均值无法描述跨启动波动或单次请求的尾延迟。

### 复现切换实验

在 `kernel-dev` 中使用上文构建的本地 OSDK。将实验目录复制到容器并设置 `bench_dir`，以可启动且包含 shell、procfs 和 `reboot` 的 initramfs 作为 `base`。[准备脚本][switch-script] 会编译当前源码中的定向回归和切换程序。两种配置均需看到全部回归零失败、84 行 `SWITCH,` 样本及 `SWITCH_DONE`。

```bash
set -eu
cd /asterinas
export PATH=/asterinas/osdk/target/release:$PATH
git apply --check "$bench_dir/kernel-gate-bench.patch"
git apply "$bench_dir/kernel-gate-bench.patch"
trap 'git -C /asterinas apply -R "$bench_dir/kernel-gate-bench.patch"' EXIT
bash "$bench_dir/switch-initramfs.sh" "$base" /tmp/switch.cpio.gz
cd kernel
for n in 1 2; do
    taskset -c "4-$((3+n))" cargo osdk run --release --target-arch x86_64 \
        --kcmd-args=loglevel=error --kcmd-args=console=hvc0 \
        --init-args=/switch.sh --initramfs=/tmp/switch.cpio.gz \
        --boot-method=grub-rescue-iso --grub-boot-protocol=multiboot2 \
        --qemu-args="-accel kvm -smp $n -no-reboot" >"/tmp/dd$n.log" 2>&1
done
```

[proposal]: design-proposal.md
[#4122]: https://github.com/asterinas/asterinas/issues/4122
[switch-src]: implementation/switch.c
[switch-script]: implementation/switch-initramfs.sh
[switch-data]: implementation/switch-samples.csv
[gate-patch]: implementation/kernel-gate-bench.patch
[gate-recheck]: implementation/gate-recheck.csv
[revision]: https://github.com/os-checker/asterinas/commit/3f04acf62620b1188aa0ba4f29fccdd6af9e0b1d
[all-sites]: https://github.com/os-checker/asterinas/commit/daf30b923c0fcfa5f7a6c47be2d50b15f694d350

[flags]: https://github.com/os-checker/asterinas/commit/442cc8b39370f20a7b40bed8ed23040867dde251
