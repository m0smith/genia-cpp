# R31 CPP-4 Sheet core

The C++ host executes the following Sheet bindings through its bounded
evaluator. It still declares `sheet_values` unsupported. The direct
adapter runs bypass only the shared runner's applicability gate.

| Binding | Observable behavior |
|---|---|
| `sheet(columns)` | Validates ordered `[name, values]` pairs, unique canonical names and equal List lengths. |
| `shape(sheet)` | Returns fresh `[[rows, n], [columns, n]]` pairs with Symbol labels. |
| `columns(sheet)` | Returns a fresh List of raw names in stored order. |
| `select(names, sheet)` | Shares source cell sequences in requested name order and spelling. |
| `where(predicate, sheet)` | Calls the predicate in row order and keeps rows whose result is Boolean true. |
| `derive(name, function, sheet)` | Adds a new named column from exact callback results in row order. |
| `rows(sheet)` | Returns fresh row and pair Lists with the original names and cells. |
| `row_get(row, name)` | Scans visited pairs by canonical name and returns the first matching cell. |
| `collect_sheet(source)` | Collects homogeneous Map records in the first record's key order. |
| `render_csv(sheet)` | Returns deterministically quoted scalar text in column and row order. |
| `sheet_records(sheet)` | Returns a reusable List of distinct ordered Maps with original names and cells. |
| `column(name, sheet)` | Returns a fresh List of exact cells in row order. |
| `with_column(name, values, sheet)` | Appends a new exact-length List column while retaining the row count. |

## Storage, callbacks and errors

Published Sheet structures and their column cell sequences are immutable.
Projection and attachment share existing sequences. Returned Lists, row pairs,
Maps and CSV strings have their own container storage. Exact cell values,
including `some`, `none`, `err` and identity-bearing handles, survive
these operations. Structural equality uses ordered canonical column names,
the stored row count and existing structural cell equality. Column identity
reuses the Map key encoder, including cross-kind numeric equivalence and
distinct Boolean, String and Symbol families.

Row count is independent of column count. Selecting zero columns retains one
empty row per input row. A zero-column Sheet produces that many empty Maps and
an empty CSV string. Converting a zero-row Sheet to records and back loses its
schema. A nonempty record round trip preserves its ordered schema and cells.
Sheet remains outside Seq. The evaluator reports its type as `GeniaSheet`.

`where` and `derive` call the raw evaluator closure entry, passing one fresh
pair-list row per invocation without ordinary argument absence admission.
Ordinary calls to a Sheet binding still follow existing outer `none`
propagation. A callback can perform effects. Failure stops processing without
returning a partial Sheet or rolling back completed effects. The evaluator
normalizes supported callback arity and pattern misses. Its existing unsupported
boundary applies to other unresolved callback dispatch and bodies.

`collect_sheet` drains a supported finite Flow once before validating record
shape, preserving the reference order of pull effects even when an early
record is invalid. List input is neither consumed nor changed. The first
non-Map, missing key or unexpected key reports its row index. C++ phase-1
Flow has no separate resource finalizer hook.

Structural Sheet failures use the existing runtime error transport with a
pipeline-preservation flag. Ordinary callable-arity, Seq-source and unmarked
callback errors follow ordinary pipeline error rules. CSV accepts String,
Symbol, numbers, booleans and nil and rejects unsupported fields with a
zero-based header or cell location. Nil gives an empty field. Every record
in a nonzero-column CSV ends with LF. CSV returns text without writing it.

The C++ value model currently has no protected carrier or declassification
authority. CPP-4 adds neither and introduces no conversion, I/O sink or
authority operation. The existing protected-facet boundary remains in force.
When protected carriers are delivered, their recursive storage and sink
checks must cover Sheet leaves as specified by the provider contract.

## Remaining prerequisites

- Canonical List, Pair and Represented keys remain outside the C++ Map
  encoder. The recorded List-key cases require the shared structural key
  work identified by R31 design finding F5 and CPP-7. CPP-6's all-46 gate
  depends on resolving that prerequisite before capability promotion.
- `r29-records-callable-composition` needs CPP-5 parenthesized-lambda calls.
  The direct alias, raw callback, pipeline and ordinary fixed-arity
  composition paths are covered locally.
- `r29-records-validated-report` and `r30-sheet-validated-report` need the
  CPP-5 validation trio. The R30 case additionally needs CPP-5 `map2`.
- `r29-existing-list-flow-guards` and `r29-records-bounded-downstream` use
  the provider's `inc` prelude binding, outside the current C++ prelude
  autoload boundary tracked by #1018. Equivalent bounded Flow and explicit
  Map conversion are tested using an inline step.
- `r30-sheet-reserved` needs the F1 closed-declaration check in CPP-5 or the
  CPP-5b declaration prerequisite. Existing Model B boundaries apply.
- Relational operations remain CPP-7 work. This slice adds no capability,
  syntax, Core IR, provider pin, gap removal or general Some pipeline lifting.

## Evidence and provider synchronization

The exact 46 Sheet names, Python reference run and baseline direct results are
in [RED evidence](evidence/cpp4-red/). Candidate direct results, 40 relational
diagnostic probes, focused tests and gated comparisons are in
[GREEN evidence](evidence/cpp4-green/). The implementation uses the R29
record-pipeline contract, R30 shaped-computation contract, R31 relational
design and Python runtime at provider commit
`86e8ae3095cdb653d790bfca035e83ee192f2dba`.

At CPP-6, update the C++ host coverage statements in `GENIA_STATE.md`,
`GENIA_RULES.md` §22, `GENIA_REPL_README.md` and the provider README with
the verified support and boundaries. Update R31 release evidence, the host
capability matrix and host-parity inventory with the final pin and counts.
Historical R29 and R30 release records describe their original evidence and
can link forward to the R31 disposition.

The book's functions chapter and the core and Unix-power cheatsheets need
their host-scope statements checked at promotion. The generated reference
already describes the same binding semantics. Regenerate only if host-scope
metadata changes. The MCP language profile currently describes the reference
host. Check its scope facts and projections if CPP-6 changes any profile
claim. Apply the provider workflow pin updates, capability declaration and
issue-backed Sheet gap removal together once the gated criteria are met.

## B1 diagnostic correction

An open function given as a column name is rejected with
`sheet expected a legal column name: map key type is not supported: GeniaOpenFunction`.
The shared name validator checks the open-function flag before classifying
ordinary named functions, which continue to report `GeniaFunctionGroup`.
Both kinds use the existing marked misuse path.

[RED observations](evidence/cpp4-b1/red.json) compare stdout, stderr and exit
code for four independent Python and reviewed-candidate runs after
`open g(0) = 1`: `sheet([[g, [1]]])`, `row_get([], g)`,
`select([g], sheet([]))` and `column(g, sheet([]))`. The ordinary
named-function control matched before the correction. The five programs are
included in the focused adapter suite. The provider's C++ Sheet capability
status remains unsupported.

The correction passed [all 47 focused programs](evidence/cpp4-b1/green-focused.txt).
Both [gated corpora](evidence/cpp4-b1/conformance-comparison.txt) match the
reviewed candidate case by case. The [direct probes](evidence/cpp4-b1/direct-summary.txt)
reproduce 38 passing and 8 unsupported Sheet cases and 40 unsupported
relational cases.
