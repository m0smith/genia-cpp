# R31 CPP-6 Sheet capability

CPP-6 (genia-2026 #1330) declares `sheet_values` `supported`. Before it, CPP-4
and CPP-5 had made all 46 original Sheet cases pass when run directly. This
slice adds no evaluator, prelude, native or Sheet behavior. It changes the
capability declaration and the committed evidence, plus the docs and tests
that describe them.

## What changed

- `src/protocol.hpp`: `capability_overrides()` adds `{"sheet_values", "supported"}`.
  `known_capabilities()` does not change, and the contract pin stays
  `8ad371551b0de2ada39bf39266066e918b966200`.
- `evidence.json` is regenerated from a genia-2026 checkout at the pin, so
  its revision classification is `current`.
- `tests/test_protocol.cpp`, changed in the RED commit: the capability test
  expects `sheet_values` to be `supported` and `sheet_relational` to be absent.
  Two new guards tie `evidence.json` and the README pin table to the declared
  revision and capability map.

RED is `72cdb5b2ceafc0f0dda2462879f4ae068d7e0341`. Its observed failure is
recorded in [the RED evidence](evidence/cpp6-red/README.md).

## Why the pin stays at `8ad3715`

The pinned revision is an ancestor of the provider baseline
`86e8ae3095cdb653d790bfca035e83ee192f2dba`. It already holds all 46 cases.
Each case file is byte-identical at both revisions (`git diff 8ad3715 86e8ae3`
is empty for every case path), and the pinned manifest defines `sheet_values`.
Between the two revisions, the spec tree adds only the 40 relational cases,
the `sheet_relational` manifest name and its gap entry.

Re-pinning to `86e8ae3` would mean adding `sheet_relational` to
`known_capabilities()`. The R31 design (finding M-1) assigns that change to
CPP-7, together with the relational implementation. A capability that is
listed is sent in every capabilities response, so listing it early is
exactly what M-1 rules out. No new contract or pin decision was needed.

At the pin the runner classifies the revision as `current`. A run from a
later genia-2026 checkout, including the genia-2026 host-parity gate,
classifies it as `resolvable_ancestor`: current-main compatibility, not
pinned conformance.

## Case inventory

The [46 case names](evidence/cpp6-green/sheet-cases.txt) are exactly the
`sheet_values` gap's `affected_tests` paths in genia-2026. Of these, 44
require `[sheet_values]` only. Two require `[flow_phase_1, sheet_values]`
(`r29-existing-list-flow-guards`, `r29-records-bounded-downstream`), and
this host already declares `flow_phase_1` supported. The
[40 relational cases](evidence/cpp6-green/relational-cases.txt) require
`[sheet_values, sheet_relational]` and exist only from the provider revision
onward.

## Evidence

| Run | `c5f0dfc` (CPP-5 merge) | CPP-6 |
| --- | --- | --- |
| Gated, pin `8ad3715` (1,197 cases) | 404 pass, 793 unsupported | **450 pass, 747 unsupported** |
| Gated, provider `86e8ae3` (1,237 cases) | 404 pass, 833 unsupported | **450 pass, 787 unsupported** |
| 46 Sheet cases, gated | 46 unsupported (capability gate) | **46 pass** |
| 40 relational cases, gated (provider) | 40 unsupported (gate) | 40 unsupported (gate) |
| 46 Sheet cases, direct (`requires` bypassed) | 46 pass | 46 pass |
| 40 relational cases, direct | 40 unsupported | 40 unsupported |
| Python reference host, 46 Sheet cases | 46 pass at both revisions | unchanged |

Every run reports zero `fail`, `protocol_error`, `crash`, `timeout` and
`invalid`. The per-case comparisons
([pin](evidence/cpp6-green/pin-case-comparison.tsv),
[provider](evidence/cpp6-green/prov-case-comparison.tsv)) change exactly
the 46 Sheet identities, from gated `unsupported` to `pass`. No other case
changes, and no case is lost.

The previously committed `evidence.json` recorded 375 pass and 822
unsupported. That file was last generated before CPP-4 and CPP-5 (the CPP-5
merge leaves it unchanged), but a fresh run at `c5f0dfc` gives 404 and 793.
CPP-6 adds the 46 Sheet cases to reach 450.

## Not in scope

This slice does not include relational operations (`sort_rows`,
`inner_join`), the `sheet_relational` declaration, or the second re-pin.
Those belong to CPP-7. It also leaves #1355 debt and the CPP-5 baseline debt
unchanged. The genia-2026 consumer pin, the `sheet_values` gap removal and
its documentation happen in the paired genia-2026 change.

## Reproduce

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build
ctest --test-dir build --output-on-failure
# from genia-2026 checked out at 8ad371551b0de2ada39bf39266066e918b966200 (and at 86e8ae3 for the provider run)
uv run python -m tools.spec_runner -v --host <genia-cpp>/build/genia-adapter --evidence evidence.json
uv run python <genia-cpp>/tests/tools/direct_eval_runner.py <genia-cpp>/build/genia-adapter --names <genia-cpp>/docs/evidence/cpp6-green/sheet-cases.txt
```
