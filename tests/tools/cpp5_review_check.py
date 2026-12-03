"""Re-run the committed CPP-5 correction protocol fixtures against an adapter."""

import argparse
import json
from pathlib import Path
import subprocess

from record_cpp5_initialization import comparable, request


def main() -> int:
    """Compare exact wire status and results, then fail on any difference."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("adapter", type=Path)
    parser.add_argument("--suite", choices=("review", "assignment", "initialization", "load", "arity"),
                        default="review")
    parser.add_argument("--recorded", default="expected",
                        choices=("reviewed", "cpp4", "checkpoint", "candidate", "corrected",
                                 "ordered", "expected"))
    args = parser.parse_args()
    evidence = Path(__file__).resolve().parents[2] / "docs/evidence"
    suites = {"review": ("b1", "b2", "b3"), "assignment": ("fixtures",),
              "initialization": ("fixtures",), "load": ("fixtures",), "arity": ("fixtures",)}
    failed = False
    for group in suites[args.suite]:
        path = evidence / f"cpp5-{args.suite}-red" / f"{group}.json"
        # Corrected and ordered columns are recorded after implementation, in the GREEN copy.
        green = evidence / f"cpp5-{args.suite}-green" / f"{group}.json"
        if args.recorded in ("corrected", "ordered") and green.exists():
            path = green
        for case in json.loads(path.read_text()):
            response = subprocess.run(
                [str(args.adapter.resolve())], input=request(case),
                text=True, capture_output=True, timeout=10, check=True,
            )
            actual = comparable(case, json.loads(response.stdout))
            matches = not response.stderr and actual == case[args.recorded]
            label = f"{group} {'PASS' if matches else 'FAIL'} {case['id']}"
            print(label if matches else f"{label} {json.dumps(actual)}")
            failed |= not matches
    return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())
