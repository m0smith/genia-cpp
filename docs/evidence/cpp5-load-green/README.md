# CPP-5 unit loading GREEN

This resolves both findings of the
[independent review](https://github.com/m0smith/genia-2026/issues/1330#issuecomment-7362126126)
of `8b763b4458628987d7e7ae063a7495539d5da5bc`. See the
[RED evidence](../cpp5-load-red/README.md) for the reproductions.
`Environment::assign` is unchanged.

## Correction

- **Reference declaration order.** The generator emits every function
  declaration of each unit in reference order, with its arity, and marks the
  ones the C++ unit sources. It fails if the sourced declarations drift or
  leave that order. Loading walks the order:
  - Sourced declarations run through the evaluator with the existing checks.
  - The others get the reference checks for a non-function binding, a user
    declaration of the same arity and an earlier load.
  - The root records each declaration as it is made. The unit is marked
    loaded only at the end.
- **Failed loads keep the reference's partial state.** A name the unit
  already declared is bound in the reference, so resolving it does not
  reload. Any other trigger, or an arity miss, reloads and fails on the first
  declaration with `Duplicate function definition: list/0`. Natively served
  names such as `length` keep working after a failed load.
- **Declarations of natively served names.** A user declaration of the same
  name and arity before the load makes the load report the reference
  duplicate. A root declaration after the load does too. The reference adds a
  missing arity to a same-named user group. C++ leaves that group unchanged,
  so a call needing the unit arity stays unsupported. The variadic
  `list(..xs)` does not occupy fixed arity 0.
- **`map_keys` and `map_values`.** Their reference bodies call `map`. A call
  through any form (direct, pipeline, `apply_raw`, callback or alias) checks
  the argument with `map_items` and then resolves `map` in the root, which
  loads the List unit. The native projection answers while that `map/2` is
  the unit's own declaration. A user `map` receives the reference call, and
  any other binding is unsupported. A first-class reference keeps the session
  root weakly, so a root binding does not form a cycle.
- **R25 lifetime documentation.** `src/cell.hpp`,
  `docs/r25-e25-2-cell-audit.md` and `docs/r25-quiescence.md` now describe the
  one release-window exception to joining.

## Results

| Suite | Result |
| --- | --- |
| [Load fixtures](load.txt) | 52 pass (48 reference, 4 boundary) |
| [Initialization fixtures](initialization.txt) | 76 pass against the `ordered` column |
| [B1–B3 review fixtures](review.txt) | 16 pass |
| [Assignment fixtures](assignment.txt) | 9 pass |
| [Focused](focused.txt) and [prelude](focused-prelude.txt) | 30 and 10 pass |
| [CPP-4 focused](cpp4-focused.txt) | 47 pass |
| [Direct Sheet](sheet.txt) | 46 pass |
| [Direct relational](relational.txt) | 40 unsupported |
| [X Part A](x.txt) | 10 pass |
| [CPP-3 direct](cpp3.txt) | 19 pass, 3 unsupported, unchanged |
| [CPP-3 focused](cpp3-focused.txt) | unchanged |
| [CTest](ctest.txt) | 15 of 15 pass, repeated five more times in parallel |
| [Pinned gated](pinned-comparison.tsv) | 404 pass, 793 unsupported |
| [Provider gated](provider-comparison.tsv) | 404 pass, 833 unsupported |

[`fixtures.json`](fixtures.json) is the RED fixture file with an `ordered`
column added. Every program matches the result its classification expects.
The RED columns are unchanged.

```bash
python3 tests/tools/cpp5_review_check.py <adapter> --suite load
python3 tests/tools/cpp5_review_check.py <adapter> --suite initialization --recorded ordered
```

The initialization GREEN fixtures gain the same `ordered` column. Its one
change from the `corrected` column is `user-length-then-count`, which now
reports the reference duplicate. That program was recorded as baseline debt
and is now classified as a reference case.

Both gated corpora have zero failed, protocol error, crash, timeout and
invalid outcomes. The unsupported sets match `8b763b4` and `41c73db` exactly,
so no gated case changes. Relative to CPP-4, the same 29 cases pass in both
corpora and none regress. The comparison tables add an `ordered` column to the
earlier ones.

The documentation ratchet, run on a clean checkout of the correction with base
`bb7fced7ba60e7d25470bad4c6909ca58cf7f379`, reports 809 records, 240 legacy
gaps, two classified exclusions and zero errors. Local clang-tidy 18.1.3, with
the same header filter, reports 73 project diagnostics, identical by file and
category to `8b763b4` ([comparison](clang-tidy.txt)). `clang-format
--dry-run -Werror` passes on every source and test file. Regenerating
`src/cpp5_prelude.hpp` from the pin and provider and formatting it reproduces
the committed file byte for byte.

The [22 additional probes](additional-probes.txt) cover shadowing, a sourced
`map` or Flow calling the projections, aliases and lambdas, root `map`
reassigned after the load, failed loads before and after `map`, a Cell value,
and the variadic `list`. In that file `green` is the correction and `cand` is
`8b763b4`. 19 programs match Python. The other three are unsupported: two
existing arity-miss diagnostics, and a user `map_keys` declaration followed
by `map_acc`, which `8b763b4` answered wrongly.

## Sweeps

[`sweep.tsv`](sweep.tsv) reruns the RED load sweep with an `ordered` column.
The provider, pin, CPP-4, `41c73db` and `8b763b4` columns reproduce the RED
file exactly.

| Column | Match | Unsupported | Wrong |
| --- | --- | --- | --- |
| `cpp4` | 51 | 198 | 272 |
| `reviewed` (`41c73db`) | 159 | 90 | 272 |
| `candidate` (`8b763b4`) | 124 | 100 | 297 |
| `ordered` | 474 | 43 | 4 |

- **No program that matched Python in any earlier column stops matching.**
- All 60 projection programs match, including the 40 that `8b763b4` lost and
  the 20 failed-load projections that every earlier revision got wrong.
- 305 of the 340 List programs match. 31 are unsupported, all of them
  failed-load sessions. In 17 the load fails before `map_acc` and the
  follow-up `map_acc` call reaches the existing unsupported boundary for an
  undefined reference name. In 9 the follow-up is a native `take` call, which
  is outside the C++ subset. In the other 5 a sourced function, or the helper
  it calls, is bound to a scalar, and the reference reports that the value is
  not callable.
- The math and validation results are unchanged.
- The four remaining wrong answers are scalar-call baseline debt: `length`,
  `length_acc`, `filter` or `filter_acc` bound to a scalar, a failed load and
  then a call of `length` or `filter`. The reference reports that the value
  is not callable; C++ reaches the native function, as CPP-4 does.

[`name-sweep.tsv`](name-sweep.tsv) reruns the initialization name sweep
(565 names, 4,569 programs) with an `ordered` column. The earlier columns
reproduce the committed [initialization sweep](../cpp5-initialization-green/sweep.tsv)
exactly.

| Column | Match | Unsupported | Diverge | Regressed | Reachable |
| --- | --- | --- | --- | --- | --- |
| `cpp4` | 1,298 | 3,223 | 48 | — | — |
| `reviewed` (`41c73db`) | 2,722 | 1,774 | 73 | 0 | 25 |
| `corrected` (`8b763b4`) | 2,732 | 1,784 | 53 | 0 | 8 |
| `ordered` | 2,757 | 1,784 | 28 | 0 | 8 |

No program changes status except 25 that move from wrong to matching. Each
assigns an unsourced List name at top level and then loads the unit, which
now reports the reference function-over-value conflict. The unsupported set is
unchanged, and the 8 reachable divergences are the same recorded baseline
debt as before.

## Remaining baseline debt

These are recorded and left unchanged:

- A function declaration over a non-function value is accepted.
- Python host bindings the C++ root lacks are assigned locally.
- `stdout` follows the native output sink.
- Calling a name bound to a scalar, such as `length = 0; length([1])`, reaches
  the native function. The reference reports that the value is not callable.
  CPP-4 behaves the same way. In the load sweep it accounts for the four
  failed-load sessions that still diverge.
- The reference adds a missing unit arity to a same-named user group. C++
  leaves the group unchanged, so a call needing that arity is unsupported.
