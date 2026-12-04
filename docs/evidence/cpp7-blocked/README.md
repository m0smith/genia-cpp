# CPP-7 blocked implementation evidence

The authorized CPP-7 sequence stopped before capability promotion at five
unsupported direct shared cases. Both C++ builds use the existing capability
declaration and pin. The consumer test commit retains the CPP-6 pin and gap.

| Revision | SHA |
| --- | --- |
| C++ baseline and current authority consumer pin | `838746d830886b6ec37e5cab18d6c14c4b2cc61f` |
| Authority baseline and current shared corpus | `974e2dc6f6e03654b7fb31be96182fc2cad528c7` |
| Existing C++ contract pin | `8ad371551b0de2ada39bf39266066e918b966200` |
| C++ RED tests | `0215ba28980a055177150989d8838fb639dc835a` |
| Authority consumer guard RED | `c826c85bbadefaf3c99cc24614ac1f4b571371ac` |
| C++ bounded runtime attempt | `098b94640a68b7aa561bc756a0839277cffb8a8a` |
| C++ test-only newline correction | `4383d4ee46038023cba7c4c79d0fca239acb247d` |

The fresh baseline C++ pinned evidence matches the CPP-6 `evidence.json`
byte for byte. The [per-case comparison](case-results.tsv) shows the pinned
and current gated C++ outcomes match by ID before and after the attempt.
All 46 original Sheet and 10 ordinary-call #1347 cases pass on both hosts.
Python passes the full 40-case relational set. With C++ gating bypassed,
the baseline returns 40 unsupported and the attempt returns 35 pass and
five unsupported. These are diagnostic runs. The normal gate still has an
explicit relational gap.

The [isolating protocol probes](isolated-blockers.json) reproduce three
prerequisites on the exact baseline outside any Sheet operation.

| Existing C++ limitation | Unchanged shared cases affected |
| --- | --- |
| The parser rejects a pipeline in a call argument, such as `f(1 \|> g)`. | `r31-inner-join-contract-example`, `r31-sort-rows-order`, `r31-sort-rows-ties-stable` |
| The parser rejects `true && false`. | `r31-sort-rows-raw-outcome-cells` |
| `1 / 0` parses and lowers. Evaluation returns unsupported in place of the exact division-by-zero diagnostic. | `r31-sort-rows-callback-failure` |

The controls show stable ties after binding the pipeline result, unchanged
Outcome cells with a comparator that avoids conjunction, and propagation
of an existing undefined-name callback error. The attempt does not change
any of the three prerequisite boundaries.

To reproduce, build the C++ base and attempt separately in Release mode.
Run `python -m tools.spec_runner --host <adapter> --evidence <result.json>`
once from the old contract pin and once from the authority baseline for
each C++ build. On the authority baseline use
`--host 'python -m hosts.python.protocol_adapter'` for Python. Select the
relational names from the second column of the TSV and run
`tests/tools/direct_eval_runner.py <adapter> --names <relational.txt>` from
the authority baseline. Use `ctest --test-dir <build> -R genia-relational-sheet-check --output-on-failure`
at the C++ RED and attempt revisions. From the authority test commit, run
`uv run pytest -q tests/doc/test_cpp_sheet_integration_sync.py tests/spec/test_r31_relational.py`.
