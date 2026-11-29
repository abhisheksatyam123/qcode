import sys
sys.path.insert(0,".")
from t8_elf_scan import *
from collections import defaultdict
files=[]
for d in (JNI,BIN,LIB,DYN):
    for p in d.rglob("*"):
        if p.is_file() and not p.is_symlink() and is_elf(p): files.append(p)
files=sorted(set(files))
need=defaultdict(list)
for p in files:
    n,so,rp=elfinfo(p)
    for x in n: need[x].append(str(p.relative_to(APP)).replace("assets/python/","A/").replace("jniLibs/arm64-v8a/","J/"))
for k in sorted(need):
    print(f"{k}  <- {len(need[k])} files, e.g. {need[k][0]}")
print("ELF files:",len(files))
