// Exercise the portable Symbol subset through the shared adapter boundary.
#include <iostream>

#include "../src/adapter.hpp"

namespace {
using genia::protocol::json;

// Run the requested adapter operation with an evaluated source fixture.
json request(const std::string& operation, const std::string& source) {
  const json input = {{"source", source}, {"argv", nullptr}, {"stdin", nullptr}};
  const json envelope = {{"protocol_version", "1"},
                         {"case_id", "symbols"},
                         {"operation", operation},
                         {"input", input}};
  return genia::adapter::handle_request(envelope.dump()).value_or(json::object());
}

// Compare the complete result and report the actual response on mismatch.
bool expect(const std::string& name, const std::string& operation, const std::string& source,
            const json& expected) {
  const auto response = request(operation, source);
  if (response.value("status", "") == "ok" && response.at("result") == expected) return true;
  std::cerr << "FAILED: " << name << " (" << response.value("status", "missing");
  if (response.value("status", "") == "ok") std::cerr << ", " << response.at("result");
  std::cerr << ")\n";
  return false;
}

// Check successful evaluation including the absence of stderr.
bool expect_eval(const std::string& name, const std::string& source, const std::string& output) {
  return expect(name, "eval", source, {{"stdout", output}, {"stderr", ""}, {"exit_code", 0}});
}
}  // namespace

// Run independent Symbol fixtures without requiring any Sheet bindings.
int main() {
  bool ok = true;
  const json quoted_var = {{"kind", "Var"}, {"name", "x"}};
  const json quote = {{"node", "IrQuote"}, {"expr", quoted_var}};
  const json statement = {{"node", "IrExprStmt"}, {"expr", quote}};
  ok &= expect("portable quote lowering", "lower", "quote(x)", {{"ir", json::array({statement})}});
  ok &= expect_eval("quote skips lookup and renders bare", "x = 7\nquote(x)", "x\n");
  ok &= expect_eval("quasiquote skips lookup", "quasiquote(unbound)", "unbound\n");
  ok &= expect_eval("Symbol equality and kind distinction",
                    "[quote(x) == quote(x), quote(x) == quote(X), quote(x) == \"x\", "
                    "\"x\" == quote(x), quote(x) != quote(y)]",
                    "[true, false, false, false, true]\n");
  ok &= expect_eval("independent key buckets and immutable replacement",
                    "m = map_put(map_put(map_new(), quote(x), 1), \"x\", 2)\n"
                    "n = map_put(m, quote(x), 3)\n"
                    "[map_get(m, quote(x)), map_get(n, quote(x)), map_get(n, \"x\"), "
                    "map_count(n), map_items(n), n]",
                    "[1, 3, 2, 2, [[x, 3], [\"x\", 2]], {x: 3, x: 2}]\n");
  ok &= expect_eval("structural collection equality and key removal",
                    "m = map_put(map_new(), quote(x), [quote(y)])\n"
                    "[m == map_put(map_new(), quote(x), [quote(y)]), "
                    "m == map_put(map_new(), \"x\", [quote(y)]), "
                    "map_has?(map_remove(m, quote(x)), quote(x))]",
                    "[true, false, false]\n");
  ok &= expect_eval("display and quote provenance", "[display(quote(ready?)), quote(\"ready?\")]",
                    "[\"ready?\", \"ready?\"]\n");
  ok &= expect_eval("represented payload round trip",
                    "unwrap_or(0, representation_match(\"label\", "
                    "represent(\"label\", quote(x)))) == quote(x)",
                    "true\n");
  ok &= expect_eval("Flow carries symbols",
                    "[\"x\", \"y\"] |> lines |> map((s) -> quote(label)) |> collect",
                    "[label, label]\n");
  ok &= expect("a quoted identifier still requires binding when evaluated as code", "eval",
               "eval(quote(unbound), empty_env())",
               {{"stdout", ""}, {"stderr", "Error: Undefined name: unbound\n"}, {"exit_code", 1}});
  ok &= expect_eval("strict JSON rejects Symbols without turning them into strings",
                    "[json_encode(quote(x)), json_encode(map_put(map_new(), quote(x), 1))]",
                    "[err(unsupported_json_value, {kind: json, operation: encode, "
                    "status: error, reason: unsupported_json_value, value_type: \"symbol\"}), "
                    "err(unsupported_json_value, {kind: json, operation: encode, "
                    "status: error, reason: unsupported_json_value, value_type: \"map-key\"})]\n");
  ok &= expect_eval("print returns scalar Symbol", "print(quote(x)) == quote(x)", "x\ntrue\n");
  ok &= expect_eval("print returns List of Symbols",
                    "print([quote(x), quote(y)]) == [quote(x), quote(y)]", "[x, y]\ntrue\n");
  ok &= expect_eval("map_get finds a Symbol key and reports missing keys",
                    "m = map_put(map_new(), quote(x), 17)\n"
                    "[map_get(m, quote(x)), map_get(map_new(), quote(x)), map_get(m, \"x\")]",
                    "[17, none(\"missing-key\", {key: x}), none(\"missing-key\", {key: \"x\"})]\n");
  ok &= expect_eval("missing-key context preserves Symbol and String types",
                    "check(none(r, c)) = [r == \"missing-key\", map_get(c, \"key\") == quote(x), "
                    "map_get(c, \"key\") == \"x\"]\n"
                    "[check(map_get(map_new(), quote(x))), check(map_get(map_new(), \"x\"))]",
                    "[[true, true, false], [true, false, true]]\n");
  ok &= expect_eval("quote accepts bare special-form identifiers",
                    "[quote(quote), quote(quasiquote), quote(import), quote(delay), quote(some), "
                    "quote(unquote), quasiquote(unquote_splicing)]",
                    "[quote, quasiquote, import, delay, some, unquote, unquote_splicing]\n");
  for (const char* invalid : {"quote()", "quote(x, y)", "unquote(x)"}) {
    if (request("eval", invalid).value("status", "") != "unsupported") {
      std::cerr << "FAILED: invalid quotation accepted: " << invalid << "\n";
      ok = false;
    }
  }
  return ok ? 0 : 1;
}
