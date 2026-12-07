# R31 CPP-7 relational Sheets

CPP-7 implements Experimental `sort_rows/2` and `inner_join/4` over existing
immutable Sheets. The canonical ledger is [genia-2026 #1346](https://github.com/m0smith/genia-2026/issues/1346).
The C++ contract pin is the genia-2026 CPP-6 integration merge,
`974e2dc6f6e03654b7fb31be96182fc2cad528c7`. It already defines
`sheet_relational` and the unchanged 40 relational cases. The paired
consumer candidate descends from that contract pin and selects this host.

## Behavior

- `sort_rows/2` uses a bounded bottom-up merge over row indices. For a strict
  weak ordering, ties retain input order. Every merge consumes an index,
  so an inconsistent comparator still yields a permutation. Each raw call
  receives fresh row and pair Lists with the original cells. A comparator
  must return Boolean. A Sheet with fewer than two rows invokes nothing.
- `inner_join/4` uses the Map key encoder for exact numeric equivalence and
  recursively legal List keys. Both Sheets and names are checked before
  duplicate output names and then left and right key cells in row order.
  The right index retains right input order. Every match retains the
  left key and exact cell values, and an empty result retains the schema.
- Ordinary outer absence propagates before dispatch. Relational misuse
  errors carry the existing Sheet mark, so an outer pipeline preserves
  their text. Callback failures use the existing raw invoke path.

F6 leaves protected-key evidence with the Python reference host. CPP-7 uses
the existing value carriers and does not add protected-carrier support.

## Three prerequisites

The original attempt passed 35 of the 40 cases directly. The five remaining
cases exposed three preexisting gaps. The maintainer authorized the bounded
corrections without changing any shared case. The [blocked run](evidence/cpp7-blocked/README.md)
and original RED `0215ba28980a055177150989d8838fb639dc835a` remain in history.

| Prerequisite | RED test commit | Runtime correction |
| --- | --- | --- |
| Pipelines inside ordinary call arguments | `bf74cb8` | `c630653` |
| Reference conjunction | `035338a` | `502e420` |
| Exact division by zero | `0cf8e2c` | `dcd0eee`, `fcbcbc4` |

An ordinary argument uses the existing pipeline expression grammar, with
equality and arithmetic at their established precedence and commas ending
arguments. The precedence routine retains the existing nesting limit.
The legacy deeply grouped expression returns unsupported and ordinary
near-limit grouping still parses and evaluates. `&&` uses the existing
binary wire shape. It evaluates the right
operand even when the left operand is false, skips the right operand on
left absence, and propagates right absence when evaluated. Otherwise it
returns the selected original operand using the guard truth relation.
Exact division by zero raises the reference diagnostic while Float64 and
mixed-domain division keep their own paths. Exact remainder and Rational
construction keep their existing boundaries.
[Observed RED](evidence/cpp7/prerequisite-red.log) · [Focused GREEN](evidence/cpp7/prerequisite-green.log)

## Evidence and reproduction

| Shared run | Cases | Pass | Unsupported | Failure classes |
| --- | ---: | ---: | ---: | ---: |
| Old C++ base, old pin `8ad3715` | 1,197 | 450 | 747 | 0 |
| Old C++ base, current authority `974e2dc` | 1,237 | 450 | 787 | 0 |
| CPP-7 C++ host, new pin `974e2dc` | 1,237 | 493 | 744 | 0 |
| Python reference, authority `974e2dc` | 1,237 | 1,219 | 18 | 0 |

The old pin's fresh evidence matched the CPP-6 committed evidence byte for
byte. The [per-case comparison](evidence/cpp7/case-comparison.tsv) shows all
40 relational cases moving to pass with all 46 original Sheet and all ten
#1347 cases retained. The three other newly passing IDs are
`reduce-on-flow-type-error` (pipeline argument),
`r22-exact-division-by-zero-rejected` and `r30-map2-callback-failure` (exact
division). [Direct relational result](evidence/cpp7/relational-direct.log)

Build a fresh Release checkout with CMake and run CTest. From genia-2026 at
the declared pin, run the normal gate with
`python -m tools.spec_runner --host <genia-adapter> --evidence evidence.json`.
Select the relational IDs from the comparison and run
`tests/tools/direct_eval_runner.py <genia-adapter> --names <relational.txt>`
from that same authority checkout for the diagnostic direct run.
