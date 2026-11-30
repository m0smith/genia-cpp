# CPP-3 second independent review RED evidence (preserved)

Finding C-1 of the second independent review of candidate `63c5d584b1c97506718eab457daa1895aa46c8f9`
(recorded on [m0smith/genia-2026#1330](https://github.com/m0smith/genia-2026/issues/1330) and
on PR #66) says Some admission for a closure that ends in a call to a registered native
consults the absence-aware registration set, so a closure delegating to `represent` or
`representation_match` could be handed a Some unchanged.

This directory records what was observed **before any implementation change**:
`src/` is byte-identical to `63c5d58` (`git diff -- src` is empty), and the new cases are
the only difference from that candidate.

| File | Content |
|---|---|
| `review2-red-cpp3-check.stdout` / `.stderr` | `genia-cpp3-check` against the unchanged build: `review2: 26/31 passed`, five failures, exit status 1. |
| `pre-fix-differential.txt` | Python reference versus the unchanged C++ host for closure forms x natives, alias and state-dependent paths, and the absence-admission side. |
| `../../../tests/cpp3_cases.json` (group `review2`) | 31 new cases. Every expectation is a Python reference observation (`tests/tools/cpp3_cases.py --verify`). The 191 earlier observations are byte-identical. |

## What the reference does

`callable.py` `_body_delegates_to_option_aware` is shared by absence and Some admission:
it accepts a final-expression call whose callee name is in the public Option-aware set, or
(only when a closure environment is supplied) whose callee is bound in that environment
without autoloading and carries either awareness flag.

- A **named or open function** is classified with its closure environment, so a bound
  registered native such as `display` counts.
- An **anonymous lambda** reaches the callable through its `__genia_body__` form, with no
  closure environment, so only the public set counts. A lambda delegating to `display` is
  not Some-aware.
- `represent` and `representation_match` are not in the public set and are not bound in
  the closure environment (observed fresh, after use, and through a native alias), so
  delegating to them is never Some-aware, in any form.

## What was observed on the unchanged candidate

1. **The reviewer's named scenario does not produce a wrong answer.** All 12
   `represent`/`representation_match` cases (named, lambda, alias, open, call-shaped stage,
   after prior use, through a native alias) already answer `unsupported`, which is the
   honest result because this host does not lift a Some through a non-Some-aware stage.
   They are retained as regression guards and are **not** RED: they pass before and after.
   Neither name is in `public_handles_none` or `registered_handles_none`, so the shared
   delegation predicate never selects them.
2. **A closely related wrong answer does exist.** The shared predicate also consults
   `registered_handles_none` for anonymous lambdas, which the reference does not. For
   `display` (a registered native that is not in the public set) a lambda was handed the
   Some unchanged and answered `"some(1)"`; the reference answers `some("1")`. Five cases
   fail (`c1-display-lambda-stage`, `-alias`, `-call-stage`, `-after-use`, `-nested-group`),
   all with the same wrong `ok` result. This is the failing set the GREEN change must fix.
3. Controls that already matched the reference stay passing: named and open delegation to
   `display`, public-name delegation from a lambda (`none?`, `some?`, `unwrap_or`), and the
   absence-admission cases.

## Deferred, not changed here

The same lambda rule applies to **absence** admission in the reference, and the unchanged
host diverges there too (`f = (x) -> display(x)` then `f(none("a"))`: reference
`none("a")`, this host calls `display`). The predicate predates CPP-3 (it is present at
the baseline `efbd6b5`), the correction authorizes Some admission only, and the
absence-admission cases in `review2` pin only behavior that already matches the
reference. It is recorded for the maintainer rather than fixed here.

## Harness note

The first differential script compared only the C++ `stdout` with the reference's
stdout plus stderr, which flagged four `reduce` rows as wrong answers. Re-run with both
streams the C++ output equals the reference diagnostic, so those rows are not defects. The
`WRONG ANSWER` markers on `reduce` rows in `pre-fix-differential.txt` are that artifact.

## After the correction (GREEN `48b8b19`)

| Check | Result |
|---|---|
| `genia-cpp3-check` | every group passes, `review2: 31/31` (was 26/31). The 12 `represent`/`representation_match` guards, the controls and the absence-admission cases are unchanged. |
| `post-fix-differential.txt` | differs from `pre-fix-differential.txt` only on lambda-delegating-to-`display` rows, which moved from a wrong `ok` to `unsupported`. |
| `generated-differential.py` / `generated-differential-result.json` | 26,460 generated programs (closure form x delegate name x argument shape x Some/None/plain value, pipeline and ordinary call). The reference was consulted on the 4,319 where either build answered `ok`. The correction fixed 9 wrong answers (all lambda `display` Some pipelines), added none, and changed no other `ok` result. |

The 28 wrong answers that remain exist identically on `63c5d58` and fall in three classes,
all of them outside this correction: `none(x)` accepting a non-String reason (18),
`json_encode` of a Some value (9), and the deferred absence-admission lambda `display`
case (1). None is a Some pipeline admission.
