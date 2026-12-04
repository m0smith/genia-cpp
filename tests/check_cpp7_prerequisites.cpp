// Exercise the bounded R31 prerequisites through the normal C++ host entry points.
#include <iostream>
#include <string>
#include <string_view>

#include "../src/engine.hpp"

namespace {
// Compare the command-mode host result with the Python reference observation.
bool expect(std::string_view name, const std::string& source, std::string_view output,
            std::string_view error = "") {
  const auto actual = genia::engine::try_run(source, false, std::nullopt, "<command>");
  if (actual && actual->exit_code == (error.empty() ? 0 : 1) && actual->stdout_text == output &&
      actual->stderr_text == error) {
    std::cout << "PASS " << name << '\n';
    return true;
  }
  std::cerr << "FAIL " << name << '\n';
  if (actual) {
    std::cerr << "exit=" << actual->exit_code << " stdout=" << actual->stdout_text
              << " stderr=" << actual->stderr_text << '\n';
  } else {
    std::cerr << "unsupported\n";
  }
  return false;
}

// Exercise complete pipelines inside an argument, ending at the call delimiter.
bool pipeline_argument() {
  bool ok =
      expect("binary precedence, left-associative pipeline, and the second argument",
             "f(x, y) = [x, y]\ng(x) = x * 2\nh(x) = x + 1\nf(1 + 2 |> g |> h, 10)", "[7, 10]\n");
  ok &= expect("postfix lambda call with a nested pipeline", "((x) -> x)(3 |> ((y) -> y + 1))",
               "4\n");
  return ok;
}
// Match AND's eager right operand except when the left is absence, and
// observe that a successful conjunction returns one of its original operands.
bool conjunction() {
  bool ok = expect("falsy left still runs the right effect and retains the left value",
                   "r = ref([])\nmark(x) = ref_update(r, (xs) -> [..xs, x])\n"
                   "a = false && mark(1)\nb = 2 && 7\nc = 0 && 7\n[a, b, c, ref_get(r)]",
                   "[false, 7, 0, [1]]\n");
  ok &=
      expect("absence of either operand and equality above conjunction",
             R"([false && none("right"), none("left") && unknown, err("x") && 7, 1 < 2 && 4 == 4])",
             "[none(\"right\"), none(\"left\"), 7, true]\n");
  ok &= expect("reference-container and numeric truth values",
               R"([[] && 42, "" && 42, {} && 42, 0.0 && 42, float64(0.0) && 42])",
               "[[], \"\", 42, 42, float64(0.0)]\n");
  ok &= expect("right error even with false on the left", "false && missing_name", "",
               "Error: Undefined name: missing_name\n");
  ok &= expect("conjunction binds more tightly than a pipeline",
               "check(x) = [x]\nfalse && true |> check", "[false]\n");
  return ok;
}
// Pin the exact division misuse boundary near positive exact, closed Float64
// and mixed-domain controls. A named pipeline stage retains its error context.
bool exact_zero() {
  constexpr std::string_view zero_error = "Error: exact division by zero\n";
  bool ok = expect("Integer divisor zero", "1 / 0", "", zero_error);
  ok &= expect("Decimal divisor zero", "1 / -0.0", "", zero_error);
  ok &= expect("Rational numerator with zero divisor", "rational(1, 2) / 0", "", zero_error);
  ok &= expect("exact zero error in a named pipeline stage", "f(x) = x / 0\n1 |> f", "",
               "Error: pipeline stage 1 failed in Value mode at f [<command>:2]: "
               "stage received int; exact division by zero\n");
  ok &= expect("nonzero Exact division still yields exact values", "[1 / 2, 1.0 / 2]",
               "[1/2, 0.5]\n");
  ok &= expect("Float64 zero keeps its own diagnostic", "float64(1.0) / float64(0.0)", "",
               "Error: float64 division by zero\n");
  ok &= expect("mixed Exact and Float64 stays a type error Outcome", "1 / float64(0.0)",
               "none(\"type-error\", {source: \"/\", left: \"int\", right: \"float\"})\n");
  // Retain the zero-remainder assertion from the superseded Catch2 group.
  // CPP-7 changes only the exact division diagnostic.
  const bool remainder_stays_unsupported = !genia::engine::try_run("1 % 0").has_value();
  if (!remainder_stays_unsupported) std::cerr << "FAIL exact remainder boundary changed\n";
  ok &= remainder_stays_unsupported;
  return ok;
}
}  // namespace

// Run one prerequisite group so each RED has a separate CTest observation.
int main(int argc, char** argv) {
  if (argc != 2) return 2;
  const std::string_view group = argv[1];
  if (group == "pipeline") return pipeline_argument() ? 0 : 1;
  if (group == "and") return conjunction() ? 0 : 1;
  if (group == "zero") return exact_zero() ? 0 : 1;
  return 2;
}
