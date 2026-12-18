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

// Require exact execution output for grouping, chained calls and function metadata.
void check_line_result(const std::string& source, const std::string& expected) {
  CAPTURE(source);
  auto result = genia::engine::try_run(source);
  REQUIRE(result);
  CHECK(result->stdout_text == expected + "\n");
  CHECK(result->stderr_text.empty());
  CHECK(result->exit_code == 0);
}

// A closing-line call on a string requires a projector, which this host refuses.
void reject_string_projectors() {
  for (std::string literal : {"\"a\nb\"", "\"\"\"a\nb\"\"\""}) {
    CAPTURE(literal);
    CHECK_FALSE(genia::engine::try_run(literal + "(1)"));
    CHECK_FALSE(genia::engine::try_run(literal + " (1)"));
    CHECK_FALSE(genia::engine::try_run("x = " + literal + "(1)\nx"));
    CHECK_FALSE(genia::engine::try_run("h() = {\n  " + literal + "(1)\n}\nh()"));
  }
  CHECK_FALSE(genia::engine::try_run("\"a\r\nb\"(1)"));
  CHECK_FALSE(genia::engine::try_run("\"a\\nb\"(1)"));
  CHECK_FALSE(genia::engine::try_run("(\"a\nb\")(1)"));
  CHECK_FALSE(genia::engine::try_run("[1, 2\n](0)"));
}
REGISTER_TEST_CASE(reject_string_projectors, "N4 closing-line string calls stay unsupported");

// A newline after the delimiter starts a statement. A closing parenthesis
// governs chaining even when its final argument spans multiple lines.
void check_string_boundaries() {
  for (std::string literal : {"\"a\nb\"", "\"\"\"a\nb\"\"\""}) {
    check_line_result(literal + "\n(1)", "1");
    check_line_result(literal + " # comment\n(1)", "1");
    const auto call = "((x) -> (y) -> y + 1)(" + literal + ")";
    check_line_result(call + "(1)", "2");
    check_line_result(call + "\n(1)", "1");
    check_line_result("h() = " + literal + "\n(1)\nh()", "\"a\\nb\"");
    check_line_result("h() = " + literal + "(1)\nh()", "1");
  }
  check_line_result("\"a\"\n(1)", "1");
  check_line_result("\"a\\nb\"\n(1)", "1");
  check_line_result("\"a\r\nb\"\r\n(1)", "1");
  check_line_result("(\"a\nb\")\n(1)", "1");
}
REGISTER_TEST_CASE(check_string_boundaries, "N4 string boundaries preserve grouping and chaining");
}  // namespace
