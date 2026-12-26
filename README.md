# qcode

C++20 toolkit for AI-powered coding agents. One `qcode` binary provides an interactive TUI, a headless HTTP/WebUI server, and a one-shot prompt client. Providers come from `opencode.json` (OpenAI, Anthropic, OpenCode Zen/Go, OpenRouter, Antigravity, and others).

## Installation

### Prebuilt release (Linux x86_64, macOS arm64)

```bash
curl -fsSL https://raw.githubusercontent.com/abhisheksatyam123/qcode/main/scripts/install.sh | sh
```

This installs the latest tagged release to `~/.qcode/<version>/` and links `qcode` into `~/.local/bin`. Set `QCODE_VERSION=v0.2.0` to pin a version. Each download is checked against the release's `SHA256SUMS`. Run `qcode --version` to see the tag and commit.

The binary uses the system OpenSSL, so install it first:

- **Debian/Ubuntu:** `sudo apt-get install libssl3`
- **Fedora/RHEL:** `sudo dnf install openssl-libs`
- **macOS:** `brew install openssl@3`

After installing, `install.sh` checks the binary's libraries with `ldd` (Linux) or `otool -L` (macOS) and prints the missing ones with the command to install them. The install still completes.

### Building from source

You will need:

- A C++20 compatible compiler (`gcc` 12+, `clang` 14+, or MSVC)
- CMake 3.16+ (3.21+ for CMake presets)
- [uv](https://docs.astral.sh/uv/) (for the build script)
- OpenSSL development headers
- Ninja (used by the build script)

Clone with submodules:

```bash
git clone --recursive <repo-url>
cd qcode
```

## Building & Running

### Build

```bash
# Debug build (default) — libqcode + unified qcode app → build/host-debug/
uv run scripts/build.py

# Release build → build/host-release/
uv run scripts/build.py --mode release
```

Or with CMake presets:

```bash
cmake --preset host-debug
cmake --build --preset host-debug --parallel --target qcode
```

The application is one target. `-DQCODE_BUILD_APP=OFF` builds only the shared libraries for embedding.

Binary (debug preset):

| Target | Path |
|--------|------|
| `qcode` | `build/host-debug/apps/qcode/qcode` |

The binary has three modes: `qcode [tui]`, `qcode serve`, and `qcode prompt`. `apps/webui` (Vite) is served by `qcode serve`; see [docs/building.md](docs/building.md).

Headless code should link `qcode::engine`. The TUI mode links `qcode::ui` (FTXUI).

### Configuration

TUI and server modes load providers from a single `opencode.json`:

- `$OPENCODE_CONFIG` if set
- otherwise `~/.config/opencode/opencode.json` (`$XDG_CONFIG_HOME/opencode/opencode.json` when XDG is set)

Set provider API keys via environment variables (e.g. `OPENAI_API_KEY`, `ANTHROPIC_API_KEY`) or in that file’s provider options.

All HTTPS traffic, including OpenCode Zen (`opencode.ai`), uses the system
OpenSSL through the same httplib client as every other provider.

OpenCode Go is a separate provider id, `opencode-go`, backed by
`https://opencode.ai/inference/go/v1`. Keep the Go subscription key in
`opencode.json` under the provider's `options.apiKey` (an
`OPENCODE_GO_API_KEY` environment variable is also honored as a fallback). Go
ids are sent verbatim (`hy3`, `longcat-2.0`,
`muse-spark-1.2-contributor`, ...) and each model is routed to its native wire
API (`chat/completions`, `responses`, `messages`, or Google
`generateContent`). Keep Go keys out of the keyless `opencode`/`/zen/v1` free
pool: `/zen/v1` is the pay-as-you-go pool and answers a Go key with
"Insufficient account funds", while attaching a Go key to the free pool makes
the free models return 429 `FreeUsageLimitError` and triggers a needless
failover. The stats screen's **Subscription limits** section shows the
Go subscription's rolling, weekly, and monthly usage (with reset times)
read live from `GET https://opencode.ai/inference/go/v1/usage`, alongside
Antigravity, Codex, and Anthropic.

OpenCode free models are the keyless `opencode` provider (Zen): qcode fills
in `https://opencode.ai/zen/v1` when `baseURL` is omitted and sends
`Bearer public` plus the OpenCode client headers, so no API key is needed.
List them with explicit `cost` 0 and `tool_call: true` (limits/efforts from
`GET https://opencode.ai/zen/v1/models`); the free pool verified 2026-12-15
is `big-pickle`, `mimo-v2.6-flash-free`, `deepseek-v4.1-flash-free`,
`iceman-free`, `nemotron-3.5-super-vl-free`, `nemotron-3.5-lightning-free`,
`hy4-flash-free`, `flint-v1.1-free`, `subq-savant-1.4-free` and
`muse-ember-1.1-free` (the last two are `responses` models; set
`"protocol": "responses"` or qcode routes them automatically). Retired ids
(`flint-40b-free`, `seaglass-alpha-free`, …) are dropped from the picker and
old sessions are remapped onto live free ids.

For an opt-in example containing Muse Ember and DeepSeek, see
[docs/opencode-zen-free.json](docs/opencode-zen-free.json). Merge its two model
entries into the existing `provider.opencode.models` object in your
`opencode.json`; do not replace the whole file or existing provider/model
entries. The example uses no key or custom headers. Although these models are
listed as free, verification returned HTTP 429 for both through direct
keyless HTTP and through the isolated official OpenCode CLI, both with and
without a proxy. Availability is therefore not guaranteed.

```jsonc
{
  "provider": {
    "opencode-go": {
      "name": "OpenCode Go",
      "options": {
        "baseURL": "https://opencode.ai/inference/go/v1",
        "apiKey": "oc_sk_your_go_key"
      },
      "models": {
        "glm-5.3-flash": {
          "tool_call": true,
          "reasoning": true,
          "reasoning_efforts": ["low", "high", "max"],
          "limit": { "context": 1000000, "output": 131072 }
        },
        "claude-haiku-5-5": {
          "tool_call": true,
          "reasoning": true,
          "thinking": { "type": "adaptive", "display": "summarized", "allow_off": false },
          "limit": { "context": 1000000, "output": 128000 }
        }
      }
    }
  }
}
```

Model behaviour lives in the same file, not in code. Per model, or once under
`model_defaults` at the top level (every provider) or per provider. Defaults
merge into each model with JSON merge-patch rules: top level, then provider,
then the model; model keys win and `null` removes an inherited key:

```jsonc
{
  // Every provider's models: default request size (capped by limit.output).
  "model_defaults": { "max_tokens": 32000 },
  "provider": {
    "anthropic": {
      "model_defaults": {
        // Claude wire form: "adaptive" = thinking{adaptive,display} + output_config.effort,
        // "enabled" (or unset) = thinking{enabled,budget_tokens}. allow_off=false hides Off.
        "thinking": { "type": "adaptive", "display": "summarized", "allow_off": false },
        // /variant picker, in order. Each key is the id; effort defaults to the id.
        "variants": {
          "low": {}, "medium": {}, "high": { "max_tokens": 32000 },
          "xhigh": { "max_tokens": 64000 }, "max": { "max_tokens": 64000 },
          "ultra": { "label": "Ultra", "effort": "max", "max_tokens": 128000,
                     "prompt": "Extra system instruction while ultra is active",
                     "description": "Max effort + 128k output" }
        }
      },
      "models": {
        "claude-opus-5-5": {
          "reasoning_default": "high",
          "limit": { "context": 1000000, "output": 128000 },
          // USD per 1M tokens; the Stats tab and header cost use these only.
          "cost": { "input": 4, "output": 20, "cache_read": 0.2, "cache_write": 5 }
        }
      }
    }
  }
}
```

Variant fields: `effort` (wire value), `max_tokens` (raises the request,
capped by `limit.output`), `budget_tokens` (budget-form models), `prompt`,
`label`, `description`, `disabled`. A plain `"reasoning_efforts": [...]` list
still works for models without a `variants` object.

Thinking tokens and text: every provider's reasoning tokens are counted and
shown in the Stats tab, the header and the logs. Models on the Responses
transport (`"protocol": "responses"`) only return *readable* thinking when a
summary is asked for, so qcode sends `reasoning.summary` automatically for any
model with `"reasoning": true`. Override it per model (or per
`model_defaults`) with `"reasoning": { "summary": "auto" | "concise" |
"detailed" | "none" }`; `"none"` sends no summary and leaves you with the
token count only.

Sampling: a model's `"temperature"` (a number, or `false` to send none) and
`"top_p"` (also accepted under its `"options"`) override the built-in model
family defaults, which apply only when the config is silent.

Limits and request size:

- `limit.context` is the only source of a model's context window. Models
  without one show no context percentage and skip automatic compaction; the
  window is never guessed from the model name.
- `max_tokens` is the default request size, capped by `limit.output`. Without
  it the request asks for `limit.output`, and with neither the provider's own
  default applies. There is no built-in cap. Subagents use the same budget;
  a model missing from the catalog uses the lead model's budget.

Session titles: like opencode, a new session is named from its first prompt
by the session's own model.
`/rename` or a title given to `/new` is never replaced.

Agent modes: exactly two, switched with `/mode [normal|orchestrator]` or
Shift+Tab in the TUI (the mode picker / `/mode` in the Web UI, `agent_mode` on
the server routes). The mode is stored per session; new sessions start in
`normal`.

- `normal`: one agent does the work itself with bash (and image). No `task`
  tool and no model catalog in the prompt, so every request is smaller.
- `orchestrator`: the lead manages subagent sessions. It sees every
  opencode.json model in its prompt, splits the request into jobs, starts one
  subagent per job with the `task` tool (in parallel, or in the background),
  answers their messages and merges their reports.

Subagents are child sessions, not a mode. They can list the team, message the
lead or a sister, and start sisters; messages and background reports are
delivered before the recipient's next step. Sessions saved with the retired
`autonomous`/`monitor` modes open as `orchestrator`, and `plan` as `normal`.

Automatic compaction: like Claude Code, a session compacts itself during the
tool loop once the next request would carry `compaction.threshold_tokens` of
context. The loop summarizes with the exact request it was about to send plus
the compaction directive (so the summary is a cheap prompt-cache read), writes
`<workspace>/scratchpad/handoff-<session>.md`, replaces the conversation with
one message (summary, the workspace task file, "continue without asking") and
keeps working. The session rows keep the full transcript; turns read history
from the latest summary on.

```json
{"model_defaults": {"compaction": {"auto": true, "threshold_tokens": 250000}}}
```

The threshold is capped at the context window minus the reply budget (10-25%
of the window): with 250000, 1M-window models compact at 250k, 262k-window
models at about 230k and 200k-window models at 168k. Without
`threshold_tokens` the cap is used; `"auto": false` turns it off, and then the
TUI prunes old tool output above 85% of the window instead. `/compact` still
compacts on demand.

Gemini (Antigravity / `protocol: google`): the variant's wire `effort` is sent
as `thinkingConfig.thinkingLevel` unchanged, `budget_tokens` as
`thinkingBudget`, and `thinking.display: "omitted"` turns thought text off
(`includeThoughts: false`). `thinking.type: "disabled"` sends no thinking
config. For example `"max": {"effort": "high", "budget_tokens": 24576}`.
The output budget (`max_tokens` / `limit.output`) is sent as
`maxOutputTokens`, and usage counts thought tokens as output, as Google bills.

Antigravity models: only `gemini-4-neon`, `gemini-helium`, `claude-opus-5-5`
and `claude-sonnet-5-5` are supported. Other ids listed under the
`antigravity` provider are dropped at load (with a warning) and never offered
in the picker or to subagents. A subagent `model` that is not in opencode.json,
or not supported, is an error rather than being passed through.

Config changes: the TUI re-reads opencode.json with `/reload` (models, prices,
variants, limits; a running turn keeps the config it started with). The server
reads it at startup, so restart `qcode serve` to apply edits. Values of the
wrong type are ignored with a warning naming their path (TUI toast + log).

Cost: each model call is priced when it runs, at the serving model's `cost`
(cache reads/writes without a price use `cost.input`). The session total in the
TUI header, the Stats tab and the server's `GET /session/<id>/stats` (`usage`)
is the sum of those calls, with a per-model split, so switching models or
editing prices later never reprices earlier calls. Calls on models without a
`cost` are counted but not costed; an explicit all-zero `cost` marks a free
model, whose calls count as $0.

### Agent modes, subagents and shortcuts

qcode has two agent modes, `normal` and `orchestrator`. Orchestrator mode starts subagents to split up work. See [docs/user-guide.md](docs/user-guide.md) for how to switch modes, how subagents are spawned, killed and resumed, what the status counts mean, the keyboard shortcuts, and `qcode db compact`.

### Start the TUI

```bash
./build/host-debug/apps/qcode/qcode
# or explicitly
./build/host-debug/apps/qcode/qcode tui
```

The TUI runs generation in-process and does not need `qcode serve`. Logs go to
`$QCODE_LOG_DIR/qcode-tui-<session>.log` (default `$HOME/.qcode/logs/`, falling
back to `/tmp/qcode-logs/`); lines from the UI thread go to `qcode-tui.log`.

### Start server mode

```bash
# Default port 9080
./build/host-debug/apps/qcode/qcode serve

# Custom port
./build/host-debug/apps/qcode/qcode serve --port 9080
```

Then open `http://localhost:9080` for the Web UI, or use prompt mode from
another terminal:

```bash
./build/host-debug/apps/qcode/qcode prompt "Hello"
```

`qcode prompt` is an HTTP client and requires a running `qcode serve` process.
Without `--session <id>` it creates a session (workspace: `--workspace <dir>`,
default the current directory) and prints its id on stderr for follow-up
prompts. The older `--prompt "Hello"` flag is also accepted.

Server logs go to `$QCODE_LOG_DIR/qcode-server-<session>.log` (same default
directory as the TUI).

For presets and compile commands, see [docs/building.md](docs/building.md). Layout of the tree is in [docs/architecture.md](docs/architecture.md).
