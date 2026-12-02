"""Re-run the committed CPP-5 correction protocol fixtures against an adapter."""

import argparse
import json
from pathlib import Path
import subprocess


def main() -> int:
    """Compare exact wire status and results, then fail on any difference."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("adapter", type=Path)
    parser.add_argument("--suite", choices=("review", "assignment", "initialization"),
                        default="review")
    parser.add_argument("--recorded",
                        choices=("reviewed", "cpp4", "checkpoint", "corrected", "expected"),
                        default="expected")
    args = parser.parse_args()
    evidence = Path(__file__).resolve().parents[2] / "docs/evidence"
    suites = {"review": ("b1", "b2", "b3"), "assignment": ("fixtures",),
              "initialization": ("fixtures",)}
    failed = False
    for group in suites[args.suite]:
        path = evidence / f"cpp5-{args.suite}-red" / f"{group}.json"
        # The corrected column is recorded after implementation, in the GREEN copy.
        green = evidence / f"cpp5-{args.suite}-green" / f"{group}.json"
        if args.recorded == "corrected" and green.exists():
            path = green
        for case in json.loads(path.read_text()):
            request = dict(
                protocol_version="1", case_id=case["id"], operation="eval",
                input=dict(source=case["source"], argv=None, stdin=None),
            )
            response = subprocess.run(
                [str(args.adapter.resolve())], input=json.dumps(request) + "\n",
                text=True, capture_output=True, timeout=10, check=True,
            )
            result = json.loads(response.stdout)
            actual = {key: result[key] for key in ("status", "result")}
            matches = not response.stderr and actual == case[args.recorded]
            label = f"{group} {'PASS' if matches else 'FAIL'} {case['id']}"
            print(label if matches else f"{label} {json.dumps(actual)}")
            failed |= not matches
    return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())
