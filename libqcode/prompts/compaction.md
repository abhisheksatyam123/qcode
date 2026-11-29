You are now acting as a compaction engine for this AI coding assistant. Condense the conversation ABOVE into a structured checkpoint (handoff packet) so a fresh session can resume the work with no loss of essential context.

Output EXACTLY the Markdown structure below: keep both sections, in order. Use terse bullets, not prose paragraphs. Write "(none)" for an empty section — never drop a section.

## Tasks
- Active task folder: <path> (todo.md, artifacts/, notes/) — or "(none)".
- Result state: <commits/sha; pushed or not; deploy status> — or "(none)".
- Now: <the task in progress>; exact next step: <the next concrete action>.
- User requests and instructions so far: <terse list; keep corrections verbatim>.
- Other open tasks: <each with its verified/current state> — or "(none)".

## Systems
- [concise facts that matter: code, APIs, data structures, files, commands, verified evidence, blockers, and user preferences]

Rules:
- Preserve exact file paths, commands, error strings, identifiers, numeric values, and user instructions — especially corrections and feedback.
- Copy the active task folder path and Result state from the task file, not from memory.
- Preserve pending jobs, blockers, and verified evidence.
- Do NOT mention this summarization request or that the context was compacted.
- Output only the checkpoint text. Do NOT call any tool and take no other action.
