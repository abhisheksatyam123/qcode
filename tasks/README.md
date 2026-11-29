# tasks/

One folder per unit of work: `tasks/<YYYY-MM-DD>-<slug>/`.

- `todo.md` is the task's single source of truth: header bullets (`Status`,
  `Created`, `Goal`), then `## Tasks`, `## Systems`, `## Result` and an
  append-only `## Log` last.
- `artifacts/` holds screenshots, probes, logs and handoffs the task produced.
  Logs (`*.log`) are gitignored; screenshots and scripts are tracked.
- `notes/` holds longer research too big for `## Systems`.
- `index.md` lists every task with its status and the commit that closed it.

Rule of thumb: a fact in `## Systems` must be backed by source (`file:line`), a
command's output, or a document. Rewrite `## Systems` in place; never append
history there -- history goes to `## Log`.
