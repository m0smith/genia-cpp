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
- The List unit sources only the `reduce`, `map`, `map_acc` and `count`
  declarations from `list.genia`. The generator also emits every declaration
  of each unit in reference order, with its arity, and fails if the sourced
  ones drift or leave that order. The unit loads on first lookup of any of the
  22 names the reference registers for `list.genia`. `map_acc` is not a
  trigger, so it is undefined until another trigger loads the unit, as in the
  reference. The other List declarations keep their existing native or
  unsupported behavior.
- Loading walks the reference declaration order. Sourced declarations run
  through the evaluator. The others get the reference checks for a
  non-function binding, a user declaration of the same arity and an earlier
  load. The root records each declaration as it is made and marks the unit
  loaded only at the end. After a failed load, a name the unit already
  declared resolves without reloading, as it is bound in the reference. Any
  trigger or arity still missing in the reference retries from the start of
  the unit. In List, this can report `Duplicate function definition: list/0`.
  A later root declaration of a natively served name and arity reports the
  reference duplicate. C++ records fixed arities that the reference adds to
  an existing user group. A call that needs one of those omitted arities
  returns `unsupported`. The numeric `range/1` forwarding path preserves
  the genuine reload error when it reaches a still-missing `range/3`.
  The variadic `list(..xs)` does not occupy fixed arity 0.
- `map_keys` and `map_values` stand in for reference bodies that call `map`.
  A call through any form (direct, pipeline, `apply_raw`, callback or alias)
  checks the argument with `map_items` and then resolves `map` in the root,
  which loads the List unit. The native projection answers while that `map/2`
  is the unit's own declaration. A user `map` receives the reference call, and
  any other binding is unsupported. A first-class reference keeps the session
  root weakly.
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
- Entry evaluation and callbacks share synchronized lexical frames. Each unit
  load installs its declarations in order under the session lock, so another
  thread sees the completed load or the retained prefix after failure. Group
  readers retain dispatch records while calls run outside the lock. Replacing
  a binding releases the displaced runtime value after unlocking. Generated
  prelude names use constant storage so workers can read them during process
  shutdown. Cell callback scheduling remains host-defined.
- A Cell callback may hold the last reference to the environment that binds
  its cell. The worker releases retired work at one point, outside every lock.
  If that release destroys the cell, the destructor detaches the worker, which
  returns instead of joining itself. Every other destruction still joins, and
  the R25 lifetime documents record this one exception. Without eager prelude closures the session root can now
  be released, which exposed this. CPP-4 already aborted intermittently when
  a function body created the cell.
- Known baseline debt is unchanged. A function declaration over a non-function
  value is accepted. Python host bindings the C++ root lacks, such as
  `inner_join`, `sort_rows` and `_execution_process`, are assigned locally.
  `stdout` follows the native output sink. Calling a name bound to a scalar,
  such as `length = 0; length([1])`, still reaches the native function where
  the reference reports that the value is not callable.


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
The [unit loading RED](evidence/cpp5-load-red/README.md) and
[GREEN](evidence/cpp5-load-green/README.md) evidence covers the reference-order
loading and `map_keys`/`map_values` correction.
The final correction has [REPL arity fixtures](evidence/cpp5-arity-red/fixtures.json)
and [Cell concurrency evidence](evidence/cpp5-concurrency-red/README.md).
