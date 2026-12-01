#!/usr/bin/env python3
"""Flags hooks on functions that are too small to be patched safely on iOS.

A hook overwrites the first bytes of the target function with a branch. If the
function is shorter than that (e.g. a 4-byte tail call), the patch spills into
the next function and the game crashes when that one runs. This happened with
AppDelegate::applicationWillResignActive on GD 2.2081 iOS (a single `b` to
AppDelegate::pauseGame).

The script reads the hook markers Geode embeds in the mod binary and, from the
bindings, the distance from each hooked address to the next known function,
which is an upper bound of the function's size.

Usage: tools/check_hooks.py <mod.ios.dylib> <bindings/2.2091 dir> [--min BYTES]
"""
import glob
import os
import re
import sys


def known_ios_addresses(bindings_dir):
    addrs = {}
    for path in glob.glob(os.path.join(bindings_dir, "*.bro")):
        cls = None
        with open(path, encoding="utf-8", errors="replace") as f:
            for line in f:
                m = re.match(r"\s*(?:\[\[.*?\]\]\s*)?class\s+([\w:]+)", line)
                if m:
                    cls = m.group(1)
                for a in re.findall(r"ios 0x([0-9a-fA-F]+)", line):
                    addrs.setdefault(int(a, 16), f"{cls}: {line.strip()[:70]}")
    return addrs


def hook_markers(binary):
    data = open(binary, "rb").read()
    hooks = {}
    for m in re.finditer(rb"\[GEODE_MODIFY_NAME\]\s*(.*?)\s*\[GEODE_MODIFY_ADDRESS\]\s*base::get\(\) \+ 0x([0-9a-fA-F]+)", data):
        hooks[m.group(1).decode()] = int(m.group(2), 16)
    for m in re.finditer(rb"\[GEODE_MODIFY_NAME\](.*?)\[GEODE_MODIFY_OFFSET\]([0-9a-fA-F]+)\[GEODE_MODIFY_END\]", data):
        hooks[m.group(1).decode()] = int(m.group(2), 16)
    return hooks


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    minimum = int(sys.argv[sys.argv.index("--min") + 1]) if "--min" in sys.argv else 24
    addrs = known_ios_addresses(sys.argv[2])
    keys = sorted(addrs)
    hooks = hook_markers(sys.argv[1])
    if not hooks:
        print("no hook markers found")
        return 1

    bad = 0
    for name, addr in sorted(hooks.items(), key=lambda kv: kv[1]):
        later = [k for k in keys if k > addr]
        size = (later[0] - addr) if later else None
        nxt = addrs[later[0]] if later else "-"
        flag = ""
        if size is not None and size < minimum:
            flag = "  <-- TOO SMALL TO HOOK"
            bad += 1
        print(f"{name:50s} 0x{addr:06x}  <= {size if size is not None else '?':>6} bytes  next: {nxt[:50]}{flag}")
    print(f"\n{len(hooks)} hooks, {bad} unsafe")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
