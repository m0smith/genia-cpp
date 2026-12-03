"""Finding 2: run the Cell-concurrent autoload program N times on one host and tally results.
Usage: race.py LABEL N   (LABEL in py, pin, cpp4, 8b7, cand)"""
import json, os, subprocess, sys
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
R = "/home/user/review"
HOSTS = {"py": (["python3", "hosts/python/protocol_adapter.py"], f"{R}/py-86e8ae3"),
         "pin": (["python3", "hosts/python/protocol_adapter.py"], f"{R}/py-8ad3715"),
         "cpp4": ([f"{R}/cpp-bb7fced/build/genia-adapter"], None),
         "41c": ([f"{R}/cpp-41c73db/build/genia-adapter"], None),
         "8b7": ([f"{R}/cpp-8b763b4/build/genia-adapter"], None),
         "cand": ([f"{R}/cpp-f9bdf36/build/genia-adapter"], None)}
SRC = "c = cell(0)\ncell_send(c, (s) -> count([1, 2]))\nreduce((a, b) -> a + b, 0, [1, 2, 3])"
REQ = json.dumps({"protocol_version": "1", "case_id": "f2", "operation": "eval",
                  "input": {"source": SRC, "argv": None, "stdin": None}}) + "\n"
cmd, cwd = HOSTS[sys.argv[1]]
env = dict(os.environ, PYTHONPATH="src:.") if cwd else None
def one(_):
    p = subprocess.run(cmd, input=REQ, text=True, capture_output=True, cwd=cwd, env=env, timeout=60)
    r = json.loads(p.stdout.strip().splitlines()[-1])
    res = r.get("result") or {}
    return json.dumps([r["status"], res.get("exit_code"), res.get("stdout"), res.get("stderr")])
with ThreadPoolExecutor(8) as pool:
    c = Counter(pool.map(one, range(int(sys.argv[2]))))
for k, v in c.most_common():
    print(v, k)
