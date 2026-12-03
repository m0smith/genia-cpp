"""Per-case sweep deltas. Usage: delta.py FRESH.tsv HIST.tsv OUT.json"""
import csv, json, sys
csv.field_size_limit(10**8)
def load(p):
    rows = list(csv.reader(open(p), delimiter="\t", quoting=csv.QUOTE_NONE))
    h = rows[0]; return h, {(i,) + tuple(r[:4]): dict(zip(h, r)) for i, r in enumerate(rows[1:])}
fh, fresh = load(sys.argv[1]); hh, hist = load(sys.argv[2])
assert set(fresh) == set(hist), "case identities differ"
print("cases", len(fresh), "fresh cols", fh[4:], "hist cols", hh[4:])
# verify reuse: shared columns must be identical
for fcol, hcol in [("provider", hh[4]), ("pin", hh[5]), ("cpp4", "cpp4"), ("ordered", "ordered")]:
    d = [k for k in fresh if fresh[k][fcol] != hist[k][hcol]]
    print(f"reuse-check fresh {fcol} vs hist {hcol}: {len(d)} differences", d[:5])
cols = {"cpp4": ("f", "cpp4"), "41c73db": ("h", "reviewed"), "8b763b4": ("h", "candidate"), "f9bdf36": ("f", "ordered")}
cls = lambda v, py: "match" if v == py else "unsupported" if v == "unsupported" else "wrong"
out = {}
for name, (src, col) in cols.items():
    s = {k: [] for k in ("lost", "gained", "to_unsupported", "from_unsupported", "new_wrong", "wrong_changed")}
    for k in fresh:
        py = fresh[k]["provider"]; new = fresh[k]["final"]
        old = (fresh if src == "f" else hist)[k][col]
        a, b = cls(old, py), cls(new, py)
        key = "|".join(map(str, k))
        if a == "match" and b != "match": s["lost"].append(key)
        if a != "match" and b == "match": s["gained"].append(key)
        if a != "unsupported" and b == "unsupported": s["to_unsupported"].append(key)
        if a == "unsupported" and b != "unsupported": s["from_unsupported"].append(key)
        if a != "wrong" and b == "wrong": s["new_wrong"].append(key)
        if a == "wrong" and b == "wrong" and old != new: s["wrong_changed"].append(key)
    out[name] = s
    print(f"final vs {name}: " + " ".join(f"{k}={len(v)}" for k, v in s.items()))
from collections import Counter
print("final totals", Counter(cls(fresh[k]["final"], fresh[k]["provider"]) for k in fresh))
print("provider!=pin", sum(fresh[k]["provider"] != fresh[k]["pin"] for k in fresh))
json.dump(out, open(sys.argv[3], "w"), indent=1)
