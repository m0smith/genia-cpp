"""Exercise the CPP-5 Cell/autoload boundary in isolated adapter processes."""

import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import subprocess

from record_cpp5_initialization import request


SOURCES = {
    "load": """c = cell(0)
cell_send(c, (s) -> count([1, 2]))
reduce((a, b) -> a + b, 0, [1, 2, 3])""",
    "assignment": """pi = 7
c = cell(0)
set_pi(s) = { pi = 8; inc(pi) }
cell_send(c, set_pi)
inc(pi)""",
    "lifetime": """f() = { c = cell(0); cell_send(c, (x) -> x + 1); 0 }
f()""",
}
EXPECTED = {"load": {"6"}, "assignment": {"8", "9"}, "lifetime": {"0"}}


def observe(adapter, payload):
    """Return exact process streams and status, preserving timeouts."""
    try:
        completed = subprocess.run([adapter], input=payload, text=True,
                                   capture_output=True, timeout=15, check=False)
    except subprocess.TimeoutExpired:
        return {"exit_code": None, "stdout": "", "stderr": "timeout"}
    return {"exit_code": completed.returncode, "stdout": completed.stdout,
            "stderr": completed.stderr}


def main():
    """Record each run and fail on a wrong result or a non-shutdown race."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("adapter", type=Path)
    parser.add_argument("scenario", choices=SOURCES)
    parser.add_argument("runs", type=int)
    parser.add_argument("--jobs", type=int, default=8)
    parser.add_argument("--tsan", action="store_true")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    payload = request({"id": args.scenario, "source": SOURCES[args.scenario]})
    adapter = str(args.adapter.resolve())
    with ThreadPoolExecutor(args.jobs) as pool:
        runs = list(pool.map(lambda _: observe(adapter, payload), range(args.runs)))
    args.output.write_text("".join(json.dumps(run) + "\n" for run in runs))
    results = Counter()
    races = Counter()
    for run in runs:
        report_blocks = run["stderr"].split("WARNING: ThreadSanitizer: ")
        for report in report_blocks[1:]:
            if ("#0 pthread_cond_broadcast " in report and
                    "#0 pthread_cond_destroy " in report and
                    ("r25_quiescence.hpp" in report or "R25Quiescence" in report)):
                races["baseline shutdown condvar"] += 1
            else:
                races["other sanitizer report"] += 1
        try:
            reply = json.loads(run["stdout"])
        except json.JSONDecodeError:
            results[f"no response (process exit {run['exit_code']})"] += 1
            continue
        result = reply.get("result") or {}
        status, code = reply["status"], result.get("exit_code")
        output, error = result.get("stdout", "").strip(), result.get("stderr", "").strip()
        if (status == "ok" and code == 0 and output in EXPECTED[args.scenario] and not error and
                (run["exit_code"] == 0 or
                 (args.tsan and run["exit_code"] == 66 and len(report_blocks) > 1))):
            results["expected"] += 1
        else:
            results[str((status, code, output, error, run["exit_code"]))] += 1
    print(f"results={dict(results)}")
    print(f"sanitizer={dict(races)}")
    return int(results["expected"] != args.runs or races["other sanitizer report"] > 0)


if __name__ == "__main__":
    raise SystemExit(main())
