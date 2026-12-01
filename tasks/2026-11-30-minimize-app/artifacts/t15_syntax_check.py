#!/usr/bin/env python3
"""T15 syntax check: g++ -std=c++20 -fsyntax-only with per-file flags from compile_commands.json.
One file at a time, each under a 3G systemd user scope. No cmake/ninja/make."""
import json, os, shlex, subprocess, sys
REPO = "/home/abhi/projects/qcode"
DB = os.path.join(REPO, "build/host-debug-tests/compile_commands.json")
cc = json.load(open(DB))
by_suffix = {}
for e in cc:
    by_suffix.setdefault(e["file"], e)
def entry_for(rel):
    for e in cc:
        if e["file"].endswith("/" + rel):
            return e
    return None
def flags_of(e):
    toks = shlex.split(e["command"])[1:]
    out, i = [], 0
    while i < len(toks):
        t = toks[i]
        if t in ("-o", "-c"):
            i += 2; continue
        if t.startswith("-") or (i > 0 and toks[i-1] in ("-isystem", "-I", "-include", "-D")):
            out.append(t)
        i += 1
    # drop the source file path (it is not a flag; the loop above kept only flag-ish tokens)
    return [t for t in out if not t.endswith((".cpp", ".cc"))]
# (source to compile, reference entry rel-path, label)
jobs = [
 ("libqcode/src/tools/bash_tool.cpp", "libqcode/src/tools/bash_tool.cpp", "edited"),
 ("libqcode/src/tools/tool_catalog.cpp", "libqcode/src/tools/tool_catalog.cpp", "edited"),
 ("apps/qcode/server/src/workspace_fs.cpp", "apps/qcode/server/src/workspace_fs.cpp", "edited (frontend)"),
 ("tests/unit/bash_tool_scope_test.cpp", "tests/unit/bash_tool_scope_test.cpp", "edited"),
 ("tests/unit/environment_info_test.cpp", "tests/unit/environment_info_test.cpp", "edited"),
 ("tests/unit/cxx_modules_test.cpp", "tests/unit/environment_info_test.cpp", "edited; NOT in compile DB, flags borrowed from environment_info_test"),
 ("libqcode/src/session/instructions.cpp", "libqcode/src/session/instructions.cpp", "header check: core/logger.h"),
 ("apps/qcode/tui/src/tui.cpp", "apps/qcode/tui/src/tui.cpp", "header check: core/jthread.h (via ui/commands.h)"),
 ("libqcode/src/session/environment_info.cpp", "libqcode/src/session/environment_info.cpp", "header check: tools/bash_tool.h (+ tool_catalog.h)"),
]
rc_total = 0
for src, ref, label in jobs:
    e = entry_for(ref)
    if e is None:
        print(f"== {src}: NO REFERENCE ENTRY ({ref}) -> FAIL"); rc_total += 1; continue
    flags = flags_of(e)
    path = os.path.join(REPO, src)
    cmd = ["systemd-run", "--user", "--scope", "--collect", "-q", "-p", "MemoryMax=3G",
           "g++", "-std=c++20", "-fsyntax-only", *flags, path]
    print(f"== {src}  [{label}]", flush=True)
    r = subprocess.run(cmd, cwd=REPO, capture_output=True, text=True)
    out = (r.stdout + r.stderr).strip()
    print(f"   exit={r.returncode}  flags={len(flags)}")
    if out:
        lines = out.splitlines()
        print("   " + "\n   ".join(lines[:60]))
        if len(lines) > 60: print(f"   ... ({len(lines)-60} more lines)")
    rc_total += (r.returncode != 0)
    sys.stdout.flush()
print(f"SUMMARY: {len(jobs)-rc_total}/{len(jobs)} passed")
