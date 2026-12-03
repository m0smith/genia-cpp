# CPP-5 verification

C++ baseline `bb7fced7ba60e7d25470bad4c6909ca58cf7f379`.
Provider baseline `86e8ae3095cdb653d790bfca035e83ee192f2dba`.
Contract pin `8ad371551b0de2ada39bf39266066e918b966200`.
Initial RED history ends at `f985704f98d0ce9105b6967265570df55ad39647`.
The prelude collision RED is `740fd86720b4b0f98e3c1db220528a8735618c8d`.
The runtime candidate is `3583292bc19fb48dd3283f70992d06f28fb9eb93`.

| Run | CPP-4 | CPP-5 |
| --- | --- | --- |
| Direct Sheet | 38 pass, 8 unsupported | 46 pass |
| Direct relational | 40 unsupported | 40 unsupported |
| Pinned gated | 375 pass, 822 unsupported | 404 pass, 793 unsupported |
| Provider gated | 375 pass, 862 unsupported | 404 pass, 833 unsupported |

Both gated runs report zero failures, protocol errors, crashes, timeouts and
invalid cases. The same 29 cases move from unsupported to pass in each
corpus. The pinned and provider TSVs record the outcome of every case, keyed
by category, name and specification path. Comparisons reconcile the verbose
runner classifications against the official evidence counts.

All 30 initial focused programs and all ten prelude collision programs
match Python. The six regressed cases again match Python stdout, stderr and
exit codes. The other two cases return to their baseline unsupported
boundaries, as recorded in [restored outcomes](restored.jsonl).
The parenthesized-lambda parse and lower requests match the Python
adapter's exact [wire projections](lambda-projection.jsonl).

The pre-correction eager implementation failed eight cases in each gated
run. Its exact patch, including the untracked validation header, and
the verbose runner logs are retained in the implementation workspace under
`work/cpp5-collision/`. The patch SHA-256 is
`5e0bf3f48e3e3c698ff1343f132fe905de713faa5fc49d9060161a2afefa0150`.
Its two focused RED mismatches are recorded in [prelude collision RED](../cpp5-red/prelude-collision.txt).

To reproduce, configure a Release build in the C++ checkout. Run
`tests/tools/cpp5_check.py` with the adapter executable, then run it with
`--fixtures tests/cpp5_prelude_cases.json`. From each provider checkout, run
`python -m tools.spec_runner -v --host <adapter> --evidence <out.json>`.
From the current provider checkout, run `tests/tools/direct_eval_runner.py`
from the C++ source with the built adapter and the existing CPP-4 Sheet
and relational case lists, the CPP-3 named cases, and
`--filter ordinary-call-none-`. Direct execution bypasses capability gating
only for these diagnostic runs.

The CPP-3 fixture for a missing List key now asserts Python's original
missing-key Outcome. The plain dispatch suite now asserts Python's direct-lambda arity diagnostic.
The historical Catch2 unsupported assertion remains visible as an expected
failure in CTest, using the existing CPP-3 migration pattern. The documentation
ratchet and the original Catch2 source retain their existing baselines.
All 47 CPP-4 focused programs, including B1, pass. The CPP-3 direct suite
reports 19 passes and three baseline unsupported results. All ten X Part A
cases pass. The additional direct suite reports 16 passes and five
unsupported cases, including the Python-only NaN constructor cases. A
local C++ value-level probe verified that the canonical encoder rejects a
NaN or illegal Outcome nested in a List.

Equivalent baseline and candidate clang-tidy probes used LLVM 23.1.6
with `bugprone-use-after-move` and
`performance-unnecessary-copy-initialization` on the adapter translation
unit, including project headers. Both reports have the same two warnings.
The hosted CI workflow runs the repository's full configured check set.
