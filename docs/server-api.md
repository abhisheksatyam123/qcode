# `qcode serve` HTTP API

Unversioned JSON API served by `qcode serve` (default port 9080). WebUI static files are mounted at `/` when present:
`vendor-*` files are sent with `Cache-Control: public, max-age=86400` (one day; the names carry no version), all others
(`index.html`, `app.js`, `style.css`, ...) with `Cache-Control: no-cache`.

`GET /api/version` returns `{"name":"qcode-server","version":"<PROJECT_VERSION>"}`. `qcode-server` remains the service/backend identifier even though it is started with `qcode serve`.

## System

| Method | Path | Notes |
|--------|------|--------|
| GET | `/health`, `/api/health` | `{"status":"ok"}` |
| GET | `/api/version` | server name + version |
| GET | `/providers` | provider/model catalog from config |

## Sessions & Generation

| Method | Path | Notes |
|--------|------|--------|
| POST | `/sessions` | Create a new session with provider, model, workspace, and optional title |
| GET | `/sessions` | List parent sessions; `?include_subagents=1` includes child rows; `&parent_session_id=<id>` scopes to parent |
| GET | `/tasks` | Live `TaskTool` subagent registry (`metadata.tasks`); `?parent_session_id=<id>` scopes to parent session |
| GET | `/session/last` | Last active session metadata and message history; `?messages=0` omits `messages` |
| GET | `/session/:id/system-prompt` | Exact system prompt generate would send for the session: identity + tools + instruction files, the per-turn orchestrator text, and the loaded instruction files (metadata only). See [Session system prompt](#session-system-prompt) |
| GET | `/session/:id` | Session metadata (includes subagent rows, `agent_mode`, `reasoning_mode`, `parent_session_id`) plus `generating`, `turn`, `message_count`, `updated_at`; no history, cheap to poll |
| POST | `/rename` | Edit session name and/or workspace: `{"session_id": "...", "title": "...", "workspace": "..."}` (title and workspace optional, at least one) |
| POST | `/session/cancel` | Stop the running turn: `{"session_id": "..."}`; also `POST /session/:id/cancel` (alias `/abort`) |
| POST | `/session/:id/mode` | Set agent mode: `{"agent_mode": "plan"|"orchestrator"}` |
| DELETE | `/session/:id` | Permanently delete session and cascade delete all messages |
| POST | `/session/:id/clear` | Truncate message history for a session |
| GET | `/session/:id/messages` | List historical messages for session |
| POST | `/session/:id/compact` | Summarize/compact session context with LLM (the session's provider/model, resolved as for generate); optional `{"keep": N}`. See [Compaction](#compaction) |
| GET | `/session/:id/stats` | Session statistics read from persisted rows (a running turn's tool calls are saved as they happen). See [Session stats](#session-stats) |
| GET | `/session/:id/logs` | Retrieve isolated session logs; optional `?raw=1` or `?lines=N` |
| GET | `/logs` | Retrieve server unscoped log; optional `?raw=1` or `?lines=N` |
| POST | `/session/:id/generate` | NDJSON stream of generation bus events (tokens, tool calls, results); see [Generation turns](#generation-turns) |
| DELETE | `/session/:id/queue` | Withdraw prompts the running turn has not taken yet: `{"text": "..."}` drops that prompt, empty body drops all |
| POST | `/generate` | Legacy single-turn generate: `{"session_id": "...", "text": "..."}` |

### Session stats

`GET /session/:id/stats` returns the session row counts (`message_count`,
`user_messages`, `assistant_messages`, `tool_calls`, `prompt_tokens`,
`completion_tokens`, `total_tokens`, `total_tool_time_ms`) plus:

- `usage`: every model call of the session (turn steps, compaction, step-cap
  summaries; subagent calls count in their child session). Totals
  `model_calls`, `input_tokens` (whole prompts incl. cache), `cache_read_tokens`,
  `cache_write_tokens`, `uncached_input_tokens`, `output_tokens`,
  `reasoning_tokens`, `cache_hit_pct`; latency `avg_call_ms`, `avg_ttft_ms`,
  `output_tok_per_s`, `model_ms_max`/`_last`; `last_input_tokens`,
  `last_effort`, `last_variant`; `cost` (`input`, `cache_read`, `cache_write`,
  `output`, USD), `priced_calls`, `unpriced_calls`, `legacy_calls`; `by_model`
  keyed `"provider/model"` with the same token and cost fields; and
  `session_cost` {`total`, `available`, `estimated`, `unpriced_calls`,
  `legacy_calls`, parts}. Each call is priced when it runs at its model's
  `cost` from opencode.json; an all-zero `cost` is a free model.
- `model_info`: the session model's config (`context_window`, `output_limit`,
  `max_tokens`, `cost`, `thinking`, `reasoning_default`, `variants`), or `null`.
- `context`: `{"used": <last prompt tokens>, "window": <limit.context, 0 = unknown>}`.

### Compaction

`POST /session/:id/compact` replays the conversation as the next turn would send it
(history after the latest summary, the turn's system prompt, tool schemas, output budget
and the session variant's thinking settings) with the compaction directive as the final
user message, so the summarizer reuses the provider's prompt cache of the last turn. The
variant is the session's `reasoning_mode`, stored by every generate call (override with
`{"reasoning_mode": ...}`). The summary replaces the history with a handoff note plus the
last `keep` messages and is written next to the active task's other outputs: `<workspace>/tasks/<folder>/artifacts/handoff-<id>.md` in the per-task layout, `<workspace>/scratchpad/handoff-<id>.md` for legacy workspaces; the call
is billed in the session's `usage`.

Automatic compaction runs inside a turn (see README, `compaction` in opencode.json): the
stream gets `{"type":"backend.conversation.compacted","text":<continuation message>,
"note":...,"tokens_before":N,"tokens_after":N,"threshold":N,"todo_path":...}`, the
session gains a `System` note and a `User` row holding the summary (later turns read
history from it), and the turn continues.

### Generation turns

A turn runs on the server and persists itself (user prompt, reasoning, tool calls/results,
assistant reply) whether or not an HTTP client stays attached; the NDJSON stream only
mirrors it. Every stream line carries `"turn": <id>`; ids are unique across sessions and
restarts, so a client drops lines whose `turn` is not the one it follows (e.g. late events
of a turn it stopped).

- `POST /session/:id/generate {"text": ...}` when idle starts a turn. The stream opens with
  `{"type":"session.started","turn":N}` and ends with `generation.complete`
  (`error` set when the turn failed).
- `provider` / `model` (id or name) default to the session's stored ones, then to the first
  configured provider. `agent_mode` and `reasoning_mode` (default `"off"`) are stored on
  the session (`GET /session/:id`) and reused by `/compact`. A provider that is given or stored but not configured is rejected with
  **400** `{"error":"provider '<p>' is not configured","providers":["<id>",...]}` (also for
  `/compact`); an unknown model falls back to the provider's first model (logged).
- The same call while a turn runs returns **202** `{"queued":true,"turn":N}`: the running
  turn takes the prompt at its next model request and emits
  `{"type":"backend.user.message.injected","text":...}` on its stream (the reply so far
  and the prompt are persisted at that point). Attachments are rejected with **409**.
  A turn being stopped is awaited first (up to 10 s, then **409**), so a prompt sent right
  after Stop starts a new turn.
- `{"resume": true}` reattaches to the running turn (reload, dropped stream, other tab).
  It opens with `{"type":"session.snapshot","messages":[...],"reasoning_text":...,
  "assistant_text":...}` — the persisted history plus the turn's not-yet-persisted text —
  followed by the turn's later events, with no gap or overlap between the two. When nothing
  runs it returns only `generation.complete`.
- `POST /session/:id/cancel` sets the turn's abort flag, drops its queued prompts and waits
  briefly (≤ 3 s) for it to end; the partial reply is persisted.

### Session Endpoints Detail

#### Create Session (`POST /sessions`)
Creates a session row in SQLite and returns the generated UUID and resolved display title.

- **Request Body**:
  ```json
  {
    "provider": "anthropic",
    "model": "claude-sonnet-4-6",
    "workspace": "/home/user/project",
    "title": "My Feature Project"
  }
  ```
  *Note*: `custom_id` is supported as an alias/fallback for `title`. If `title` is omitted, the title defaults to `"Session - <model>"`.

- **Response (200 OK)**:
  ```json
  {
    "id": "3f6e4a2d-8b1c-4f9e-9d2a-1c5e7b3a9f0d",
    "workspace": "/home/user/project",
    "title": "My Feature Project"
  }
  ```

- **Error (400 Bad Request)**:
  ```json
  {"error": "provider and model required"}
  ```

#### List Sessions (`GET /sessions`)
- **Query Parameters**:
  - `include_subagents` (optional, boolean `1` or `true`): Include child/delegated subagent sessions.
  - `parent_session_id` (optional, string): Scope listed sessions to subagents of a specific parent.

- **Response (200 OK)**:
  ```json
  [
    {
      "id": "3f6e4a2d-8b1c-4f9e-9d2a-1c5e7b3a9f0d",
      "title": "My Feature Project",
      "workspace": "/home/user/project",
      "provider": "anthropic",
      "model": "claude-sonnet-4-6",
      "agent_mode": "orchestrator",
      "reasoning_mode": "off",
      "parent_session_id": ""
    }
  ]
  ```

#### Edit Session (`POST /rename`)
Changes the session name, its workspace directory, or both.
- **Request Body** (`title` and `workspace` are optional; at least one is required):
  ```json
  {
    "session_id": "3f6e4a2d-8b1c-4f9e-9d2a-1c5e7b3a9f0d",
    "title": "Refactored Core Module",
    "workspace": "~/project/core"
  }
  ```
- `workspace` is trimmed, `~` expands to `$HOME`, and the result is normalized (no trailing `/`). It must be an absolute path to an existing directory. Later turns, uploads and the Files view use the new directory.
- **Response (200 OK)**: the stored values.
  ```json
  {"ok": true, "id": "3f6e4a2d-...", "title": "Refactored Core Module", "workspace": "/home/user/project/core"}
  ```
- **Errors**: `400` `title or workspace is required`, `workspace must be an absolute path`, `workspace not found: <path>`; `404` `session not found` (when `workspace` is given); `409` `cannot change workspace while a turn is running`.

#### Session system prompt

`GET /session/:id/system-prompt`

Returns the full prompt for the session's stored agent mode, as the next
generate turn would send it. `system_prompt` is the identity, tool contract,
and the [user/project instruction files](user-guide.md#custom-instructions);
`turn_prefix` is the runtime context `turn_prefix.cpp` appends to the end of
the system prompt (orchestrator: the model catalog; every mode: the
environment block). It is sent once per request as part of the system prompt,
not added to the history.
`prompt_parts` lists the built-in prompt files the prompt was assembled from
(`orchestrator`, `normal`, `subagent`, `core-rules`, `subagent-rules`) with
each part's source: `"builtin"` for the text
embedded in the binary, or the absolute path of a runtime override file (see
[Built-in prompts](user-guide.md#built-in-prompts)).
`instructions` lists the loaded files without their content.

- **Response (200 OK)**:
  ```json
  {
    "session_id": "3f6e4a2d-8b1c-4f9e-9d2a-1c5e7b3a9f0d",
    "agent_mode": "orchestrator",
    "workspace": "/home/user/project",
    "system_prompt": "### Identity\n\nYou are the Lead Orchestrator...",
    "turn_prefix": "\n\n### Models for subagents (from opencode.json)\n...",
    "prompt_parts": [
      {"name": "orchestrator", "source": "builtin"},
      {"name": "core-rules", "source": "builtin"}
    ],
    "instructions": [
      {"path": "/home/user/.config/qcode/AGENTS.md", "scope": "global",
       "bytes": 812, "truncated": false},
      {"path": "/home/user/project/AGENTS.md", "scope": "project",
       "bytes": 2310, "truncated": false}
    ]
  }
  ```

- **Error (404 Not Found)**:
  ```json
  {"error": "session not found"}
  ```

## Filesystem (Session Workspace)

| Method | Path | Description |
|--------|------|-------------|
| GET | `/session/:id/files` | Git changes in the session workspace: `files` (porcelain status + per-file `insertions`/`deletions`), counts, and `diff` against `HEAD`. Runs `git add -N .` so untracked files show in the diff. `diff` is cut at 512 KiB (whole lines); `diff_truncated` is then `true` |
| GET | `/session/:id/fs/list` | List directory contents (`?path=...`) |
| GET | `/session/:id/fs/search` | Search workspace tree by path substring (`?q=...&limit=...`); returns `results` (`name`, `type`, `path`, `size`) and `truncated`. Skips hidden entries and common generated dirs (`.git`, `node_modules`, `build`, …); bounded walk |
| POST | `/session/:id/fs/copy` | Copy a file/folder into a directory: JSON `{source, dest_dir}`. Destination keeps the source basename; if it exists, a ` (copy)` / ` (copy 2)` suffix is used instead of overwriting. Returns `dest`, `name`, `renamed` |
| GET | `/session/:id/fs/read` | Read file text content (`?path=...`) |
| GET | `/session/:id/fs/raw` | Stream raw binary file (`?path=...`) |
| PUT | `/session/:id/fs/write` | Write file content (`?path=...`) |
| POST | `/session/:id/fs/create` | Create a new empty file or folder: JSON `{path, type: "file"\|"dir"}`. Missing parent folders are created; returns `409` if the path already exists |
| POST | `/session/:id/fs/upload` | Upload a file from the browser into a workspace folder: query `dir` (relative target folder, optional) and `name` (relative file path, may contain subfolders), raw body is the file bytes. 25 MiB cap; parent folders are created; collisions become `name-2.ext`, etc. |
| POST | `/session/:id/fs/delete` | Delete a file or folder (recursive): JSON `{path}`. The workspace root cannot be deleted; a symlink is unlinked itself, never followed. Returns `path`, `type`, `removed` |
| GET | `/session/:id/fs/exists` | Check file existence (`?path=...`) |

*Security*: Absolute paths, null bytes, and path escapes outside the session's workspace root are strictly rejected. File read payloads are capped at 2 MiB.

## Images

### Image attachments on generation

`POST /session/:id/generate` accepts an optional `attachments` array; each image rides
the user message in the provider's own format (OpenAI `image_url` data URL / Responses
`input_image`, Anthropic base64 `image` block, Gemini `inlineData`):

```json
{
  "session_id": "...",
  "text": "Describe this screenshot",
  "attachments": [
    {"path": "docs/diagram.png", "description": "architecture draft"},
    {"mime_type": "image/png", "data": "<base64>"}
  ]
}
```

`path` resolves against the session workspace (or absolute) and loads like the agent's
`image` tool: png/jpeg/webp/gif, max 3.75 MB. Raw `data` requires `mime_type` (`image/*`,
max 10 MiB decoded). Attachments persist in the session history across reloads and
compaction.
