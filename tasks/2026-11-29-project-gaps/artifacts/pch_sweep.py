#!/usr/bin/env python3
"""Compile every tests/unit translation unit with -fsyntax-only and WITHOUT the
precompiled header, mirroring CI (where PCH is skipped when C++ modules are on).

Any TU that fails here but builds locally depends on symbols that only the
tests/CMakeLists.txt PCH supplies (gtest/gmock/json/httplib/STL).
"""
import json, os, shlex, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

DB = sys.argv[1] if len(sys.argv) > 1 else "build/host-debug-tests/compile_commands.json"
db = json.load(open(DB))

def strip(entry):
    cmd = entry["command"] if "command" in entry else " ".join(entry["arguments"])
    toks, out, skip = shlex.split(cmd), [], False
    for t in toks:
        if skip:
            skip = False
            continue
        if t == "-include":
            skip = True
            continue
        if t.startswith("-include") or "-Winvalid-pch" in t or t.endswith("cmake_pch.hxx") or t.endswith(".pch"):
            continue
        if t == "-o":
            skip = True
            continue
        out.append(t)
    return out + ["-fsyntax-only"]

targets = [e for e in db if "/tests/unit/" in e["file"]]
print(f"{len(targets)} test TUs", flush=True)

def run(entry):
    r = subprocess.run(strip(entry), capture_output=True, text=True)
    if r.returncode != 0:
        first = next((l for l in (r.stderr or "").splitlines() if "error:" in l), "")
        return (entry["file"], first.strip())
    return None

bad = []
with ThreadPoolExecutor(max_workers=2) as ex:
    for res in ex.map(run, targets):
        if res:
            bad.append(res)
            print("FAIL", os.path.basename(res[0]), "|", res[1][:160], flush=True)

print(f"\n{len(bad)} of {len(targets)} test TUs need PCH-only symbols")
