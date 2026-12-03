#!/usr/bin/env python3
"""Compare CPP-5 programs with outcomes observed from the Python reference."""

import argparse
import json
from pathlib import Path
import subprocess


def main() -> int:
    """Run each fixture in an independent adapter process and report all differences."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("adapter", type=Path, help="path to the genia-adapter executable")
    parser.add_argument("--fixtures", type=Path,
                        default=Path(__file__).resolve().parents[1] / "cpp5_cases.json")
    options = parser.parse_args()
    failures = 0
    for case in json.loads(options.fixtures.read_text()):
        request = {
            "protocol_version": "1",
            "case_id": case["id"],
            "operation": "eval",
            "input": {"source": case["source"], "argv": None, "stdin": None},
        }
        process = subprocess.run(
            [str(options.adapter.resolve())],
            input=json.dumps(request) + "\n",
            capture_output=True,
            text=True,
            timeout=10,
        )
        response = json.loads(process.stdout)
        matches = (
            process.returncode == 0
            and not process.stderr
            and response.get("status") == "ok"
            and response.get("result") == case["result"]
        )
        if matches:
            print(f"PASS {case['id']}")
        else:
            failures += 1
            actual = response.get("result") if response.get("status") == "ok" else response
            if response.get("status") == "unsupported":
                actual = "unsupported"
            print(f"FAIL {case['id']} expected {case['result']} received {actual}")
    return int(failures != 0)


if __name__ == "__main__":
    raise SystemExit(main())
