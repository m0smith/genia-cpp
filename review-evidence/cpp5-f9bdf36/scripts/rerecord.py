"""Independently re-record committed CPP-5 fixtures and compare with committed columns.

Usage: rerecord.py FIXTURES.json OUT.json col=host ...
hosts: py, pin, cpp4, 41c, 8b7, cand
"""
import json, os, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

R = "/home/user/review"
HOSTS = {
    "py": (["python3", "hosts/python/protocol_adapter.py"], f"{R}/py-86e8ae3"),
    "pin": (["python3", "hosts/python/protocol_adapter.py"], f"{R}/py-8ad3715"),
    "cpp4": ([f"{R}/cpp-bb7fced/build/genia-adapter"], None),
    "41c": ([f"{R}/cpp-41c73db/build/genia-adapter"], None),
    "8b7": ([f"{R}/cpp-8b763b4/build/genia-adapter"], None),
    "cand": ([f"{R}/cpp-f9bdf36/build/genia-adapter"], None),
}


def request(case):
    if case.get("mode") == "repl":
        op, payload = "cli", {"source": case["source"], "file": None, "command": None,
                              "stdin": case["source"], "argv": [], "debug_stdio": False}
    else:
        op, payload = "eval", {"source": case["source"], "argv": None, "stdin": None}
    return json.dumps({"protocol_version": "1", "case_id": case["id"], "operation": op,
                       "input": payload}) + "\n"


def run(h, case):
    cmd, cwd = HOSTS[h]
    env = dict(os.environ, PYTHONPATH="src:.") if cwd else None
    p = subprocess.run(cmd, input=request(case), text=True, capture_output=True, cwd=cwd, env=env,
                       timeout=60)
    r = json.loads(p.stdout.strip().splitlines()[-1])
    res = r.get("result")
    if case.get("mode") == "repl" and res is not None:
        res = dict(res, stdout=res["stdout"].rstrip("\n"), stderr=res["stderr"].rstrip("\n"))
    return {"status": r["status"], "result": res, "adapter_stderr": p.stderr}


def main():
    fx = json.load(open(sys.argv[1]))
    cols = [a.split("=") for a in sys.argv[3:]]
    with ThreadPoolExecutor(4) as pool:
        res = list(pool.map(lambda c: {col: run(h, c) for col, h in cols}, fx))
    out, diffs = [], 0
    for c, r in zip(fx, res):
        row = {"id": c["id"], "classification": c["classification"]}
        for col, _ in cols:
            mine = {"status": r[col]["status"], "result": r[col]["result"]}
            row[col] = mine
            if r[col]["adapter_stderr"].strip():
                row[col + "_adapter_stderr"] = r[col]["adapter_stderr"]
            if col in c and c[col] != mine:
                diffs += 1
                print(f"DIFF {c['id']} {col}: committed={json.dumps(c[col])} mine={json.dumps(mine)}")
        out.append(row)
    json.dump(out, open(sys.argv[2], "w"), indent=1, ensure_ascii=False)
    print(f"{len(fx)} fixtures, {diffs} column differences from committed")


if __name__ == "__main__":
    main()
