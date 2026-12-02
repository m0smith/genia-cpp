"""Sweep reference-owned names for CPP-5 initialization and assignment timing.

The name set is every Python autoload registration, every public root binding
and every name declared by a registered prelude unit. Each name runs through
an in-function assignment and a top-level assignment, each alone and each
followed by loading one bounded C++ unit (list, math or validation), plus an
in-function assignment after the name's own bounded unit has loaded. Divergent
C++ results are classified against the baseline column: regressed (baseline
matched Python), reachable (baseline unsupported) or changed (both diverge). Python columns come from genia-2026
checkouts and C++ columns from adapter executables. The output is a TSV with
one comparable result per column, followed by a summary on stderr.
"""

import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import re
import subprocess
import sys

NAMES = """
import json
import sys
sys.path.insert(0, "src")
from genia.environment import runtime_owned_manifest
from genia.interpreter import make_global_env
r = make_global_env().runtime_scope()
units = {}
for (name, _), path in r.autoloads.items():
    units.setdefault(name, path)
declared = {}
for path in sorted(set(r.autoloads.values())):
    for name in runtime_owned_manifest([path]):
        declared.setdefault(name, path)
print(json.dumps({"autoload": units, "declared": declared, "host": sorted(r.values)}))
"""

# A bare reference to one trigger loads each unit the C++ host can load.
LOADERS = {"std/prelude/list.genia": "count", "std/prelude/math.genia": "inc",
           "std/prelude/validation.genia": "validate_each"}
IDENTIFIER = re.compile(r"^[a-z_][A-Za-z0-9_]*[?!]?$")


def programs(name: str, unit: str | None) -> list[tuple[str, str]]:
    """Return the template label and source for each program run for name."""
    rows = [("fn-before", f"f() = {{ {name} = 1; 0 }}; f(); {name}"),
            ("top-level", f"{name} = 1; {name}")]
    for path, loader in LOADERS.items():
        short = Path(path).stem
        rows.append((f"fn-before-{short}", f"f() = {{ {name} = 1; 0 }}; f(); {loader}; {name}"))
        rows.append((f"top-level-{short}", f"{name} = 1; {loader}; {name}"))
    if unit in LOADERS:
        rows.append(("fn-after", f"{LOADERS[unit]}; f() = {{ {name} = 1; 0 }}; f(); {name}"))
    return rows


def encode(response: dict) -> str:
    """Render one comparable result on a single TSV field."""
    if response["status"] != "ok":
        return response["status"]
    result = response["result"]
    return json.dumps([result["exit_code"], result["stdout"], result["stderr"]],
                      ensure_ascii=False)


def run(command: list[str], cwd: Path | None, env: dict | None, source: str) -> str:
    """Run one eval request in a fresh adapter process."""
    line = json.dumps({"protocol_version": "1", "case_id": "sweep", "operation": "eval",
                       "input": {"source": source, "argv": None, "stdin": None}}) + "\n"
    process = subprocess.run(command, input=line, text=True, capture_output=True,
                             cwd=cwd, env=env, timeout=60, check=False)
    try:
        return encode(json.loads(process.stdout.strip().splitlines()[-1]))
    except (IndexError, json.JSONDecodeError, KeyError):
        return "protocol_error"


def main() -> int:
    """Write the sweep TSV to stdout and report divergences from each C++ baseline."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--python", action="append", default=[], metavar="LABEL=CHECKOUT")
    parser.add_argument("--adapter", action="append", default=[], metavar="LABEL=EXECUTABLE")
    parser.add_argument("--baseline", default="cpp4", help="C++ column used for new divergences")
    parser.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    hosts = []
    for spec in args.python:
        label, checkout = spec.split("=", 1)
        hosts.append((label, ["python3", "hosts/python/protocol_adapter.py"], Path(checkout),
                      dict(os.environ, PYTHONPATH="src:.")))
    for spec in args.adapter:
        label, executable = spec.split("=", 1)
        hosts.append((label, [str(Path(executable).resolve())], None, None))
    reference = hosts[0][2]
    names = json.loads(subprocess.check_output([sys.executable, "-c", NAMES], cwd=reference))
    kinds: dict[str, tuple[str, str | None]] = {}
    for name in names["host"]:
        kinds[name] = ("host", None)
    for name, path in names["declared"].items():
        kinds.setdefault(name, ("declared", path))
    for name, path in names["autoload"].items():
        kinds[name] = ("autoload", path)
    rows = [(name, kind, unit, label, source)
            for name, (kind, unit) in sorted(kinds.items()) if IDENTIFIER.match(name)
            for label, source in programs(name, unit)]
    with ThreadPoolExecutor(args.jobs) as pool:
        results = list(pool.map(
            lambda row: [run(command, cwd, env, row[4]) for _, command, cwd, env in hosts], rows))
    labels = [label for label, *_ in hosts]
    print("\t".join(["name", "kind", "unit", "program", *labels]))
    for (name, kind, unit, label, _), outcome in zip(rows, results):
        print("\t".join([name, kind, unit or "", label, *outcome]))
    for index, label in enumerate(labels):
        if index < len(args.python):
            if outcome_differs := sum(o[index] != o[0] for o in results):
                print(f"{label}: {outcome_differs} programs differ from {labels[0]}",
                      file=sys.stderr)
            continue
        base = labels.index(args.baseline) if args.baseline in labels else None
        counts = dict.fromkeys(("match", "unsupported", "diverge", "regressed", "reachable",
                                "changed"), 0)
        for (name, _, _, program, _), outcome in zip(rows, results):
            actual, expected = outcome[index], outcome[0]
            baseline = outcome[base] if base is not None and base != index else actual
            if actual == expected:
                counts["match"] += 1
                continue
            counts["unsupported" if actual == "unsupported" else "diverge"] += 1
            # Regressed: the baseline matched Python. Reachable: the baseline was
            # unsupported and this column now diverges. Changed: both diverge differently.
            if baseline == expected:
                category = "regressed"
            elif actual == "unsupported" or baseline == actual:
                continue
            elif baseline == "unsupported":
                category = "reachable"
            else:
                category = "changed"
            counts[category] += 1
            print(f"{label} {category.upper()} {name} {program}", file=sys.stderr)
        print(f"{label}: programs={len(rows)} " +
              " ".join(f"{key}={value}" for key, value in counts.items()), file=sys.stderr)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
