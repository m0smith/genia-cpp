# R31 CPP-5 Sheet prerequisites

CPP-5 exercises all 46 original Sheet cases directly through the adapter.
The `sheet_values` capability remains gated. CPP-6 owns capability
promotion, provider synchronization and the corresponding parity evidence.

- `map2` performs ordinary outer absence admission, then checks the callback
  category, List arguments and equal lengths before invoking callbacks. Raw
  invocation preserves each element and returned Outcome. Calls run in index
  order. Empty Lists invoke nothing, and a failure retains prior effects.
- The shared `validate_field` and `validate_each` Genia wrappers delegate to
  bounded host primitives. Field lookup prefers an exact key before a dotted
  path. Validation invokes callbacks raw and preserves source ordering.
  `validate_each` retains existing absence and error outcomes, unwraps one
  Some for validation, and defers work for Flows. `collect_validated`
  separates clean values and indexed diagnostics, consuming a Flow once.
- A parenthesized lambda can be called using the ordinary closure machinery.
  Parse and Core IR projections use the existing Call and IrCall forms.
- Entry-scope closed function declarations check runtime-owned names before
  evaluating annotations. Other closed declaration execution and general
  annotation evaluation remain outside this slice.
- Maps and Sheets share the R18 canonical key encoding for legal recursive
  Lists. The encoding preserves order and numeric equivalence while keeping
  Boolean and Symbol identities distinct from numeric and String identities.
  Collection APIs retain the original raw key values as required by their
  existing rules. Shared storage and protection boundaries continue to apply.
- Math, validation and List are lazily loaded as shared source units. Their
  declarations are generated from the Python prelude with documentation
  metadata removed. The declared triggers are taken from the reference registry
  and loading preserves source order, file-level deduplication and real
  duplicate checks. The existing `inc`, `sum`, `validate_field` and
  `validate_each` cases keep their normal entry points. Validation bodies
  that depend on other host primitives can still report unsupported.
- The List unit holds only the `reduce`, `map`, `map_acc` and `count`
  declarations from `list.genia`, in source order. The generator fails if
  they drift. It loads on first lookup of any of the 22 names the reference
  registers for `list.genia`. `map_acc` is not a trigger, so it is undefined
  until another trigger loads the unit, as in the reference. The other List
  declarations keep their existing native or unsupported behavior. A
  user declaration that would collide with one of them in the reference, such
  as `length` followed by `count`, does not raise the reference duplicate
  error. That debt is recorded in the initialization fixtures.
- No prelude function is bound at session start. The session binds `print`,
  the bounded host natives, `stdin` and host `pi`, as the reference binds
  `pi` before any unit loads. The math unit's own `pi = pi` keeps an earlier
  assignment. An assignment before a unit loads therefore follows the
  ordinary lexical rule below and never reaches a prelude function the
  reference has not loaded.
- The F1 check uses the generated runtime ownership set for the contract pin.
  The known-globals catalogue keeps its existing lookup and discovery role.
  Both reference revisions exclude `test` from runtime ownership.
- Ordinary assignment searches the existing mutable frame chain and updates
  the first matching binding. It defines a new binding in the active frame
  when the name is absent. Parameters and function declarations still use
  local definition. The change applies to the evaluator's existing lexical
  frames, including a root binding installed by prelude loading. General
  block scope, immutable and module assignment remain outside this slice.
- A Cell callback may hold the last reference to the environment that binds
  its cell. The worker releases retired work at one point, outside every lock.
  If that release destroys the cell, the worker detaches and returns instead
  of joining itself. Without eager prelude closures the session root can now
  be released, which exposed this. CPP-4 already aborted intermittently when
  a function body created the cell.
- Known baseline debt is unchanged. A function declaration over a non-function
  value is accepted. Python host bindings the C++ root lacks, such as
  `inner_join`, `sort_rows` and `_execution_process`, are assigned locally.


The maintainer moved the recursive List-key prerequisite forward from CPP-7
and the bounded `inc` prerequisite forward from the #1018 prelude work.
Relational operations remain deferred. The two formerly unsupported cases
`first-on-flow-type-error` and `model-b-c-opt-pipe-lift` exposed the eager
`inc` collision during development and returned to their CPP-4 boundaries
after the lookup correction. The former needs the List `first` prelude
dispatch and its Flow mismatch diagnostic. The latter needs automatic Some
pipeline lifting.

At CPP-6 promotion, update the provider host capability matrix, parity
inventory and R31 release evidence against the promoted host and coordinated
gap record. Verify host-scope claims in GENIA_STATE.md, GENIA_RULES.md,
GENIA_REPL_README.md, README, applicable generated function documentation,
the book and cheatsheets, and MCP profile and semantic-facts projections.
Provider semantics and its current pinned-host claims remain governed by the
existing provider revision.

See the [full direct and gated evidence](evidence/cpp5-green/README.md).

See the [B1–B3 correction evidence](evidence/cpp5-review-green/README.md)
and the [subsequent lexical assignment correction](evidence/cpp5-assignment-green/README.md).
The [initialization RED](evidence/cpp5-initialization-red/README.md) and
[GREEN](evidence/cpp5-initialization-green/README.md) evidence covers the
prelude initialization correction.
