"""Diff two dwm-allocs.ps1 snapshots: allocations that appeared / disappeared, grouped by
(width, height, D3DDDI format). Usage: python dwm-allocs-diff.py before.json after.json"""
import collections
import json
import sys

FMT = {21: "BGRA8", 113: "RGBA16F", 32: "RGBA8", 0: "buffer", 35: "R10G10B10A2"}


def load(path):
    rows = json.load(open(path, encoding="utf-8-sig"))
    return {r["h"]: r for r in (rows if isinstance(rows, list) else [rows])}


def report(title, rows):
    g, n = collections.Counter(), collections.Counter()
    for r in rows:
        k = (r["w"], r["ht"], FMT.get(r["fmt"], f"fmt{r['fmt']}"), r["adapter"][-6:])
        g[k] += r["size"]
        n[k] += 1
    total = sum(g.values())
    print(f"{title}: {sum(n.values())} allocations, {total / 2**20:.1f} MB")
    for k, v in g.most_common(15):
        print(f"  {v / 2**20:7.1f} MB  {n[k]:4} x  {k[0]}x{k[1]} {k[2]}  adapter ..{k[3]}")


a, b = load(sys.argv[1]), load(sys.argv[2])
report("appeared", [b[h] for h in b.keys() - a.keys()])
report("disappeared", [a[h] for h in a.keys() - b.keys()])
