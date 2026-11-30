# R31 CPP-3 runtime prerequisites

This slice delivers the Option, equality, list and map primitives that the
accepted R31 design (`docs/design/r31-relational-sheet-design.md`, slice CPP-3)
lists as prerequisites of the C++ Sheet work, and resolves the two findings
deferred from CPP-2 ([F-1 and F-2](https://github.com/m0smith/genia-2026/issues/1330#issuecomment-7287325701)).
It is tracked by [m0smith/genia-2026#1330](https://github.com/m0smith/genia-2026/issues/1330)
and changes no capability declaration, no contract pin and no Sheet gap:
`sheet_values` and `sheet_relational` stay `unsupported`.

Every behavior below is an observation of the Python reference host. The 222
regression cases in [`tests/cpp3_cases.json`](../tests/cpp3_cases.json) are
generated from, and can be re-verified against, that host with
`tests/tools/cpp3_cases.py` (`--generate` / `--verify`), so no expectation is a
local guess.

## Delivered behavior

| Binding | C++ behavior |
|---|---|
| `some(value[, context])` | Constructs a Some Outcome. Any other argument count is the reference error `some(...) expects 1 or 2 arguments`. An absence payload is wrapped, not propagated (`some(nil)` is `some(none("nil"))`). A present context renders after the payload, and the internal null a missing absence context binds means no context. The reference lowers a one-argument `some(x)` to the Option constructor, so no binding shadows it and it is never delegation to an Option-aware callee; a user binding of `some` used with another argument count is answered unsupported. |
| `nil` | The bare literal evaluates to the absence `none("nil")`, the portable lowering of the literal. It is therefore equal to `none("nil")`, becomes `none("nil")` inside lists and maps, and follows ordinary absence propagation and `unwrap_or`. `nil(...)`, bare `none` and a bare `some` stay unsupported. |
| `unwrap_or(default, option)` | The Some payload, or the default for an absence Outcome. Any other second argument is the reference error `unwrap_or expected an option value, received <type>`, including `err` and the internal null a missing absence context binds. |
| Outcome `==` / `!=` | Constructor kinds compare first. Some compares its payload, none and err their reason, then each compares its context. An absent context equals only an absent context, never an empty Map. Payloads use the same exact numeric and structural relation, so `some(1) == some(1.0)`. |
| Represented `==` / `!=` | Equal facet and equal carried value. Layer order and duplicate layers participate. |
| Native function references | References to the same native compare equal, because the reference host has one entity per native. |
| Comparison depth | Equality nesting is bounded at 10,000 levels and a deeper value is answered unsupported. This bound is looser than the reference host's own recursion limit (about 1,000 levels for Some chains), so between those depths this host answers where the reference reports a recursion error. |
| `length(list)` | The element count, computed without recursion, so lists past the prelude depth bound work. Any other value is the reference no-match error `No matching case for function length_acc/2 with arguments [<value>, 0]` when the value has a deterministic rendering. |
| `filter(predicate, list)` | Eager. The predicate is invoked raw, so an absence element reaches it. Only a Boolean `true` verdict keeps an item. A non-list, non-Flow source is the Seq-compatibility error. Flow `filter` is unchanged. A user definition named `filter` still wins. |
| `map_keys(map)`, `map_values(map)` | Keys or values in insertion order, with the stored original key values. Any other value is `map_items expected a map as first argument, received <type>`, now also raised by `map_items`. |
| `each`, `scan` on non-Seq input | Every value kind this host constructs has its reference type name in the Seq-compatibility and pipeline-stage diagnostics. The error is raised before any callback. |
| `map_get(map, key)` miss (F-2) | The shared typed `none("missing-key", {key: <original key>})` for every legal key kind: Integer, Decimal, Rational, Float64, Boolean, String and Symbol. The Decimal spelling `2.50` is retained as its canonical `2.5`. It is the `missing_map_key` constructor that `get` already used, so the two agree. |
| `json_decode` misuse (F-1) | The received value is named by the one `runtime_type_name` function, so `json_decode(quote(x))` reports `symbol`, and `some(1)`, `err(...)`, functions and Represented values report their reference names. |

`length`, `map_keys` and `map_values` can also be passed as values
(`map(length, xs)`).

## Honest boundaries kept

- **Some in pipelines.** The reference host auto-unwraps a Some for an
  ordinary stage and re-wraps the result. This slice does not implement that
  lifting, and `some(...)` makes the case reachable, so a Some piped into a stage
  that is not Some-aware is answered `unsupported`. Some-aware natives (the public
  Option-aware set and `err`; not `represent` or `representation_match`, which the
  reference unwraps for) and closures (explicit `some(...)` patterns or
  delegation to an Option-aware callee other than a one-argument `some(x)`) receive
  it unchanged. Delegation is classified as the reference classifies it: a named or open
  function counts a final call to a public Option-aware name or to a callee found through
  its closure environment (a bound native reference or a registered native such as
  `display`), while an anonymous lambda is classified from its body alone, so only the
  public Option-aware names count. A lambda that ends in `display(x)` therefore is not
  Some-aware and a piped Some is answered `unsupported`, where a named function with the
  same body receives it unchanged. Delegating to `represent` or `representation_match`
  is never Some-aware in any form. A `some` pipeline stage is unsupported. Before this slice, a Some from `get` piped into a
  plain stage could produce a wrong answer (`get("a", {a: [1, 2]}) |> ((x) -> x == [1, 2])`
  gave `false`, the reference gives `some(true)`); that now stays unsupported.
  The error wording for a failing stage that did receive a Some uses the
  reference text `pipeline value was some(<type>) (auto-unwrapped)`.
- **Syntax projections.** `nil` and `some(...)` evaluate, but `lower` still
  answers `unsupported` for them (the portable shapes are IrOptionNone and
  IrOptionSome, which this host does not project) and `parse` answers
  `unsupported` for `nil`. `parse` of `some(1)` reports the reference `Call`
  shape. No Core IR semantics or syntax were added.
- **Callback failures.** A predicate with the wrong arity or a non-callable
  predicate keeps answering `unsupported`; callback errors propagate.
- **Keys.** `map_get` and `get` on List or Map keys stay unsupported (the
  reference treats List keys as legal). Relational key encoding belongs to
  CPP-7.
- **`scan` over a list** stays unsupported, as before.

## Named shared cases

The design names the primitives and says the RED evidence is "named cases",
but it does not list identifiers. The 22 cases in
[`r31-cpp3-named-cases.txt`](r31-cpp3-named-cases.txt) are the existing,
ungated shared cases whose source exercises a CPP-3 prerequisite. All 22 were
`unsupported` on the baseline. Now 19 pass on both corpora:

`option-some-render-basic`, `outcome-some-context-render`,
`error-outcome-some-invalid-arity`, `error-outcome-some-zero-arg`,
`stdlib-map-option-elements`, `stdlib-reduce-none-elements`,
`stdlib-filter-list-basic`, `stdlib-filter-list-no-match`,
`stdlib-filter-option-elements`, `seq-compatible-filter-nonseq-error`,
`map-keys`, `map-values`, `map-put-replace-existing-key-preserves-order`,
`map-remove-then-reinsert-appends-at-end`,
`r18-map-equal-keys-share-every-operation`, `r18-equality-kind-separation`,
`r18-equality-structural-contents`, `r18-equality-inequality-is-negation`,
`r18-identity-bearing-equality`.

Three stay `unsupported` for reasons outside CPP-3:

| Case | Remaining blocker |
|---|---|
| `representation-display-values` | `display` of a container renders nested Strings in debug form (a defect that predates this slice and is not changed here), and a bare `none` statement is unsupported. |
| `representation-debug-repr-values` | `debug_repr` is not implemented, and a bare `none` statement is unsupported. |
| `format-display-option-some` | General `format` templates (`{name}` placeholders) are not implemented. |

Three further cases pass that were not named: `model-b-a-recursion-in-list` and
`model-b-a-recursion-in-map` (the two eval cases that previously needed the
`nil` literal) and `outcome-pattern-context`.

Two RED cases, `some-display` and `some-debug-repr`, exercised `display` and
`debug_repr` container rendering. That behavior is not a CPP-3 prerequisite, so
they were removed from the list rather than implemented, and
the defect is recorded above.

## Sheet-gated cases

The 86 `sheet_values` cases (40 also `sheet_relational`) were run directly
with the capability gate bypassed (`tests/tools/direct_eval_runner.py`). All 86
were `unsupported` before and after this slice, because each needs the Sheet
core (CPP-4) or later. Of them 64 use none of the CPP-3 primitives; the others
use `nil` (11), `some(` (8), `unwrap_or` (5), `length` (2) and one each of
`filter`, `map_keys`, `map_values`, `each` and `scan`, and 12 compare values.
None of these are claimed to pass. The direct run of all 531 gated cases is
otherwise unchanged, including four pre-existing failures that need
capabilities this host does not declare.

## Evidence

| | |
|---|---|
| CPP-3 baseline | `efbd6b53e11869997f0a17f9f0dce6c46b8b6d68` |
| C++ contract pin (unchanged) | `8ad371551b0de2ada39bf39266066e918b966200` |
| Provider comparison baseline | `86e8ae3095cdb653d790bfca035e83ee192f2dba` |
| RED | `7c85c4e945a02dc74ac1c3b96fc168933bfe6dce` |
| GREEN | `f2dff70d78b391f73ae0e9ce542d0b93f9661bd3` |
| Review RED | `7151907f9f2e9e34e225e2b1096834b1e6de6c41` |
| Review GREEN | `25c3b6b618e58d91841966b9312b15a978374949` |
| Review 2 RED | `bb4e7779bb69cd39056493679cfc92b4699a4339` (`docs/evidence/cpp3-red3`) |
| Review 2 GREEN | the commit after Review 2 RED (`fix(cpp3)`); the final candidate SHA is recorded on #1330 |

| Corpus | Cases | Baseline pass / unsupported | Candidate pass / unsupported | Failure classes |
|---|---:|---:|---:|---:|
| C++ contract pin | 1,197 | 353 / 844 | 375 / 822 | 0 |
| Provider baseline | 1,237 | 353 / 884 | 375 / 862 | 0 |

The 22 additional passes are the same cases on both corpora. No case that
passed on the baseline stops passing (`docs/evidence/cpp3-green/regressions-*.txt`
are empty). The ten X Part A (`ordinary-call-none-*`) cases pass, and the CPP-2
Symbol checks and the eleven earlier CTest targets pass. The preserved RED
evidence is in `docs/evidence/cpp3-red`: the 158 original reference cases had 140
failures against the unchanged adapter.

The checked-in `evidence.json` is regenerated for the unchanged contract pin and
differs from the previous file only in its pass and unsupported counts.

## Test and documentation ratchet notes

`tests/test_engine.cpp` holds one assertion that pinned a String-key `map_get`
miss as unsupported, which F-2 supersedes. The file's Catch2 syntax is a
baselined parse gap in the maintained-code documentation ratchet, so any edit
to it counts as a changed gap. CMake therefore excludes that single test by name,
keeps it visible as the `WILL_FAIL` target `genia-cpp3-superseded-map-get-miss`, and
the replacement is group `f2` of `genia-cpp3-check`. Removing the stale test in a
ratchet-compatible change is left to the maintainers. No
baseline debt was added or retired; the 242 legacy gaps are unchanged.

## Provider-side documentation updates for scheduled integration

These are recorded for the scheduled provider integration and are not made in
`genia-2026` by this change. The provider workflow pins still select the earlier
C++ baseline, so no provider document should claim this behavior yet.

- `GENIA_STATE.md` C++ host entry: add the CPP-3 primitives and their
  boundaries (above), and update the Model B Slice A statement.
- `docs/host-interop/HOST_CAPABILITY_MATRIX.md` (lines mentioning two eval cases
  needing the unimplemented `nil` literal): both now pass.
- Host-parity inventory and `docs/releases/R31.md`: record the 375-pass evidence
  and the unchanged Sheet gaps.
- `GENIA_RULES.md`, `GENIA_REPL_README.md`, the root `README.md`, the generated
  function reference, the MCP language profile and the book chapters need no
  semantic change: no Genia behavior changed, only C++ coverage of existing
  reference behavior.
- `spec/known_host_gaps.json`: no entry changes; the Sheet gaps remain.

## Independent review

The first independent review of `41bb491` failed the candidate on six wrong
answers that no earlier case exposed (a one-argument `some(x)` body counted as
delegation, shadowable `some`, `represent` and `representation_match` treated as
Some-aware, `unwrap_or` accepting a missing context, a missing context stored as a
present none, and fresh closures for native references breaking identity
equality) plus an unbounded-recursion crash and a `some` pattern binding `false`
for a missing context. They were reproduced as 21 `review` cases first
(`docs/evidence/cpp3-red2`), then corrected; two of those cases were then marked
honest-`unsupported` (a Some piped into a non-Some-aware lambda or named stage), since
pipeline lifting is not implemented. A second review of the correction passed with
non-blocking findings, recorded here and in the handoff. Group `review` is part of
`genia-cpp3-check`.

A separate review of candidate `63c5d58` then blocked acceptance with finding C-1: Some
admission for a closure ending in a call to a registered native consulted the
absence-aware registration set. The finding named `represent` and `representation_match`.
Re-observed on the reference host and the unchanged build (`docs/evidence/cpp3-red3`),
every closure form delegating to those two natives already answered `unsupported`,
because neither name is in the public set or the registered set, so those 12 cases are
regression guards rather than failures. The shared delegation predicate did produce a wrong answer
for a different native: an anonymous lambda ending in `display(x)` was handed a piped Some
unchanged and answered `"some(1)"`, where the reference unwraps, calls and re-wraps
(`some("1")`). The reference classifies a lambda from its body alone and consults the
closure environment only for named and open functions. Group `review2` pins the five failing
cases, the guards and the controls, and Some admission for a lambda now counts only the
public Option-aware names. Absence admission is unchanged.

Deferred, not changed here: the reference applies the same lambda rule to absence
admission, and the predicate (present at the baseline `efbd6b5`) still consults the
registered set for a lambda. `f = (x) -> display(x)` then `f(none("a"))` returns
`none("a")` on the reference and calls `display` here. It needs its own review because
it changes absence behavior outside this slice's authorization.

## Remaining limitations

`display` and `debug_repr` container rendering (so a Some inside a displayed
container can still render nested Strings in debug form, as any container does),
bare `none`, general `format` templates, pipeline Some lifting, `scan` over a
list, List and Map key lookups, projection of the Option constructors and
everything Sheet-related are not part of this slice. The review also recorded
defects that exist unchanged on the baseline and are not corrected here:
`none` accepting a non-String reason, `err("q", <missing context>)` storing the
internal null as a context, redefining a function after an autoloaded native of
the same name has been used, `json_encode` of Some values, equality of stdin
sources, Float64 exponent rendering, and unbounded recursion when rendering or
destroying any very deeply nested value (lists, Outcomes, Represented values; printing a
40,000-level Some chain crashes, as the baseline does for lists). Because `some(...)`
and the missing-context binding make them easier to reach, `err("e", <missing
context>)` stores the internal null as a context where the reference stores none.
