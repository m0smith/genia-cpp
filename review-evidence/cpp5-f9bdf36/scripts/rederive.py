"""Re-derive focused fixture expectations from live Python provider and pin."""
import json, os, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

R = "/home/user/review"
C = f"{R}/cpp-f9bdf36"


def py(checkout, source, mode=None):
    if mode == "repl":
        req = {"protocol_version": "1", "case_id": "x", "operation": "cli",
               "input": {"source": source, "file": None, "command": None, "stdin": source,
                         "argv": [], "debug_stdio": False}}
    else:
        req = {"protocol_version": "1", "case_id": "x", "operation": "eval",
               "input": {"source": source, "argv": None, "stdin": None}}
    p = subprocess.run(["python3", "hosts/python/protocol_adapter.py"], input=json.dumps(req) + "\n",
                       text=True, capture_output=True, cwd=checkout,
                       env=dict(os.environ, PYTHONPATH="src:."), timeout=60)
    r = json.loads(p.stdout.strip().splitlines()[-1])
    res = r.get("result")
    if mode == "repl" and res:
        res = dict(res, stdout=res["stdout"].rstrip("\n"), stderr=res["stderr"].rstrip("\n"))
    return {"status": r["status"], "result": res}


def check(label, cases, expected_of):
    def one(c):
        return [py(f"{R}/py-86e8ae3", c["source"], c.get("mode")),
                py(f"{R}/py-8ad3715", c["source"], c.get("mode"))]
    with ThreadPoolExecutor(4) as pool:
        res = list(pool.map(one, cases))
    bad = 0
    for c, (p, q) in zip(cases, res):
        exp = expected_of(c)
        if exp is None:
            continue
        m1, m2 = p == exp, q == exp
        if not (m1 and m2):
            bad += 1
            print(f"  {label} {c['id']}: provider={'=' if m1 else json.dumps(p)} pin={'=' if m2 else json.dumps(q)} expected={json.dumps(exp)}")
    print(f"{label}: {len(cases)} cases, {bad} not equal to live Python (provider and pin)")


plain = lambda c: {"status": "ok", "result": c["result"]}
check("cpp5_cases", json.load(open(f"{C}/tests/cpp5_cases.json")), plain)
check("cpp5_prelude", json.load(open(f"{C}/tests/cpp5_prelude_cases.json")), plain)
check("cpp4_cases", json.load(open(f"{C}/tests/cpp4_cases.json")), plain)
for g in ("b1", "b2", "b3"):
    cs = json.load(open(f"{C}/docs/evidence/cpp5-review-red/{g}.json"))
    check(f"review-{g} (expected column)", cs, lambda c: c.get("python") or (c["expected"] if c["expected"]["status"] == "ok" else None))
cs = json.load(open(f"{C}/docs/evidence/cpp5-assignment-red/fixtures.json"))
check("assignment (expected column)", cs, lambda c: c.get("python") or (c["expected"] if c["expected"]["status"] == "ok" else None))
