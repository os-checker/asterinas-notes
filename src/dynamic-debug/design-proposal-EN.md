# Asterinas Dynamic Debug Design Proposal

- Status: design proposal under discussion
- Baseline: Asterinas upstream `main`, `7e0f2a14f` (checked 2026-12-09)
- Related issues: [#2941] and [#4122]
- Implementation plan: [roadmap][roadmap]
- 中文版：[design-proposal.md][chinese]

## Summary

This proposal adds runtime selection of individual Debug logging sites to Asterinas. The first stage establishes a static catalog and atomic gate with usable control semantics. After the generic runtime patching mechanism in [#4122] has landed and passed safety review, the x86_64 hot path can switch to static branches. The two stages share the catalog, selectors, and policy, allowing a direct measurement of the replacement's benefit. The design still needs maintainer review.

## Problem and upstream state

[#2941] explains how globally enabling Debug lets systemd and other background tasks flood syscall logs, hiding output for the target program. Compile time removal requires a rebuild and cannot narrow diagnostics while the system runs. The issue also asks how OSTD and the kernel divide responsibilities and how Linux module/function/file selectors map to Rust paths and components.

The following table describes upstream `main` and the insertion points for this design:

| Location | Upstream behavior | Design implication |
|---|---|---|
| `ostd/src/log/macros.rs` | `debug!` delegates to `log!`; `log_enabled!` checks `STATIC_MAX_LEVEL` and the atomic global `max_level()` before building a `Record` with formatting arguments | Add the per-site gate before argument evaluation; there is no static call site catalog today |
| `ostd/src/log/logger.rs` | `Record` carries level, prefix, module path, file, and line; `set_max_level` synchronizes OSTD and third party `log` global levels and requires sequential calls | A transient `Record` cannot enumerate never-run sites; the new control path must coordinate global level updates |
| `ostd/src/log/bridge.rs` | Third party Trace maps to OSTD Debug and the bridge relies on the global level | First party site control does not automatically cover third party logs; first party OSTD has no separate Trace level |
| `kernel/core/comps/logger` | The kernel logger receives and emits an already constructed `Record` | Filtering at this layer is too late to avoid argument evaluation |
| `kernel/core/src/fs/fs_impls/procfs` | Upstream has a procfs file framework but no `dynamic_debug/control` | It can host the proposed control file; the catalog and policy still need to be added |

First party OSTD uses eight syslog severities from Emerg to Debug. Upstream has no per-site state and cannot selectively enable Debug sites at runtime.

## Goals and scope

- Enumerate Debug sites, including sites never executed, and select them by source file, line, and Rust module path. A component selector needs an explicit mapping.
- Avoid evaluating arguments, allocating, locking, or scanning rules on the disabled path. The x86_64 target is a static branch without an extra data load or indirect call; generated code and benchmarks must establish the actual cost.
- Preserve existing boot behavior and compile time removal. Other architectures may continue to use an atomic fallback.
- Allow privileged runtime updates with defined errors and safe concurrent behavior.
- Exclude full debugfs, loadable modules, arbitrary per-site severity filtering, native text patching on every architecture, static calls, ftrace/eBPF, and process or PID filtering from the first stage. A file selector cannot identify one process.

## Design overview

The [roadmap][roadmap] separates this design into three stages. The work item IDs do not imply that upstream `main` already provides those capabilities. Stage two may be developed alongside stage one, but stage three requires both to be complete.

| Stage | Roadmap work | Delivery and dependency | User-visible behavior |
|---|---|---|---|
| 1. Deliver Dynamic Debug | D0–D4: settle the interface, register sites, implement the atomic gate, policy, and procfs control file | No runtime text patching dependency. Validate suppressed argument evaluation, permissions, concurrency, and catalog completeness; record an atomic hot path baseline | Users can list never-run sites and enable or disable first party Debug sites at runtime |
| 2. Deliver code patching independently | P1–P3 under [#4122]: boot slots, SMP runtime patching, safe static branch API | OSTD validates instruction changes, CPU synchronization, and exception contexts. Work may proceed in parallel without changing the stage-one control file | Dynamic Debug continues to use atomic gates |
| 3. Integrate and measure static branches | D5–D6: batch patching, x86_64 backend replacement, safety and performance review | Requires stable stage-one policy/catalog and the stage-two safe API. Compare atomic and static branch backends under the same workload | Control semantics stay the same; the x86_64 disabled path can use static branches while other architectures retain atomic gates |

The responsibilities and data flows remain stable across the stages:

- **Logging path:** OSTD's Debug macro emits static site metadata. At execution it checks the site gate, constructs a `Record` only when enabled, and sends it to the existing logger. The gate reads atomic state in stage one and may become a static branch on x86_64 in stage three. Non-Debug macros retain global filtering.
- **Configuration path:** The kernel receives privileged commands through procfs/VFS, parses selectors, computes site policy, and invokes a safe OSTD gate-update API. Catalog, selectors, and file semantics do not change with the gate backend. OSTD owns static registration and future unsafe instruction patching; the kernel retains `deny(unsafe_code)`.

The following sections define sites and macros, the control interface, backend replacement, and update and safety constraints. The [roadmap][roadmap] retains detailed tasks and validation records.

### Call site catalog

The first stage emits a static descriptor for each Debug macro expansion, recording at least a full Rust module path, source path, line, level, and gate. The catalog must enumerate sites before they run. A catalog index can identify a site within one boot; `file:line` can collide across macros or crates and is insufficient as an identity. Never expose code addresses to userspace. Candidate extensions include column, prefix, and an extractable literal format template. Do not store `format_args!` or runtime arguments in static metadata.

Upstream `debug!` only forwards to generic `log!`. Per-site selection requires a distinct Debug expansion path rather than filtering only in the logger backend:

| Call form | Proposed expansion path | Compatibility requirement |
|---|---|---|
| `debug!("value={value}")` | Emit a Debug site descriptor and check its gate before constructing `format_args!` | Preserve formatting syntax and implicit captures; the enabling condition now combines site policy with hard limits |
| `log!(Level::Debug, "value={value}")` | Use the same per-site path as `debug!`, without bypassing the catalog | `log!` currently requires a compile time level; recognize Debug by the constant's value rather than only by input token spelling, or explicitly restrict supported forms and audit callers |
| `info!`, `warn!`, and other non-Debug calls | Retain compile time and global-level filtering, without a controllable Debug site | Preserve their enabling conditions and argument evaluation timing |

Linux makes a similar distinction. With Dynamic Debug enabled, `pr_debug()` expands to a descriptor, `DYNAMIC_DEBUG_BRANCH()`, and `__dynamic_pr_debug()`, while `pr_info()` directly expands to `printk(KERN_INFO ...)`. After its gate, `pr_debug()` still reaches `printk`; the difference is site metadata and the control path before output, not a wholly separate output backend. Without Dynamic Debug, `pr_debug()` becomes ordinary `printk(KERN_DEBUG ...)` or no output according to the `DEBUG` build setting.

These are expansion requirements, not upstream implementation. One viable implementation dispatches inside `log!` by the compile time level value to a Debug site path or the ordinary global path, rather than matching only the literal `Level::Debug` tokens in a `macro_rules!` arm. If this emits static descriptors for non-Debug calls too, the catalog must expose only Debug sites and the extra binary size must be measured. Future `class` or explicit function labels may need extra metadata arguments on `debug!`, for example a proposed `debug!(class: "fs", "...")`. `log!(Level::Debug, ...)` must either offer equivalent metadata syntax or explicitly document that such extensions require `debug!`. Rust has no stable general `function_name!`; a module path must not silently stand in for a function name. Formatting expressions are still constructed only after the gate succeeds. A linker section approach also needs final ELF audits for alignment, bounds, generic monomorphization, inlining, and LTO; all execution slots for one logical site must follow the same policy.

### Control interface

#### Control file and catalog

The first stage proposes a virtual `/proc/dynamic_debug/control` file without requiring a complete debugfs implementation. Reads generate a current catalog from static sites and policy, including sites that have never run. Writes parse commands and update matching sites; the file stores neither the commands nor historical logs. Each catalog row should include site ID, source location, full Rust module path, policy state, and effective state. IDs are stable only within one boot; offset reads must bound memory use. For example, the catalog could look like this (fields and escaping remain to be finalized):

```text
# id file:line module policy effective
42 kernel/core/src/fs/foo.rs:160 aster_core::fs::foo Inherit off
```

Here `off` is the current effective state. If the global level becomes Debug, the policy stays `Inherit` while effective state becomes `on`. A future debugfs path can share this backend. An ordinary sysfs attribute is unsuitable for the catalog.

#### Command syntax and selectors

Initially, each write accepts one `selector value action` command. The selector chooses Debug sites and the action changes their policy. Catalog traversal occurs only during configuration, not on the logging hot path. Compared with the [Linux notes][linux-dyndbg]:

| Selector | Linux matching | Asterinas first stage | Example |
|---|---|---|---|
| `module` | Kernel module name, with `*` and `?` globs | Full Rust module path; exact value or a trailing `*` prefix match. Crate, module path, and component are not assumed to map one-to-one | `module aster_core::fs::*` |
| `file` | Source-tree path or basename; globs and optional function/line suffixes | Exact source path or basename; a source path may end in `*` for prefix matching | `file inode.rs` |
| `line` | One line, closed range, or open range | One decimal line initially; ranges are an extension | `line 1603` |
| `func` | Function name with globs | Unsupported initially; Rust has no stable general `function_name!` | — |
| `format` | Literal substring of a static format template, not formatted runtime output | Unsupported initially; needs safe static-template extraction | — |
| `class` | Predeclared module class name | Unsupported initially; needs an explicit class/component mapping | — |

Linux ANDs multiple selectors, allows an empty selector to match all, and accepts semicolon or newline separated command batches. The Asterinas first stage accepts none of these forms; combined conditions, line ranges, general globs, and batches require explicit syntax and error rules when added. Unknown keywords, actions, or encodings should return `EINVAL`. Decide between `ENOENT` for zero matches and Linux's successful zero-match behavior before freezing the ABI.

#### Actions and state

Asterinas needs to distinguish an explicit disable from following the global threshold, so each site keeps three policy states. The proposed control actions are:

| Written action | Asterinas policy | Global `Info` | Global `Debug` | Linux meaning |
|---|---|---|---|---|
| `+p` | `ForceOn`, force this Debug site on | Emits | Emits | Set print flag `p`, retain other flags |
| `-p` | `ForceOff`, force this Debug site off | Silent | Silent | Clear print flag `p`, retain other flags |
| `inherit` | `Inherit`, remove per-site override | Silent | Emits | **No equivalent Linux flags command** |
| `=_` | Not accepted initially | — | — | Clear all flags including `p`, so printing is disabled; does not restore inheritance |

The table assumes Debug was compiled in and the global level is not `Off`; `Off` always suppresses output. Linux `=p` assigns only the `p` flag and does not restore a default either. With the currently supported `p/t/m/f/s/l/d` bits, `-ptmfsld` and `=_` both leave zero flags; `=_` assigns the empty set directly and does not depend on listing every flag. Linux has no persistent rule under which function sites inherit a module switch: commands directly change the matching sites in order. For ordinary unclassified sites, `module a +p` followed by `module a func foo =_` disables matching sites in `foo` while other sites in `a` remain enabled. Another `module a +p` enables those sites again. Without `module a`, `func foo =_` may also match same-named functions in other modules. Classed sites have separate selection constraints, so `module a +p` does not unconditionally cover them.

Under the Asterinas proposal, an `Inherit` site can become enabled again when the global level changes to Debug. Using `inherit` instead of reusing `=_` avoids opposite outcomes for one command across the two systems. The catalog should expose policy and effective state separately rather than encode all three states as `=p`/`=_`.

```sh
# Proposed interface; upstream main has no such file. Use actual catalog paths.
cat /proc/dynamic_debug/control
echo 'module aster_core::fs::* +p' > /proc/dynamic_debug/control
echo 'module aster_core::fs::* inherit' > /proc/dynamic_debug/control
```

Writes need a length bound, UTF-8 and escaping rules, and defined errno values. Only principals with `SYS_ADMIN` in the initial user namespace may modify state; file mode also restricts writes. Input must never supply code addresses or patch bytes.

#### Policy and existing logging APIs

Each Debug site has `Inherit`, `ForceOn`, or `ForceOff` policy. `Inherit` follows the global threshold, `ForceOn` can enable selected sites at `loglevel=info`, and `ForceOff` can silence noisy sites at global Debug. The compile time ceiling and global `Off` are hard limits; non-Debug logs keep their global threshold. Reboot restores inheritance, and early boot uses upstream global filtering until the catalog is ready.

`log_enabled!` retains its global-query contract; checking a particular Debug site requires a separate site gate. The third party `log` crate keeps global filtering initially, and its macros cannot be guaranteed to pass through a first party gate before argument evaluation. Global level changes must coordinate with site policy to keep OSTD and third party `log` levels synchronized.

### Relationship with `#4122` and staged execution backends

[#4122] proposes generic OSTD code patching, not a logging catalog or query policy. Dynamic Debug proceeds in this order so functionality and the optimization can be assessed separately:

1. **Land the atomic backend first.** Give each site atomic Debug state; validate the control interface, selectors, permissions, and suppressed argument evaluation. Record disabled hot path cost, catalog size, and batch configuration latency as a baseline.
2. **Land [#4122] independently.** OSTD implements generic runtime patching and validates multicore synchronization, exception contexts, and executable-page permissions. The Dynamic Debug interface remains the same.
3. **Replace the x86_64 gate.** Use a per-site static branch instead of an atomic read while retaining the catalog, policy, and control semantics. Other architectures keep atomic gates. Compare disabled paths, switching latency, and code size under the same workload before adopting the optimization.

The following shows the expected call-side API change. All names are schematic, not upstream APIs; descriptors and policy remain the same, and each site owns an independent branch:

```rust
// Stage one: check the compile time ceiling, then the site's atomic gate.
if STATIC_MAX_LEVEL.is_enabled(Level::Debug) && SITE.atomic_enabled() {
    write_record(/* construct format_args! only here */);
}
// Control side: SITE.set_policy(policy) updates atomic state.

// Stage three: the same macro location uses its own static branch.
if STATIC_MAX_LEVEL.is_enabled(Level::Debug) && SITE.branch().is_enabled_unlikely() {
    write_record(/* construct format_args! only here */);
}
// Control side: collect changed sites' set_enabled_patch()/set_disabled_patch()
// into a batch of CodePatch values, then call code_patch::apply_patches(...).
```

`define_static_branch!`, `set_enabled_patch`, `set_disabled_patch`, and `apply_patches` are candidate APIs in [#4122]; integration follows the API that actually lands. Sharing one key between unrelated sites would incorrectly toggle them together. The effective branch state combines the global level and site policy, so the static branch stage must recompute and batch affected sites when the global level changes. Inspect disassembly of the disabled path rather than assuming a NOP always implies a particular control flow.

### Updates and concurrency

**Why coordination is needed.** One selector can match thousands of sites while other CPUs execute logging macros. Another administrator can issue the opposite command, and the global `set_max_level` may change. Mutating sites during parsing would leave partial state after a syntax error. Patching one site at a time would repeatedly pause other CPUs. Upstream `set_max_level` also updates both OSTD and the third party `log` level and warns that concurrent callers can desynchronize them. Configuration needs serialization; the logging hot path must not take that lock.

**Linux's approach.** `lib/dynamic_debug.c` uses `ddebug_lock` around catalog iteration and rule updates, including seq-file reads. Per-site flags or static keys govern execution. Linux executes multiple commands in sequence and offers no whole-batch rollback. Readers may therefore observe a transition; the interface must not claim an atomic transaction across all sites.

**Asterinas proposal.** The configuration path follows this sequence without taking its lock on the logging hot path:

1. **Prepare the change:** In task context, check privilege and the complete input, parse and match it, and build a plan. Return syntax errors or zero-match results before mutation; repeated settings should be idempotent.
2. **Commit serially:** Under a configuration lock, recheck the global level and policy version. The atomic backend writes each site independently, so readers may see a mix of old and new states. The static branch backend constructs and validates a `CodePatch` batch, calls `apply_patches` once, and publishes policy and catalog state only on success.
3. **Handle failures and global changes:** If patching can partially apply, provide rollback or reliable resynchronization and block further configuration while state is inconsistent. Global level updates take the same path and synchronize the third party bridge before returning.

A log that already passed its gate may appear after a disable command; this allowed race does not mean configuration failed.

### Safety boundary

**Why runtime code modification needs special care.** An atomic gate only changes data; another CPU reads either its old or new state. A static branch rewrites instructions that another CPU may be fetching. A writer lock does not stop that CPU from seeing mixed bytes. Normal interrupts can be constrained by interrupt masking or IPI parking, but NMI (non-maskable interrupt) and #MC (machine check) do not follow ordinary interrupt masking. Logging macros may be reached indirectly through panic, exception paths, shared helpers, or callbacks. This is why the transitive reachability of patchable sites matters, rather than just checking NMI handler source files for `debug!`.

**Linux's approach and limit.** Linux Dynamic Debug uses per-site static keys and jump labels. x86 text patching has dedicated instruction modification and CPU synchronization protocols; a mutex around writers is insufficient. Those architecture-specific Linux protocols do not prove that a proposed five-byte Asterinas slot is safe in NMI/#MC contexts.

**Asterinas proposal.** Stage one uses atomic gates without modifying instructions. Static branches require three safeguards:

- **Prove patching safety:** The OSTD patcher from [#4122] validates slot bounds, targets, overlap, executable-page write permissions, and online-CPU synchronization. It defines behavior for interrupts, NMI/#MC, and CPUs executing a slot. OSTD contains unsafe code and W^X/write-alias details.
- **Audit call paths:** Inspect transitive calls from panic and exceptions and from patcher, parking, and trap paths. Sites that cannot be proven unreachable from unsafe contexts keep an atomic gate, or the native backend waits. The patcher must neither log recursively nor wait on a lock owned by a parked CPU.
- **Constrain control:** Restrict who may change global state, consider source-path disclosure and sensitive Debug content, and never rely on log argument side effects for program correctness.

## Linux compatibility and differences

Compatibility here means borrowing Linux's entry path and some command conventions, not its complete text ABI. The comparison uses the local Linux `Documentation/admin-guide/dynamic-debug-howto.rst`, `include/linux/dynamic_debug.h`, and `lib/dynamic_debug.c`; see the [Linux notes][linux-dyndbg].

| Aspect | Linux | Asterinas proposal |
|---|---|---|
| Sites and output | `pr_debug()`, `dev_dbg()`, etc. emit `_ddebug` descriptors; enabled output goes to printk | First party OSTD Debug macros emit descriptors; output uses the existing logger; third party `log` keeps global filtering |
| Catalog | `__dyndbg` contains module, function, file, line, format, and flags/class; includes never-run sites and loadable modules | Static catalog initially records Rust module path, file, line, level, and policy; function, class, and dynamic modules are later work |
| Paths | procfs control file, plus a debugfs alias when mounted | procfs first; debugfs may later point at the same backend |
| Queries | Selectors are ANDed; `*`/`?`, ranges, empty selectors, and batches are supported | One command and one selector initially; extensions need explicit versioning |
| State | `+p`/`-p` set/clear the print bit, `=p` assigns only print, `=_` clears flags | `+p`/`-p` force on/off; `inherit` restores inheritance; Linux `=_` is not accepted |
| Global level | dyndbg selects sites; console loglevel affects console visibility | An explicit site can emit Debug at `loglevel=info`; global `Off` is a hard stop |
| Hot path | Uses per-site static keys when jump labels are available, otherwise tests flags | Atomic gate first; x86_64 may switch to static branches after [#4122] lands and is validated |

Even Linux scripts using only procfs and `module/file/line +p/-p` must inspect Rust paths, output columns, and privileges. Scripts that depend on `=p`, `=_`, general globs, batches, function, or class cannot be reused unchanged. Linux `=_` clears flags and disables printing; Asterinas `inherit` can resume printing when the global level is Debug. They are not equivalent and should not both be described as a generic “reset to default.”

## Alternatives

| Option | Trade-off |
|---|---|
| Filter only in logger backend | Simple, but arguments have already been evaluated and execution history cannot enumerate never-run sites |
| Per-site atomic state | Portable and easy to validate, but adds an atomic load and branch on the disabled path; suitable for the first stage |
| Static branch | Moves work to configuration changes and meets the performance aim of [#2941], subject to the safety of [#4122] |
| Compile time features only | Can remove code entirely but require rebuilding; retain as a hard ceiling |

## Validation and staged adoption

The [roadmap][roadmap] tracks detailed tasks. Each stage has an acceptance focus corresponding to the backend sequence above:

1. **Atomic backend:** Validate the static catalog, gate, control semantics, privilege, and concurrency; establish a performance baseline.
2. **Generic patcher:** Wait for independent runtime patching safety validation under [#4122].
3. **Static branch:** Replace the x86_64 gate and compare disabled hot path cost, code and catalog size, batch switch latency, and exceptional-context safety under the same workload.

Do not claim “zero overhead” without measurements.

### Acceptance criteria

1. Enumerate never-run sites within one boot and select by file, line, and module. At `loglevel=info`, only chosen Debug sites emit; defaults remain compatible.
2. Disabled sites do not evaluate side-effecting arguments. Cover `debug!`, direct `log!(Level::Debug, ...)`, Debug passed through a compile time constant, non-Debug macros, macro hygiene, implicit format captures, generics/inlining/LTO, early boot, and bridge behavior.
3. Concurrent SMP logging and repeated configuration do not deadlock. Invalid commands and failed patches never report false success. Privilege checks and offset reads work.
4. Measure x86_64 release disassembly, hot path, binary/catalog size, and batch switch latency. The atomic backend has equivalent behavior on other architectures.
5. Enable native patching only after safety review, and document interface limits and diagnostic examples.

## Open questions

- Should explicit Debug overrides supersede the global Debug threshold while `Off` remains a hard stop?
- Should the atomic backend land before [#4122] replaces it, and what is the smallest OSTD registration API?
- How closely should the Linux path, selectors, and globs be followed? Is `inherit` the right action for removing an override? Who owns the component mapping?
- What NMI/machine-check reachability and W^X proof is required before native patching?
- When should `log_enabled!` and the third party bridge gain site aware behavior?

## Sources and references

- [#2941] describes the global Debug problem and asks about OSTD/kernel boundaries and selector mapping. It is closed and does not approve this proposal.
- [#4122] proposes common OSTD/x86 boot and runtime patching; this design depends only on a future safety-reviewed implementation.
- The [roadmap][roadmap] tracks implementation stages; the [Linux notes][linux-dyndbg], [DebugFS notes][debugfs], and [patching background][alternatives] supply further context.
- Source inspection: Asterinas upstream `main` `ostd/src/log/{macros,logger,bridge}.rs` and `kernel/core/comps/logger`; Linux `include/linux/dynamic_debug.h`, `lib/dynamic_debug.c`, and `Documentation/admin-guide/dynamic-debug-howto.rst`. These local source trees can change independently.

[#2941]: https://github.com/asterinas/asterinas/issues/2941
[#4122]: https://github.com/asterinas/asterinas/issues/4122
[roadmap]: roadmap.md
[linux-dyndbg]: appendix/linux-dynamic-debug.md
[debugfs]: appendix/debugfs.md
[alternatives]: alternatives.md
[chinese]: design-proposal.md
