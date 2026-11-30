#!/usr/bin/env python3
"""Run shared spec cases directly against an E16-1 adapter, ignoring `requires`.

The ordinary shared runner never sends a case whose `requires` list names a
capability the host does not declare (e.g. `sheet_values`, which the C++ host
deliberately leaves `unsupported`). This tool bypasses only that applicability
gate so the individual runtime prerequisites those cases need can be observed
in isolation. It does not change any capability declaration and its results are
diagnostic evidence, never a conformance claim.

Usage, from a genia-2026 checkout at the revision under test:

    python3 direct_eval_runner.py <adapter> [--filter SUBSTR] [--only-gated]
        [--names FILE] [--json OUT.json]

`<adapter>` is the genia-adapter executable. Each case runs in its own adapter
process through the reference runner's own request builder and comparator, so
the classification (pass / fail / unsupported / protocol_error / crash /
timeout) matches the shared runner exactly.
"""
from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path.cwd()))

from tools.spec_runner.comparator import compare_spec  # noqa: E402
from tools.spec_runner.host_executor import (  # noqa: E402
    _outcome_to_actual_result,
    build_host_request,
)
from tools.spec_runner.loader import discover_specs  # noqa: E402
from tools.spec_runner.protocol import run_adapter_request  # noqa: E402


def classify(spec, adapter: str, timeout: float) -> dict:
    """Return one case's direct-run classification as a JSON-ready dict."""
    request = build_host_request(spec)
    if request is None:
        return {"name": spec.name, "kind": "unsupported", "detail": "not expressible"}
    outcome = run_adapter_request([adapter], request, timeout=timeout)
    if outcome.kind in ("unsupported", "protocol_error", "crash", "timeout"):
        return {"name": spec.name, "kind": outcome.kind, "detail": outcome.reason}
    actual = _outcome_to_actual_result(request["operation"], spec.category, outcome.result)
    failures = compare_spec(spec, actual)
    if failures:
        return {
            "name": spec.name,
            "kind": "fail",
            "detail": [str(failure) for failure in failures],
        }
    return {"name": spec.name, "kind": "pass", "detail": None}


def main() -> int:
    """Parse arguments, run the selected cases and print one line per case."""
    parser = argparse.ArgumentParser()
    parser.add_argument("adapter")
    parser.add_argument("--filter", default="")
    parser.add_argument("--only-gated", action="store_true")
    parser.add_argument("--names", help="file of exact case names, one per line (# comments allowed)")
    parser.add_argument("--timeout", type=float, default=10.0)
    parser.add_argument("--json")
    args = parser.parse_args()

    specs, _invalid = discover_specs()
    wanted = None
    if args.names:
        wanted = {
            line.split("#")[0].strip()
            for line in Path(args.names).read_text().splitlines()
            if line.split("#")[0].strip()
        }
        missing = wanted - {spec.name for spec in specs}
        if missing:
            print("UNKNOWN CASES", sorted(missing), file=sys.stderr)
            return 2
    rows = []
    for spec in specs:
        if wanted is not None and spec.name not in wanted:
            continue
        if args.filter and args.filter not in spec.name:
            continue
        if args.only_gated and not spec.requires:
            continue
        row = classify(spec, args.adapter, args.timeout)
        row["requires"] = list(spec.requires)
        row["category"] = spec.category
        rows.append(row)
        print(f"{row['kind']:<12} {spec.name}")
    counts: dict[str, int] = {}
    for row in rows:
        counts[row["kind"]] = counts.get(row["kind"], 0) + 1
    print("SUMMARY", json.dumps(counts, sort_keys=True), "cases", len(rows))
    if args.json:
        Path(args.json).write_text(json.dumps(rows, indent=2) + "\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
