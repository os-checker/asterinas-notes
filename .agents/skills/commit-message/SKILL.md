---
name: commit-message
description: Use when composing commit subjects for changes in this repository. Applies the project’s path-based commit subject convention.
---

# Project commit messages

When creating a commit in this repository, choose the subject prefix from the changed file paths:

1. **One changed file:** start with that file’s stem (filename without extension), followed by a colon and a concise description.
   - Example: changing `src/a/b.md` → `b: 补充实现说明`
2. **Multiple changed files:** start with the closest common parent directory of the changed files, followed by a colon and a concise description.
   - Example: changing `src/a/b.md` and `src/a/c.md` → `a: 补充相关说明`
3. **Common parent is the project root:** use a conventional, meaningful type prefix such as `fix:`, `chore:`, or `feat:`. Avoid `docs:` because this repository is itself documentation-focused and that prefix adds no useful scope.

Keep the description specific to the change. Use the nearest shared directory name for scoped multi-file changes; do not use a broader ancestor when a closer common parent exists.
