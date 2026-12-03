"""Independent CPP-5 review probe harness (437276c review).

Usage: probe.py CASES.json OUT.json [host,host,...]
CASES: list of {"id", "source", optional "mode": "repl"|"eval"|"parse"|"lower"}.
Each case runs in a fresh adapter process per host. Results are
[exit_code, stdout, stderr] (REPL output right-stripped) or the status string.
"""
import json, os, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

R = "/home/user/rev"
ALL = {
    "py": (["python3", "hosts/python/protocol_adapter.py"], f"{R}/py-86e8ae3"),
    "pin": (["python3", "hosts/python/protocol_adapter.py"], f"{R}/py-8ad3715"),
    "cpp4": ([f"{R}/build-bb7fced/genia-adapter"], None),
    "41c": ([f"{R}/build-41c73db/genia-adapter"], None),
    "8b7": ([f"{R}/build-8b763b4/genia-adapter"], None),
    "f9b": ([f"{R}/build-f9bdf36/genia-adapter"], None),
    "7e1": ([f"{R}/build-7e18793/genia-adapter"], None),
    "cand": ([f"{R}/build-437276c/genia-adapter"], None),
}


def request(case):
    mode = case.get("mode", "eval")
    if mode in ("parse", "lower"):
        op, payload = mode, {"source": case["source"]}
    elif mode == "repl":
        op, payload = "cli", {"source": case["source"], "file": None, "command": None,
                              "stdin": case["source"], "argv": [], "debug_stdio": False}
    else:
        op, payload = "eval", {"source": case["source"], "argv": None, "stdin": None}
    return json.dumps({"protocol_version": "1", "case_id": case["id"], "operation": op,
                       "input": payload}) + "\n"


def run(label, case):
    cmd, cwd = ALL[label]
    if cwd is None and not os.path.exists(cmd[0]):
        return "n/a"
    env = dict(os.environ, PYTHONPATH="src:.") if cwd else None
    try:
        p = subprocess.run(cmd, input=request(case), text=True, capture_output=True, cwd=cwd,
                           env=env, timeout=60)
        r = json.loads(p.stdout.strip().splitlines()[-1])
    except Exception as e:  # noqa: BLE001
        return f"protocol_error:{type(e).__name__}"
    if r["status"] != "ok":
        return r["status"]
    res = r["result"]
    if case.get("mode") in ("parse", "lower"):
        return json.dumps(res, sort_keys=True)
    out, err = res["stdout"], res["stderr"]
    if case.get("mode") == "repl":
        out, err = out.rstrip("\n"), err.rstrip("\n")
    return json.dumps([res["exit_code"], out, err], ensure_ascii=False)


def main():
    cases = json.load(open(sys.argv[1]))
    hosts = sys.argv[3].split(",") if len(sys.argv) > 3 else list(ALL)
    with ThreadPoolExecutor(4) as pool:
        rows = list(pool.map(lambda c: {h: run(h, c) for h in hosts}, cases))
    out = []
    for c, d in zip(cases, rows):
        py = d.get("py")
        tags = []
        if "pin" in d and d["pin"] != py:
            tags.append("PIN!=PY")
        for k in hosts:
            if k in ("py", "pin"):
                continue
            v = d[k]
            tags.append(f"{k}:" + ("M" if v == py else "U" if v == "unsupported" else "n/a" if v == "n/a" else "W"))
        print(f"### {c['id']}  {' '.join(tags)}")
        print(f"    src : {c['source']!r} [{c.get('mode', 'eval')}]")
        print(f"    py  : {py}")
        for k in hosts:
            if k != "py" and d[k] != py:
                print(f"    {k:4}: {d[k]}")
        out.append({**c, "results": d})
    json.dump(out, open(sys.argv[2], "w"), indent=1, ensure_ascii=False)


if __name__ == "__main__":
    main()
