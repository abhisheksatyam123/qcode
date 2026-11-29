"""T8 verification: sizes before/after, duplicate hashes, NEEDED resolution, bootstrap symlink names."""
import hashlib, re, subprocess, tarfile, tempfile, glob, os
from pathlib import Path
from collections import defaultdict
APP = Path("/home/abhi/projects/qcode/apps/android/app/src/main")
JNI, LIB, BIN = APP/"jniLibs/arm64-v8a", APP/"assets/python/lib", APP/"assets/python/bin"
DYN = LIB/"python3.14/lib-dynload"
JAVA = APP/"java/com/qcode/android/PythonBootstrap.java"
BACKUP = sorted(glob.glob("/home/abhi/tmp/t8-backup-*.tar"))[-1]
SYS = {"libc.so","libm.so","libdl.so","liblog.so"}

def dyn(p):
    return subprocess.run(["readelf","-d",str(p)],capture_output=True,text=True).stdout
def needed(p):
    return re.findall(r"\(NEEDED\)\s+Shared library: \[([^\]]+)\]", dyn(p))
def is_elf(p):
    return p.is_file() and not p.is_symlink() and p.open("rb").read(4)==b"\x7fELF"
def sha(p): return hashlib.sha256(p.read_bytes()).hexdigest()
def dir_bytes(paths):
    return sum(p.stat().st_size for p in paths if p.is_file() and not p.is_symlink())

# ---- before (from backup tar) ----
tmp = Path(tempfile.mkdtemp(prefix="t8-before-"))
with tarfile.open(BACKUP) as t: t.extractall(tmp)
B_JNI = tmp/"jniLibs/arm64-v8a"; B_LIB = tmp/"assets/python/lib"
before_jni = dir_bytes(B_JNI.iterdir()); before_lib_top = dir_bytes(B_LIB.glob("*.so*"))
after_jni = dir_bytes(JNI.iterdir()); after_lib_top = dir_bytes(LIB.glob("*.so*"))
print("== 1. sizes (bytes) ==")
print(f"jniLibs/arm64-v8a : before {before_jni:>10}  files {len(list(B_JNI.iterdir())):>2}  after {after_jni:>10}  files {len(list(JNI.iterdir())):>2}")
print(f"assets/python/lib top-level .so*: before {before_lib_top:>10}  files {len(list(B_LIB.glob('*.so*'))):>2}  after {after_lib_top:>10}  files {len(list(LIB.glob('*.so*'))):>2}")
print(f"assets/python/lib/python3.14 (untouched) bytes: {sum(p.stat().st_size for p in (LIB/'python3.14').rglob('*') if p.is_file())}")
tot_b = before_jni+before_lib_top; tot_a = after_jni+after_lib_top
print(f"TOTAL top-level native bytes: before {tot_b} after {tot_a} saved {tot_b-tot_a} ({(tot_b-tot_a)/1e6:.2f} MB)")

# ---- 2. duplicate hashes ----
print("\n== 2. duplicate sha256 across jniLibs/arm64-v8a + assets/python/lib top-level ==")
h = defaultdict(list)
for p in list(JNI.iterdir()) + [p for p in LIB.glob("*.so*") if p.is_file()]:
    h[sha(p)].append(str(p.relative_to(APP)))
dups = {k:v for k,v in h.items() if len(v)>1}
print("files:", sum(len(v) for v in h.values()), "duplicate groups:", len(dups))
for k,v in dups.items(): print("  DUP", v)

# ---- bootstrap symlink names from the Java source ----
java = JAVA.read_text()
native_names = re.findall(r'NATIVE_LIBS = \{([^}]*)\}', java)[0]
native_names = re.findall(r'"([^"]+)"', native_names)
alias_block = re.search(r'LIB_ALIASES = \{(.*?)\n    \};', java, re.S).group(1)
aliases = re.findall(r'\{"([^"]+)",\s*"([^"]+)"\}', alias_block)
link_names = set(native_names) | {a for a,_ in aliases}
print("\n== bootstrap links parsed from PythonBootstrap.java ==")
print("native:", native_names)
print("aliases:", aliases)

# ---- 3. NEEDED resolution ----
print("\n== 3. NEEDED resolution ==")
jni_names = {p.name for p in JNI.iterdir()}
lib_names = {p.name for p in LIB.glob("*.so*")}
elfs = []
for d in (JNI, BIN, LIB, DYN):
    for p in d.rglob("*"):
        if p.is_file() and not p.is_symlink() and is_elf(p): elfs.append(p)
unresolved = []
resolved_by = defaultdict(int)
for p in sorted(set(elfs)):
    for n in needed(p):
        if n in SYS: resolved_by["system"] += 1; continue
        if n in jni_names: resolved_by["jniLibs"] += 1; continue
        if n in lib_names: resolved_by["assets/lib"] += 1; continue
        if n in link_names: resolved_by["bootstrap-link"] += 1; continue
        unresolved.append((str(p.relative_to(APP)), n))
print("ELF files scanned:", len(set(elfs)), " resolution counts:", dict(resolved_by))
print("unresolved:", len(unresolved))
for f,n in unresolved: print("  ", f, "->", n)

# bin/python3 RUNPATH / libqcode_python3 check
print("\nNEEDED of jniLibs members:")
for n in sorted(jni_names):
    print("  ", n, needed(JNI/n))
