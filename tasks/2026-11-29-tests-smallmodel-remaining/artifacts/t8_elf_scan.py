import subprocess, sys, hashlib, os, re
from pathlib import Path
APP = Path("/home/abhi/projects/qcode/apps/android/app/src/main")
JNI = APP/"jniLibs/arm64-v8a"; LIB = APP/"assets/python/lib"; BIN = APP/"assets/python/bin"; DYN = LIB/"python3.14/lib-dynload"
def elfinfo(p):
    out = subprocess.run(["readelf","-d",str(p)],capture_output=True,text=True).stdout
    needed=[];soname=None;rpath=None
    for l in out.splitlines():
        m=re.search(r"\(NEEDED\).*\[(.+)\]",l)
        if m: needed.append(m.group(1))
        m=re.search(r"\(SONAME\).*\[(.+)\]",l)
        if m: soname=m.group(1)
        m=re.search(r"\((RUNPATH|RPATH)\).*\[(.+)\]",l)
        if m: rpath=m.group(2)
    return needed,soname,rpath
def is_elf(p):
    with open(p,"rb") as f: return f.read(4)==b"\x7fELF"
def sha(p): return hashlib.sha256(Path(p).read_bytes()).hexdigest()
def total(d):
    return sum(p.stat().st_size for p in d.rglob("*") if p.is_file() and not p.is_symlink()) if d.exists() else 0
if __name__=="__main__":
    mode = sys.argv[1] if len(sys.argv)>1 else "report"
    print("== sizes ==")
    print("jniLibs/arm64-v8a bytes:", total(JNI), "files:", len([p for p in JNI.iterdir()]) if JNI.exists() else 0)
    print("assets/python/lib bytes (excl. python3.14 tree):", sum(p.stat().st_size for p in LIB.glob("*") if p.is_file()))
    print("assets/python/lib/python3.14 tree bytes:", total(LIB/"python3.14"))
    print("== duplicate sha256 across jniLibs+lib(top-level .so*) ==")
    h={}
    for d in (JNI,LIB):
        for p in d.glob("*.so*") if d==LIB else d.iterdir():
            if p.is_file() and not p.is_symlink(): h.setdefault(sha(p),[]).append(str(p.relative_to(APP)))
    dups={k:v for k,v in h.items() if len(v)>1}
    print("duplicate groups:",len(dups))
    for k,v in dups.items(): print(" ",k[:12],v)
    print("== ELF NEEDED per file ==")
    files=[]
    for d in (JNI,BIN,LIB,DYN):
        if d.exists():
            for p in sorted(d.rglob("*")) if d in (BIN,LIB) else sorted(d.iterdir()):
                if p.is_file() and not p.is_symlink() and is_elf(p) and (d not in (LIB,) or p.parent==LIB or d==DYN or True):
                    files.append(p)
    # exclude nothing special; dedupe
    files=sorted(set(files))
    provided={}
    for p in list(JNI.iterdir())+list(LIB.glob("*"))+list(DYN.glob("*")):
        pass
    have=set(x.name for x in JNI.iterdir())|set(x.name for x in LIB.iterdir() if x.is_file() or x.is_symlink())
    SYS={"libc.so","libm.so","libdl.so","liblog.so"}
    unresolved=[]
    for p in files:
        needed,soname,rpath=elfinfo(p)
        print(f"{p.relative_to(APP)} soname={soname} rpath={rpath}")
        for n in needed:
            if n in SYS or n.startswith("ld-android"): continue
            if n in have: continue
            unresolved.append((str(p.relative_to(APP)),n))
    print("== unresolved NEEDED (not sys, not in jniLibs/lib, not symlink) ==")
    for x in unresolved: print(" ",x)
