# CPP-5 prelude initialization RED

The [independent review](https://github.com/m0smith/genia-2026/issues/1330#issuecomment-7354525489)
of `41c73dbd6016fc99eafb09a100571d92ba51a4a0` found two initialization
inconsistencies. The nearest-binding assignment correction is not itself in
question.

- **N1.** The C++ host bound `count`, `reduce`, `map` and `map_acc` at session
  start. Python loads them from `list.genia` on first use of any list trigger.
  An in-function assignment before that load therefore replaced a shared
  function in C++, where Python defines a local.
- **N2.** Python binds host `pi` at session start, and the math unit's
  `pi = pi` keeps it. The candidate had no `pi` before the math unit loaded,
  so an in-function assignment created a local, which the later load then
  ignored.

This directory preserves the failing evidence before any implementation.

## Fixtures

[`fixtures.json`](fixtures.json) has 76 programs. Each records the provider
(`python`, `86e8ae3`), the contract pin (`pin`, `8ad3715`), CPP-4 (`cpp4`,
`bb7fced`) and the reviewed candidate (`reviewed`, `41c73db`). Every program
except `map-acc-after-load` gives identical provider and pin results. That
program renders a function, whose printed metadata count differs between the
two Python revisions.

Each program has a classification:

| Classification | Expected result | Programs |
| --- | --- | --- |
| `reference` | the provider result | 66 |
| `boundary` | `unsupported`, with a reason naming the existing CPP-4 boundary | 6 |
| `baseline-debt` | the unchanged CPP-4 divergence, with a reason; not corrected here | 4 |

The matrix covers every review program, plus:

- `count`, `reduce`, `map`, `map_acc` and `pi` before and after their unit
  loads
- scalar and callable assignments, local names and repeated invocations
- pre-existing root bindings, and top-level bindings followed by a unit load
- callbacks, pipelines, aliases and arity retries
- declarations before and after loading
- triggers through other list names (`filter`, `length`, `first`)
- controls for the existing boundaries

At RED, the reviewed candidate fails 30 programs and CPP-4 fails 44.

- 11 `reference` programs match at CPP-4 and fail in the reviewed candidate.
  These are the regressions.
- 18 `reference` programs fail in both.
- `map-acc-call-preload` calls `map_acc` before the list unit loads. Python
  reports an undefined name. Both C++ revisions return `[0, 2]` from an eagerly
  bound `map_acc`. A call to any unbound name answers unsupported in C++, so
  the boundary expects `unsupported`.

Replay with:

```bash
python3 tests/tools/cpp5_review_check.py <adapter> --suite initialization
```

`--recorded reviewed` or `--recorded cpp4` checks an adapter against the recorded columns.

## Name sweep

[`sweep.tsv`](sweep.tsv) extends the review's autoload-name sweep. It covers
every Python autoload registration, public root binding and name declared by
a registered prelude unit. Each name runs through:

- an in-function assignment and a top-level assignment
- each of those followed by loading one bounded C++ unit (list, math or validation)
- an in-function assignment after the name's own unit has loaded

```bash
python3 tests/tools/sweep_cpp5_initialization.py --python python=<provider> --python pin=<pin> \
  --adapter cpp4=<cpp4-adapter> --adapter reviewed=<reviewed-adapter>
```

The sweep covers 565 names and 4,569 programs. The provider and pin differ on 9
programs, all of which display a host function or a function's metadata
(`inner_join`, `sort_rows` and `map_acc` after the list unit loads).

| Column | Match | Unsupported | Diverge | Regressed | Reachable | Changed |
| --- | --- | --- | --- | --- | --- | --- |
| `cpp4` | 1,298 | 3,223 | 48 | — | — | — |
| `reviewed` | 2,722 | 1,774 | 73 | 0 | 25 | 0 |

Divergences are classified against `cpp4`:

- **Regressed**: CPP-4 matched Python.
- **Reachable**: CPP-4 was unsupported and the column now diverges.
- **Changed**: both diverge, with different results.

The sweep's last expression displays the swept name. CPP-4 could not display a
prelude function, so the N1 programs show up as reachable divergences, not
regressions. The fixtures call those names instead, which shows they are
regressions.

The 25 reachable divergences are:

- **N1**: `count`, `reduce`, `map` and `map_acc` with an in-function
  assignment, alone and followed by each unit load (16). The reviewed
  candidate replaces the eager root function. Python defines a local and
  later loads the function.
- **N2**: `pi` with an in-function assignment followed by the math unit (1).
  Python rebinds host `pi`, and the candidate creates a local.
- **Baseline debt, not in scope**: `_execution_process`, `inner_join` and
  `sort_rows` with an in-function assignment followed by the math or
  validation unit (6). These are Python host bindings the C++ root does not
  have, so C++ assigns locally. The pin has no `inner_join` or `sort_rows`
  either, and C++ matches the pin for those. With a top-level `stdout`
  assignment followed by the math or validation unit (2), Python reports
  `stdout sink is not configured` and C++ prints the assigned value. Both
  divergences existed at CPP-4, which could not run these programs.
