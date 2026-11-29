#!/usr/bin/env python3
"""J6 extra experiments: where does the cacheable prefix break?

1. repeat a warmed prefix (control)
2. append tokens at the END of the system prompt   -> should keep the prefix hit
3. change the FIRST line of the system prompt      -> should kill the hit
   (this is exactly what `{{task_id}}`/`Task: <description>` does in
   libqcode/prompts/subagent.md, expanded at the top of every subagent prompt)
4. same as 3 but the volatile tokens are moved to the END (proposed fix)
5. repeat 1 after a 120 s idle gap (implicit-cache TTL check)

Uses the same envelope as j6_cache_probe.py (random requestId, no sessionId:
the probe showed those do not matter for Gemini implicit caching).
"""
from __future__ import annotations

import importlib.util
import os
import sys
import time
import uuid

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("probe", os.path.join(HERE, "j6_cache_probe.py"))
probe = importlib.util.module_from_spec(spec)
spec.loader.exec_module(probe)

MODEL = sys.argv[1] if len(sys.argv) > 1 else "tab_flash_lite_preview"
TOKEN = probe.access_token()
BASE = probe.SYSTEM_TEXT
FIRST_LINE, REST = BASE.split("\n", 1)

rows = []


def call(label: str, system_text: str) -> dict:
    body = probe.envelope(MODEL, probe.random_request_id(), None, "Reply OK.")
    body["request"]["systemInstruction"]["parts"][0]["text"] = system_text
    status, payload = probe.post(TOKEN, body)
    usage = payload.get("response", payload).get("usageMetadata", {}) if isinstance(payload, dict) else {}
    prompt = int(usage.get("promptTokenCount", 0) or 0)
    cached = int(usage.get("cachedContentTokenCount", 0) or 0)
    row = {"label": label, "status": status, "prompt": prompt, "cached": cached,
           "pct": 100.0 * cached / prompt if prompt else 0.0}
    rows.append(row)
    print(f"{label:52s} status={status} prompt={prompt} cached={cached} ({row['pct']:.0f}%)", flush=True)
    return row


def main() -> None:
    print(f"model={MODEL} base_chars={len(BASE)}")
    call("1 control repeat (warm)", BASE)
    call("1 control repeat again", BASE)
    call("2 append 200 tokens at END", BASE + "\n" + "Tail note: " + "x" * 800)
    call("3 change FIRST line (subagent task_id)", "Your task_id is sub-abc; provider. " + BASE)
    call("4 volatile line moved to END", BASE + "\nYour task_id is sub-abc; provider.")
    print("   idle 120 s …", flush=True)
    time.sleep(120)
    call("5 control repeat after 120 s idle", BASE)

    print("\n| experiment | status | prompt | cached | hit % |")
    print("|---|---|---|---|---|")
    for r in rows:
        print(f"| {r['label']} | {r['status']} | {r['prompt']} | {r['cached']} | {r['pct']:.0f}% |")


if __name__ == "__main__":
    main()
