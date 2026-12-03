"""Record CPP-5 initialization fixture results from Python checkouts and C++ adapters.

Each fixture keeps its source, classification and reason. This tool fills the
named result columns without changing those fields. Python columns come from a
genia-2026 checkout's protocol adapter. C++ columns come from adapter executables.

A fixture with `"mode": "repl"` runs its source as one scripted REPL session
through the CLI operation. Its stdout and stderr are compared without trailing
newlines, as the shared spec runner compares CLI results.

`expected` follows the classification: `reference` expects the provider result,
`boundary` expects unsupported, and `baseline-debt` expects the unchanged CPP-4
result (or `debt_result` when CPP-4 cannot run the program). Each C++ column
gets a `<label>_matches` flag.
"""

import argparse
import json
import os
from pathlib import Path
import subprocess

UNSUPPORTED = {"status": "unsupported", "result": None}


def expected(case: dict) -> dict:
    """Return the accepted result for one classified fixture."""
    if case["classification"] == "reference":
        return case["python"]
    if case["classification"] == "boundary":
        return UNSUPPORTED
    return case.get("debt_result", case["cpp4"])


def request(case: dict) -> str:
    """Return one E16-1 eval request, or a scripted REPL CLI request, for a fixture."""
    if case.get("mode") == "repl":
        operation, payload = "cli", {"source": case["source"], "file": None, "command": None,
                                     "stdin": case["source"], "argv": [], "debug_stdio": False}
    else:
        operation, payload = "eval", {"source": case["source"], "argv": None, "stdin": None}
    return json.dumps({"protocol_version": "1", "case_id": case.get("id", "sweep"),
                       "operation": operation, "input": payload}) + "\n"


def comparable(case: dict, response: dict) -> dict:
    """Keep status and result, stripping trailing CLI newlines for a REPL fixture."""
    result = response.get("result")
    if case.get("mode") == "repl" and result is not None:
        result = dict(result, stdout=result["stdout"].rstrip("\n"),
                      stderr=result["stderr"].rstrip("\n"))
    return {"status": response["status"], "result": result}


def run(command: list[str], cwd: Path | None, env: dict[str, str] | None, case: dict) -> dict:
    """Run one adapter process and keep only the comparable status and result."""
    process = subprocess.run(command, input=request(case), text=True, capture_output=True,
                             cwd=cwd, env=env, timeout=60, check=True)
    return comparable(case, json.loads(process.stdout.strip().splitlines()[-1]))


def main() -> None:
    """Fill the requested columns and rewrite the fixture file in place."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fixtures", type=Path)
    parser.add_argument("--python", action="append", default=[], metavar="LABEL=CHECKOUT")
    parser.add_argument("--adapter", action="append", default=[], metavar="LABEL=EXECUTABLE")
    args = parser.parse_args()
    hosts = []
    for spec in args.python:
        label, checkout = spec.split("=", 1)
        env = dict(os.environ, PYTHONPATH="src:.")
        hosts.append((label, ["python3", "hosts/python/protocol_adapter.py"], Path(checkout), env))
    for spec in args.adapter:
        label, executable = spec.split("=", 1)
        hosts.append((label, [str(Path(executable).resolve())], None, None))
    cases = json.loads(args.fixtures.read_text())
    adapters = [spec.split("=", 1)[0] for spec in args.adapter]
    for case in cases:
        for label, command, cwd, env in hosts:
            case[label] = run(command, cwd, env, case)
        case["expected"] = expected(case)
        for label in dict.fromkeys(("cpp4", "reviewed", "candidate", "corrected", "ordered",
                                    *adapters)):
            if label in case:
                case[f"{label}_matches"] = case[label] == case["expected"]
    args.fixtures.write_text(json.dumps(cases, indent=2, ensure_ascii=False) + "\n")


if __name__ == "__main__":
    main()
