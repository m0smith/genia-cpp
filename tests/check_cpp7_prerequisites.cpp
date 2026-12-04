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
}  // namespace

// Run one prerequisite group so each RED has a separate CTest observation.
int main(int argc, char** argv) {
  if (argc != 2) return 2;
  const std::string_view group = argv[1];
  if (group == "pipeline") return pipeline_argument() ? 0 : 1;
  if (group == "and") return conjunction() ? 0 : 1;
  return 2;
}
