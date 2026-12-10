#!/usr/bin/env python3
"""vf4-nx: everything the Switch build needs from YOUR MAME set, made on the PC.

It runs steps 1 and 3 of the upstream builder (upstream/tools/make_game.py)
and stops before compiling, since the Switch build compiles with devkitA64
(the Makefile):

  1. reads the set (gds-0036f.chd + vf4tuned.zip), writes
     build/data/VF41_S.BIN (the disc's encrypted DIMM image, 240 MiB) and
     build/data/dimm.key, and decrypts the two programs;
  2. translates main.bin and test.bin to C: build/gen/main, build/gen/test;
  3. writes the translated code's tables: build/tables/tables.c, tables_test.c.

Usage (from the project's root, Python 3.12+):
  python3 -I tools/prepare.py --set /mnt/c/ruta/a/tu/set
  python3 -I tools/prepare.py --again       (translate again from build/data)

Nothing here leaves your PC: build/ is git-ignored. Never share build/ or the
.nro (it holds the game's translated code).
"""
import argparse
import hashlib
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
UP = os.path.join(ROOT, "upstream")
sys.path.insert(0, os.path.join(UP, "tools"))
try:
    from vf4build import naomi  # noqa: E402
    import make_tables  # noqa: E402
except ImportError as e:
    sys.exit("upstream/ is missing or incomplete (%s): see README.md, step 2" % e)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--set", help="the folder with gds-0036f.chd and vf4tuned.zip (or MAME's roms/ folder)")
    ap.add_argument("--again", action="store_true", help="use build/data as it is")
    args = ap.parse_args()
    if not args.set and not args.again:
        ap.error("give --set FOLDER (or --again)")

    build = os.path.join(ROOT, "build")
    data = os.path.join(build, "data")
    work = os.path.join(build, "work")
    os.makedirs(work, exist_ok=True)

    if args.again:
        img = os.path.join(data, "VF41_S.BIN")
        if not os.path.isfile(img):
            sys.exit("build/data/VF41_S.BIN is missing: run with --set first")
        with open(os.path.join(data, "dimm.key")) as f:
            key = bytes.fromhex(f.read().strip())
        progs = {}
        with open(img, "rb") as f:
            for p, (off, size, sha1) in naomi.PROGRAMS.items():
                f.seek(off)
                progs[p] = naomi.decrypt(f.read(size), key)
                if hashlib.sha1(progs[p]).hexdigest() != sha1:
                    sys.exit("build/data/dimm.key does not decrypt the image: run with --set")
    else:
        progs = naomi.extract(args.set, data, print)

    for p in ("main", "test"):
        bin_path = os.path.join(work, "%s.bin" % p)
        with open(bin_path, "wb") as f:
            f.write(progs[p])
        gen = os.path.join(build, "gen", p)
        shutil.rmtree(gen, ignore_errors=True)
        print("translating %s.bin%s" % (p, " (about a minute)" if p == "main" else ""))
        r = subprocess.run([sys.executable, "-I", os.path.join(UP, "translator", "translate.py"),
                            "--program", p, "--image", bin_path, "--out", gen])
        if r.returncode:
            sys.exit("the translator failed on %s.bin" % p)

    make_tables.write(os.path.join(build, "tables"))
    print("done: now `make` (devkitA64) builds vf4-nx.nro")


if __name__ == "__main__":
    main()
