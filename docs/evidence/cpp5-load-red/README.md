# CPP-5 unit loading RED

This evidence was recorded before the correction for the
[independent review](https://github.com/m0smith/genia-2026/issues/1330#issuecomment-7362126126)
of `8b763b4458628987d7e7ae063a7495539d5da5bc`. That review found two List
loading regressions:

1. **Native `map_keys` and `map_values` skip the List load.** The reference
   declares `map_keys(m) = map(map_item_key, map_items(m))` and
   `map_values(m) = map(map_item_value, map_items(m))`. Calling either one
   resolves `map` in the root and so loads the List unit. The reviewed
   candidate computes the result natively and loads nothing. A later `map`
   declaration then succeeds where the reference reports a duplicate, and a
   later `map_acc` call is undefined.
2. **A failed List load breaks later calls.** The reference evaluates
   `list.genia` declaration by declaration. When one declaration fails, the
   earlier ones stay defined and the file is not marked loaded. A later name
   that was defined resolves without a reload. A later name that was not
   defined reloads the file, which fails on the first declaration with
   `Duplicate function definition: list/0`. The C++ List unit holds only four
   of the 34 declarations, so a reload fails at `reduce/3` instead, and a
   native call such as `length` reloads when the reference would not.

The same cause explains debt that the earlier GREEN evidence recorded. The
declarations the C++ unit does not source get no conflict checks, so a user
`length(xs)` declaration before or after the load does not raise the
reference duplicate.

## Fixtures

[`fixtures.json`](fixtures.json) holds 52 classified programs. Programs with
`"mode": "repl"` run as one scripted REPL session through the CLI operation.
They cover:

- `map_keys` and `map_values` through a call, a pipeline, `apply_raw`, a
  callback and an alias, before a `map` declaration or a `map_acc` call
- a failed load through the projection, an argument error that stops before
  the load, and a reference that does not call
- a user `map/1` or `map/2`, a scalar root `map` and a local `map`
- `count`, `map` or `reduce` bound to a scalar, a failed load, and then a
  second call to a name that was defined, a name that was not, or an arity
  miss
- scalar and user declarations of names the C++ unit does not source, before
  and after the load, with the same arity and with another arity
- the same failed-load sequences for the fully sourced math and validation
  units, as controls

Each program has provider `86e8ae3`, pin `8ad3715`, CPP-4 `bb7fced`, the first
reviewed candidate `41c73db` and the current candidate `8b763b4` results. The
two Python revisions agree on every program.

| Column | Reference match | Reference unsupported | Reference wrong | Boundary unsupported | Boundary wrong |
| --- | --- | --- | --- | --- | --- |
| `cpp4` | 20 | 8 | 20 | 3 | 1 |
| `reviewed` (`41c73db`) | 24 | 4 | 20 | 3 | 1 |
| `candidate` (`8b763b4`) | 19 | 7 | 22 | 2 | 2 |

48 programs are `reference`. Four are `boundary`, where the correction is
expected to answer unsupported:

- a scalar root `map` before `map_keys`, where the reference reports a
  pipeline-stage diagnostic
- native `first` after a failed load
- the REPL form of the `map_items` argument error
- the `take` control

Ten reference programs matched in both CPP-4 and `41c73db` and are wrong or
unsupported in `8b763b4`. All ten are `map_keys` or `map_values` followed by a
`map` declaration or a `map_acc` call. Nineteen reference programs are wrong
in every C++ revision. They are the failed-load sequences, the conflict checks
for unsourced declarations and a user `map/2` used by `map_keys`.

```bash
python3 tests/tools/cpp5_review_check.py <adapter> --suite load
```

The check compares each program with the result its classification expects.

## Sweep

`sweep.tsv` runs `tests/tools/sweep_cpp5_initialization.py --templates load`.
For each of the 56 function declarations in the List, math and validation
units it runs:

- a REPL session that binds the name to a scalar, loads the unit and then
  calls one of a fixed set of unit names, for each name in the set
- an eval program that declares the function and then loads the unit
- an eval program that loads the unit and then declares the function

It also runs `map_keys` and `map_values` through each call form, with an empty
and a one-entry map, followed by a `map` declaration, a `map_acc` call or a
failed load.

The two Python revisions agree on all 521 programs.

| Column | Match | Unsupported | Wrong | Lost vs `cpp4` | Lost vs `reviewed` |
| --- | --- | --- | --- | --- | --- |
| `cpp4` | 51 | 198 | 272 | — | 108 |
| `reviewed` (`41c73db`) | 159 | 90 | 272 | 0 | — |
| `candidate` (`8b763b4`) | 124 | 100 | 297 | 40 | 40 |

- **Projections.** All 40 programs that `8b763b4` loses are `map_keys` or
  `map_values` followed by a `map` declaration or a `map_acc` call, through
  every call form. The 20 failed-load projections are wrong in every C++
  revision.
- **List unit.** 257 of the 340 List programs are wrong in `8b763b4`: 199
  failed-load sessions and 58 declarations before or after the load that miss
  the reference conflict. The other 68 failed-load sessions are unsupported.
  CPP-4 and `41c73db` are wrong on 252.
- **Math and validation.** Both units are sourced whole. `41c73db` and
  `8b763b4` already match on every supported program.

The sweep prints each regression against the `cpp4` baseline on stderr.

```bash
python3 tests/tools/sweep_cpp5_initialization.py --templates load \
  --python python=<provider> --python pin=<pin> \
  --adapter cpp4=<bb7fced adapter> --adapter reviewed=<41c73db adapter> \
  --adapter candidate=<8b763b4 adapter> --jobs 8 > sweep.tsv
```
