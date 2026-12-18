# Asterinas Dynamic Debug Design Proposal

This proposal lets developers enable a single `debug!` call through `/proc/dynamic_debug/control`, reproduce a problem, and turn the call off again without rebooting. We propose starting with an atomic switch and evaluating the static branches proposed in [#4122] to reduce the cost of disabled calls.

The baseline is Asterinas [`82be03a4d`][baseline]. The [prototype][prototype] implements the control semantics below and experiments with static branches at two x86_64 sites. Two questions for reviewers are how per-site switches should interact with the global log level and how Linux selectors should map to Rust.

## Investigating a failed fchdir

Suppose `fchdir` fails on Asterinas NixOS. We want to check which file descriptor the application passed. In `kernel/core/src/syscall/chdir.rs`, the kernel already logs that value before looking up the file.

```rust
debug!("raw_fd = {}", raw_fd);
```

In the baseline, `debug!` delegates to `log!(Level::Debug, ...)`. All calls share one runtime log level. Raising it from Info to Debug also turns on syscall logs from systemd and other background processes, burying the message we need. [#2941] describes this problem. Filtering the output with `grep` still leaves the kernel paying to evaluate arguments, format messages, and emit those logs.

We want to keep the global level at Info. First, list the `debug!` calls in this file. We call each such source location a **site**.

```sh
control=/proc/dynamic_debug/control
grep -F 'chdir.rs:' "$control"
```

Each row shows a site ID, file and line, Rust module path, and current flags. Here are the two entries for this build.

```text
122 kernel/core/src/syscall/chdir.rs:15 aster_core::syscall::chdir =_
121 kernel/core/src/syscall/chdir.rs:30 aster_core::syscall::chdir =_
```

Line 15 logs the pathname passed to `chdir`. Line 30 logs the file descriptor passed to `fchdir`. Both are disabled (`=_`). Enable just line 30.

```sh
site='file chdir.rs line 30'
echo "$site +p" > "$control"
# Reproduce the problem and look for raw_fd in the kernel log.
echo "$site -p" > "$control"
```

Between the two writes, any process reaching line 30 triggers the message. Line 15 stays disabled. The control file reports site state. Messages go to the existing logger.

## How a site works

The build determines which sites exist. At runtime, the kernel can change their switches repeatedly through a shared catalog.

| When | What happens | Example at line 30 |
|---|---|---|
| Compilation and linking | The macro emits a descriptor and the linker collects descriptors into a catalog | The site is visible before the first call to `fchdir` |
| A control file write | The kernel matches sites and asks OSTD to update them | `+p` changes the flags from `=_` to `=p` |
| Execution reaches the call | The site checks its switch before constructing a record | `sys_fchdir` logs `raw_fd` without matching a path or line number again |

Configuration and logging can run concurrently. Matching strings at configuration time leaves one switch check on the syscall path. Static branches can move that decision to configuration time as well, with the same user interface.

## Control interface

### Enabling or disabling all sites

With no selector, `+p` enables every registered `debug!` site and `-p` disables every one. Neither command changes the global log level.

```sh
# Enable all sites.
echo "+p" > /proc/dynamic_debug/control
# Disable all sites.
echo "-p" > /proc/dynamic_debug/control
```

Both commands overwrite previous choices. For example, after `+p`, write `file chdir.rs line 15 -p` to silence just the pathname. A subsequent `-p` clears every print bit, including line 30. It does not restore the earlier selection. At global Off, enabling registered sites returns `EPERM`. Sites omitted at build time cannot be enabled.

### Selecting sites

We adopt the procfs path and common command forms from [Linux Dynamic Debug][linux-dyndbg]. Asterinas already has procfs, so the interface can ship independently of debugfs. A future debugfs alias should share the catalog and command handler.

```text
command  := { selector } action
selector := "module" pattern | "file" pattern | "line" number
action   := ("+" | "-" | "=") [pmfsltd_]+
number   := [0-9]+
```

Each command ends with one action. A `pattern` is one nonempty field. There is no quoting or escaping. Selectors can appear in any order, at most once per kind, and all must match. Selecting `file chdir.rs` alone picks both sites. Selecting `line 30` alone can pick sites in other files. Combining them lets us narrow the selection. Omitting all selectors applies the action to every site.

| Selector | Matching rule |
|---|---|
| `module aster_core::syscall::*` | Match the full Rust path from `module_path!()` exactly, or by prefix with a trailing `*` |
| `file chdir.rs` | Match either the basename or the full path in the catalog exactly. A trailing `*` matches a prefix of the full path |
| `line 30` | Match a decimal line number from 1 to 4294967295. Signs and ranges are invalid |

We keep the Linux keyword `module` and use Rust module paths as values. The compiler provides the path at each call, and it distinguishes modules within a crate. Selecting a component would require a mapping from source files to components. A module path alone cannot identify a function, as the two functions in our example illustrate.

Only the final `*` has wildcard meaning. For example, `file chdir.rs` matches a basename, while `file chdir*` only matches full paths starting with `chdir`. Use the full path in the catalog to distinguish files with the same name.

IDs are valid for one boot. Source locations can change between builds, so scripts should check the catalog first. If several sites share a location, the command updates every matching site.

### Site switches and the global log level

Only `p` enables printing. As in Linux, no optional fields are enabled by default. With Debug enabled at boot, sites start at `=p`. Otherwise they start at `=_`. The logger still supplies the timestamp and severity.

| Flag | Effect |
|---|---|
| `p` | Evaluate the arguments and print the message |
| `m` | Add the Rust module path |
| `f` | Add the enclosing function name, inferred from a Rust type name on a best-effort basis |
| `s`, `l` | Add the source path and line number independently |
| `t` | Add the thread ID, or `<intr>` or `<kernel>` when appropriate |
| `d` | Append up to 12 stack addresses in task context with interrupts enabled, otherwise show `[stack unavailable]` |

Use `+` to add flags, `-` to remove them, and `=` to replace the set. The catalog lists flags in `pmfsltd` order. The placeholder `_` contributes no bits. Repeated letters have no extra effect. Each command takes one action, so use two commands to remove the module and enable printing while retaining other fields.

```sh
echo "$site =mfsl" > "$control"
echo "$site -m; $site +p" > "$control"
```

Line 30 now shows `=pfsl`. Calling `fchdir(98105)` produces `sys_fchdir:kernel/core/src/syscall/chdir.rs:30: raw_fd = 98105`. Both `-p` and global Off preserve formatting choices. Use `=p` for just the message or `=_` to clear all flags.

We propose retaining compile-time elimination and the boot-time log selection while allowing independent changes at runtime.

| Condition or operation | Effect on `debug!` |
|---|---|
| `STATIC_MAX_LEVEL` excludes Debug | The build removes the call and its descriptor. Runtime configuration cannot restore it |
| Boot with Debug enabled | All registered sites start enabled, preserving boot-time debugging |
| Boot at Info or another lower non-Off level | Sites start disabled. Use `+p` to enable selected sites |
| Switch between non-Off levels at runtime | Preserve each print bit. `+p` works at Info and `-p` works at Debug |
| Boot at or switch to Off | Clear every print bit. Attempts to enable matching sites return `EPERM`. Leaving Off keeps sites disabled until explicitly enabled |

Changing the verbosity of ordinary logs preserves an ongoing investigation. The trade-off is that calling `set_max_level(Debug)` at runtime no longer enables every `debug!` site. Write `+p` with no selectors to do that. Clearing the switches on Off keeps logging silent without an extra global load at each site.

Generic `log!` calls, including explicit `Level::Debug` calls, other level macros, and the third-party `log` bridge still use global filtering. `log_enabled!(Level::Debug)` also queries the global filters. Wrapping our example in that check would suppress the selected site at Info.

### Parsing and error handling

The control file has mode `0644` and supports reads by offset through EOF. Writing also requires `SYS_ADMIN` in the initial user namespace. Each `write()` is independent. The handler ignores the write offset and never joins fragments across writes.

1. **Check the entire input.** VFS permission failures return the corresponding error. Missing capability returns `EPERM`. The limit is 4095 bytes including whitespace, comments, and separators. Oversize writes return `E2BIG` and faults while copying user memory return `EFAULT`. These errors occur before any command runs. An empty write returns 0.
2. **Split commands.** Split on newlines and semicolons first. Skip empty fragments and fragments whose first non-whitespace byte is `#`. Remaining fragments must be valid UTF-8. Split fields on ASCII whitespace and ignore everything from the first field beginning with `#` to the end of that fragment. Thus `+p # note; -p` executes two commands, while `+p#note` is an invalid action.
3. **Execute in order.** Missing fields, duplicate or unknown selectors, invalid encoding, invalid lines, and unsupported actions return `EINVAL` without changing any site for that command. A valid command matching no sites succeeds. Later commands still run after an error. The write returns the byte count on success or the last error on failure. Successful changes remain in effect.

Consider a single write containing these three commands.

```text
module aster_core::syscall::chdir +p
file chdir.rs +x
file chdir.rs line 15 -p
```

The first enables both sites. The second fails because `+x` is unsupported. The third disables line 15. In the absence of other writers, line 30 remains enabled even though `write()` returns `EINVAL`. Read the catalog to check the result.

## From the catalog to the call site

A configuration change illustrates the division of responsibilities raised in [#2941]. The kernel decides which sites the user selected. OSTD controls how those sites change execution safely.

### Registering sites at compile and link time

For each retained call, OSTD's `debug!` macro defines a static `LogSite` containing `module_path!()`, `file!()`, `line!()`, and an initially zero `AtomicU8`. The linker script retains `.log_sites`. OSTD uses the section boundaries to expose a read-only catalog and initializes print bits before making the control interface available.

The macro captures each location once. The catalog, file selector, and log record use the same site metadata. OSDK supplies the project root so absolute paths in the tree become project-relative. Other absolute paths fall back to the basename. Relative paths are unchanged.

Registration on first execution could miss the very first failure. Static registration lets us enable the message before calling `fchdir`, at the cost of space for every retained descriptor. The final ELF needs checks for alignment, contiguous records, and the mapping from sites to execution locations after optimization.

### Applying a command

These safe APIs connect the kernel to OSTD in the prototype. `LoggingOff` indicates that the global level prevents enabling a site. The kernel maps it to `EPERM`.

```rust
pub fn sites() -> impl ExactSizeIterator<Item = &'static LogSite>;
pub fn update_all_flags(update: FlagUpdate) -> Result<(), LoggingOff>;
pub fn update_flags(selected: &[&'static LogSite], update: FlagUpdate) -> Result<(), LoggingOff>;
```

1. **procfs** checks permissions, copies the input, and passes it to the kernel's Dynamic Debug handler.
2. **The kernel** parses the selectors and action, then scans the catalog for the intersection of file and line matches. Our `+p` command passes just the reference for line 30 and `FlagUpdate::Add(DebugFlags::PRINT)`.
3. **OSTD** checks the Off restriction and applies updates under the configuration lock. It encapsulates the state and patch addresses. The kernel needs no access to writable code pages.

Commands without selectors call `update_all_flags()` directly, avoiding a temporary array of references to the whole catalog. Both paths update the same site state.

One command and a global level change share the same lock. Another writer can run between two commands in one write. Neither logging nor catalog reads take this lock. Readers may see a mix of old and new states during a batch. A call that already passed its check may finish logging after the site is disabled.

### Checking the switch at execution time

The important part of the expansion at line 30 looks like this, omitting the declaration and record metadata.

```rust
let flags = SITE.flags();
if flags.contains(DebugFlags::PRINT) {
    write_record(flags, format_args!("raw_fd = {}", raw_fd));
}
```

The bit controls entry to the logging path and publishes no other mutable data, so relaxed atomic accesses suffice. An enabled site submits its record directly to the logger without applying the global Info filter again. A disabled site skips argument evaluation. By the time a logger receives a `Record`, argument expressions have already run.

## Reducing a disabled site to one NOP

The developer might change a switch twice while the syscall runs repeatedly. The atomic version loads a byte, tests a bit, and branches on every visit. The static branches proposed in [#4122] move the decision to configuration time on x86_64.

| State at line 30 | Configuration operation | Next execution of `sys_fchdir` |
|---|---|---|
| Disabled | Reserve a five-byte NOP | Fall through to the file lookup |
| Enabled | `+p` replaces the NOP with a JMP | Jump to the log path, record `raw_fd`, and continue |
| Disabled again | `-p` restores the NOP | Skip logging |

An enabled branch reads the flags once for both the print decision and formatting. Formatting-only changes require no patch. Each logical site has an independent static key. Inlining can produce several instruction locations for one key. Under the configuration lock, OSTD should identify keys whose print bit changes, submit all affected locations together through the proposed `code_patch::apply_patches` API in [#4122], and publish the catalog state after success. One module-wide change can then share one CPU synchronization.

Integration requires two guarantees.

- **Recoverable updates.** If patches can partially succeed, the patching API must support rollback or recovery. A failed operation must not leave the catalog permanently inconsistent with the code.
- **Safe execution during patching.** OSTD validates instruction locations, manages code page permissions, and synchronizes CPUs. The configuration lock only serializes writers. Sites reachable through NMI, machine check, panic, or patch callbacks while other CPUs are parked should retain the atomic switch until patching them is proven safe.

The prototype uses a dedicated patcher only for `sys_chdir` and `sys_fchdir`. OSDK checks instruction boundaries and jump targets in the final x86_64 release ELF. The initiating CPU parks peers using interprocessor interrupts (IPIs). After the slots are rewritten, each CPU serializes instruction execution before resuming. Other sites and architectures retain atomic switches. The general patch API and failure recovery still need independent review.

### Execution and configuration costs

#### Cost of executing code with logging disabled

On one QEMU/KVM vCPU, we timed two loops in the same x86_64 release kernel. Each loop ran 2 million iterations over 32 disabled `debug!` sites. We divided the elapsed timestamp counter (TSC) ticks by 64 million site visits. This includes loop overhead and excludes configuration writes.

| Measurement | Atomic (ticks/site) | Static branch (ticks/site) | Static / atomic |
|---|---:|---:|---:|
| Boot 1 | 0.43285 | 0.08409 | 19.30% |
| Boot 2 | 0.43485 | 0.08494 | 19.43% |
| Both boots combined | 0.43465 | 0.08420 | 19.42% |
| Separate repeat | 0.43693 | 0.10517 | 24.09% |

Each boot provided 21 paired samples. We report the median for each backend and the median of the pairwise ratios. The [two boots][gate-data] together gave 42 pairs. The [separate repeat][gate-repeat] contributed another 21 pairs, excluded from the combined row.

The atomic loop loads and tests a flag at each site. The static branch loop executes a NOP instead. Across the two boots, the static branch loop took **80.6% less time**. Neither the single-site microbenchmark nor the end-to-end `fchdir` test showed a speedup.

#### Cost of changing the configuration

Here we measure **TSC ticks per write to the control file**. Atomic updates only change flags. Switching a static branch also requires patching instructions and synchronizing CPUs, so the write takes longer. After warm-up, each configuration ran 21 batches of 64 operations per action. We report the median batch mean. Timing includes permission checks, parsing, matching, and updates. It excludes opening the file and reading back the catalog.

| vCPUs | Sites | Atomic enable | Branch enable | Atomic disable | Branch disable |
|---:|---:|---:|---:|---:|---:|
| 1 | 1 | 3,600 | 8,530 | 3,553 | 8,447 |
| 1 | 32 | 7,253 | 11,914 | 7,204 | 12,138 |
| 2 | 1 | 3,586 | 26,095 | 3,571 | 25,779 |
| 2 | 32 | 7,429 | 29,471 | 7,414 | 29,691 |

With two vCPUs, enabling one static branch cost about 7.3 times as much as enabling one atomic site. Repeating the enable on an already enabled branch took only 3,939 ticks, as it required no patch or CPU rendezvous. Enabling 32 branches together cost about 13% more than enabling one and shared a single rendezvous. Single-site commands matched module and line, while batches matched only the module. Each vCPU configuration used one boot. These measurements cannot predict tail latency in production workloads. See the [experiment log][implementation] for details.

## Linux compatibility

Linux also accepts bare `+p` and `-p`. Without a `class` selector, Linux matches the default class only. Sites assigned to a named class require a separate query. Asterinas initially has no classes.

Linux records calls such as `pr_debug()` in `_ddebug` descriptors. It uses static branches with jump labels and checks flags otherwise. Asterinas adopts the control path, selector intersection, ordered execution, and flag operations. Scripts must account for different catalog columns, Rust module paths, and permissions. Function, format, class, line range, and general glob support are outside the initial scope.

## Review and validation

Should switching to Debug at runtime preserve per-site choices? Does the intersection of Rust module, file, and line cover the initial use cases, or do we need a stable function selector?

The opening example provides an acceptance test for either backend. Boot at Info and check both entries before the first call. Enable only line 30, invoke both `chdir` and `fchdir`, and verify that only the latter logs. Change the global level and confirm the selection survives. Finally, disable the site and check that arguments are no longer evaluated. Permission errors, partial batch failures, concurrent updates, and patch recovery need separate tests.

[#2941]: https://github.com/asterinas/asterinas/issues/2941
[#4122]: https://github.com/asterinas/asterinas/issues/4122
[baseline]: https://github.com/asterinas/asterinas/tree/82be03a4d37da5949e3f78962abae9cdab1dc630
[prototype]: https://github.com/os-checker/asterinas/pull/3
[linux-dyndbg]: https://docs.kernel.org/admin-guide/dynamic-debug-howto.html
[implementation]: implementation.md
[gate-data]: implementation/kernel-gate-samples.csv
[gate-repeat]: implementation/gate-recheck.csv
