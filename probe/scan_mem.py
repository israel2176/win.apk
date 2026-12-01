#!/usr/bin/env python3
# Scan a frozen redroid process's readable memory (via adb) for the 21-byte window whose
# 65599-polynomial hash (start 0x9e77e) is the protector's target 0x12c87c2e.
import subprocess, sys
SER = "127.0.0.1:5555"
PID = sys.argv[1]
K, START, TARGET, M = 0x1003F, 0x9E77E, 0x12C87C2E, 0xFFFFFFFF
k21 = 1
for _ in range(21): k21 = (k21 * K) & M

def sh(args, binary=False):
    r = subprocess.run(["adb","-s",SER]+args, capture_output=True)
    return r.stdout if binary else r.stdout.decode("latin-1","replace")

def maps():
    txt = sh(["shell","cat",f"/proc/{PID}/maps"])
    out=[]
    for line in txt.splitlines():
        p=line.split()
        if len(p)<2: continue
        a,b=p[0].split("-"); lo,hi=int(a,16),int(b,16); perms=p[1]
        name=p[5] if len(p)>=6 else ""
        if perms[0]=="r" and perms[3]!="s" and 0<hi-lo<=0x4000000:
            out.append((lo,hi,perms,name))
    return out

def readmem(lo,hi):
    n=hi-lo
    return sh(["exec-out","dd",f"if=/proc/{PID}/mem","bs=4096",
               f"skip={lo//4096}",f"count={(n+4095)//4096}"], binary=True)[:n]

def roll(buf,base):
    hits=[]
    if len(buf)<21: return hits
    h=0
    for i in range(21): h=(h*K+buf[i])&M
    for i in range(len(buf)-20):
        if (h+START*k21)&M==TARGET: hits.append((base+i,bytes(buf[i:i+21])))
        if i+21<len(buf): h=(h*K+buf[i+21]-buf[i]*k21)&M
    return hits

regs=maps()
print(f"[scan] pid {PID}: {len(regs)} readable regions",flush=True)
total=0
for lo,hi,perms,name in regs:
    try: buf=readmem(lo,hi)
    except Exception: continue
    for addr,win in roll(buf,lo):
        total+=1
        print(f"[FOUND] 0x{addr:x} {perms} {name}  hex={win.hex()} ascii={''.join(chr(c) if 32<=c<127 else '.' for c in win)!r}",flush=True)
print(f"[scan] pid {PID} done: {total} hit(s)",flush=True)
