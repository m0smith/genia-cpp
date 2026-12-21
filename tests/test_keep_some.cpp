// Check R32 D3 diagnostics and routing against the command-mode reference.
#include "../src/engine.hpp"
#include "../third_party/catch2/catch.hpp"

namespace {
// Retain the command source name for exact pipeline diagnostics.
auto run_flow(const std::string& source) {
  return genia::engine::try_run(source, false, "", "<command>");
}

// Require a successful evaluation before comparing the captured output.
std::string stdout_of(const std::string& source) {
  auto result = run_flow(source);
  REQUIRE(result);
  REQUIRE(result->exit_code == 0);
  REQUIRE(result->stderr_text.empty());
  return result->stdout_text;
}

// Exercise eager validation and demand-driven item and stage failures.
void check_keep_some() {
  const std::string prefix = R"(f(x) = "b" -> err("boom", {n: 1}) | x -> some(x)
lines(["a", "b", "c"]) |> )";
  {  // err item
    auto result = run_flow(prefix + "map(f) |> keep_some |> collect");
    REQUIRE(result);
    CHECK(result->stderr_text ==
          "Error: pipeline stage 3 failed in Explicit bridge mode at collect [<command>:2]: "
          "stage received flow; keep_some expected items to be some(...) or none(...), received "
          "err\n");
  }
  {  // err from stage
    auto result = run_flow(prefix + "keep_some(f) |> collect");
    REQUIRE(result);
    CHECK(result->stderr_text ==
          "Error: pipeline stage 2 failed in Explicit bridge mode at collect [<command>:2]: "
          "stage received flow; keep_some expected stage(item) to return some(...) or none(...), "
          "received err\n");
  }
  {  // unpulled error
    CHECK(stdout_of(prefix + "keep_some(f) |> take(1) |> collect") == "[\"a\"]\n");
  }
  {  // invalid stage
    auto result = run_flow("keep_some(7, lines([]))");
    REQUIRE(result);
    CHECK(result->stderr_text == "Error: keep_some expected a function, received int\n");
    result = run_flow("lines([\"a\"]) |> keep_some(7) |> collect");
    REQUIRE(result);
    CHECK(result->stderr_text ==
          "Error: pipeline stage 1 failed in Flow mode at keep_some(7) [<command>:1]: "
          "stage received flow; keep_some expected a function, received int\n");
  }
}

REGISTER_TEST_CASE(check_keep_some, "Flow keep_some raises lazily at the consuming stage");

// A none returned by the stage routes the original err to the handler.
void check_dead_handler() {
  CHECK(stdout_of(R"(f(x) = "b" -> err("boom", {n: 1}) | x -> some(x)
g(o) = some(v) -> some(v) | err(r, c) -> none("read-failed")
d = ref([])
r = lines(["a", "b", "c"]) |> map(f) |> keep_some_else(g, (x) -> ref_update(d, (l) -> [..l, x])) |> collect
[r, ref_get(d)])") == "[[\"a\", \"c\"], [err(\"boom\", {n: 1})]]\n");
}
REGISTER_TEST_CASE(check_dead_handler,
                   "Flow keep_some_else gives the dead handler the original item");
}  // namespace
