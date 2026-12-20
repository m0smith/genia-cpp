"""Verify C++ host declarations against the checked-out CI reference, offline."""

import difflib
import json
from pathlib import Path
import re
import sys

from genia import make_global_env
from genia.callable import GeniaFunctionGroup, _callable_explicitly_handles_none


def inventory(reference, source):
    """Render installed bindings and verify the separately dispatched Sheet groups."""
    manifest = json.loads((reference / "tests/data/p1_host_binding_inventory.json").read_text())
    values = make_global_env([]).values
    public = {name for name, visibility in manifest["bindings"].items()
              if visibility == "runtime-public"}
    if public != values.keys() or public.intersection(manifest["internal"]):
        raise ValueError("Runtime visibility disagrees with the P1 inventory")
    sheet = (source / "sheet.hpp").read_text().split("> bindings{{")[1].split("}};")[0]
    sheets = {name: int(count) for name, count in re.findall(r'\{"(\w+)", (\d+)\}', sheet)}
    rows = []
    for name, value in sorted(values.items()):
        counts = sorted(value.functions) if isinstance(value, GeniaFunctionGroup) else []
        flags = {_callable_explicitly_handles_none(value, n) for n in counts or [1]}
        if len(flags) != 1 or len(counts) > 2 or 0 in counts:
            raise ValueError(f"Unrepresentable host signature for {name}")
        aware = flags.pop()
        if name in sheets:
            if counts != [sheets.pop(name)] or aware:
                raise ValueError(f"Sheet signature changed for {name}")
            continue
        fields = list(map(str, counts))
        if aware:
            fields += ["0"] * (2 - len(fields)) + ["true"]
        rows.append('      {"%s", {%s}},\n' % (name, ", ".join(fields)))
    if sheets:
        raise ValueError(f"Unknown Sheet bindings {sheets}")
    return "".join(rows)


def main():
    """Compare generated rows with the checked-in table. Write only on explicit request."""
    source = Path(__file__).resolve().parents[1] / "src"
    header = source / "host_bindings.hpp"
    prefix, table = header.read_text().split(" bindings{\n")
    actual, suffix = table.split("  };\n", 1)
    expected = inventory(Path.cwd(), source)
    if sys.argv[1:] == ["--write"]:
        header.write_text(prefix + " bindings{\n" + expected + "  };\n" + suffix)
    elif actual != expected:
        sys.exit("".join(difflib.unified_diff(actual.splitlines(True), expected.splitlines(True),
                                              "host_bindings.hpp", "reference")))


if __name__ == "__main__":
    main()
