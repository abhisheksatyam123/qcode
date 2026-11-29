#!/usr/bin/env python3
"""Antigravity prompt-cache probe (J6).

Sends the same fixed ~8k-token systemInstruction several times to the
Antigravity v1internal endpoint and reports usageMetadata.cachedContentTokenCount
per call for four envelope variants:

  a  current qcode envelope: random requestId per call, no sessionId
  b  stable `request.sessionId` per conversation, random requestId
  c  stable `request.sessionId` + stable requestId ("agent/<sid>/<ts>/<sid>/0")
  d  brand-new conversations sharing the same system prefix (two fresh
     sessionIds, one repeated) -- does a new subagent inherit the prefix cache?

Usage:
  python3 j6_cache_probe.py --model gemini-4-hydrogen-sonar            # print table
  python3 j6_cache_probe.py --model ... --write                         # also write md
  python3 j6_cache_probe.py --variant a --variant c                     # subset

Never prints the OAuth token.
"""
from __future__ import annotations

import argparse
import json
import os
import sys
import time
import urllib.error
import urllib.request
import uuid
from datetime import datetime, timezone

HOST = "daily-cloudcode-pa.sandbox.googleapis.com"
PATH = "v1internal:generateContent"
PROJECT = "rising-fact-p41fc"
USER_AGENT = "antigravity/hub/2.8.0 (aidev_client; os_type=linux; arch=amd64)"

TOKEN_FILE = os.path.expanduser("~/.gemini/antigravity-cli/antigravity-oauth-token")


def access_token() -> str:
    with open(TOKEN_FILE) as f:
        doc = json.load(f)
    tok = doc.get("token", doc)
    token = tok.get("access_token", "")
    if not token:
        sys.exit("no access_token in " + TOKEN_FILE)
    return token


def build_system_text(target_tokens: int = 8000) -> str:
    """Deterministic, human-ish pseudorandom rules text (~1 token / 4 chars)."""
    chunks = []
    target_chars = target_tokens * 4
    words = ("alpha beta gamma delta epsilon zeta eta theta iota kappa lambda mu "
             "nu xi omicron pi rho sigma tau upsilon phi chi psi omega").split()
    i = 0
    total = 0
    while total < target_chars:
        w = [words[(i * 7 + j * 13) % len(words)] for j in range(9)]
        line = (f"Rule {i:04d}: when the {w[0]} step touches {w[1]}-{w[2]} state, "
                f"prefer {w[3]} over {w[4]}; never widen {w[5]} and keep {w[6]} "
                f"bounded by {w[7]} unless {w[8]} is already set.")
        chunks.append(line)
        total += len(line) + 1
        i += 1
    return "\n".join(chunks)


SYSTEM_TEXT = build_system_text()


def post(token: str, body: dict, timeout: int = 180) -> tuple[int, dict | str]:
    req = urllib.request.Request(
        f"https://{HOST}/{PATH}",
        data=json.dumps(body).encode(),
        headers={"Authorization": "Bearer " + token,
                 "Content-Type": "application/json",
                 "User-Agent": USER_AGENT},
    )
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            return resp.status, json.loads(resp.read().decode())
    except urllib.error.HTTPError as err:
        try:
            return err.code, json.loads(err.read().decode())
        except Exception:
            return err.code, err.read().decode()[:300]


def envelope(model: str, request_id: str, session_id: str | None,
             user_text: str) -> dict:
    request = {
        "contents": [{"role": "user", "parts": [{"text": user_text}]}],
        "systemInstruction": {"parts": [{"text": SYSTEM_TEXT}]},
        "generationConfig": {"maxOutputTokens": 8, "temperature": 0},
    }
    if session_id:
        request["sessionId"] = session_id
    return {
        "project": PROJECT,
        "requestId": request_id,
        "request": request,
        "model": model,
        "userAgent": "antigravity",
        "requestType": "agent",
    }


def random_request_id() -> str:
    u = str(uuid.uuid4())
    ts = int(time.time() * 1000)
    return f"agent/{u}/{ts}/{u}/0"


def stable_request_id(session_id: str) -> str:
    # Same shape as the real client, but the session part never changes.
    return f"agent/{session_id}/1759000000000/{session_id}/0"


def run_variant(token: str, model: str, variant: str, calls: int,
                spacing: float, rows: list[dict]) -> None:
    session = f"j6-{uuid.uuid4()}"
    if variant == "a":
        plan = [("random requestId, no sessionId", None, random_request_id)
                for _ in range(calls)]
    elif variant == "b":
        plan = [("stable request.sessionId, random requestId", session,
                 random_request_id) for _ in range(calls)]
    elif variant == "c":
        plan = [("stable sessionId + stable requestId", session,
                 lambda s=session: stable_request_id(s)) for _ in range(calls)]
    elif variant == "d":
        fresh1, fresh2 = f"j6-{uuid.uuid4()}", f"j6-{uuid.uuid4()}"
        seq = [fresh1, fresh2, fresh1]
        plan = [(f"new conversation {n + 1} (sessionId {sid[:14]}…)", sid,
                 lambda s=sid: stable_request_id(s))
                for n, sid in enumerate(seq)]
    else:
        raise SystemExit("unknown variant " + variant)

    for n, (label, sid, rid) in enumerate(plan):
        body = envelope(model, rid(), sid, "Reply with the single word OK.")
        status, payload = post(token, body)
        usage = {}
        if isinstance(payload, dict):
            usage = payload.get("response", payload).get("usageMetadata", {}) or {}
        prompt = int(usage.get("promptTokenCount", 0) or 0)
        cached = int(usage.get("cachedContentTokenCount", 0) or 0)
        row = {"variant": variant, "call": n + 1, "label": label, "status": status,
               "prompt": prompt, "cached": cached,
               "pct": (100.0 * cached / prompt) if prompt else 0.0,
               "error": "" if status == 200 else str(payload)[:200]}
        rows.append(row)
        print(f"  {variant}{n + 1} status={status} prompt={prompt} cached={cached} "
              f"({row['pct']:.0f}%) {row['error']}", flush=True)
        if n + 1 < len(plan):
            time.sleep(spacing)


def markdown(rows: list[dict], model: str, args) -> str:
    lines = [f"# J6 Antigravity prompt-cache probe", "",
             f"- run: {datetime.now(timezone.utc).isoformat(timespec='seconds')}",
             f"- model: `{model}`",
             f"- endpoint: `https://{HOST}/{PATH}`",
             f"- systemInstruction: {len(SYSTEM_TEXT)} chars "
             f"(~{len(SYSTEM_TEXT) // 4} tokens), identical for every call",
             f"- calls per variant: {args.calls_per_variant}, spacing: {args.spacing}s",
             "", "| variant | call | status | prompt | cached | hit % | note |",
             "|---|---|---|---|---|---|---|"]
    for r in rows:
        lines.append(f"| {r['variant']} | {r['call']} | {r['status']} | "
                     f"{r['prompt']} | {r['cached']} | {r['pct']:.0f}% | "
                     f"{r['label']}{(' — ' + r['error']) if r['error'] else ''} |")
    lines.append("")
    return "\n".join(lines)


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--model", default="gemini-4-hydrogen-sonar")
    ap.add_argument("--variant", action="append", default=None,
                    help="a/b/c/d (repeatable); default all")
    ap.add_argument("--calls-per-variant", type=int, default=3)
    ap.add_argument("--spacing", type=float, default=2.0)
    ap.add_argument("--write", action="store_true",
                    help="append the table to artifacts/j6_probe_results.md")
    args = ap.parse_args()

    variants = args.variant or ["a", "b", "c", "d"]
    token = access_token()
    rows: list[dict] = []
    print(f"model={args.model} system_chars={len(SYSTEM_TEXT)}")
    for v in variants:
        print(f"variant {v}:")
        run_variant(token, args.model, v, args.calls_per_variant, args.spacing, rows)

    print()
    print(markdown(rows, args.model, args))
    if args.write:
        out = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                           "j6_probe_results.md")
        with open(out, "a") as f:
            f.write(markdown(rows, args.model, args) + "\n")
        print("appended to", out)


if __name__ == "__main__":
    main()
