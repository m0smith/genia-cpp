# CPP-5 lexical assignment correction

The saved checkpoint `7d8378ce9a53de7bff250adef5fdae4a926b1d0f` returned
`[7, 8]` for the prelude-loaded reproduction. It evaluated the assignment by
defining a fresh local binding even when a matching binding existed in a
reachable mutable frame. Loading the full math unit made the existing defect
observable because the caller could subsequently invoke the installed `dec`.

The [RED fixtures](../cpp5-assignment-red/fixtures.json) preserve
Python protocol results and the exact checkpoint results. The prelude and
enclosing-root tests differ at RED. The other seven are controls for local
binding updates, a parameter's precedence, capture visibility and fresh names.
Run `python tests/tools/cpp5_review_check.py <adapter> --suite assignment`.
All nine tests pass on the corrected adapter. The original 40 comparisons
and the 16 B1–B3 cases also pass.

Ordinary assignment now updates the first existing mutable slot along the
frame chain. If lookup finds no slot, assignment creates one in the current
frame. The implementation uses the evaluator's existing frame ownership
and leaves scope construction to the existing runtime.

| Suite | Result |
| --- | --- |
| Direct Sheet | 46 pass |
| Direct relational | 40 unsupported |
| Pinned gated | 404 pass, 793 unsupported |
| Provider gated | 404 pass, 833 unsupported |
| X Part A | 10 pass |

Both gated corpora have zero failure-class outcomes. The complete matrices
retain the CPP-4, reviewed and B1–B3 checkpoint results for comparison.
The lexical assignment correction changes no gated case in either corpus.

The maintained-code documentation ratchet reports 781 records, 240 legacy
gaps, two classified exclusions and zero errors. The full comparable
[clang-tidy runs](clang-tidy.txt) exited successfully. The six extra warnings
come from the generated prelude header and its use in the B1–B3 correction.

All 47 CPP-4 focused programs and the CPP-3 and CPP-2 Symbol regression
executables pass. The CPP-3 direct suite has 19 passes and three previously
unsupported cases.
