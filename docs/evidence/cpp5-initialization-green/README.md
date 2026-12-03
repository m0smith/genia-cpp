# CPP-5 prelude initialization GREEN

This resolves N1 and N2 from the
[independent review](https://github.com/m0smith/genia-2026/issues/1330#issuecomment-7354525489)
of `41c73dbd6016fc99eafb09a100571d92ba51a4a0`. See the
[RED evidence](../cpp5-initialization-red/README.md) for the reproductions.
Nearest-binding assignment in `Environment::assign` is unchanged.

## Correction

- **No prelude function is bound at session start.** The generated
  `src/cpp5_prelude.hpp` adds a List unit holding only the `reduce`, `map`,
  `map_acc` and `count` declarations from `list.genia`, in source order. It
  loads lazily through the existing autoload path. Any of the 22 names the
  reference registers for `list.genia` triggers it. The generator selects
  those declarations and fails if they drift.
- **`map_acc` follows the reference.** It is declared by the List unit but is
  not a trigger. It is undefined until another trigger loads the unit and
  visible afterwards.
- **Host `pi` is bound at session start**, as in the reference. The math unit's
  own `pi = pi` keeps any earlier assignment, so the earlier autoload special
  case for `pi` is removed.
- **Cell lifetime.** The eager prelude closures used to keep every session root
  alive. Once the root could be released, a Cell callback could drop the last
  reference to the environment that binds its cell. The cell was then
  destroyed on its own worker, and the join aborted the process. The R25
  adapter tests aborted on every run. The worker now releases retired work at
  one point, outside every lock. If that release destroys the cell, the
  destructor detaches the worker, which returns without touching the cell.
  Every other destruction still joins. CPP-4 already aborted intermittently on
  `f() = { c = cell(0); cell_send(c, (x) -> x + 1); 0 }`. Two R25 hardening
  tests cover the direct and engine cases. Both fail without the fix.

## Results

| Suite | Result |
| --- | --- |
| [Initialization fixtures](initialization.txt) | 76 pass (66 reference, 6 boundary, 4 baseline debt) |
| [B1–B3 review fixtures](review.txt) | 16 pass |
| [Assignment fixtures](assignment.txt) | 9 pass |
| [Focused](focused.txt) and [prelude](focused-prelude.txt) | 30 and 10 pass |
| [CPP-4 focused](cpp4-focused.txt) | 47 pass |
| [Direct Sheet](sheet.txt) | 46 pass |
| [Direct relational](relational.txt) | 40 unsupported |
| [X Part A](x.txt) | 10 pass |
| [CPP-3 direct](cpp3.txt) | 19 pass, 3 unsupported, unchanged |
| [CPP-3 focused](cpp3-focused.txt) | unchanged |
| [CTest](ctest.txt) | 15 of 15 pass, including the CPP-3 and CPP-2 Symbol executables |
| [Pinned gated](pinned-comparison.tsv) | 404 pass, 793 unsupported |
| [Provider gated](provider-comparison.tsv) | 404 pass, 833 unsupported |

The [16 additional probes](additional-probes.txt) cover:

- parameter shadowing and functions passed as values
- capture before load and repeated loads
- declarations before and after load
- pipelines and Flows
- `pi` with each math trigger
- nested assignment

In that file `green` is the correction and `cand` is the reviewed candidate.
14 programs match Python. The other two are unsupported in both C++
revisions and are existing boundaries.

[`fixtures.json`](fixtures.json) is the RED fixture file with a `corrected`
column added. The RED columns are unchanged.

```bash
python3 tests/tools/cpp5_review_check.py <adapter> --suite initialization --recorded corrected
```

Both gated corpora have zero failed, protocol error, crash, timeout and
invalid outcomes. The unsupported sets match the reviewed candidate exactly,
so no gated case changes. Relative to CPP-4, the same 29 cases pass in both
corpora and none regress.

The documentation ratchet, run against a clean checkout with base
`bb7fced7ba60e7d25470bad4c6909ca58cf7f379`, reports 793 records, 240 legacy
gaps, two classified exclusions and zero errors. The
[clang-tidy comparison](clang-tidy.txt) uses local clang-tidy 18.1.3 with the
same header filter for both revisions. Both exit 0, with 70 project
diagnostics for the reviewed candidate and 73 for the correction:

- two new ones for the Cell release markers, which follow the existing
  `g_cell_staged_sends` pattern
- one generated List source array and one array decay for its selection
- one fewer decay, from the removed `pi` special case

`clang-format --dry-run -Werror` passes on every source and test file.

## Name sweep

[`sweep.tsv`](sweep.tsv) reruns the RED sweep with a `corrected` column. The
provider, pin, CPP-4 and reviewed columns reproduce the RED file exactly.

| Column | Match | Unsupported | Diverge | Regressed | Reachable | Changed |
| --- | --- | --- | --- | --- | --- | --- |
| `cpp4` | 1,298 | 3,223 | 48 | — | — | — |
| `reviewed` | 2,722 | 1,774 | 73 | 0 | 25 | 0 |
| `corrected` | 2,732 | 1,784 | 53 | 0 | 8 | 0 |

Divergences are classified against `cpp4`. Compared with the reviewed
candidate:

- **No program that matched Python stops matching.**
- **10 programs now match.**
  - `pi` with an in-function assignment, alone and followed by each unit
    load.
  - `map_acc` with an in-function assignment, alone and followed by the math
    or validation unit, where Python reports an undefined name.
  - `map`, `map_acc` and `reduce` assigned at top level and then the list
    unit loaded, where Python reports the function-over-value conflict.
- **13 programs become unsupported.** These are the N1 in-function assignments
  to `count`, `map`, `reduce` and `map_acc`, where the reviewed candidate
  printed the assigned `1`. As in Python, the swept name now resolves to the
  loaded prelude function, and displaying a function is the existing CPP-4
  unsupported boundary. The fixtures call these functions instead and match
  Python.
- **The 8 remaining reachable divergences are unchanged RED baseline debt:**
  - `_execution_process`, `inner_join` and `sort_rows` assigned in a function
    and followed by the math or validation unit
  - `stdout` assigned at top level and followed by the math or validation
    unit

## Remaining baseline debt

These are recorded and left unchanged:

- A function declaration over a non-function value is accepted.
- Python host bindings the C++ root lacks are assigned locally.
- `stdout` follows the native output sink.
- The List unit is a subset, so a user `length` declaration followed by
  `count` does not raise the reference duplicate error. The later
  [unit loading correction](../cpp5-load-green/README.md) resolves this: its
  `ordered` column in [`fixtures.json`](fixtures.json) matches all 76
  programs, and `user-length-then-count` is now classified as a reference
  case.
