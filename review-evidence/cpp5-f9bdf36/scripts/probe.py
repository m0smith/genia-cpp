"""Run probe programs on Python provider, pin and C++ adapters; print comparison.

Usage: probe.py CASES.json [--out results.json]
CASES: list of {"id", "source", optional "mode": "repl"}.
"""
import json, os, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

R = "/home/user/review"
HOSTS = [
    ("py", ["python3", "hosts/python/protocol_adapter.py"], f"{R}/py-86e8ae3"),
    ("pin", ["python3", "hosts/python/protocol_adapter.py"], f"{R}/py-8ad3715"),
    ("cpp4", [f"{R}/cpp-bb7fced/build/genia-adapter"], None),
    ("41c", [f"{R}/cpp-41c73db/build/genia-adapter"], None),
    ("8b7", [f"{R}/cpp-8b763b4/build/genia-adapter"], None),
    ("cand", [f"{R}/cpp-f9bdf36/build/genia-adapter"], None),
]


def request(case):
    if case.get("op") in ("parse", "lower"):
        op, payload = case["op"], {"source": case["source"]}
    elif case.get("mode") == "repl":
        op, payload = "cli", {"source": case["source"], "file": None, "command": None,
                              "stdin": case["source"], "argv": [], "debug_stdio": False}
    else:
        op, payload = "eval", {"source": case["source"], "argv": None, "stdin": None}
    return json.dumps({"protocol_version": "1", "case_id": case["id"], "operation": op,
                       "input": payload}) + "\n"


def run(host, case):
    label, cmd, cwd = host
    if not os.path.exists(cmd[0]) and cmd[0] != "python3":
        return "n/a"
    env = dict(os.environ, PYTHONPATH="src:.") if cwd else None
    try:
        p = subprocess.run(cmd, input=request(case), text=True, capture_output=True, cwd=cwd,
                           env=env, timeout=60)
        r = json.loads(p.stdout.strip().splitlines()[-1])
    except Exception as e:  # noqa
        return f"protocol_error:{type(e).__name__}"
    if r["status"] != "ok":
        return r["status"]
    res = r["result"]
    if case.get("op") in ("parse", "lower"):
        return json.dumps(res, sort_keys=True)
    out, err = res["stdout"], res["stderr"]
    if case.get("mode") == "repl":
        out, err = out.rstrip("\n"), err.rstrip("\n")
    return json.dumps([res["exit_code"], out, err], ensure_ascii=False)


def main():
    cases = json.load(open(sys.argv[1]))
    with ThreadPoolExecutor(8) as pool:
        rows = list(pool.map(lambda c: [run(h, c) for h in HOSTS], cases))
    out = []
    for c, row in zip(cases, rows):
        d = dict(zip([h[0] for h in HOSTS], row))
        py = d["py"]
        tag = []
        if d["pin"] != py:
            tag.append("PIN!=PY")
        for k in ("cpp4", "41c", "8b7", "cand"):
            v = d[k]
            tag.append(f"{k}:" + ("M" if v == py else "U" if v == "unsupported" else "n/a" if v == "n/a" else "W"))
        print(f"### {c['id']}  {' '.join(tag)}")
        print(f"    src: {c['source']!r}{' [repl]' if c.get('mode') == 'repl' else ''}")
        print(f"    py  : {py}")
        if d["pin"] != py:
            print(f"    pin : {d['pin']}")
        seen = {}
        for k in ("cpp4", "41c", "8b7", "cand"):
            if d[k] != py:
                print(f"    {k:4}: {d[k]}")
        out.append({**c, **d})
    if len(sys.argv) > 3 and sys.argv[2] == "--out":
        json.dump(out, open(sys.argv[3], "w"), indent=1, ensure_ascii=False)


if __name__ == "__main__":
    main()
