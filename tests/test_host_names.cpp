// Entry declarations must preserve runtime binding kind and arity precedence.
#include "../src/engine.hpp"
#include "../third_party/catch2/catch.hpp"

namespace {
// Compare both streams so a definition cannot silently run a replacement.
void expect_program(const std::string& source, const std::string& output,
                    const std::string& error = "") {
  CAPTURE(source);
  auto run = genia::engine::try_run(source);
  CHECK(run.has_value());
  if (!run) return;
  CHECK(run->stdout_text == output);
  CHECK(run->stderr_text == error);
  CHECK(run->exit_code == (error.empty() ? 0 : 1));
}

// Ordinary host callables are values and reject function declarations.
void value_names() {
  for (std::string name :
       {"print", "display", "utf8_encode", "argv", "Format", "null?", "stdin", "pi"}) {
    expect_program(
        name + "(a) = 987\n" + name + "(1)", "",
        "Error: Cannot define function " + name + "/1: name already bound to non-function value\n");
  }
  expect_program(
      "print(1)\nprint(a) -> 987\nprint(2)", "1\n",
      "Error: Cannot define function print/1: name already bound to non-function value\n");
  auto repl = genia::engine::try_repl("print(a) = 987\n1\n");
  REQUIRE(repl);
  CHECK(repl->stderr_text ==
        "Error: Cannot define function print/1: name already bound to non-function value\n");
  CHECK(repl->stdout_text == "1\n");
}
REGISTER_TEST_CASE(value_names, "Host names reject definitions over plain values");

// Host records precede user clauses. Other fixed arities extend the group.
void group_names() {
  expect_program("exact(a) -> 987\nexact(1)", "1\n");
  expect_program("exact(1)\nexact(a,b) = 9\n[exact(1),exact(1,2)]", "[1, 9]\n");
  expect_program("exact(a) = 9\nexact(a,b) = 8\n[exact(1),exact(1,2)]", "[1, 8]\n");
  expect_program("exact(a) = 9\nexact(b) = 8\nexact(1)", "",
                 "Error: Duplicate function definition: exact/1\n");
  expect_program("map2(a,b,c) = 9\nmap2(1,1,1)", "", "Error: map2 expected a function\n");
  expect_program("config_standard(a,b) = 9\nconfig_standard(1,1)", "",
                 "Error: config_standard expected an overrides map, received int\n");
  expect_program("config_standard(a,b,c) = 9\nconfig_standard(1,1,1)", "",
                 "Error: config_standard expected an overrides map, received int\n");
  expect_program("exact(a,b) = 9\n1 |> exact(1)", "9\n");
  expect_program("exact(a) = 9\n1 |> exact", "1\n");
  expect_program("model(x) = 9\nmodel(1)", "9\n");
  CHECK_FALSE(genia::engine::try_run("model(a,b,c,d) = 987\nmodel(1,1,1,1)"));
  CHECK_FALSE(genia::engine::try_run("exact(none(x)) = 987\nexact(1)"));
}
REGISTER_TEST_CASE(group_names, "Host names preserve native arities");

// Template binding, assignment, lexical shadowing and delayed prelude loads
// are independent of ordinary runtime-group declaration.
void shadowing() {
  expect_program("pattern exact(a) = some(a)\nexact(1)", "some(1)\n");
  // The reference extends map2 through print. Alias extension is unsupported here.
  CHECK_FALSE(genia::engine::try_run("print = map2\nprint(a) = 9\nprint(1)"));
  expect_program("apply_raw = (a,b)->9\napply_raw(1,2)", "9\n");
  expect_program("represent = (a,b)->9\nrepresent(\"secret\",1)", "9\n");
  expect_program("print = 5\nprint", "5\n");
  expect_program("exact = (a) -> 9\nexact(1)", "9\n");
  expect_program("f(print) = print(1)\nf((x)->9)", "9\n");
  expect_program("f() = { exact = (a) -> 9\n exact(1) }\nf()", "9\n");
  // The autoloaded list unit calls the runtime apply_raw binding.
  expect_program("apply_raw = (a,b)->9\nmap((x)->x+1,[1,2])", "[9, 9]\n");
  expect_program(
      "map((x)->x+1,[1,2])\napply_raw(a,b)=9\n1", "",
      "Error: Cannot define function apply_raw/2: name already bound to non-function value\n");
  expect_program("length([1])\nlength(a)=9\nlength(1)", "",
                 "Error: Duplicate function definition: length/1\n");
  expect_program("sum([1,2])\nlength([1,2])", "2\n");
  for (std::string name : {"length", "upper", "parse_int"})
    expect_program(name + "(a) = 9\n" + name + "(1)", "9\n");
  expect_program("map_put(a,b,c) = 9\nmap_put(1,2,3)", "9\n");
  expect_program("map_get(a,b) = 9\nmap_get(1,2)", "9\n");
}
REGISTER_TEST_CASE(shadowing, "Host names preserve assignment and prelude shadowing");
}  // namespace

namespace {
// Ordinary calls must propagate the first absence before native validation.
void plain_absence() {
  expect_program(R"([config_args(none("x")),config_get(1,none("x")),config_get_or(none("x"),1,1)])",
                 "[none(\"x\"), none(\"x\"), none(\"x\")]\n");
  expect_program(R"([refinement_match((x)->true,none("x"))])", "[some(none(\"x\"))]\n");
}
REGISTER_TEST_CASE(plain_absence, "Host names propagate absence before plain calls");
}  // namespace

namespace {
// Internal hooks remain definable. Public underscore names use host declarations.
void installed_bindings() {
  expect_program(
      "_sum(a)=987\n_sum(1)", "",
      "Error: Cannot define function _sum/1: name already bound to non-function value\n");
  expect_program("_diagnostic_error(a)=987\n_diagnostic_error(1)", "987\n");
  for (std::string name : {"_as_seq", "_collect", "_each", "_ensure_seq_compatible", "_evolve",
                           "_run", "_scan", "_seq_reduce", "_seq_transform"})
    expect_program(name + "(a)=987\n" + name + "(1)", "987\n");
  expect_program("shape(a,b)=\"Doc.\" 9\nshape(1,2)", "9\n");
  expect_program("refinement_match(a)=1\n[refinement_match((x)->true,none(\"x\"))]",
                 "[some(none(\"x\"))]\n");
  CHECK_FALSE(genia::engine::try_run("assert_eq(a)=1\n[assert_eq(none(\"x\"),none(\"x\"))]"));
}
REGISTER_TEST_CASE(installed_bindings,
                   "Host names preserve installed visibility and none admission");
}  // namespace

namespace {
// Both revisions propagate absence with these nonconflicting declarations.
void datastore_overloads() {
  expect_program("datastore_peer(a)=1\n[datastore_peer(none(\"x\"),1,1,1)]", "[none(\"x\")]\n");
  expect_program("datastore_capabilities(a,b)=1\n[datastore_capabilities(none(\"x\"))]",
                 "[none(\"x\")]\n");
  CHECK_FALSE(genia::engine::try_run("datastore_peer(a,b,c,d)=987\ndatastore_peer(1,2,3,4)"));
}
REGISTER_TEST_CASE(datastore_overloads, "Host names preserve nonconflicting datastore overloads");
}  // namespace
