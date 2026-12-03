"""Independent concurrency stress for CPP-5 review (437276c).

Usage: conc.py ADAPTER SCENARIO RUNS JOBS OUT.jsonl
Prints result tallies and a sanitizer classification based on stack frames:
  shutdown  : report whose frames are only the R25 quiescence condvar pattern
  env       : any frame in environment/evaluator/global_env/cpp5_prelude/value
  other     : anything else
"""
import json, re, subprocess, sys
from collections import Counter
from concurrent.futures import ThreadPoolExecutor

S = {
    # committed scenarios (copied verbatim from tests/tools/cpp5_concurrency_check.py)
    "load": "c = cell(0)\ncell_send(c, (s) -> count([1, 2]))\nreduce((a, b) -> a + b, 0, [1, 2, 3])",
    "assignment": "pi = 7\nc = cell(0)\nset_pi(s) = { pi = 8; inc(pi) }\ncell_send(c, set_pi)\ninc(pi)",
    "lifetime": "f() = { c = cell(0); cell_send(c, (x) -> x + 1); 0 }\nf()",
    # reviewer scenarios
    "math-vs-list": "c = cell(0)\ncell_send(c, (s) -> inc(s))\ncount([1, 2])",
    "validation-vs-math": "c = cell(0)\ncell_send(c, (s) -> validate_each([], (x) -> some(x)))\ninc(1)",
    "failed-load": "append(a, b) = 0\nc = cell(0)\ncell_send(c, (s) -> count([1]))\ncount([1])",
    "group-extend": "f(x) = x\nc = cell(0)\ncell_send(c, (s) -> f(1))\nf(x, y) = x + y\nf(1, 2)",
    "root-assign": "x = 0\nc = cell(0)\nset_x(s) = { x = 5; s }\ncell_send(c, set_x)\nx = 1\nx",
    "two-cells": "a = cell(0)\nb = cell(0)\ncell_send(a, (s) -> count([1]))\ncell_send(b, (s) -> inc(s))\nmap((x) -> x, [1, 2])",
    "alias-extend": "f(x) = x\nal = f\nc = cell(0)\ncell_send(c, (s) -> al(1))\nf(x, y) = x + y\nal(1, 2)",
}
EXPECTED = {
    "load": {(0, "6")}, "assignment": {(0, "8"), (0, "9")}, "lifetime": {(0, "0")},
    "math-vs-list": {(0, "2")}, "validation-vs-math": {(0, "2")},
    # main thread fails first (append/2) or the worker failed first (list/0 on retry)
    "failed-load": {(1, "Error: Duplicate function definition: append/2"),
                    (1, "Error: Duplicate function definition: list/0")},
    "group-extend": {(0, "3")}, "root-assign": {(0, "1"), (0, "5")},
    "two-cells": {(0, "[1, 2]")}, "alias-extend": {(0, "3")},
}
ENV = re.compile(r"(environment\.hpp|evaluator\.hpp|global_env\.hpp|cpp5_prelude\.hpp|value\.hpp)")


def req(src):
    return json.dumps({"protocol_version": "1", "case_id": "c", "operation": "eval",
                       "input": {"source": src, "argv": None, "stdin": None}}) + "\n"


def once(adapter, src):
    try:
        p = subprocess.run([adapter], input=req(src), text=True, capture_output=True, timeout=30)
        return {"exit": p.returncode, "stdout": p.stdout, "stderr": p.stderr}
    except subprocess.TimeoutExpired:
        return {"exit": None, "stdout": "", "stderr": "TIMEOUT"}


def classify(report):
    if ENV.search(report):
        return "env"
    if "pthread_cond_broadcast" in report and "pthread_cond_destroy" in report and \
            ("r25_quiescence" in report or "R25Quiescence" in report):
        return "shutdown"
    return "other"


def main():
    adapter, scen, runs, jobs, out = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4]), sys.argv[5]
    with ThreadPoolExecutor(jobs) as pool:
        rs = list(pool.map(lambda _: once(adapter, S[scen]), range(runs)))
    with open(out, "w") as f:
        for r in rs:
            f.write(json.dumps(r) + "\n")
    res, san = Counter(), Counter()
    for r in rs:
        reports = r["stderr"].split("WARNING: ThreadSanitizer: ")[1:]
        for rep in reports:
            san[classify(rep)] += 1
        if r["stderr"] == "TIMEOUT":
            res["TIMEOUT"] += 1
            continue
        try:
            reply = json.loads(r["stdout"].strip().splitlines()[-1])
        except Exception:  # noqa: BLE001
            res[f"no-response(exit {r['exit']})"] += 1
            continue
        if reply["status"] != "ok":
            res[reply["status"]] += 1
            continue
        x = reply["result"]
        key = (x["exit_code"], (x["stdout"] if x["exit_code"] == 0 else x["stderr"]).strip())
        ok = key in EXPECTED[scen] and r["exit"] in (0, 66)
        res[("expected " if ok else "UNEXPECTED ") + repr(key) + ("" if r["exit"] == 0 else f" proc-exit={r['exit']}")] += 1
    print(scen, dict(res), "sanitizer:", dict(san))


if __name__ == "__main__":
    main()
