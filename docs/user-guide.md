# qcode user guide

This guide covers the two agent modes, subagents, keyboard shortcuts, and
database maintenance. Setup and configuration are in the [README](../README.md).

## First run

qcode reads providers and models from one `opencode.json` (`$OPENCODE_CONFIG`,
else `~/.config/opencode/opencode.json`). `qcode --help` prints the path.
Add a provider with at least one model to that file. Its API key can go in the
file or come from the environment, for example `OPENAI_API_KEY`. Without a
provider, the TUI shows a setup screen with the same steps, and `qcode serve`
exits with an error that names the file.

`qcode prompt` needs a running server. Start one with `qcode serve`, or pass
`--server <url>`.

## Agent modes

qcode has two modes. The mode decides whether the agent can delegate work.

| Mode | What the agent does |
|------|---------------------|
| `normal` (default) | Works alone with bash, and with images when the model supports them. It has no `task` tool. |
| `orchestrator` | Splits the request into jobs, starts subagents (in parallel or in the background), answers their messages, and merges their reports. |

Switch modes in any of these ways:

- TUI: `/mode normal`, `/mode orchestrator`, or `/mode toggle`. Shift+Tab toggles too. The footer shows the current mode.
- Web UI: pick the mode in the agent picker, or run `/mode toggle`.

Saved sessions from older builds map onto the two modes. `autonomous` and
`monitor` become `orchestrator`. `plan`, `build`, and empty become `normal`.

A subagent session has a fixed role and cannot change mode.

## Subagents

In orchestrator mode the agent uses the `task` tool. Each subagent is a child
session with its own history. It cannot see the lead's conversation, so the
prompt must contain every detail it needs.

| Action | What it does |
|--------|--------------|
| `run` (default) | Starts a subagent and returns its final report. Several `run` calls in one message run in parallel. |
| `run` with `background: true` | Returns a `task_id` at once. The report arrives later as a message. |
| `run` with `task_id` and `prompt` | Continues a finished subagent with its history. Use `message` for a running one. |
| `run` with `fresh: true` | Starts a new subagent although finished ones exist. |
| `status` | Lists the team, or one task. |
| `wait` | Blocks until a background task finishes or a message arrives (up to 3600 s). |
| `kill` | Stops a background task. Blocking subagents are stopped by the lead's interrupt instead. |
| `message` | Sends text to a running subagent, or to `lead`. |

### Reuse before new

The agent is told to give follow-up work to a subagent that already knows the
area. When the session has finished subagents, a `run` with neither `task_id`
nor `fresh: true` starts nothing: it returns the list of subagents to choose from.

In the chat, each call shows what happened: **New**, **Continued**, **Message**,
**Wait**, **Team status**, **Stop**, or **Reuse check** (the list was returned).

### Retries

A subagent that fails with a transient provider error (rate limit, overload,
5xx, or timeout) is resumed in the same session up to two times, after 2 s and
then 4 s. Other errors are reported at once.

### Kill and status

- A kill requested before the subagent returns marks the task **killed**. Its partial output is kept, and the report says so.
- If the subagent finished before the kill arrived, the task stays **done**.

Status names:

| Status | Meaning |
|--------|---------|
| running | Still working. |
| done | Finished with a report. |
| error (Failed in the web UI) | Ended with a provider or runner error. |
| interrupted | Ended with no final answer, for example after a crash. |
| killed | Stopped by `kill` before it returned. |
| saved (web UI) | A stored subagent session that is no longer live. |

In the TUI, press `k` on the Subagents tab (with an empty prompt) to stop the
selected running subagent. In the web panel, a running row has a Stop button. Both call
the same kill. The kill aborts the subagent's in-flight provider request, so the row turns
killed within about a second. The panel updates from the lead's event stream while the
lead's turn runs, and falls back to a 10 s refresh while a row is still running (for a
subagent that outlives the turn). The `kill` action does the same from the lead.

The TUI Subagents tab shows the total and the count per status, for example
`SUBAGENTS (3) · 1 running · 1 failed · 1 done`. The web panel shows the same
counts as a summary line under the heading.

### Opening a subagent

- TUI: open the Subagents tab and click a task. Press Esc to return to the parent.
- Web UI: click a subagent in the panel. The banner's **Back to parent** button returns you.

### Stopping a turn

Esc aborts the running turn in the TUI. A second Esc forces the UI to stop. In
the web UI, Escape cancels the active generation. Background subagents keep
running when the lead's turn ends. Stop one with `kill`.

A cancel (Esc, or `POST /session/<id>/cancel`) also stops the lead's subagents, blocking
and background, and their in-flight requests are cut. Each stops within about a second,
and a stopped blocking subagent is recorded as killed.

## Custom instructions

qcode loads instruction files and appends them to the system prompt of the
orchestrator, normal, and subagent agents:

| Scope | File |
|-------|------|
| global | `~/.config/qcode/AGENTS.md`, then `~/.config/opencode/AGENTS.md` |
| project | the nearest `AGENTS.md` (else `CLAUDE.md`) from the workspace up to the git root, never above `$HOME` |
| config | every path in the top-level `"instructions": ["..."]` array of `opencode.json` (`~` and workspace-relative paths expand) |

Files are read fresh on every turn, deduplicated by canonical path, and each
is capped at 32 KiB (a `[truncated]` marker is appended). Missing files are
skipped. The files are not committed anywhere by qcode; they are plain
Markdown you own. Use `GET /session/:id/system-prompt` (or the WebUI
`/prompt` command) to see the exact assembled prompt.

## Built-in prompts

The built-in prompt texts live as plain Markdown files in the repository under
`libqcode/prompts/`:

| File | Used for |
|------|----------|
| `orchestrator.md` | orchestrator-mode identity |
| `normal.md` | normal-mode identity |
| `subagent.md` | subagent intro and bullets |
| `subagent-rules.md` | the `### Rules` block every subagent prompt carries |
| `compaction.md` | the compaction (handoff summary) directive |

They are embedded into the binary at build time, so editing one triggers a
rebuild and installed copies ship only the binary. Any of them can be
overridden without a rebuild: put a file with the same name in
`$QCODE_PROMPTS_DIR` when that variable is set, otherwise in
`~/.config/qcode/prompts/`. An override is re-read on every turn (no restart)
and applies to every session; files are capped at 64 KiB. As usual for
Markdown, one trailing newline is not part of the text.

`subagent.md` is a template. `{{task_id}}`, `{{provider}}` and `{{model}}`
expand to the subagent's session id and model, and `{{description_line}}`
expands to `Task: <description>` on its own line, or to nothing when the task
has no description.

Use `GET /session/:id/system-prompt` (or the WebUI `/prompt` command) to see
the assembled prompt and the `prompt_parts` list, which names each part and
says whether it came from `builtin` or from an override file.

## Keyboard shortcuts (TUI)

| Key | Action |
|-----|--------|
| Enter | Send the prompt. |
| Alt+Enter | New line in the prompt. |
| Shift+Tab | Toggle normal and orchestrator mode. |
| Esc | Close the open popup, leave a subagent view, or abort the running turn. |
| F3 | Copy mode. Mouse tracking is off, so the terminal can select text. Press again to turn it back on. |
| Ctrl+P | Command palette. |
| Ctrl+E (Mac: Cmd+E) | Web UI, open markdown file: switch between editing and preview at the same scroll position. |

Slash commands include `/mode` (or `/agent normal|orchestrator|toggle` in the web UI), `/compact [N]` (keeps the last N messages, default 4), `/help`, and `/stop`.

## Database maintenance

Space freed by deleted data stays in the database file until it is rewritten.
To reclaim it, run:

```sh
qcode db compact
```

The command prints the size before and after, in bytes. It needs the write
lock. If another qcode process is writing to the database, it refuses with
`another qcode process is using ...`, exits with status 1, and leaves the file
unchanged. A qcode process that is open but idle does not block it. Close the
other process (or stop `qcode serve`) and run the command again.

## Running the server on your network

`qcode serve` listens on `127.0.0.1` only by default. Only programs on the same
machine can reach it, and a web page in your browser cannot, because requests
from other sites are refused.

To reach the server from another machine, bind a network address:

```sh
qcode serve --host 0.0.0.0 --port 9080
```

That bind is open: every program that can route to this machine can use the API
and the WebUI. To require a token, set `QCODE_SERVER_TOKEN`:

```sh
QCODE_SERVER_TOKEN=$(openssl rand -hex 24) qcode serve --host 0.0.0.0 --port 9080
```

- The token is optional, including on a non-loopback bind.
- The token may use only letters, digits, `-`, `.`, `_` and `~`, because it goes
  into a URL.
- At startup the server prints a sign-in line such as
  `Sign in: http://<this-machine-address>:9080/?token=…`. Replace the placeholder
  with this machine's address on your network.

Signing in in a browser:

1. Open the sign-in URL. The server exchanges the token for a cookie and
   redirects to the same page without the token in the address bar.
2. If you open the page without the cookie (for example after a restart), you
   land on the sign-in page. Paste the token there.

The cookie is `HttpOnly` and `SameSite=Strict`, so page scripts cannot read it and
other sites cannot send it. Its value is random for each server start, not the
token itself, so restarting the server signs every browser out.

API clients send the token instead of the cookie:

```sh
curl -H "Authorization: Bearer $QCODE_SERVER_TOKEN" http://<host>:9080/api/version
```

`/health` and `/api/health` need no token, so load balancers and status checks
still work.

Limits to know about:

- The token and the cookie travel over plain HTTP. On a network you do not
  trust, put the server behind a reverse proxy that terminates TLS, or use an
  SSH tunnel, before you sign in.
- The token is printed to the terminal at startup and is never written to the
  server logs.
- Restarting the server with a new token signs out every browser.

## Tool process memory limits

The `bash` tool runs commands that the agent starts (builds, test runners, dev
servers, browsers). On Linux, when a systemd user manager is reachable, each
command runs in its own transient systemd scope instead of the server's
cgroup. A runaway command is then OOM-killed inside its own scope, or reclaimed
by systemd-oomd as the heaviest cgroup, while the server keeps running.

The scope is enabled only when all of these hold: Linux,
`systemd-run` is on `PATH` (or at `/usr/bin/systemd-run`), and
`$XDG_RUNTIME_DIR/systemd/private` or `$XDG_RUNTIME_DIR/bus` exists. The first
use probes `systemd-run --user --scope ... true`; if the probe fails, the tool
falls back to a plain `sh -c` child. These environment variables tune it:

- `QCODE_TOOL_SCOPE=0` disables scopes (the fallback is the old behaviour:
  children are charged to the server's cgroup).
- `QCODE_TOOL_MEMORY_MAX` sets the scope's `MemoryMax`; default `60%` of
  physical RAM.
- `QCODE_TOOL_SWAP_MAX` sets the scope's `MemorySwapMax`; default `1G`.

The server unit's own `MemoryHigh`/`MemoryMax` still bound the server process
and any unscoped fallback commands.
