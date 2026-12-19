// Exercise internal callback boundaries without enabling public lifecycle names.
#include "../src/engine.hpp"
#include "../src/lifecycle.hpp"
#include "../third_party/catch2/catch.hpp"

namespace {
using namespace genia;
using value::Value;

// Invoke real Genia closures and compare recorded reasons with uncaught CLI text.
void callback_results() {
  for (std::string body :
       {"1 / 0", "absent_xyz", "float64(1) % float64(0)", "(1 |> divide) + 1", "err(\"x\", 7)"}) {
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

// Malformed peer outcomes stay distinct from valid application failures.
void peer_outcomes() {
  auto x = Value::make_string("x");
  CHECK(classify(Value::make_outcome_some(x)) == Outcome::Success);
  CHECK(classify(Value::make_outcome_err(x, empty_context())) == Outcome::Error);
  CHECK(classify(Value::make_outcome_err(x, std::nullopt)) == Outcome::Error);
  CHECK(classify(Value::make_outcome_err(x, x)) == Outcome::Malformed);
  CHECK(classify(Value::make_outcome_none(x)) == Outcome::Malformed);
  CHECK(classify(x) == Outcome::Malformed);
  for (auto source : {"lifecycle_scope([], (s) -> 1)", "lifecycle_child(1, [], (s) -> 1)",
                      "lifecycle_context(1, quote(x))", "lifecycle_repeat([], [], (s) -> 1)",
                      "lifecycle_config(1)"})
    CHECK_FALSE(engine::try_run(source));
}
REGISTER_TEST_CASE(peer_outcomes, "Lifecycle classification and public refusal");
}  // namespace
