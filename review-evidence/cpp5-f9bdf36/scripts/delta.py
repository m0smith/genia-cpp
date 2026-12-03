"""Per-case delta analysis of a sweep TSV.

Usage: delta.py FRESH.tsv COMMITTED.tsv OUTDIR
For the final column vs each earlier C++ column: lost matches (incl. match->unsupported),
gained matches, unsupported transitions, new wrong answers. Python column 0 is the oracle;
also reports provider/pin disagreement and committed-vs-fresh differences.
"""
import csv, json, sys
from collections import Counter
from pathlib import Path

fresh, committed, outdir = sys.argv[1], sys.argv[2], Path(sys.argv[3])
outdir.mkdir(parents=True, exist_ok=True)


def load(p):
    with open(p, newline="") as f:
        rows = list(csv.reader(f, delimiter="\t", quoting=csv.QUOTE_NONE))
    return rows[0], rows[1:]


hdr, rows = load(fresh)
chdr, crows = load(committed)
key = lambda r: tuple(r[:4])
print("header", hdr)
print("committed header", chdr)
fk = [key(r) for r in rows]
ck = [key(r) for r in crows]
print(f"rows fresh={len(rows)} committed={len(crows)} same keys in order={fk == ck} dup keys={len(fk) - len(set(fk))}")
cmap = {key(r): dict(zip(chdr, r)) for r in crows}
diff = Counter()
for r in rows:
    d = dict(zip(hdr, r))
    c = cmap.get(key(r))
    for col in hdr[4:]:
        if c is not None and col in c and c[col] != d[col]:
            diff[col] += 1
print("fresh vs committed column differences:", dict(diff) or "none")
P, PIN = hdr[4], hdr[5]
cpp = hdr[6:]
final = cpp[-1]
print(f"{P} vs {PIN} disagreements:", sum(dict(zip(hdr, r))[P] != dict(zip(hdr, r))[PIN] for r in rows))


def cls(v, py):
    return "match" if v == py else ("unsupported" if v == "unsupported" else "wrong")


summary = {}
for col in cpp:
    summary[col] = Counter(cls(dict(zip(hdr, r))[col], dict(zip(hdr, r))[P]) for r in rows)
print("status counts:", {k: dict(v) for k, v in summary.items()})
report = {}
for base in cpp[:-1]:
    t = Counter()
    sets = {"lost": [], "gained": [], "to_unsupported": [], "from_unsupported": [],
            "new_wrong": [], "wrong_changed": []}
    for r in rows:
        d = dict(zip(hdr, r))
        b, f, py = cls(d[base], d[P]), cls(d[final], d[P]), d[P]
        t[(b, f)] += 1
        k = " | ".join(r[:4])
        if b == "match" and f != "match":
            sets["lost"].append(k)
        if b != "match" and f == "match":
            sets["gained"].append(k)
        if b != "unsupported" and f == "unsupported":
            sets["to_unsupported"].append(k)
        if b == "unsupported" and f != "unsupported":
            sets["from_unsupported"].append(k)
        if f == "wrong" and b != "wrong":
            sets["new_wrong"].append(k)
        if f == "wrong" and b == "wrong" and d[base] != d[final]:
            sets["wrong_changed"].append(k)
    report[base] = {k: v for k, v in sets.items()}
    print(f"\n{final} vs {base}: transitions {dict(sorted(t.items()))}")
    for k, v in sets.items():
        print(f"  {k}: {len(v)}")
        for x in v[:12]:
            print(f"     {x}")
json.dump(report, open(outdir / "delta.json", "w"), indent=1)
