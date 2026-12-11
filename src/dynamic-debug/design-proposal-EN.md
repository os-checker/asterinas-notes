# Asterinas Dynamic Debug Design Proposal

- Status: design proposal under discussion
- Design baseline: local Asterinas `main` (`82be03a4d`)
- Prototype: local `dynamic-debug` branch (per-site flags work based on `3e4de2230`)
- Related issues: [#2941] and [#4122]
- Implementation plan: [roadmap][roadmap]
- 中文版：[design-proposal.md][chinese]

## Summary

Dynamic Debug lets Asterinas enable or disable Debug logging at individual call sites at runtime. The first stage establishes a static catalog and an atomic gate. Once the general runtime patching mechanism in [#4122] has landed and passed safety review, x86_64 can use static branches. Both stages share the catalog, selectors, and flag operations, so they can be compared under the same workload. The design is open for maintainer discussion.

## Background

When investigating a failed `accept`, a developer may need only a few Debug messages from `accept.rs`. Enabling Debug globally can bury those messages in logs from unrelated code paths. Dynamic Debug lets the developer enable selected `debug!` call sites while reproducing the problem and disable them afterward. The setting applies to a source call site. Any process that reaches an enabled site can trigger its log.

## Goals and scope

- **Logging layer.** OSTD registers `debug!` sites and controls emission per site. Start with atomic gates, then evaluate x86_64 static branches.
- **Interface layer.** `/proc/dynamic_debug/control` lists sites and allows users to enable or disable them by module, file, or line number, or update all sites at once.

## Design overview

OSTD owns the site catalog, site state, and logging path. The kernel's procfs and VFS layers receive commands, resolve selectors against the OSTD catalog, and submit flag updates. The first stage provides these semantics with atomic state. Static branches use the same catalog and commands, with separate safety and performance validation. The [roadmap] tracks the implementation stages.

### Logging layer

#### Site state

Each `debug!` expansion registers a `LogSite` with the Rust module path, source file, line number, and state. The state stores `DebugFlags`, which include the print bit and flags for additional information. The linker retains `.log_sites`, and OSTD builds the catalog from its section boundaries, so a site can be listed before it runs. Catalog IDs are valid for one boot. Multiple sites can share a `file:line` pair. The interface exposes source locations and flags, while code addresses stay inside OSTD. Validate section alignment, record layout, and the effects of monomorphization, inlining, and LTO on sites and execution slots in the final ELF.

#### Printing rules

Suppose the global log level is Info and a developer enables Debug logging in `accept.rs`. The gate belongs at the call site because formatting arguments have already been evaluated by the time a logger receives a `Record`. An enabled site constructs `format_args!` and a `Record`, then sends it to the existing logger. A disabled call such as `debug!("peer = {:?}", inspect_peer())` skips `inspect_peer()`.

The first stage supports flags that control log content. The `p` flag controls record generation. At an enabled site, `m`, `f`, `l`, `t`, and `s` request the module name, function name, source line, thread ID, and source file name, respectively. The `d` flag requests a stack trace. Module, file, and line come from the call site. The thread ID and stack trace are collected when generating the record. Function names need explicit metadata or compile-time extraction. The module path is displayed as the module name. Collect additional information only after the site gate passes.

Generic `log!` continues to check `STATIC_MAX_LEVEL` and the runtime global level before formatting. This includes direct calls with `Level::Debug` and wrappers such as `info!` and `warn!`. Only `debug!` registers controllable sites. `log_enabled!()` reports the global filter, which also governs the third-party `log` bridge.

#### Site switches and the global log level

An independent build-time configuration determines whether a `debug!` call is registered. Registered sites are disabled by default. At runtime, each site's `p` bit controls whether it generates a record. A registered site can be enabled with `+p` even if `STATIC_MAX_LEVEL=Info`. Changing the global level for ordinary logs leaves these sites alone.

A selector limits the command to matching sites. Omitting it matches every registered site.

```sh
# Enable all registered Debug sites.
echo "+p" > /proc/dynamic_debug/control

# Disable all registered Debug sites.
echo "-p" > /proc/dynamic_debug/control
```

Batch and per-site commands update the same state in execution order, following Linux Dynamic Debug's site controls and selector-free commands. [Linux Dynamic Debug documentation](https://docs.kernel.org/admin-guide/dynamic-debug-howto.html)

#### Atomic state in the first stage

An `AtomicU8` stores each site's flags. The hot path loads the site's byte and checks `p`. Dynamic Debug commands update this bit. Catalog reads and the call-site gate use the same field.

```rust
// LogSite accessors. Site registration is omitted.
pub fn flags(&self) -> DebugFlags {
    DebugFlags::from_bits_truncate(self.state.load(Ordering::Relaxed))
}

pub fn enabled(&self) -> bool {
    self.flags().contains(DebugFlags::PRINT)
}

// The logging path expanded by debug! at the call site.
if __LOG_SITE.enabled() {
    write_record(/* Construct arguments and read the requested flags here. */);
}
```

Configuration writers share a lock, serializing each command's batch of updates against other Dynamic Debug commands. The macro's hot path reads only the atomic state. Concurrent loggers may see old state at some sites and new state at others during a batch. A record that passed the gate may still be emitted after the site is disabled. Data access and the logger must satisfy the calling context's constraints. This stage requires no instruction patching or CPU rendezvous and establishes a baseline for controls, cross-architecture behavior, and performance.

#### Static branches and the [#4122] interface

Static branches move the decision from each execution of a site to the configuration update. On x86_64, a disabled site executes a five-byte NOP. Enabling it replaces the slot with a JMP to the compiler-declared logging path. The macro constructs logging arguments after the branch permits emission. Verify the instruction layout and metadata in the final ELF.

[#4122] proposes a general OSTD code-patching facility. Dynamic Debug owns the catalog, selectors, flags, and enablement policy. The general facility owns instruction patching and CPU synchronization. Each logical site has its own static key. If inlining or monomorphization produces multiple slots for a key, the update must cover them all.

The following example uses the proposed interface. Each expansion declares an initially disabled key and associates that key's patch constructors with its `LogSite`. Site registration and record construction are omitted.

```rust
// Inside debug!.
ostd::define_static_branch! {
    static RX_DEBUG = false;
}
if RX_DEBUG.is_enabled_unlikely() {
    write_record(/* Construct arguments and read the requested flags here. */);
}

// Configuration path for a command that enables RX and other sites.
let patches = [
    RX_DEBUG.set_enabled_patch(),
    // Add set_enabled_patch() for each other selected key.
];
ostd::code_patch::apply_patches(patches)?;
// On success, publish the PRINT bits exposed by the catalog.
```

The atomic version checks `flags().contains(DebugFlags::PRINT)`. The static-branch version uses `is_enabled_unlikely()` to emit a slot that falls through when disabled. A `-p` command uses `set_disabled_patch()` and the same submission path. The `LogSite` still serves catalog reads and configuration and provides the additional output flags.

A command can affect several keys.

1. Compute each selected site's old and new `p` values. Prepare patches only for native sites whose print bit changes. A formatting-only update leaves the instructions in place.
2. Under the configuration lock, submit the native patches as one batch through the safe [#4122] interface. A selector-free command uses the same path. This allows a single CPU rendezvous for the batch.
3. Publish the catalog state after patching succeeds. If the patcher can partially apply a batch, roll it back or resynchronize the catalog and branches before accepting another update.

The final implementation will follow the API that lands in [#4122]. The prototype's five-byte slots and temporary module allowlist provide a way to validate the approach. In the proposed integration, OSTD owns the safety boundary and the kernel submits site updates. See the [runtime patching appendix][runtime-patching] and the [prototype's ELF and patching walkthrough](implementation.md).

#### Safety boundaries of the two backends

The atomic backend updates data, so concurrent readers can see the old or new value. The static-branch backend updates executable instructions. Other CPUs may fetch them or enter the site from an exception path even while configuration writers hold a mutex. The native backend requires validation at two levels.

| Level | Requirements for static branches |
|---|---|
| OSTD patcher | Check slots, instruction boundaries, targets, overlap, and existing instruction bytes. Handle code-page permissions, instruction visibility, and synchronization of online CPUs as required by the architecture. Keep unsafe code and code-page writes inside OSTD. |
| Dynamic Debug call sites | Audit reachability from ordinary IRQs, NMIs, machine checks, panic paths, and patcher callbacks. With an IPI rendezvous, sites that can still run during patching retain the atomic backend. Patch and rendezvous paths must avoid recursive logging and waits on locks held by parked CPUs. |

Linux x86 text patching provides a reference for the synchronization protocol. Before expanding native coverage, audit which exception contexts can reach patched sites under the [#4122] implementation.

#### Performance validation

Across 32 consecutive disabled sites, static branches took about **one fifth** of the atomic backend's time. The median paired ratio was 19.5% in the host userspace microbenchmark and 19.42% with real `debug!` sites in one Asterinas kernel. Disassembly showed consecutive five-byte NOPs for the static-branch group and a flag load, bit test, and conditional branch at each atomic site.

The single-site microbenchmark and end-to-end `fchdir` comparison showed no speedup. The former visits one site per loop iteration. The latter also measures syscall entry and exit and file descriptor handling. Throughput and latency on representative workloads and the cost of batch patching still need measurement. See the [implementation and validation notes](implementation.md) for the method, disassembly, and raw samples.

### Interface layer

#### Reading and writing the control file

The first stage exposes the catalog and write interface through `/proc/dynamic_debug/control`. It uses Linux Dynamic Debug's procfs path and common command syntax, with Asterinas Rust site information in the listing. A future debugfs alias can use the same backend.

Reads render the current catalog and flags, including sites that have never run. The file supports offset reads and EOF. The proposed row format is shown below. Site IDs and paths depend on the build.

```text
# id file:line module flags
42 kernel/core/src/syscall/accept.rs:19 aster_core::syscall::accept =_
```

Writes submit commands. The kernel finds matching sites and updates their flags. The listing shows the complete flag set, for example `=p` for the print bit alone and `=_` for an empty set. The file presents site state. Command history and log records are outside this interface.

#### Command format, selectors, and flags

A command contains one flag operation and at most one selector, with fields separated by ASCII whitespace.

```text
[<selector> <value>] <+|-|=><flags>
```

One write can contain multiple commands separated by newlines or semicolons (`;`). Both whole-line comments starting with `#` and trailing comments after whitespace are supported. The parser splits the input first, then ignores a field beginning with `#` and any text through the end of that command segment.

```text
# Enable receive-path sites and disable sites in accept.rs.
module aster_core::net::* +p; file accept.rs -p
line 1603 +p  # Also enable the sites on line 1603.
```

| Selector | First-stage support | Possible extensions |
|---|---|---|
| `module` | Exact Rust module path or prefix matching with a trailing `*`, such as `module aster_core::fs::* +p` | General globs. The mapping between crates, Rust modules, and components needs its own definition. |
| `file` | Exact source path or basename. A trailing `*` can match a source path prefix. | Linux's general glob rules and function or line suffixes. |
| `line` | One decimal line number, such as `line 1603 -p` | Closed and open-ended ranges. |
| `func`, `format`, `class` | Deferred | Function metadata, extractable static format strings, and a class mapping, respectively. |

Omitting the selector matches all sites. Combining selectors by intersection and using general globs are future extensions. See the compatibility section below and the [Linux reference][linux-dyndbg].

| Operation | Effect on matching sites |
|---|---|
| `+flags` | Add the specified bits. Applying `+p` to `=m` gives `=pm`. |
| `-flags` | Remove the specified bits. Applying `-p` to `=pm` gives `=m`. |
| `=flags` | Replace the entire set. Use `=p` for the print bit alone or `=_` to clear all bits. |

The site flags are defined in `ostd/src/log/site.rs`. Prototype commentary is omitted here.

```rust
bitflags! {
    /// Dynamic Debug flags stored at a log site.
    #[derive(Clone, Copy, Debug, PartialEq, Eq)]
    pub struct DebugFlags: u8 {
        /// Prints the message.
        const PRINT = 1 << 0;
        /// Requests the module name.
        const MODULE = 1 << 1;
        /// Requests the function name.
        const FUNCTION = 1 << 2;
        /// Requests the source line.
        const LINE = 1 << 3;
        /// Requests the thread ID.
        const THREAD = 1 << 4;
        /// Requests the source filename.
        const SOURCE = 1 << 5;
        /// Requests a stack trace.
        const STACK = 1 << 6;
    }
}
```

```sh
control=/proc/dynamic_debug/control
grep -F 'accept.rs:' "$control"
printf '%s\n' 'file accept.rs +p' > "$control"
# After reproducing the issue, clear only the print bit on those sites.
printf '%s\n' 'file accept.rs -p' > "$control"
```

Commands update matching sites directly. If a module command enables a group and a file command later disables some of those sites, repeating the module command enables them again. Each site stores the resulting flags without a separate module policy.

#### Parsing, errors, and multiline writes

Each `write()` is a complete input. The kernel checks file permissions and `SYS_ADMIN` in the initial user namespace, checks the length, and copies the entire input before processing it. The parser ignores the file offset and handles each write independently. The limit is 4095 bytes per write, including separators and whitespace.

| Case | First-stage result |
|---|---|
| Empty write | Return 0. |
| All commands succeed | Return the number of bytes written. A valid selector that matches no sites succeeds. |
| Missing capability or write permission | Missing `SYS_ADMIN` returns `EPERM`. VFS reports file permission errors. Skip the entire batch. |
| Input exceeds 4095 bytes or copying fails | Return `E2BIG` for an oversized input or `EFAULT` for a user-memory fault. Skip the entire batch. |
| Invalid command | Invalid UTF-8, missing or extra fields, unknown selectors, invalid line numbers, invalid operations, and unknown flags return `EINVAL`. Record the error and continue with the next command. |

The parser splits on newlines or semicolons and processes each segment in order. It skips empty and comment-only segments. OSTD serializes the site updates for each valid command. Other writers may update configuration between two commands in the same write.

For example, a single write can contain these three lines.

```text
module aster_core::syscall::* +p
typo x +p # This fails.
file accept.rs -p # This still runs.
```

The first line enables matching module sites, the second fails with `EINVAL`, and the third disables matching sites in `accept.rs`. The write returns the error from the **last failed command**. Successful commands' changes remain in effect. This matches Linux's ordered command processing. The logging layer's batch patch protocol handles consistency within a single static-branch update.

## Linux compatibility and differences

Asterinas follows Linux's site-control semantics. A write can contain multiple commands that execute in order. A selector limits the sites matched, and omitting it selects all sites. The `+`, `-`, and `=` operations add, remove, and replace flags. The site's `p` bit controls record generation independently of the global log level. [Linux Dynamic Debug reference][linux-dyndbg]

The first stage supports `module`, `file`, and single-line `line` selectors. Linux scripts that depend on combined selectors, complex globs, line ranges, function selectors, or classes need adaptation. Check Rust paths, catalog columns, permissions, and the output format of additional flags when porting scripts.

| Aspect | Linux | Asterinas proposal |
|---|---|---|
| Call sites and output | `pr_debug()`, `dev_dbg()`, and related helpers emit `_ddebug` descriptors and call printk when enabled. | First-party OSTD `debug!` emits site descriptors and uses the existing logger. The third-party `log` bridge retains global filtering. |
| Catalog | `__dyndbg` contains module, function, file, line, format, and flags/class information, including sites in loadable modules. | The initial listing contains Rust module paths, files, lines, and flags. Function and class columns and dynamic module catalogs are deferred. |
| Control path | A procfs control file and a debugfs alias when debugfs is enabled and mounted. | Procfs in the first stage. A debugfs alias may later use the same backend. |
| Hot path | Static keys with jump labels, otherwise a flag check. | Atomic gate first, with x86_64 static branches after [#4122] lands and passes validation. |

## Alternatives

| Option | Trade-off |
|---|---|
| Filter in the logger backend | Simple, but formatting arguments have already been evaluated, and transient records cannot enumerate sites that have never run. |
| Per-site atomic state | Portable and straightforward to validate. The disabled path still performs an atomic load and branch. This is the first-stage implementation. |
| Static branches | Move work to configuration changes and address the performance goal in [#2941]. Depend on the safety of [#4122]. |
| Compile-time switches | Control which sites are included in Dynamic Debug. Runtime per-site control requires site state. |

## Validation and staged rollout

The [roadmap] tracks individual tasks. Each stage has its own acceptance criteria.

1. **Atomic backend.** Validate the static catalog, gate, control semantics, permissions, and concurrency. Establish the performance baseline.
2. **General patcher.** Complete the independent runtime patch safety review in [#4122].
3. **Static branches.** Replace the x86_64 gate, then compare disabled-path performance, code and catalog size, batch update latency, and exception-context safety on the same workloads.

Performance claims should reflect measured results.

## Open questions

- Should Asterinas provide the optional debugfs control-file alias at `/sys/kernel/debug/dynamic_debug/control`?
  - Linux debugfs is optional. Production systems may disable it or leave it unmounted. The proposal uses `/proc/dynamic_debug/control` as the regular interface. A debugfs alias could reuse the backend if needed.
- Should the atomic backend land first, followed by the static branch integration with [#4122]?
- Should further alignment of `log_enabled!()` and the third-party bridge be part of the next stage?

## References

- [#2941] describes target logs being lost amid globally enabled Debug output and asks how to divide responsibilities between OSTD and the kernel and map Linux selectors to Rust. The issue is closed and serves as background for this proposal.
- [#4122] proposes startup and runtime instruction patching for OSTD/x86. This design depends on a future implementation that passes safety review.
- The [roadmap] tracks implementation stages. The [Linux reference][linux-dyndbg] and [debugfs appendix][debugfs] provide control-interface background. The [runtime patching appendix][runtime-patching] walks through a static branch in Linux and the Asterinas proposal.
- Prototype code on the local `dynamic-debug` branch includes `ostd/src/log/{macros,site}.rs`, `osdk/src/base_crate/x86_64.ld.template`, and `kernel/core/src/fs/fs_impls/procfs/dynamic_debug.rs`. The focused C regression is in `test/initramfs/src/regression/fs/procfs/dynamic_debug.c`.
- Source references include Asterinas `main` at `ostd/src/log/{macros,logger,bridge}.rs` and `kernel/core/comps/logger`, and Linux at `include/linux/dynamic_debug.h`, `lib/dynamic_debug.c`, and `Documentation/admin-guide/dynamic-debug-howto.rst`.

[#2941]: https://github.com/asterinas/asterinas/issues/2941
[#4122]: https://github.com/asterinas/asterinas/issues/4122
[roadmap]: roadmap.md
[linux-dyndbg]: appendix/linux-dynamic-debug.md
[debugfs]: appendix/debugfs.md
[runtime-patching]: appendix/asterinas-runtime-patching.md
[chinese]: design-proposal.md
