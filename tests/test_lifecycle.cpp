// Exercise internal callback boundaries without enabling public lifecycle names.
#include "../src/engine.hpp"
#include "../src/lifecycle.hpp"
#include "../third_party/catch2/catch.hpp"

namespace {
using namespace genia;
using value::Value;

// Invoke real Genia closures and compare recorded reasons with uncaught CLI text.
void callback_results() {
  for (std::string body : {"1 / 0", "absent_xyz", "float64(1) % float64(0)",
                           "float64(1) / float64(0)", "(1 |> divide) + 1", "err(\"x\", 7)"}) {
    CAPTURE(body);
    auto source = "divide(x) = x / 0\nf() = " + body + "\n";
    auto cli = engine::try_run(source + "f()", false, std::nullopt, "<command>");
    REQUIRE(cli);
    runtime_io::RunGuard guard(nullptr, "<command>", std::nullopt);
    auto parsed = parser::parse_program(source + "f");
    REQUIRE(parsed);
    auto ir = lowering::lower_program(*parsed);
    REQUIRE(ir);
    auto fn = evaluator::eval_program(*ir);
    REQUIRE(fn);
    auto result = evaluator::capture_callback([&] { return evaluator::invoke_raw(*fn, {}); });
    if (body.starts_with("err")) {
      REQUIRE(std::holds_alternative<Value>(result));
      CHECK(std::get<Value>(result).kind == value::Kind::Outcome);
    } else {
      REQUIRE(std::holds_alternative<value::FlowError>(result));
      const auto& message = std::get<value::FlowError>(result).message;
      CHECK(cli->stderr_text == "Error: " + message + "\n");
      // Keep the failing stage inside the callback, outside tail position.
      if (body == "(1 |> divide) + 1") {
        CHECK(message ==
              "pipeline stage 1 failed in Value mode at divide [<command>:2]: "
              "stage received int; exact division by zero");
      }
    }
  }
}
REGISTER_TEST_CASE(callback_results, "Lifecycle callback returns and canonical raises");

// Host refusal has no reason. Unknown internal faults must escape unchanged.
void callback_faults() {
  CHECK(std::holds_alternative<std::monostate>(
      evaluator::capture_callback([] { return std::optional<Value>{}; })));
  CHECK(std::holds_alternative<std::monostate>(evaluator::capture_callback(
      []() -> std::optional<Value> { throw value::UnsupportedError{}; })));
  CHECK_THROWS_AS(evaluator::capture_callback(
                      []() -> std::optional<Value> { throw std::logic_error("fault"); }),
                  std::logic_error);
}
REGISTER_TEST_CASE(callback_faults, "Lifecycle callback separates unsupported and faults");
using namespace genia::lifecycle;

// Handles share expiry and cannot retain the executing scope.
void scope_aliases() {
  CHECK_FALSE(live(Value::make_opaque()));
  Value alias;
  {
    Scope scope;
    auto handle = scope.handle();
    alias = handle;
    CHECK_FALSE(live(alias));
    scope.transition(Lifetime::Entering);
    CHECK(live(alias));
    scope.transition(Lifetime::Active);
    CHECK(live(handle));
    scope.transition(Lifetime::Exiting);
    CHECK(live(alias));
    scope.transition(Lifetime::Completed);
    CHECK_FALSE(live(alias));
    CHECK_FALSE(render::display(alias));
    CHECK_THROWS_AS(scope.transition(Lifetime::Entering), std::logic_error);
    CHECK_FALSE(live(alias));
  }
  CHECK_FALSE(live(alias));
  {
    Scope scope;
    scope.transition(Lifetime::Entering);
    alias = scope.handle();
  }
  CHECK_FALSE(live(alias));
  Scope failed;
  failed.transition(Lifetime::Entering);
  failed.transition(Lifetime::Failed);
  CHECK_FALSE(live(failed.handle()));
}
REGISTER_TEST_CASE(scope_aliases, "Lifecycle handle lifetime and aliases");

// Check ordered fields, primary ownership and nested Outcome retention.
void records() {
  auto inner = Value::make_outcome_none(Value::make_string("x"));
  CHECK(
      render::display(result(ScopeKind::Root, inner, std::nullopt, {})) ==
      R"g({status: ok, state: completed, scope: root, phase: exit, peer: none("lifecycle-no-peer"), result: some(none("x")), primary_failure: none("lifecycle-no-failure"), cleanup_failures: []})g");
  CHECK(render::display(summary(std::nullopt)) ==
        R"g({status: ok, phase: work, peer: none("lifecycle-no-peer")})g");
  Failure f{Phase::Exit, "b", Value::make_string("close"), empty_context()};
  CHECK(render::display(summary(f)) == "{status: error, phase: exit, peer: some(b)}");
  CHECK(
      render::display(result(ScopeKind::Child, Value::make_boolean(true), f, {f})) ==
      R"g({status: error, state: failed, scope: child, phase: exit, peer: some(b), result: some(true), primary_failure: {peer: some(b), phase: exit, reason: "close", context: {}}, cleanup_failures: [{peer: some(b), phase: exit, reason: "close", context: {}}]})g");
  Failure w{Phase::Work, std::nullopt, Value::make_string("exact division by zero"),
            empty_context()};
  CHECK(
      render::display(result(ScopeKind::Element, std::nullopt, w, {})) ==
      R"g({status: error, state: failed, scope: element, phase: work, peer: none("lifecycle-no-peer"), result: none("lifecycle-no-result"), primary_failure: {peer: none("lifecycle-no-peer"), phase: work, reason: "exact division by zero", context: {}}, cleanup_failures: []})g");
}
REGISTER_TEST_CASE(records, "Lifecycle closed record order");

// Check peer failure causes without invoking callbacks, and report mismatches via Catch2.
void peer_outcomes() {
  auto x = Value::make_string("x");
  CHECK(classify(Value::make_outcome_some(x)) == Outcome::Success);
  CHECK(classify(Value::make_outcome_err(x, empty_context())) == Outcome::Error);
  CHECK(classify(Value::make_outcome_err(x, std::nullopt)) == Outcome::Error);
  CHECK(classify(Value::make_outcome_err(x, x)) == Outcome::ContextNotMap);
  CHECK(classify(Value::make_outcome_none(x)) == Outcome::NotOutcome);
  CHECK(classify(x) == Outcome::NotOutcome);
  // lifecycle_repeat runs since #99 slice 2; lifecycle_config is still refused.
  CHECK_FALSE(engine::try_run("lifecycle_config(1)"));
}
REGISTER_TEST_CASE(peer_outcomes, "Lifecycle classification and public refusal");

// Compare complete command results or require refusal without partial output.
void root_probe(const char* label, const char* source, const char* output = nullptr,
                const char* error = "") {
  CAPTURE(label);
  auto run = engine::try_run(source, false, std::nullopt, "<command>");
  if (!output) {
    CHECK_FALSE(run);
    return;
  }
  CHECK(run.has_value());
  if (!run) return;
  CHECK(run->stdout_text == output);
  CHECK(run->stderr_text == error);
  CHECK(run->exit_code == (*error ? 1 : 0));
}

// Mirror the seven R14 root programs and their complete shared expectations.
void shared_roots() {
  root_probe(
      "r14-scope-empty-success", R"g(lifecycle_scope([], (s) -> 7))g",
      "{status: ok, state: completed, scope: root, phase: exit, peer: none(\"lifecycle-no-peer\"), "
      "result: some(7), primary_failure: none(\"lifecycle-no-failure\"), cleanup_failures: []}\n");
  root_probe("r14-scope-enter-err-unwinds", R"g(log = ref([])
note(x) = ref_update(log, (xs) -> [..xs, x])
peer(n, entered, exited) = {
  name: n,
  enter: (s) -> { note([n, "enter"])
    entered },
  exit: (s, r) -> { note([n, "exit", r.status, r.phase, r.peer])
    exited }
}
o = lifecycle_scope([peer(quote(a), some(1), some("nil")), peer(quote(b), err("no-b", {code: 4}), some("nil")), peer(quote(c), some(3), some("nil"))], (s) -> note("work"))
[o, ref_get(log)])g",
             "[{status: error, state: failed, scope: root, phase: enter, peer: some(b), result: "
             "none(\"lifecycle-no-result\"), primary_failure: {peer: some(b), phase: enter, "
             "reason: \"no-b\", context: {code: 4}}, cleanup_failures: []}, [[a, \"enter\"], [b, "
             "\"enter\"], [a, \"exit\", error, enter, some(b)]]]\n");
  root_probe(
      "r14-scope-enter-exit-order", R"g(log = ref([])
note(x) = ref_update(log, (xs) -> [..xs, x])
peer(n, entered, exited) = {
  name: n,
  enter: (s) -> { note([n, "enter"])
    entered },
  exit: (s, r) -> { note([n, "exit", r.status, r.phase, r.peer])
    exited }
}
o = lifecycle_scope([peer(quote(a), some(1), some("nil")), peer(quote(b), some(2), some("nil"))], (s) -> { note("work")
  7 })
[o.status, o.result, ref_get(log)])g",
      "[ok, some(7), [[a, \"enter\"], [b, \"enter\"], \"work\", [b, \"exit\", ok, work, "
      "none(\"lifecycle-no-peer\")], [a, \"exit\", ok, work, none(\"lifecycle-no-peer\")]]]\n");
  root_probe(
      "r14-scope-exit-failures-order", R"g(log = ref([])
note(x) = ref_update(log, (xs) -> [..xs, x])
peer(n, entered, exited) = {
  name: n,
  enter: (s) -> { note([n, "enter"])
    entered },
  exit: (s, r) -> { note([n, "exit", r.status, r.phase, r.peer])
    exited }
}
lifecycle_scope([peer(quote(a), some(1), err("a-failed", {})), peer(quote(b), some(2), some("nil")), peer(quote(c), some(3), err("c-failed", {}))], (s) -> 7))g",
      "{status: error, state: failed, scope: root, phase: exit, peer: some(c), result: some(7), "
      "primary_failure: {peer: some(c), phase: exit, reason: \"c-failed\", context: {}}, "
      "cleanup_failures: [{peer: some(a), phase: exit, reason: \"a-failed\", context: {}}]}\n");
  root_probe("r14-scope-handle-expires",
             R"g(o = lifecycle_scope([], (s) -> (() -> lifecycle_context(s, quote(a))))
kept = unwrap_or(0, o.result)
p = lifecycle_scope([], (t) -> kept())
f = p.primary_failure
[p.status, f.phase, f.reason])g",
             "[error, work, \"lifecycle-scope-expired\"]\n");
  root_probe("r14-scope-work-outcome-is-data", R"g(e = lifecycle_scope([], (s) -> err("x", {}))
n = lifecycle_scope([], (s) -> none("y"))
[e.status, e.result, n.status, n.result])g",
             "[ok, some(err(\"x\", {})), ok, some(none(\"y\"))]\n");
  root_probe(
      "r14-scope-work-raise-and-cleanup-failure",
      R"g(bad = {name: quote(b), enter: (s) -> some(1), exit: (s, r) -> err("close-failed", {})}
lifecycle_scope([bad], (s) -> 1 / 0))g",
      "{status: error, state: failed, scope: root, phase: work, peer: none(\"lifecycle-no-peer\"), "
      "result: none(\"lifecycle-no-result\"), primary_failure: {peer: none(\"lifecycle-no-peer\"), "
      "phase: work, reason: \"exact division by zero\", context: {}}, cleanup_failures: [{peer: "
      "some(b), phase: exit, reason: \"close-failed\", context: {}}]}\n");
}
REGISTER_TEST_CASE(shared_roots, "Lifecycle shared root cases");

// Exercise construction-time misuse and handle ownership across nested calls.
void child_boundaries() {
  root_probe("shadow before entry",
             R"g(p(n) = {name: n, enter: (s) -> some(1), exit: (s,r) -> some(nil)}
o = lifecycle_scope([p(quote(a))], (s)-> lifecycle_child(s,[p(quote(a))],(t)->1))
f = o.primary_failure
f.reason)g",
             "\"lifecycle_child peer name 'a' shadows context already exposed by this scope or an "
             "ancestor scope\"\n");
  root_probe("expired child", R"g(o = lifecycle_scope([], (s)->lifecycle_child(s, [], (t)->t))
c = unwrap_or(0,o.result)
lifecycle_child(unwrap_or(0,c.result), [], (t)->1))g",
             "", "Error: lifecycle-scope-expired\n");
}
REGISTER_TEST_CASE(child_boundaries, "Lifecycle child construction and ownership");

// Evaluate isolated root programs and report validation or unwind mismatches via Catch2.
void root_boundaries() {
  root_probe("visibility", R"g(log = ref([])
note(x) = ref_update(log, (xs) -> [..xs, x])
a = {name: quote(a), enter: (s) -> { note(lifecycle_context(s, quote(b)))
 some(1) }, exit: (s,r) -> { note(lifecycle_context(s, quote(b)))
 some(nil) }}
b = {name: quote(b), enter: (s) -> { note(lifecycle_context(s, quote(a)))
 some(2) }, exit: (s,r) -> some(nil)}
o = lifecycle_scope([a,b], (s) -> lifecycle_context(s,quote(b)))
[o.result, ref_get(log)])g",
             "[some(some(2)), [some(1), some(2)]]\n");
  root_probe("enter and exit raises",
             R"g(a = {name: quote(a), enter: (s) -> some(1), exit: (s,r) -> 1 / 0}
b = {name: quote(b), enter: (s) -> absent_xyz, exit: (s,r) -> some(nil)}
lifecycle_scope([a,b], (s) -> 1))g",
             "{status: error, state: failed, scope: root, phase: enter, peer: some(b), result: "
             "none(\"lifecycle-no-result\"), primary_failure: {peer: some(b), phase: enter, "
             "reason: \"Undefined name: absent_xyz\", context: {}}, cleanup_failures: [{peer: "
             "some(a), phase: exit, reason: \"exact division by zero\", context: {}}]}\n");
  root_probe("nested", R"g(a = {name: quote(a), enter: (s) -> some(1), exit: (s,r) -> some(nil)}
o = lifecycle_scope([a], (s) -> lifecycle_scope([], (t) -> [lifecycle_context(s, quote(a)), lifecycle_context(t, quote(a))]))
i = unwrap_or(0,o.result)
i.result)g",
             "some([some(1), none(\"lifecycle-context-absent\")])\n");
  root_probe("inner failure", R"g(o = lifecycle_scope([], (s) -> lifecycle_scope([], (t) -> 1 / 0))
i = unwrap_or(0,o.result)
[o.status,i.status])g",
             "[ok, error]\n");
  root_probe("aliases", R"g(a = {name: quote(a), enter: (s) -> some(1), exit: (s,r) -> some(nil)}
w(s) = { m = {v: s}
 [lifecycle_context(m.v, quote(a)), lifecycle_context(unwrap_or(0,nth(0,[s])), quote(a))] }
o = lifecycle_scope([a],w)
o.result)g",
             "some([some(1), some(1)])\n");
  root_probe("equal", R"g(o = lifecycle_scope([], (s) -> [s == s, [s] == [s], {v:s} == {v:s}])
o.result)g",
             "some([true, true, true])\n");
  root_probe("different", R"g(o = lifecycle_scope([], (s) -> lifecycle_scope([], (t) -> s == t))
i = unwrap_or(0,o.result)
i.result)g",
             "some(false)\n");
  root_probe("expired", R"g(o = lifecycle_scope([], (s) -> s)
lifecycle_context(unwrap_or(0,o.result), 1))g",
             "", "Error: lifecycle-scope-expired\n");
  root_probe("duplicate",
             R"g(a = {name: quote(a), enter: (s) -> print("entered"), exit: (s,r) -> some(nil)}
lifecycle_scope([a,a], (s) -> 1))g",
             "", "Error: lifecycle_scope received duplicate peer name 'a' in one peer list\n");
  root_probe("fields",
             R"g(a = {name: quote(a), enter: (s) -> print("entered"), exit: (s,r) -> some(nil)}
lifecycle_scope([a,{name: 1}], (s) -> 1))g",
             "",
             "Error: lifecycle_scope expected a lifecycle definition with exactly 'name', 'enter', "
             "and 'exit' fields\n");
  root_probe("peer type",
             R"g(a = {name: quote(a), enter: (s) -> print("entered"), exit: (s,r) -> some(nil)}
lifecycle_scope([a,1], (s) -> 1))g",
             "", "Error: lifecycle_scope expected a lifecycle definition map, received int\n");
  root_probe("name type", R"g(lifecycle_scope([{name:"a",enter:1,exit:1}],(s)->1))g", "",
             "Error: lifecycle_scope expected a non-empty peer name symbol, received str\n");
  root_probe("list type", R"g(lifecycle_scope(1, (s)->1))g", "",
             "Error: lifecycle_scope expected a list of lifecycle definitions, received int\n");
  root_probe("handle type", R"g(lifecycle_context(1,1))g", "",
             "Error: lifecycle_context expected a lifecycle scope handle, received int\n");
  root_probe("context name", R"g(o = lifecycle_scope([], (s) -> lifecycle_context(s,"a"))
o.primary_failure)g",
             "{peer: none(\"lifecycle-no-peer\"), phase: work, reason: \"lifecycle_context "
             "expected a non-empty context name symbol, received str\", context: {}}\n");
  root_probe("pipeline outside", R"g(run(x) = lifecycle_scope([], (s) -> x / 0)
o = 1 |> run
o.primary_failure)g",
             "{peer: none(\"lifecycle-no-peer\"), phase: work, reason: \"exact division by zero\", "
             "context: {}}\n");
  root_probe(
      "pipeline inside", R"g(divide(x) = x / 0
o = lifecycle_scope([], (s) -> 1 |> divide)
o.primary_failure)g",
      "{peer: none(\"lifecycle-no-peer\"), phase: work, reason: \"pipeline stage 1 failed in Value "
      "mode at divide [<command>:2]: stage received int; exact division by zero\", context: {}}\n");
  root_probe(
      "non-tail", R"g(divide(x) = x / 0
w(s) = (1 |> divide) + 1
o = lifecycle_scope([],w)
o.primary_failure)g",
      "{peer: none(\"lifecycle-no-peer\"), phase: work, reason: \"pipeline stage 1 failed in Value "
      "mode at divide [<command>:2]: stage received int; exact division by zero\", context: {}}\n");
  root_probe("refuse tail even when the error bypasses stage decoration",
             "w(s) = 1 |> sheet\no = lifecycle_scope([],w)\no.primary_failure");
  root_probe("refuse tail", R"g(divide(x) = x / 0
w(s) = 1 |> divide
o = lifecycle_scope([],w)
o.primary_failure)g");
  root_probe("refuse nested tail", R"g(divide(x) = x / 0
w(s) = { a = 1
 a |> divide }
o = lifecycle_scope([], (t) -> w(t))
o.primary_failure)g");
  root_probe("refuse render", R"g(lifecycle_scope([], (s) -> s))g");
  root_probe("refuse list", R"g(lifecycle_scope([], (s) -> [s]))g");
  root_probe("refuse map", R"g(lifecycle_scope([], (s) -> {v:s}))g");
  root_probe("malformed enter",
             R"g(o = lifecycle_scope([{name:quote(a),enter:(s)->42,exit:(s,r)->some(nil)}],(s)->1)
f = o.primary_failure
f.context)g",
             "{cause: not_outcome}\n");
  root_probe(
      "malformed exit",
      R"g(o = lifecycle_scope([{name:quote(a),enter:(s)->some(1),exit:(s,r)->err("x",7)}],(s)->1)
f = o.primary_failure
f.context)g",
      "{cause: context_not_map}\n");
  root_probe("scope directly as a stage", "o = ((s) -> 7) |> lifecycle_scope([])\no.result",
             "some(7)\n");
  root_probe("expired identity",
             "o = lifecycle_scope([], (s) -> s)\nh = unwrap_or(0,o.result)\nh == h", "true\n");
  root_probe(
      "refuse enter",
      R"g(lifecycle_scope([{name:quote(a),enter:(s)->split("a",","),exit:(s,r)->some(nil)}],(s)->1))g");
  root_probe(
      "refuse exit",
      R"g(lifecycle_scope([{name:quote(a),enter:(s)->some(1),exit:(s,r)->split("a",",")}],(s)->1))g");
  root_probe("refuse callback", R"g(lifecycle_scope([], (s) -> split("a",",")))g");
  root_probe("refuse partial", R"g(lifecycle_scope([], (s) -> { print(1)
 split("a",",") }))g");
  root_probe("refuse nested",
             R"g(lifecycle_scope([], (s) -> lifecycle_scope([], (t) -> split("a",","))))g");
}
REGISTER_TEST_CASE(root_boundaries, "Lifecycle root validation and callback boundaries");

// Evaluate isolated patterns and report context mismatches via Catch2. Missing context
// is absent in an err, while explicit Genia nil is a non-map context.
void missing_error_context() {
  for (const auto& [pat, arg] : std::vector<std::pair<std::string, std::string>>{
           {"none", R"(none("x"))"}, {"some", "some(1)"}, {"err", R"(err("x"))"}}) {
    auto source = "mk(o) = (" + pat + "(r, c)) -> err(\"e\", c)\nmk(" + arg + ")";
    root_probe(pat.c_str(), source.c_str(), "err(\"e\")\n");
    root_probe(pat.c_str(), (source + " == err(\"e\")").c_str(), "true\n");
  }
  root_probe("explicit nil", "err(\"e\", nil)", "err(\"e\", none(\"nil\"))\n");
  root_probe("map", "err(\"e\", {})", "err(\"e\", {})\n");
  auto error = native_functions::call("err", {Value::make_string("e"), Value::make_nil()});
  REQUIRE(error);
  CHECK(classify(*error) == Outcome::Error);
  CHECK_FALSE(error->outcome_context);
  CHECK(classify(Value::make_outcome_err(Value::make_string("e"),
                                         Value::make_outcome_none(Value::make_string("nil")))) ==
        Outcome::ContextNotMap);
}
REGISTER_TEST_CASE(missing_error_context, "Lifecycle missing error context");

// A runtime group's first matching record is its native implementation.
// Plain assignment instead replaces the entire binding at the entry scope.
void lifecycle_declarations() {
  const char* scope_error =
      "Error: lifecycle_scope expected a list of lifecycle definitions, received int\n";
  root_probe("same arity", "lifecycle_scope(a,b) = 9\nlifecycle_scope(1,2)", "", scope_error);
  root_probe("context", "lifecycle_context(a,b) = 9\nlifecycle_context(1,2)", "",
             "Error: lifecycle_context expected a lifecycle scope handle, received int\n");
  root_probe("built-in still present", "lifecycle_scope(a) = 9\nlifecycle_scope(1,2)", "",
             scope_error);
  root_probe("overload", "lifecycle_scope(a) = 9\nlifecycle_scope(1)", "9\n");
  root_probe("alias", "f = lifecycle_scope\nlifecycle_scope(a) = 9\nf(1)", "9\n");
  root_probe("both", "lifecycle_scope(a,b) = 9\nlifecycle_scope(a) = 8\nlifecycle_scope(1)", "8\n");
  root_probe("duplicate",
             "lifecycle_scope(a,b) = 9\nlifecycle_scope(a,b) = 8\nlifecycle_scope(1,2)", "",
             "Error: Duplicate function definition: lifecycle_scope/2\n");
  root_probe("work", "lifecycle_scope(a,b) = 9\no = lifecycle_scope([], (s)->7)\no.result",
             "some(7)\n");
  root_probe("scalar assignment", "lifecycle_scope = 5\nlifecycle_scope", "5\n");
  root_probe("lambda assignment", "lifecycle_scope = (a,b) -> 9\nlifecycle_scope(1,2)", "9\n");
  root_probe("assignment after definition",
             "lifecycle_scope(a,b) = 9\nlifecycle_scope = 5\nlifecycle_scope", "5\n");
  root_probe("child overload", "lifecycle_child(x) = 9\nlifecycle_child(1)", "9\n");
  root_probe("child native", "lifecycle_child(a,b,c) = 9\nlifecycle_child(1,2,3)", "",
             "Error: lifecycle_child expected a lifecycle scope handle, received int\n");
  root_probe("repeat native", "lifecycle_repeat(a,b,c) = 9\nlifecycle_repeat(1,2,3)", "",
             "Error: lifecycle_repeat expected a Seq-compatible value (list or Flow); received "
             "int.\n");
  root_probe("repeat empty", "lifecycle_repeat([], [], (s) -> 1)", "[]\n");
  root_probe("config native", "lifecycle_config(a) = 9\nlifecycle_config(1)");
}
REGISTER_TEST_CASE(lifecycle_declarations, "Lifecycle host groups retain native arities");

// A pull failure crosses the real pipeline catch before callback capture.
// Only recognized language errors acquire pipeline diagnostics.
void pipeline_faults() {
  auto original = std::make_exception_ptr(value::FlowError{"sheet failure", true});
  auto preserved = evaluator::language_error(original);
  CHECK(preserved.preserve_pipeline);
  CHECK(preserved.message == "sheet failure");
  runtime_io::RunGuard guard(nullptr, "<command>", std::nullopt);
  auto parsed = parser::parse_program("items |> collect");
  REQUIRE(parsed);
  auto ir = lowering::lower_program(*parsed);
  REQUIRE(ir);
  auto env = evaluator::new_session_environment();
  auto invoke = [&] { return evaluator::eval_in_environment(*ir, env); };
  env->define("items", flow::make_flow([] {
                return []() -> std::optional<Value> { throw value::UnsupportedError{}; };
              }));
  CHECK_THROWS_AS(invoke(), value::UnsupportedError);
  env->define("items", flow::make_flow([] {
                return []() -> std::optional<Value> { throw std::logic_error("internal"); };
              }));
  CHECK_THROWS_AS(evaluator::capture_callback(invoke), std::logic_error);
}
REGISTER_TEST_CASE(pipeline_faults, "Lifecycle pipeline preserves refusal and internal exceptions");

// Partial entry still unwinds. Stack unwinding from active work expires
// escaped aliases even when the normal terminal transition was bypassed.
void exceptional_expiry() {
  Scope partial;
  auto alias = partial.handle();
  partial.transition(Lifetime::Entering);
  partial.transition(Lifetime::Exiting);
  CHECK(live(alias));
  partial.transition(Lifetime::Failed);
  CHECK_FALSE(live(alias));
  try {
    Scope active;
    active.transition(Lifetime::Entering);
    active.transition(Lifetime::Active);
    alias = active.handle();
    REQUIRE(live(alias));
    throw std::logic_error("internal");
  } catch (const std::logic_error&) {
    CHECK_FALSE(live(alias));
  }
}
REGISTER_TEST_CASE(exceptional_expiry, "Lifecycle partial entry and exceptional active expiry");
}  // namespace

namespace {
// The fixture barrier keeps the handle live and makes worker observations deterministic.
void worker_refusal() {
  const std::string peer =
      "p = {name: quote(a), enter: (s) -> some(1), exit: (s,r) -> some(nil)}\n";
  for (bool process : {false, true}) {
    const std::string start = process ? "q = spawn((m) -> " : "c = cell(0)\ncell_send(c, (n) -> ";
    const std::string end = process ? ")\nsend(q,1)\n" : ")\n";
    const std::string status = process ? "process_alive?(q)" : "cell_status(c)";
    const auto job = start + "cons(1,2)" + end;
    CAPTURE(process);
    CHECK_FALSE(engine::try_run("print(1)\n" + job + "_r25_await_idle()\n" + status, true));
    CHECK_FALSE(engine::try_run(peer + "o = lifecycle_scope([p], (s) -> { " + start +
                                    "lifecycle_context(s,quote(a))" + end + "_r25_await_idle()\n" +
                                    status + " })\no.result",
                                true));

    CHECK_FALSE(engine::try_run(job + "_r25_await_idle()\n1 / 0", true));
    const std::string repl = "1\nlifecycle_scope([], (s) -> { ";
    auto control = engine::try_repl(repl + start + "1" + end + "7 })\n");
    REQUIRE(control);
    CHECK(control->stdout_text.find("result") != std::string::npos);
    // A separate entry drains work admitted by the preceding submission.
    const bool previous = value::g_r25_fixture_enabled;
    value::g_r25_fixture_enabled = true;
    auto session = engine::try_repl(repl + job + "7 })\n_r25_await_idle()\n");
    value::g_r25_fixture_enabled = previous;
    CHECK_FALSE(session);
    auto ok = engine::try_run(start + "1 / 0" + end + "_r25_await_idle()\n" + status, true);
    REQUIRE(ok);
    CHECK(ok->stdout_text == (process ? "false\n" : "\"failed\"\n"));
  }
  const std::string nested = ")\nc=cell(0)\ncell_send(c,(n)->send(q,1))\n_r25_await_idle()\n7";
  auto normal = engine::try_run("q=spawn((m)->1" + nested, true);
  REQUIRE(normal);
  CHECK(normal->stdout_text == "7\n");
  CHECK_FALSE(engine::try_run("q=spawn((m)->cons(1,2)" + nested, true));
  auto rest =
      engine::try_run("lifecycle_scope(..xs) = 9\nlifecycle_scope(a) = 8\nlifecycle_scope(1)");
  if (rest) CHECK(rest->stdout_text == "8\n");
}
REGISTER_TEST_CASE(worker_refusal, "Lifecycle worker refusal discards the entire run");
}  // namespace

namespace {
// An unknown worker exception must cross the thread boundary intact.
void worker_fault() {
  // Keep this evaluation isolated through the last staged dispatch.
  value::WorkerRun run(evaluator::worker_language_raise);
  auto cell = value::Cell::create(Value{});
  cell->send([](const Value&) -> std::optional<Value> { throw std::logic_error("fault"); });
  cell->await_idle();
  CHECK_THROWS_AS(run.supported(), std::logic_error);
}
REGISTER_TEST_CASE(worker_fault, "Lifecycle worker internal faults remain internal");
}  // namespace

namespace {
// Send through a preexisting process from independent entries. A refusal
// belongs only to the sender, even while another evaluation is active.
void worker_isolation() {
  auto process = value::Process::create(
      [](const Value&) -> std::optional<Value> { throw value::UnsupportedError{}; });
  // This run stays live while the other submitting thread finishes.
  value::WorkerRun outer(evaluator::worker_language_raise);
  bool supported = true;
  std::thread sender([&] {
    // Account for this message independently of the process creation site.
    value::WorkerRun inner(evaluator::worker_language_raise);
    process->send(Value{});
    process->await_idle();
    supported = inner.supported();
  });
  sender.join();
  CHECK_FALSE(supported);
  CHECK(outer.supported());
}
REGISTER_TEST_CASE(worker_isolation, "Lifecycle worker refusal is isolated by sender");
}  // namespace

namespace {
// Fixture barriers make the target failure and subsequent dispatch deterministic.
void worker_dispatch() {
  const std::string failed = "a=spawn((m)->1/0)\nsend(a,1)\n_r25_await_idle()\n";
  for (bool process : {false, true}) {
    CAPTURE(process);
    const std::string start = process ? "b=spawn((n)->" : "c=cell(0)\ncell_send(c,(n)->";
    const std::string finish = process ? ")\nsend(b,1)\n_r25_await_idle()\nprocess_alive?(b)"
                                       : ")\n_r25_await_idle()\ncell_status(c)";
    CHECK_FALSE(engine::try_run(failed + start + "{ send(a,1)\n 5 }" + finish, true, std::nullopt,
                                "<command>"));
    auto result =
        engine::try_run("f(x)=x/0\n" + start + "n |> f" + finish, true, std::nullopt, "<command>");
    CHECK(result);
    if (!result) continue;
    CHECK(result->stdout_text == (process ? "false\n" : "\"failed\"\n"));
  }
}
REGISTER_TEST_CASE(worker_dispatch, "Lifecycle worker dispatch refusal and pipeline raises");

// A failed dispatch cannot publish a replacement, and host faults remain faults.
void dispatch_fault() {
  // Inspect the ticket only after the worker has retired its staged action.
  value::WorkerRun run(evaluator::worker_language_raise);
  auto cell = value::Cell::create(Value::make_string("old"));
  cell->send([](const Value&) {
    value::stage_cell_send([] { throw std::logic_error("dispatch"); });
    return Value::make_string("new");
  });
  cell->await_idle();
  CHECK_THROWS_AS(run.supported(), std::logic_error);
  CHECK(cell->backing_state()->get().text == "old");
}
REGISTER_TEST_CASE(dispatch_fault, "Lifecycle worker dispatch fault precedes publication");
}  // namespace
