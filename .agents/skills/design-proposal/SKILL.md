---
name: design-proposal
description: Write or revise Asterinas design proposals using patterns observed in the upstream C-design-proposal issues.
---

# Asterinas design proposal writing

Use this skill when drafting or revising an Asterinas design proposal. Also apply `document-writing-style` for Markdown links in this repository.

## Evidence and scope

On 2026-12-09, the `C-design-proposal` label on `asterinas/asterinas` contained 62 issues (including short proposals and entries with no Markdown headings). All 62 issue bodies were fetched, including those without Markdown headings. A simple heading scan found motivation/problem/background headings in 54, design/proposal/solution/implementation headings in 48, alternatives/options/drawbacks in 20, validation/testing/verification in 6, and open questions in 15; 53 bodies include fenced code. These counts are approximate because headings and wording vary. Their structures vary; there is no mandatory upstream template. Examples: [#4316] develops motivation, reclaim policy, data structures and validation; [#3743] adds Linux background, scope, design and plan; [#3188] gives summary, goals, detailed API, alternatives and open questions; [#4122], while not in the label sample, is a related detailed mechanism proposal. Earlier issues such as [#1356] and [#1912] often use a generic RFC template; do not copy empty sections from it.

## Recommended structure

1. Lead with a short summary of the decision sought and the problem it solves. State proposal status and code baseline when relevant.
2. Explain a concrete failure or use case, then the current Asterinas behavior and why it is insufficient. Separate current code, pending prototypes and proposed behavior.
3. State goals, constraints and non-goals. Include Linux behavior when compatibility matters, and distinguish compatibility of concepts, paths, command syntax and observable semantics.
4. Give the design overview before implementation details. Organize details by the actual mechanisms and boundaries: API/data model, execution path, control path, lifecycle, concurrency and safety. Show small examples or diagrams when they clarify behavior.
5. Explain alternatives and trade-offs, validation strategy, migration/staging and remaining questions where the topic needs them. Put outstanding decisions at the end; do not leave the core behavior unspecified.
6. Cite issues and local source documentation. Keep a separate roadmap for detailed task lists and test logs.

## Style

- Use descriptive headings tied to the subject; numbering is optional. Favor an argument that moves from problem to constraints to design to consequences.
- Make behavior testable with concrete examples, error cases, invariants and boundary conditions. Explain *why* each layer owns its part of the design.
- Use precise, conditional language for unmerged work and proposed APIs. Never describe a proposal as implemented solely because another issue describes it.
- Compare with Linux only where it affects implementation or userspace expectations. State incompatible behavior explicitly.
- Keep prose concise and self-contained. Introduce terms before using them, avoid unexplained acronyms, and keep long implementation plans in the roadmap.
- For bilingual proposals, maintain matching section order, tables, examples, decisions and links in both languages; translate meaning rather than wording. Mark version-specific source observations consistently.

## Review checklist

- Can a reader understand the motivation, proposed behavior and layer boundaries without opening linked documents?
- Are baseline, prototype, target and Linux behavior distinguished?
- Are error, privilege, concurrency and safety behaviors explicit?
- Do examples match the documented current or future interface?
- Are compatibility claims narrow enough for actual scripts and ABIs?
- Are both language versions aligned and all reference links defined?

[#4316]: https://github.com/asterinas/asterinas/issues/4316
[#3743]: https://github.com/asterinas/asterinas/issues/3743
[#3188]: https://github.com/asterinas/asterinas/issues/3188
[#1356]: https://github.com/asterinas/asterinas/issues/1356
[#1912]: https://github.com/asterinas/asterinas/issues/1912
[#4122]: https://github.com/asterinas/asterinas/issues/4122
