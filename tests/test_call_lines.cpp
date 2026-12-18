// Check the reference's line boundary for named calls in statements and expressions.
#include "../src/engine.hpp"
#include "../third_party/catch2/catch.hpp"

namespace {
// Run each fragment with a function whose result distinguishes calls from grouping.
void check_named_call_lines() {
  const std::string definition = "f(a) = a + 1\n";
  for (const auto& [source, expected] :
       std::vector<std::pair<std::string, std::string>>{{"f\n(1)", "1\n"},
                                                        {"h() = {\nf\n(1)\n}\nh()", "1\n"},
                                                        {"f # comment\n(1)", "1\n"},
                                                        {"f(1) # comment\n(3)", "3\n"},
                                                        {"x = f\n(1)", "1\n"},
                                                        {"1 |> f\n(3)", "3\n"},
                                                        {"1 |>\nf\n(3)", "3\n"},
                                                        {"1 |>\nf", "2\n"},
                                                        {"f(\n1)", "2\n"},
                                                        {"none\n(1)", "1\n"}}) {
    CAPTURE(source);
    auto result = genia::engine::try_run(definition + source);
    REQUIRE(result);
    CHECK(result->stdout_text == expected);
    CHECK(result->stderr_text.empty());
    CHECK(result->exit_code == 0);
  }
}
REGISTER_TEST_CASE(check_named_call_lines, "N2 named calls respect statement boundaries");

// The reference rejects these fragments. Refuse them without guessing diagnostics.
void reject_split_calls() {
  for (auto source : {"[f\n(1)]", "f(f\n(1))", "[1 |> f\n(3)]", "[quote\n(1)]", "[some\n(1)]",
                      "[none\n(1)]", "f\n(x) = x\nf(1)"}) {
    CAPTURE(source);
    CHECK_FALSE(genia::engine::try_run(std::string("f(a) = a + 1\n") + source));
  }
}
REGISTER_TEST_CASE(reject_split_calls, "N2 split calls in expressions stay unsupported");
}  // namespace
