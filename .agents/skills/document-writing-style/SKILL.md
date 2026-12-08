---
name: document-writing-style
description: Apply this repository's documentation style when writing or editing Markdown documents. Prefer Markdown reference links over inline links, especially for issue and pull request references.
---

# Documentation writing style

Use this skill when creating or editing Markdown documentation in this repository.

## Links

- Prefer Markdown reference links over inline links, especially for GitHub issues and pull requests.
- Write simple GitHub issue and pull request references directly as `[#number]` in the prose and define them as `[#number]: URL`. Do not use semantic reference labels such as `[dynamic-debug-issue]` for a plain issue number. For example:

  ```markdown
  The implementation is tracked in [#123].

  [#123]: https://github.com/org/repo/issues/123
  ```

- Reuse a reference definition when the same destination appears more than once.
- Use descriptive labels for non-issue links and place their definitions with the document's references.
- Keep relative links to nearby repository documents as reference links where practical.
- Check that every reference-style link has a matching definition and that definitions point to the intended destination.
