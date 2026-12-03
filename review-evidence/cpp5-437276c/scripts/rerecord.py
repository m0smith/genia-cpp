"""Re-run committed fixture python/pin columns against live references and the
candidate against `expected`; report every difference. Independent oracle check."""
import json, os, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
R = "/home/user/rev"
HOSTS = {"python": (["python3", "hosts/python/protocol_adapter.py"], f"{R}/py-86e8ae3"),
         "pin": (["python3", "hosts/python/protocol_adapter.py"], f"{R}/py-8ad3715"),
         "cand": ([f"{R}/build-437276c/genia-adapter"], None),
         "cpp4": ([f"{R}/build-bb7fced/genia-adapter"], None)}
def req(c):
    if c.get("mode") == "repl":
        return {"protocol_version": "1", "case_id": c["id"], "operation": "cli", "input": {"source": c["source"], "file": None, "command": None, "stdin": c["source"], "argv": [], "debug_stdio": False}}
    return {"protocol_version": "1", "case_id": c["id"], "operation": "eval", "input": {"source": c["source"], "argv": None, "stdin": None}}
def run(h, c):
    cmd, cwd = HOSTS[h]
    p = subprocess.run(cmd, input=json.dumps(req(c)) + "\n", text=True, capture_output=True, cwd=cwd,
                       env=dict(os.environ, PYTHONPATH="src:.") if cwd else None, timeout=60)
    r = json.loads(p.stdout.strip().splitlines()[-1])
    res = r.get("result")
    if c.get("mode") == "repl" and res:
        res = dict(res, stdout=res["stdout"].rstrip("\n"), stderr=res["stderr"].rstrip("\n"))
    return {"status": r["status"], "result": res}
suite = sys.argv[1]; path = f"{R}/cpp-437276c/docs/evidence/cpp5-{suite}-red/fixtures.json"
fx = json.load(open(path)); hosts = sys.argv[2].split(",")
with ThreadPoolExecutor(4) as pool:
    got = list(pool.map(lambda c: {h: run(h, c) for h in hosts}, fx))
diffs = 0; summary = {"cand_vs_expected": 0, "cand_vs_python": 0, "cand_unsupported": 0, "cand_wrong": 0}
for c, g in zip(fx, got):
    for h in hosts:
        col = {"cand": "expected"}.get(h, h)
        if col in c and g[h] != c[col]:
            diffs += 1; print(f"DIFF {suite} {c['id']} {h} vs recorded {col}: live={json.dumps(g[h])} recorded={json.dumps(c[col])}")
    if "cand" in g:
        if g["cand"] == g.get("python"): summary["cand_vs_python"] += 1
        elif g["cand"]["status"] == "unsupported": summary["cand_unsupported"] += 1
        else:
            summary["cand_wrong"] += 1; print(f"WRONG {suite} {c['id']} [{c.get('classification')}] cand={json.dumps(g['cand'])} py={json.dumps(g.get('python'))}")
    if g.get("python") != g.get("pin"): print(f"PIN!=PY {suite} {c['id']}")
json.dump([{**c, "live": g} for c, g in zip(fx, got)], open(f"{R}/rerecord/{suite}.json", "w"), indent=1)
print(suite, "fixtures", len(fx), "recorded-column diffs", diffs, summary)
