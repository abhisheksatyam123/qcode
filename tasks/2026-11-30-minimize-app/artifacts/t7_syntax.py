import json, shlex, subprocess, sys
cc = json.load(open('/home/abhi/projects/qcode/build/host-debug-tests/compile_commands.json'))
want = ['libqcode/src/config/config.cpp','libqcode/src/providers/provider_profile.cpp',
 'libqcode/src/providers/authenticated_providers.cpp','libqcode/src/transform/provider_transform.cpp',
 'libqcode/src/generation/generation_controller.cpp','libqcode/src/generation/generation_service.cpp',
 'libqcode/src/tools/task_tool.cpp','libqcode/src/tools/task_target.cpp','libqcode/src/ui/commands.cpp',
 'tests/unit/tui_bus_test.cpp']
log = open('t7_syntax.log','w')
for e in cc:
    f = e['file']
    if not any(f.endswith('/'+w) for w in want): continue
    args = shlex.split(e['command'])
    out = []; skip = False
    i = 0
    compiler = args[0]
    while i < len(args):
        a = args[i]
        if a in ('-o','-MF','-MT','-MQ'):
            i += 2; continue
        if a in ('-c',) or a == '-MD' or a == '-MMD' or a.startswith('-o'):
            i += 1; continue
        if a == f or a.endswith(f.split('/')[-1]) and a == e['file']:
            i += 1; continue
        out.append(a); i += 1
    cmd = ['systemd-run','--user','--scope','--collect','-q','-p','MemoryMax=3G', *out, '-fsyntax-only', f]
    r = subprocess.run(cmd, cwd=e['directory'], capture_output=True, text=True)
    print(f, 'rc=', r.returncode, file=log)
    if r.returncode: print(r.stderr[-3000:], file=log)
    log.flush()
    print(f.split('/')[-1], 'rc', r.returncode, flush=True)
