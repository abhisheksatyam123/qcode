# J6 — Antigravity / Hydrogen prompt-caching probe results

Date: 2026-11-29 (IST). Scripts: `artifacts/j6_cache_probe.py` (variants a–d),
`artifacts/j6_probe_extra.py` (prefix-break + TTL experiments).

## Status of the Hydrogen probe (re-probe completed 17:04 IST)

During the first probing window `gemini-4-hydrogen-sonar` was **quota-exhausted**
(HTTP 429 `RESOURCE_EXHAUSTED`, `quotaResetTimeStamp` 2026-11-29T11:31:57Z = 17:01 IST),
reproduced on both `daily-cloudcode-pa.sandbox.googleapis.com` and
`cloudcode-pa.googleapis.com`, for every `gemini-*` id in `fetchAvailableModels`.

The scheduled re-probe ran after the reset and **every call returned 200**
(12/12, `artifacts/j6_reprobe.log`):

- a (current envelope: random `requestId`, no `sessionId`): 0% / 0% / 75%
- b (stable `request.sessionId`, random `requestId`): 0% / 75% / 75%
- c (stable `sessionId` + stable `requestId`): 75% / 75% / 75%
- d (**brand-new conversations**, same prefix): 75% / 75% / 75%

Conclusion: once the ~8k-token prefix is warm, a brand-new conversation inherits
the cache; `sessionId` / `requestId` make no difference. The cold first calls are
prefix warm-up after the multi-hour quota pause, not per-session misses. The J6
fix (identical prefix up to the trailing `### This subagent` section) is the right
lever; steady-state hit is ~75% of prompt tokens.

Surrogate for the mechanics: `tab_flash_lite_preview` — Gemini family, same
`v1internal:generateContent` endpoint, same envelope, own (non-exhausted) quota, and it
does report `usageMetadata.cachedContentTokenCount`. `request.sessionId` acceptance was
also checked against `claude-sonnet-4-6` / `gpt-oss-120b-medium` (200, see below).

## Probe A — envelope variants (model `tab_flash_lite_preview`)

Fixed systemInstruction: 32140 chars (~8035 tokens), identical for every call; user
message "Reply with the single word OK."; `maxOutputTokens` 8; 3 calls per variant,
2 s apart. Endpoint `POST https://daily-cloudcode-pa.sandbox.googleapis.com/v1internal:generateContent`.

| variant | what it changes | call | prompt | cached | hit % |
|---|---|---|---|---|---|
| a | current qcode envelope: random `requestId` per call, no `sessionId` | 1 | 8120 | 0 | 0% |
| a | | 2 | 8120 | 6134 | 76% |
| a | | 3 | 8120 | 6134 | 76% |
| b | stable `request.sessionId` per conversation, random `requestId` | 1 | 8120 | 6134 | 76% |
| b | | 2 | 8120 | 6134 | 76% |
| b | | 3 | 8120 | 6134 | 76% |
| c | stable `request.sessionId` + stable `requestId` (`agent/<sid>/<ts>/<sid>/0`) | 1 | 8120 | 6134 | 76% |
| c | | 2 | 8120 | 6134 | 76% |
| c | | 3 | 8120 | 6134 | 76% |
| d | brand-new conversations (two fresh sessionIds, one repeated) sharing the prefix | 1 | 8120 | 6134 | 76% |
| d | | 2 | 8120 | 6134 | 76% |
| d | | 3 | 8120 | 6134 | 76% |

Reading:
- Random `requestId` does **not** defeat Gemini implicit caching (a2/a3 hit 76%).
- A stable `request.sessionId` adds **nothing** (b == a once warm).
- A stable `requestId` adds nothing either (c == b == a).
- A **fresh session** inherits the cached prefix when the bytes match (d1 = 76%), so the
  cache is content-keyed, not session-keyed.
- `request.sessionId` is accepted by the wire (HTTP 200, not the 400 that
  `cache_control` produces) — it is simply ignored for caching.
- Ceiling for this 8120-token prompt is 6134 cached (75.6%); the tail is not cached.

## Probe B — where the prefix breaks (model `tab_flash_lite_preview`)

Same envelope (random requestId, no sessionId), one request each.

| experiment | status | prompt | cached | hit % |
|---|---|---|---|---|
| 1 control repeat (warm) | 200 | 8116 | 6134 | 76% |
| 1 control repeat again | 200 | 8116 | 6134 | 76% |
| 2 append 200 tokens at END of system prompt | 200 | 8222 | 6134 | 75% |
| 3 change the FIRST line (simulates `{{task_id}}` at the top of subagent.md) | 200 | 8127 | **0** | **0%** |
| 4 same volatile line moved to the END | 200 | 8128 | 6134 | 75% |
| 5 control after 120 s idle | 200 | 8116 | 6134 | 76% |

Reading: implicit caching is a **head-prefix** cache. Anything volatile at the start of
`systemInstruction` zeroes the hit; the same line at the end costs nothing. TTL is not
the cause of step-0 misses (still warm after 120 s).

## Probe C — the real qcode bug this explains (from logs, no network)

`libqcode/prompts/subagent.md` (before this change) began with
`... Your task_id is {{task_id}}; you run on {{provider}}:{{model}}.` and line 2
`{{description_line}}`. Four sibling subagents launched within 1.3 s and all got
`cached: 0` on step 0, with *different* prompt sizes because of that unique head:

```
12:53:48.195 [subagent:ses_...b5k87x] Token usage - prompt: 3529, cached: 0, ...
12:53:48.785 [subagent:ses_...zkeidk] Token usage - prompt: 3244, cached: 0, ...
12:53:48.792 [subagent:ses_...gqpba5] Token usage - prompt: 3070, cached: 0, ...
12:53:49.503 [subagent:ses_...9dfwfz] Token usage - prompt: 2971, cached: 0, ...
```

Steady state within one conversation was already high (e.g. `prompt: 33722, cached: 30656`
= 91%), and the persisted session usage already counts it
(`~/.qcode.db` → sessions.usage_stats for ses_1795937025491zkeidk:
`input_tokens 298828, cache_read_tokens 244988` = 82%).

## Decision

- Do **not** add `request.sessionId` or pin `requestId`: measured zero gain, and
  `requestId` must stay unique per request (server contract). No envelope change made.
- Fix the actual cause: move the per-subagent identity (task_id / provider:model /
  description) out of the head of the system prompt to the very end
  (`### This subagent` section after the environment block). Expected effect for a
  fresh sibling: ~2.9k cached prefix tokens instead of 0 (the shared part of the
  subagent prompt), plus unchanged steady state.

## Implemented (2026-11-29 ~14:15 IST)

- `libqcode/prompts/subagent.md`: static identity + bullets only (no placeholders).
- `libqcode/src/generation/generation_service.cpp:293-333`: `subagent_system_prompt`
  appends the per-subagent identity as the final `### This subagent` section, after the
  environment block (static parts: rules, task-folder bullet, tool contract, provider
  catalog, workspace instructions, env block).
- Overrides of `subagent.md` that still use `{{task_id}}` / `{{provider}}` / `{{model}}` /
  `{{description_line}}` keep expanding (expansion runs over the whole template).
- Expected gain: a fresh sibling's step 0 can reuse the shared prefix instead of
  `cachedContentTokenCount = 0`. From the logged whole-prompt sizes (2971–3529 tokens),
  the shared prefix is roughly 2.9–3.4k tokens (everything except the ~40-token tail and
  the user message). Re-measure on Hydrogen after 17:01 IST.
- Caveats: siblings that run on *different* models still diverge inside the shared part
  (provider catalog `[you]` marker, and the tool-contract text when vision support
  differs); siblings on the same model are byte-identical up to the tail.
## Re-probe on Hydrogen (2026-11-29 17:04 IST)

- run: 2026-11-29T11:34:08+00:00
- model: `gemini-4-hydrogen-sonar`
- endpoint: `https://daily-cloudcode-pa.sandbox.googleapis.com/v1internal:generateContent`
- systemInstruction: 32140 chars (~8035 tokens), identical for every call
- calls per variant: 3, spacing: 2.0s

| variant | call | status | prompt | cached | hit % | note |
|---|---|---|---|---|---|---|
| a | 1 | 200 | 8102 | 0 | 0% | random requestId, no sessionId |
| a | 2 | 200 | 8102 | 0 | 0% | random requestId, no sessionId |
| a | 3 | 200 | 8102 | 6053 | 75% | random requestId, no sessionId |
| b | 1 | 200 | 8102 | 0 | 0% | stable request.sessionId, random requestId |
| b | 2 | 200 | 8102 | 6053 | 75% | stable request.sessionId, random requestId |
| b | 3 | 200 | 8102 | 6053 | 75% | stable request.sessionId, random requestId |
| c | 1 | 200 | 8102 | 6053 | 75% | stable sessionId + stable requestId |
| c | 2 | 200 | 8102 | 6053 | 75% | stable sessionId + stable requestId |
| c | 3 | 200 | 8102 | 6053 | 75% | stable sessionId + stable requestId |
| d | 1 | 200 | 8102 | 6053 | 75% | new conversation 1 (sessionId j6-9f7f7a9d-04…) |
| d | 2 | 200 | 8102 | 6053 | 75% | new conversation 2 (sessionId j6-1de86288-1d…) |
| d | 3 | 200 | 8102 | 6053 | 75% | new conversation 3 (sessionId j6-9f7f7a9d-04…) |

