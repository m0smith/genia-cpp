// Exercise internal callback boundaries without enabling public lifecycle names.
#include "../src/engine.hpp"
#include "../third_party/catch2/catch.hpp"

namespace {
using namespace genia;
using value::Value;

// Invoke real Genia closures and compare recorded reasons with uncaught CLI text.
void callback_results() {
  for (std::string body :
       {"1 / 0", "absent_xyz", "float64(1) % float64(0)", "1 |> divide", "err(\"x\", 7)"}) {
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
      CHECK(cli->stderr_text == "Error: " + std::get<value::FlowError>(result).message + "\n");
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
}  // namespace
