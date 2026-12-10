---
name: document-writing-style
description: Apply this repository's documentation style when writing or editing Markdown documents. Prefer Markdown reference links over inline links, especially for issue and pull request references.
---

# Documentation writing style

Use this skill when creating or editing Markdown documentation in this repository.

## Paragraphs and lists

- Avoid project numbering in document headings unless the headings describe an explicitly ordered sequence of steps. Prefer descriptive headings for sections that can be read independently.

- When a paragraph contains a clear sequence, dependency, or set of parallel points, introduce the overall point in a short sentence and express the parts as a numbered or bulleted list. Use numbers when order matters; otherwise use bullets.
- Give each item a short statement of its main point, then explain the reason, behavior, or consequence within that item. Keep the items parallel in scope and wording so readers can follow the progression.
- Do not turn every sentence into a list. Keep connected reasoning in prose when splitting it would obscure the argument. Avoid repeating the same stage or condition in both prose and a list.
- In bilingual documents, preserve the same list structure and substantive points in each language.

## Links

- Prefer Markdown reference links over inline links, especially for GitHub issues and pull requests.
- In headings, render issue numbers as inline code rather than reference links: write ``## `#123` Title`` rather than `## [#123] Title`. In this project's mdBook rendering, a heading containing `[#123]` may fail to render. Keep the linked `[#123]` form in surrounding prose.
- Write simple GitHub issue and pull request references directly as `[#number]` in the prose and define them as `[#number]: URL`. Do not use semantic reference labels such as `[dynamic-debug-issue]` for a plain issue number. For example:

  ```markdown
  The implementation is tracked in [#123].

  [#123]: https://github.com/org/repo/issues/123
  ```

- Reuse a reference definition when the same destination appears more than once.
- Use descriptive labels for non-issue links and place their definitions with the document's references.
- Keep relative links to nearby repository documents as reference links where practical.
- Check that every reference-style link has a matching definition and that definitions point to the intended destination.

## Chinese emphasis in mdBook

- When bold Chinese text ends with a full-width colon and is followed by Chinese prose, put a space before the opening `**` and after the closing `**`: ` **要点：** 说明`. The compact form `**要点：**说明` may render incorrectly in this project's mdBook setup.
- Apply the same spacing inside list items, after the list marker (for example, `-  **要点：** 说明` or `1.  **步骤：** 说明`).
