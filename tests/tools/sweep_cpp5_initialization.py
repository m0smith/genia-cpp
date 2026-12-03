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

`--templates load` sweeps unit loading instead. For each function declared by
a loadable unit it runs a scripted REPL session that binds the name to a
scalar, fails the unit load and then calls each of a fixed list of unit
names; an eval program that declares the function before the unit loads; and
one that declares it after. It also calls the native `map_keys` and
`map_values`, whose reference bodies call `map`, through each call form
before a List declaration or `map_acc` call.
"""

import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import re
import subprocess
import sys

from record_cpp5_initialization import comparable, request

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


# Calls that load each unit, with an alternative for when the swept name is the loader.
LOAD_CALLS = {
    "list": ("count([1])", "length([1])"),
    "math": ("inc(1)", "dec(1)"),
    "validation": ("validate_each([], (x) -> some(x))",
                   'diagnostic_reason(map_put(map_new(), "reason", 1))'),
}
FOLLOW_UPS = {
    "list": ("length([1])", "count([1])", "reduce((a, b) -> a + b, 0, [1])",
             "map((x) -> x, [1])", "map_acc((x) -> x, [], [])", "filter((x) -> true, [1])",
             "take(1, [1])", "map((x) -> x)"),
    "math": ("inc(1)", "dec(1)", "max(1, 2)", "sum([1])", "abs_impl(0 - 1)"),
    "validation": LOAD_CALLS["validation"],
}
HEADER = re.compile(r"^([A-Za-z_][A-Za-z0-9_]*[?!]?)\(([^)]*)\)\s*=", re.MULTILINE)
PROJECTIONS = {
    "call": "{name}({m})", "pipe": "{m} |> {name}", "apply-raw": "apply_raw({name}, [{m}])",
    "callback": "g(f) = f({m}); g({name})", "alias": "f = {name}; f({m})",
}
PROJECTION_FOLLOW_UPS = {"declare-map": "map(x, y) = 99; 0", "map-acc": "map_acc((x) -> x, [], [])"}


def unit_declarations(checkout: Path, unit: str) -> list[tuple[str, int]]:
    """Return each function declaration of a unit, in source order, with its fixed arity."""
    source = (checkout / f"src/genia/std/prelude/{unit}.genia").read_text()
    return [(name, len([p for p in params.split(",") if p.strip() and
                        not p.strip().startswith("..")]))
            for name, params in HEADER.findall(source)]


def load_rows(checkout: Path) -> list[tuple[str, str, str, str, dict]]:
    """Return the unit-loading programs as sweep rows."""
    rows = []
    for unit, (loader, alternative) in LOAD_CALLS.items():
        for name, arity in unit_declarations(checkout, unit):
            load = alternative if loader.startswith(name + "(") else loader
            header = f"{name}({', '.join(f'a{i}' for i in range(arity))}) = 0"
            for follow_up in FOLLOW_UPS[unit]:
                rows.append((name, unit, f"scalar-failed-load:{follow_up}",
                             {"mode": "repl", "source": f"{name} = 0\n{load}\n{follow_up}"}))
            rows.append((name, unit, f"declared-before:{arity}",
                         {"source": f"{header}; {load}; 0"}))
            rows.append((name, unit, f"declared-after:{arity}",
                         {"source": f"{load}; {header}; 0"}))
    for name in ("map_keys", "map_values"):
        for form, template in PROJECTIONS.items():
            for m in ("map_new()", 'map_put(map_new(), "a", 1)'):
                call = template.format(name=name, m=m)
                for label, follow_up in PROJECTION_FOLLOW_UPS.items():
                    rows.append((name, "projection", f"{form}:{m}:{label}",
                                 {"source": f"{call}; {follow_up}"}))
                rows.append((name, "projection", f"{form}:{m}:failed-load",
                             {"source": f"count = 0; {call}; 0"}))
    return [(name, "load", unit, label, case) for name, unit, label, case in rows]


def encode(response: dict) -> str:
    """Render one comparable result on a single TSV field."""
    if response["status"] != "ok":
        return response["status"]
    result = response["result"]
    return json.dumps([result["exit_code"], result["stdout"], result["stderr"]],
                      ensure_ascii=False)


def run(command: list[str], cwd: Path | None, env: dict | None, case: dict) -> str:
    """Run one eval request, or scripted REPL session, in a fresh adapter process."""
    process = subprocess.run(command, input=request(case), text=True, capture_output=True,
                             cwd=cwd, env=env, timeout=60, check=False)
    try:
        return encode(comparable(case, json.loads(process.stdout.strip().splitlines()[-1])))
    except (IndexError, json.JSONDecodeError, KeyError):
        return "protocol_error"


def main() -> int:
    """Write the sweep TSV to stdout and report divergences from each C++ baseline."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--python", action="append", default=[], metavar="LABEL=CHECKOUT")
    parser.add_argument("--adapter", action="append", default=[], metavar="LABEL=EXECUTABLE")
    parser.add_argument("--baseline", default="cpp4", help="C++ column used for new divergences")
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--templates", choices=("names", "load"), default="names")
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
    rows = [(name, kind, unit, label, {"source": source})
            for name, (kind, unit) in sorted(kinds.items()) if IDENTIFIER.match(name)
            for label, source in programs(name, unit)]
    if args.templates == "load":
        rows = load_rows(reference)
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
