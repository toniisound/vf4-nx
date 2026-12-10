#!/usr/bin/env python3
"""vf4-nx: names the samples of sdmc:/switch/vf4-nx/profile.txt (source/nx_prof.c).

    python3 -I tools/profile.py profile.txt [build/vf4-nx.elf] [--top N]

Prints the functions by share of the samples (pc), the hottest instructions
with their disassembly, and the functions by lr (whom the leaves were called
from). Needs the .elf of the very build that made the profile."""
import bisect
import os
import subprocess
import sys

DKP = os.environ.get("DEVKITPRO", "/opt/devkitpro")
NM = os.path.join(DKP, "devkitA64/bin/aarch64-none-elf-nm")
OBJDUMP = os.path.join(DKP, "devkitA64/bin/aarch64-none-elf-objdump")


def symbols(elf):
    out = subprocess.run([NM, "-n", "-S", "--defined-only", elf], capture_output=True, text=True, check=True).stdout
    addrs, names, ends = [], [], []
    for line in out.splitlines():
        p = line.split()
        if len(p) == 4 and p[2] in "tTwW":
            a, size = int(p[0], 16), int(p[1], 16)
            addrs.append(a); names.append(p[3]); ends.append(a + size)
        elif len(p) == 3 and p[1] in "tTwW":
            a = int(p[0], 16)
            addrs.append(a); names.append(p[2]); ends.append(a)
    return addrs, names, ends


def name_of(sym, off):
    addrs, names, ends = sym
    i = bisect.bisect_right(addrs, off) - 1
    if i < 0:
        return "?"
    if ends[i] > addrs[i] and off >= ends[i]:
        return "?(after %s)" % names[i]
    return names[i]


def group(name):
    if name.startswith("M_") or name.startswith("gen_") and not name.startswith("gen_test"):
        return "translated main.bin"
    if name.startswith("T_") or name.startswith("gen_test"):
        return "translated test.bin"
    return name


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    top = 40
    if "--top" in sys.argv:
        top = int(sys.argv[sys.argv.index("--top") + 1])
        args = [a for a in args if a != str(top)]
    prof = args[0]
    elf = args[1] if len(args) > 1 else "build/vf4-nx.elf"
    sym = symbols(elf)
    pcs, lrs, head = {}, {}, ""
    with open(prof) as f:
        for line in f:
            p = line.split()
            if p and p[0] == "P":
                pcs[int(p[1], 16)] = int(p[2])
            elif p and p[0] == "L":
                lrs[int(p[1], 16)] = int(p[2])
            elif p and p[0] == "samples":
                head = line.strip()
    total = sum(pcs.values()) or 1
    print(head)

    def table(counts, title, key):
        agg = {}
        for off, n in counts.items():
            k = key(name_of(sym, off)) if off != 0xffffffff else "(outside the image)"
            agg[k] = agg.get(k, 0) + n
        print("\n== %s ==" % title)
        acc = 0
        for k, n in sorted(agg.items(), key=lambda kv: -kv[1])[:top]:
            acc += n
            print("%6.2f%% %6.2f%%  %7d  %s" % (100.0 * n / total, 100.0 * acc / total, n, k))

    table(pcs, "by group (pc)", group)
    table(pcs, "functions (pc)", lambda n: n)
    table(lrs, "callers (lr)", lambda n: n)

    print("\n== hottest instructions ==")
    for off, n in sorted(pcs.items(), key=lambda kv: -kv[1])[:top]:
        if off == 0xffffffff:
            continue
        d = subprocess.run([OBJDUMP, "-d", "--no-show-raw-insn", "--start-address=%#x" % max(0, off - 8),
                            "--stop-address=%#x" % (off + 4), elf], capture_output=True, text=True).stdout
        ins = [l.strip() for l in d.splitlines() if l.strip()[:1].isdigit() or l.strip()[:1] in "abcdef"]
        ins = [l for l in ins if ":" in l and not l.endswith(">:")]
        print("%6.2f%%  %s  %s" % (100.0 * n / total, name_of(sym, off), " | ".join(ins[-3:])))


if __name__ == "__main__":
    main()
