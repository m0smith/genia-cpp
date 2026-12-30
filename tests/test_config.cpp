// Configuration, protected carrier, Template and call-boundary regressions.
// Catch2 registers named functions and fixture methods so declarations remain
// visible to the C++ documentation checker.
#include <unistd.h>

#include <fstream>
#include <string>

#include "../src/adapter.hpp"
#include "../src/config_host.hpp"
#include "../src/engine.hpp"
#include "../third_party/catch2/catch.hpp"

namespace {
using genia::engine::try_run;

// R10 literal snapshots preserve identity, precedence, empty and missing.
void literal_snapshots() {
  auto result = try_run(
      R"genia(p = config_provider([{kind: quote(values), values: {K: "", X: "x"}}, {kind: quote(values), values: {K: "shadow"}}]) |> unwrap_or(none)
[display(p), debug_repr(p), p == p, config_get(p, "K"), config_get(p, "X"), config_get(p, "Y")])genia");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text ==
        "[\"<config-provider>\", \"<config-provider>\", true, some(\"\"), some(\"x\"), "
        "none(\"config-missing\")]\n");
}
REGISTER_TEST_CASE(literal_snapshots,
                   "R10 literal snapshots preserve identity, precedence, empty and missing");

// R10 config_get, config_provider and config_view raise reference misuse errors.
void config_misuse() {
  // Pair one misuse program with its exact non-sensitive error.
  struct Case {
    const char* source;
    const char* stderr_text;
  };
  const Case cases[] = {
      {"provider = config_provider([]) |> unwrap_or(none)\nconfig_get(provider, "
       "\"SENSITIVE\\u0000KEY\")",
       "Error: config_get expected a non-empty configuration key string without NUL, received "
       "string\n"},
      {"config_provider([{kind: quote(values), values: {SENSITIVE_KEY: 42}}])",
       "Error: config_provider expected valid string keys and string values at source index 0\n"},
      {"provider = config_provider([]) |> unwrap_or(none)\nconfig_view(provider, "
       "\"PREFIX_SENTINEL\\u0000HIDDEN\")",
       "Error: config_view expected a prefix string without NUL, received string\n"},
      {"provider = config_provider([]) |> unwrap_or(none)\nconfig_get_or(provider, \"MISSING\", "
       "42)",
       "Error: pipeline stage expected a callable value, received int\n"},
  };
  for (const auto& c : cases) {
    CAPTURE(c.source);
    auto result = try_run(c.source);
    REQUIRE(result.has_value());
    CHECK(result->stdout_text.empty());
    CHECK(result->stderr_text == c.stderr_text);
    CHECK(result->exit_code == 1);
  }
}
REGISTER_TEST_CASE(config_misuse,
                   "R10 config_get, config_provider and config_view raise reference misuse errors");

// R10 config_get_or calls the fallback only when the key is missing.
void lazy_fallback() {
  auto result = try_run(R"genia(calls = ref(0)
fallback() = {
  ref_update(calls, (n) -> n + 1)
  "fallback"
}
provider = config_provider([{kind: quote(values), values: {FOUND: "value", EMPTY: ""}}]) |> unwrap_or(none)
[
  config_get_or(provider, "FOUND", fallback),
  config_get_or(provider, "EMPTY", fallback),
  config_get_or(provider, "MISSING", fallback),
  ref_get(calls)
])genia");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "[some(\"value\"), some(\"\"), some(\"fallback\"), 1]\n");
}
REGISTER_TEST_CASE(lazy_fallback,
                   "R10 config_get_or calls the fallback only when the key is missing");

// R10 config_view captures provider and exact prefix as an ordinary callable.
void view_capture() {
  auto result = try_run(R"genia(provider = config_provider([{
  kind: quote(values),
  values: {SERVER_PORT: "8080", DB_PORT: "5432", DIRECT: "", Server_PORT: "case"}
}]) |> unwrap_or(none)
server = config_view(provider, "SERVER_")
database = config_view(provider, "DB_")
direct = config_view(provider, "")
mixed = config_view(provider, "Server_")
[server("PORT"), database("PORT"), direct("DIRECT"), mixed("PORT"), server("MISSING"), ["PORT"] |> map(server)])genia");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text ==
        "[some(\"8080\"), some(\"5432\"), some(\"\"), some(\"case\"), none(\"config-missing\"), "
        "[some(\"8080\")]]\n");
}
REGISTER_TEST_CASE(view_capture,
                   "R10 config_view captures provider and exact prefix as an ordinary callable");

// Postfix calls apply to a call result, including config_view lookups.
void postfix_calls() {
  // A named function returning a lambda is not yet callable through its result
  // in this host (even via an intermediate binding), so chain lambdas instead.
  auto result = try_run(
      R"genia(provider = config_provider([{kind: quote(values), values: {SERVER_PORT: "8080"}}]) |> unwrap_or(none)
[((a) -> (b) -> (c) -> a + b + c)(1)(2)(3), config_view(provider, "SERVER_")("PORT")])genia");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "[6, some(\"8080\")]\n");
}
REGISTER_TEST_CASE(postfix_calls,
                   "Postfix calls apply to a call result, including config_view lookups");

// R13 config_args normalizes pairs and rejects collisions atomically.
void argument_normalization() {
  auto result =
      try_run(R"(config_args(["--Db-Host2", "--value", "--empty", "", "--", "ignored"]))");
  REQUIRE(result);
  CHECK(result->stdout_text ==
        "some({kind: values, values: {DB_HOST2: \"--value\", EMPTY: \"\"}})\n");
  for (auto source : {R"(config_args(["--db-port","5432","--Db-Port","8080"]))",
                      R"(config_args(["--bad_name","value"]))", R"(config_args(["--db-port"]))",
                      R"(config_args(["--db-2","value"]))"}) {
    auto error = try_run(source);
    REQUIRE(error);
    CHECK(error->stdout_text ==
          "err(\"config-source-invalid\", {source_kind: arguments, stage: parse})\n");
  }
  auto misuse = try_run(R"(config_args(["--",1]))");
  REQUIRE(misuse);
  CHECK(misuse->stderr_text == "Error: config_args expected a list containing only strings\n");
}
REGISTER_TEST_CASE(argument_normalization,
                   "R13 config_args normalizes pairs and rejects collisions atomically");

// R13 config_args receives command arguments after the CLI separator.
void command_arguments() {
  auto response = genia::adapter::handle_cli(
      "args",
      {{"argv",
        {"-c", "config_args(argv())", "--", "--server-port", "8080", "--", "input.jsonl"}}});
  REQUIRE(response);
  CHECK(response->dump().find("SERVER_PORT") != std::string::npos);
}
REGISTER_TEST_CASE(command_arguments,
                   "R13 config_args receives command arguments after the CLI separator");

// R13 config_standard rejects malformed arguments before acquisition.
void standard_validation() {
  auto result = try_run(R"(config_standard({}, ["--bad_name", "value"]))");
  REQUIRE(result);
  CHECK(result->stdout_text ==
        "err(\"config-source-invalid\", {source_kind: arguments, stage: parse})\n");
  auto invalid = try_run(R"(config_standard({}, ["--bad_name"], ""))");
  REQUIRE(invalid);
  CHECK(invalid->stderr_text ==
        "Error: config_standard expected a non-empty dotenv path string without NUL\n");
}
REGISTER_TEST_CASE(standard_validation,
                   "R13 config_standard rejects malformed arguments before acquisition");

/// Isolate configuration from process state and restore callbacks on assertion failure.
struct ConfigFixture {
  genia::config::Host saved = genia::config::host;
  int environments = 0, reads = 0;
  std::string bytes, path;
  // Install per-test snapshot providers borrowing the fixture until teardown.
  ConfigFixture() {
    genia::config::host = {[&] {
                             ++environments;
                             return genia::config::Source{{"A", "env"}, {"B", "env"}, {"C", "env"}};
                           },
                           [&](const std::string& name) {
                             ++reads;
                             path = name;
                             return std::optional(bytes);
                           }};
  }
  // Restore the thread-local host even after a failed assertion.
  ~ConfigFixture() { genia::config::host = saved; }

  /// Assert exact observable output including absence of diagnostics.
  void output(const std::string& source, const std::string& expected) {
    auto result = try_run(source);
    REQUIRE(result);
    CHECK(result->stderr_text.empty());
    CHECK(result->exit_code == 0);
    CHECK(result->stdout_text == expected + "\n");
  }
  // R13 snapshots precedence and exact path.
  void snapshot_precedence();
  // R13 snapshots temporary dotenv grammar.
  void dotenv_grammar();
  // R13 snapshots reject invalid grammar without disclosure.
  void invalid_dotenv();
  // R13 snapshots validate before acquiring.
  void validation_order();
  // R13 snapshots normalize missing and failed sources.
  void source_failures();
  // R13 pipe constructs a local provider in the map lambda.
  void pipe_snapshots();
  // Environment snapshots with malformed UTF-8 answer unsupported.
  void malformed_environment();

  const std::string standard = R"(config_standard({}, []))";
};

METHOD_AS_TEST_CASE(ConfigFixture::snapshot_precedence, "R13 snapshots precedence and exact path");

// R13 snapshots precedence and exact path.
void ConfigFixture::snapshot_precedence() {
  bytes = "C=file\nD=file";
  output(R"(p=config_standard({A:""}, ["--a","arg","--b","arg"], "explicit.env") |> unwrap_or(none)
[config_get(p,"A"),config_get(p,"B"),config_get(p,"C"),config_get(p,"D"),config_get(p,"D")])",
         R"([some(""), some("arg"), some("env"), some("file"), some("file")])");
  CHECK(path == "explicit.env");
  CHECK(environments == 1);
  CHECK(reads == 1);
  output(standard, "some(<config-provider>)");
  CHECK(path == ".env");
  CHECK(reads == 2);
}

METHOD_AS_TEST_CASE(ConfigFixture::dotenv_grammar, "R13 snapshots temporary dotenv grammar");

// R13 snapshots temporary dotenv grammar.
void ConfigFixture::dotenv_grammar() {
  char file[] = "/tmp/genia-env-XXXXXX";
  int fd = mkstemp(file);
  REQUIRE(fd >= 0);
  close(fd);
  // Borrow the temporary pathname for the duration of this test.
  struct Cleanup {
    const char* file;
    // Remove the temporary file on all exits, ignoring cleanup failures.
    ~Cleanup() { unlink(file); }
  } cleanup{file};
  std::ofstream(file, std::ios::binary)
      << "\xEF\xBB\xBF \t# ignored\r\n\t\r\n _1 \t= plain text \t# ignored\r\n"
         "A=' \\n# ' #tail\na=\"\\\\\\\"\\n\\r\\t\"#tail\nB=#comment\nC=\nD=${A}";
  genia::config::host.dotenv = [&](const std::string& name) {
    if (name != ".env") throw std::runtime_error("unexpected");
    // Read the fixture as bytes without translating its line endings.
    std::ifstream in{file, std::ios::binary};
    return std::optional(std::string(std::istreambuf_iterator<char>(in), {}));
  };
  output(
      R"(p=config_provider([{kind:quote(dotenv),path:".env",required:true}]) |> unwrap_or(none)
[config_get(p,"_1"),config_get(p,"A"),config_get(p,"a"),config_get(p,"B"),config_get(p,"C"),config_get(p,"D")])",
      R"([some("plain text"), some(" \\n# "), some("\\\"\n\r\t"), some(""), some(""), some("${A}")])");
}

METHOD_AS_TEST_CASE(ConfigFixture::invalid_dotenv,
                    "R13 snapshots reject invalid grammar without disclosure");

// R13 snapshots reject invalid grammar without disclosure.
void ConfigFixture::invalid_dotenv() {
  for (auto invalid :
       {"1A=x",  "é=x",    "A-B=x",     "export A=x", "A",        "A=x\nA=y",        "#\r",
        "A=a#b", "A=a'b",  "A=a\"b",    "A=a\\b",     "A=\uFEFF", "\uFEFF\uFEFFX=x", "A='x",
        "A=\"x", "A='x'y", "A=\"x\" y", "A=\"\\q\"",  "A=\"x\\",  "A='x\ny'",        "A=\"x\ny\"",
        "A=\v\r"}) {
    bytes = invalid;
    output(standard,
           R"(err("config-source-invalid", {source_index: 3, source_kind: dotenv, stage: parse}))");
  }
  bytes = "\xff";
  output(standard,
         R"(err("config-source-invalid", {source_index: 3, source_kind: dotenv, stage: decode}))");
}

METHOD_AS_TEST_CASE(ConfigFixture::validation_order, "R13 snapshots validate before acquiring");

// R13 snapshots validate before acquiring.
void ConfigFixture::validation_order() {
  for (auto fields : {"", ",path:\"x\"", ",path:\"\",required:true", ",path:1,required:true",
                      ",path:\"x\",required:1", ",path:\"x\",required:true,extra:true",
                      ",path:\"x\\u0000\",required:true"}) {
    auto result =
        try_run(std::string("config_provider([{kind:quote(environment)},{kind:quote(dotenv)") +
                fields + "}])");
    REQUIRE(result);
    CHECK(result->stderr_text ==
          "Error: config_provider expected a valid dotenv descriptor at source index 1\n");
  }
  CHECK(environments == 0);
  CHECK(reads == 0);
}

METHOD_AS_TEST_CASE(ConfigFixture::source_failures,
                    "R13 snapshots normalize missing and failed sources");

// R13 snapshots normalize missing and failed sources.
void ConfigFixture::source_failures() {
  auto& host = genia::config::host;
  host.dotenv = [](auto&) { return std::nullopt; };
  output(standard, "some(<config-provider>)");
  const auto failure =
      R"(err("config-provider-failure", {source_index: 3, source_kind: dotenv, stage: acquire}))";
  output(R"(config_standard({}, [], "explicit.env"))", failure);
  host.dotenv = [](auto&) -> std::optional<std::string> { throw std::runtime_error("raw"); };
  output(standard, failure);
  host.dotenv = {};
  output(
      standard,
      R"(err("config-source-unavailable", {source_index: 3, source_kind: dotenv, stage: acquire}))");
  host.environment = [] { return genia::config::Source{{"", "bad"}}; };
  output(standard, R"(err("config-provider-failure", {source_index: 2}))");
  host.environment = []() -> genia::config::Source { throw std::runtime_error("raw"); };
  output(standard, R"(err("config-provider-failure", {source_index: 2}))");
  host.environment = {};
  output(standard, R"(err("config-source-unavailable", {source_index: 2}))");
}

METHOD_AS_TEST_CASE(ConfigFixture::pipe_snapshots,
                    "R13 pipe constructs a local provider in the map lambda");

// R13 pipe constructs a local provider in the map lambda.
void ConfigFixture::pipe_snapshots() {
  auto result = genia::pipe_mode::try_run_pipe(R"(map((line) -> {
    provider = config_standard({SERVER_PORT: "configured"}, []) |> unwrap_or(none)
    config_view(provider, "SERVER_")("PORT")
  }) |> each(print))",
                                               "row\n");
  REQUIRE(result);
  CHECK(result->stdout_text == "some(configured)\n");
  CHECK(result->stderr_text.empty());
  CHECK(result->exit_code == 0);
  CHECK(environments == 1);
  CHECK(reads == 1);
}

/// Check both streams for every protected fixture before comparing exact results.
void check_protected(const std::string& expression, const std::string& expected,
                     bool error = false) {
  auto result = try_run(
      R"(p=config_provider([{kind:quote(values),values:{TOKEN:"PAYLOAD_SENTINEL_591",EMPTY:"",A:"SAME",B:"SAME",C:"OTHER"}}]) |> unwrap_or(none)
a=secret_get(p,"TOKEN",quote(outbound))
t=a |> unwrap_or(none)
)" + expression);
  REQUIRE(result);
  for (auto payload : {"PAYLOAD_SENTINEL_591", "SAME", "OTHER", "R10_PROVING_PAYLOAD_SENTINEL_595",
                       "R13_PROVING_PAYLOAD_SENTINEL_676"}) {
    REQUIRE(result->stdout_text.find(payload) == std::string::npos);
    REQUIRE(result->stderr_text.find(payload) == std::string::npos);
  }
  CHECK(result->exit_code == (error ? 1 : 0));
  CHECK(result->stdout_text == (error ? "" : expected + "\n"));
  CHECK(result->stderr_text == (error ? "Error: " + expected + "\n" : ""));
}

// R10 protected rendering and rejection.
void protected_output() {
  check_protected(
      R"([display(t),debug_repr(t),debug_repr([a]),t,err("e",t)])",
      R"(["<protected>", "<protected>", "[some(<protected>)]", <protected>, err("e", <protected>)])");
  check_protected("print(t)", "protected-value: print", true);
  check_protected(R"(print(err("e",{k:[a]})))", "protected-value: print", true);
  check_protected("log([a])", "protected-value: log", true);
  for (std::string name : {"upper", "trim", "parse_int", "utf8_encode", "concat", "contains"})
    check_protected(name + ((name == "concat" || name == "contains") ? "(t,t)" : "(t)"),
                    name + " expected a string, received protected", true);
  check_protected("json_encode([t])", R"(err("protected-value", {operation: "json-encode"}))");
  check_protected("map_put({}, t, 1)", "protected values cannot be map keys", true);
  check_protected(R"(strip_representation("secret", "PAYLOAD_SENTINEL_591"))",
                  R"(strip_representation cannot use reserved protected facet "secret")", true);
}
REGISTER_TEST_CASE(protected_output, "R10 protected rendering and rejection");

// R10 protected purpose and view validation.
void secret_validation() {
  check_protected("secret_get(1,1,1)", "secret_get expected a non-empty purpose symbol", true);
  check_protected("secret_get(1,1,quote(use))",
                  "secret_get expected a configuration provider, received int", true);
  check_protected(
      R"(secret_get(p,"",quote(use)))",
      "secret_get expected a non-empty configuration key string without NUL, received string",
      true);
  check_protected("secret_view(1,1,1)",
                  "secret_view expected a configuration provider, received int", true);
  check_protected(
      R"(secret_view(p,"",quote(use))(""))",
      "secret_view expected a non-empty logical name string without NUL, received string", true);
  check_protected(R"(v=secret_view(p,"",quote(use))
[v("TOKEN") |> protected_match("secret") |> some?, v("EMPTY") |> protected_match("secret") |> some?, v("MISSING")])",
                  R"gen([true, true, none("config-missing")])gen");
}
REGISTER_TEST_CASE(secret_validation, "R10 protected purpose and view validation");

// R10 protected identity matching and transport.
void protected_identity() {
  check_protected(R"(x=secret_get(p,"A",quote(use))
y=secret_get(p,"B",quote(use))
z=secret_get(p,"C",quote(use))
dup(x,y) = (q,q) -> true | (q,r) -> false
[x==x,x==y,x==z,[{k:x}]==[{k:y}],{k:x}=={k:x},dup(x,x),dup(x,y),dup(x,z),none?(assert_eq(x,x)),t=="PAYLOAD_SENTINEL_591",a==secret_get(p,"TOKEN",quote(outbound))])",
                  "[true, false, false, false, true, true, false, false, true, false, false]");
  check_protected(R"([protected_match("secret",t),protected_match("secret",a)])",
                  R"gen([some(<protected>), none("representation-mismatch")])gen");
  check_protected(
      R"(transported=[t] |> each((value) -> value) |> collect |> first |> unwrap_or(none)
[transported==t,display(transported)])",
      R"([true, "<protected>"])");
}
REGISTER_TEST_CASE(protected_identity, "R10 protected identity matching and transport");

// R10 protected defaults are lazy and preserve Outcomes.
void secret_defaults() {
  check_protected(
      R"([secret_get_or(p,"TOKEN",quote(use),1),secret_get_or(p,"MISSING",quote(use),()->"SAME")])",
      "[some(<protected>), some(<protected>)]");
  check_protected(R"(secret_get_or(p,"MISSING",quote(use),()->some("SAME",{k:1})))",
                  "some(<protected>, {k: 1})");
  check_protected(R"(secret_get_or(p,"MISSING",quote(use),()->some([t])))",
                  "secret_get_or default success cannot contain a protected value", true);
  check_protected(
      R"([secret_get_or(p,"MISSING",quote(use),()->none("config-missing")),secret_get_or(p,"MISSING",quote(use),()->err("e",t))])",
      R"gen([none("config-missing"), err("e", <protected>)])gen");
  check_protected(R"(calls=ref(0)
fallback() = {
  ref_update(calls,(n)->n+1)
  "SAME"
}
[secret_get_or(p,"EMPTY",quote(use),fallback),secret_get_or(p,"MISSING",quote(use),fallback),ref_get(calls)])",
                  "[some(<protected>), some(<protected>), 1]");
}
REGISTER_TEST_CASE(secret_defaults, "R10 protected defaults are lazy and preserve Outcomes");

// R10 protected rejection precedence and diagnostics.
void protected_diagnostics() {
  check_protected(
      R"(json_encode(represent("other",t)))",
      R"gen(err(unsupported_json_value, {kind: json, operation: encode, status: error, reason: unsupported_json_value, value_type: "represented"}))gen");
  check_protected(R"(json_encode(represent("json",t)))",
                  R"(err("protected-value", {operation: "json-encode"}))");
  check_protected(R"(format("{x:5}",{x:t}))", "protected-value: format", true);
  check_protected(R"(format("{x}",{x:t}))", "protected-value: format", true);
  check_protected("inspect([a])", "protected-value: log", true);
  check_protected(R"(trace("TOKEN",t))", "protected-value: log", true);
  check_protected(R"(assert_eq(a,secret_get(p,"TOKEN",quote(outbound))))", "assert_eq failed",
                  true);
  check_protected(R"(protected_match("json",t))",
                  R"(protected_match expected reserved protected facet "secret")", true);
  check_protected("map_put({},[t],1)", "protected values cannot be map keys", true);
  check_protected(
      "[t+1,t<t,-t]",
      R"([none("type-error", {source: "+", left: "protected", right: "int"}), none("type-error", {source: "<", left: "protected", right: "protected"}), none("type-error", {source: "unary-minus", received: "protected"})])");
}
REGISTER_TEST_CASE(protected_diagnostics, "R10 protected rejection precedence and diagnostics");

// R10 protected Sheet key precedence and CSV.
void protected_sheet_keys() {
  check_protected(R"(render_csv(sheet([["k",[t]]])))",
                  "protected-value: render-csv cell at row 0, column 0", true);
  check_protected("sheet([[t,[1]]])", "protected values cannot be Sheet column names", true);
  check_protected(R"(inner_join("k","k",sheet([["k",[]]]),sheet([["k",[[a]]]])))",
                  "protected-value: inner-join key at left row 0", true);
  check_protected(R"(inner_join("k","k",sheet([["k",[t]]]),sheet([["k",[nil]]])))",
                  "inner_join expected a legal key at left row 0", true);
}
REGISTER_TEST_CASE(protected_sheet_keys, "R10 protected Sheet key precedence and CSV");

// E32 Templates lift conversions and preserve contextual Outcomes.
void template_lifting() {
  check_protected(
      R"(pattern Port(value) = refinement_match((n) -> n > 0 && n <= 65535, value)
[some("8080",{k:1}) |> parse_int |> Port, some(0) |> Port, some(2,{k:1}) |> ((n)->n+1), none("x",{k:1}) |> upper, err("e",{k:1}) |> upper, some(1) |> some?])",
      R"gen([some(8080), none("refinement-mismatch"), some(3, {k: 1}), none("x", {k: 1}), err("e", {k: 1}), true])gen");
  check_protected(R"(some(["8080"]) |> each((x)->x) |> collect)", R"(["8080"])");
}
REGISTER_TEST_CASE(template_lifting,
                   "E32 Templates lift conversions and preserve contextual Outcomes");

// E32 Templates preserve protected identity and case fallthrough.
void template_identity() {
  check_protected(R"(pattern Secret(value) = protected_match("secret", value)
extract(value) = Secret(bound) -> display(bound) | _ -> "miss"
held = a |> Secret |> unwrap_or(none)
checked = refinement_match((x)->x==t,held) |> unwrap_or(none)
[extract(t),extract("fixture"),held==t,checked==t])",
                  R"(["<protected>", "miss", true, true])");
  check_protected(R"(pattern Nope(x)=err("e",{k:1})
f(x)=Nope(y) -> y | _ -> 0
f(1))",
                  R"(err("e", {k: 1}))");
}
REGISTER_TEST_CASE(template_identity,
                   "E32 Templates preserve protected identity and case fallthrough");

// E32 Templates reject non-boolean predicates.
void predicate_errors() {
  check_protected("refinement_match((x)->x,1)",
                  "refinement_match predicate must return bool, received int", true);
  check_protected("refinement_match((x)->x,t)",
                  "refinement_match predicate must return bool, received protected", true);
}
REGISTER_TEST_CASE(predicate_errors, "E32 Templates reject non-boolean predicates");

// E32 Templates collect ordered record diagnostics.
void record_diagnostics() {
  check_protected(
      R"(v(r)=validate_record(r,{name:(x)->validate_required("name",x)})
c=validate_each([{name:"Ada"},none("blank_line"),{id:9}],v) |> collect_validated
[c("clean"),c("diagnostics")])",
      R"gen([[{name: "Ada"}], [{index: 1, kind: skipped, reason: "blank_line", context: none("nil")}, {index: 2, kind: error, reason: record_validation_failed, context: some({diagnostics: [{field: "name", status: error, reason: "missing required field", context: {field: "name", reason: "missing required field"}}]})}]])gen");
}
REGISTER_TEST_CASE(record_diagnostics, "E32 Templates collect ordered record diagnostics");

// E32 Templates keep protected record fields and lift map entries.
void protected_records() {
  check_protected(R"(v(r)=validate_record(r,{name:(x)->validate_required("name",x)})
{clean:v({name:t}), matched:protected_match("secret",t) |> some?})",
                  "{clean: some({name: <protected>}), matched: true}");
}
REGISTER_TEST_CASE(protected_records,
                   "E32 Templates keep protected record fields and lift map entries");

// E32 Templates dispatch context-free Outcome patterns inside list arms.
void outcome_arms() {
  check_protected(R"(f(x)=[some(v),err(e)] -> [v,e] | _ -> 0
f([some(1,{k:2}),err("e",{k:1})]))",
                  R"([1, "e"])");
}
REGISTER_TEST_CASE(outcome_arms,
                   "E32 Templates dispatch context-free Outcome patterns inside list arms");

// A call never continues across a newline, matching the reference.
void postfix_lines() {
  // Reference: a `(` that starts a line begins a new statement; inside brackets
  // it is a parse error (answered unsupported here). A `(` on the same line
  // continues the call even when its arguments span lines.
  auto top = try_run("f = (a) -> (b) -> a + b\nf(1)\n(2)");
  REQUIRE(top.has_value());
  CHECK(top->stdout_text == "2\n");
  auto block = try_run("h() = {\n  ((a) -> (b) -> 99)(1)\n  (2)\n}\nh()");
  REQUIRE(block.has_value());
  CHECK(block->stdout_text == "2\n");
  auto lambda = try_run("((a) -> 1)\n(5)");
  REQUIRE(lambda.has_value());
  CHECK(lambda->stdout_text == "5\n");
  auto same_line = try_run("f = (a) -> (b) -> a + b\nf(1)(\n2)");
  REQUIRE(same_line.has_value());
  CHECK(same_line->stdout_text == "3\n");
  CHECK_FALSE(try_run("f = (a) -> (b) -> a + b\n[f(1)\n(2)]").has_value());
}
REGISTER_TEST_CASE(postfix_lines,
                   "A call never continues across a newline, matching the reference");

// Configuration views are distinct identity-bearing callables.
void view_identity() {
  auto result = try_run(
      R"genia(p = config_provider([{kind: quote(values), values: {A_X: "1", B_X: "2"}}]) |> unwrap_or(none)
a = config_view(p, "A_")
[a == a, a == config_view(p, "A_"), a == config_view(p, "B_"), a == secret_view(p, "A_", quote(use)), print == print])genia");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "[true, false, false, false, true]\n");
}
REGISTER_TEST_CASE(view_identity, "Configuration views are distinct identity-bearing callables");

METHOD_AS_TEST_CASE(ConfigFixture::malformed_environment,
                    "Environment snapshots with malformed UTF-8 answer unsupported");

// Environment snapshots with malformed UTF-8 answer unsupported.
void ConfigFixture::malformed_environment() {
  // The reference decodes such entries with surrogate escapes, and later
  // behaviour is host-specific (replacement output, internal length errors),
  // so this host refuses the snapshot rather than approximate it.
  for (auto entry : {genia::config::Source{{"A", "ok"},
                                           {"B",
                                            "a\xff"
                                            "b"}},
                     genia::config::Source{{"A", "ok"}, {"B\xfe", "v"}},
                     genia::config::Source{{"A", "ok"}, {"B", "\xed\xa0\x80"}}}) {
    genia::config::host.environment = [entry] { return entry; };
    CHECK_FALSE(try_run(R"(p = config_provider([{kind: quote(environment)}]) |> unwrap_or(none)
config_get(p, "A"))")
                    .has_value());
    CHECK_FALSE(
        try_run(R"(config_standard({}, []) |> unwrap_or(none) |> ((p) -> config_get(p, "A")))")
            .has_value());
  }
  genia::config::host.environment = [] { return genia::config::Source{{"A", "ok"}}; };
  output(R"(p = config_provider([{kind: quote(environment)}]) |> unwrap_or(none)
config_get(p, "A"))",
         R"(some("ok"))");
}
}  // namespace

namespace {
using genia::adapter::SnapshotSetupError;
using genia::protocol::json;

/// Send one fixture request through the same decoder as the adapter binary.
std::optional<json> snapshot_request(const json& input) {
  return genia::adapter::handle_request(
      json{{"operation", "eval"}, {"case_id", "fixture"}, {"input", input}}.dump());
}

/// Exercise byte-for-byte path matching, missing and failed reads, and unavailable callbacks.
void fixture_sources() {
  auto host =
      genia::adapter::snapshot_host(json{{"environment_unavailable", false},
                                         {"environment", {{"A", "env"}}},
                                         {"dotenv_unavailable", false},
                                         {"files", {{".env", "A=café"}}},
                                         {"file_bytes", {{"binary", "00ff80"}, {"empty", ""}}},
                                         {"read_fail", {"locked"}}});
  REQUIRE(std::getenv("PATH") != nullptr);
  CHECK(host.environment() == genia::config::Source{{"A", "env"}});
  CHECK(host.dotenv(".env") == "A=café");
  CHECK_FALSE(host.dotenv("./.env"));
  CHECK_FALSE(host.dotenv("/etc/passwd"));
  CHECK(host.dotenv("binary") == std::string("\0\xff\x80", 3));
  CHECK(host.dotenv("empty") == "");
  CHECK_THROWS_AS(host.dotenv("locked"), std::runtime_error);
  auto unavailable = genia::adapter::snapshot_host(
      json{{"environment_unavailable", true}, {"dotenv_unavailable", true}});
  CHECK_FALSE(unavailable.environment);
  CHECK_FALSE(unavailable.dotenv);
}
REGISTER_TEST_CASE(fixture_sources, "C3 snapshot callbacks read only the seed");

/// Verify setup and evaluation failures both preserve an existing caller's callbacks.
void fixture_scope() {
  genia::adapter::ScopedSnapshotHost outer(genia::adapter::snapshot_host(
      json{{"environment", {{"KEY", "outer"}}}, {"files", {{"file", "outer"}}}}));
  const std::string lookup = R"(p=config_provider([{kind:quote(environment)}]) |> unwrap_or(none)
config_get(p,"KEY"))";
  json input{{"source", lookup},
             {"fixtures", {"config_snapshot"}},
             {"config_snapshot", {{"environment", {{"KEY", "inner"}}}}}};
  auto check_result = [&](const std::string& expected) {
    auto response = snapshot_request(input);
    REQUIRE(response);
    REQUIRE(response->at("status") == "ok");
    CHECK(response->at("result").at("stdout") == expected);
  };
  auto check_outer = [] {
    CHECK(genia::config::host.environment().at("KEY") == "outer");
    CHECK(genia::config::host.dotenv("file") == "outer");
  };
  check_result("some(\"inner\")\n");
  check_outer();
  // The ref handoff ensures the worker has observed the request's callbacks.
  input["source"] = "read_key() = {\n" + lookup +
                    "\n}\nr=ref()\nw=spawn((x)->ref_set(r,read_key()))\nsend(w,1)\nref_get(r)";
  check_result("some(\"inner\")\n");
  input["source"] = "config_provider(0)";
  auto failure = snapshot_request(input);
  REQUIRE(failure);
  CHECK(failure->at("result").at("exit_code") == 1);
  check_outer();
  input["config_snapshot"] = nullptr;
  CHECK_THROWS_AS(snapshot_request(input), SnapshotSetupError);
  check_outer();
  input.erase("config_snapshot");
  input["source"] = lookup;
  check_result("none(\"config-missing\")\n");
  input["source"] = R"(config_standard({}, [], "locked"))";
  input["config_snapshot"] = {{"read_fail", {"locked"}}};
  check_result(
      "err(\"config-provider-failure\", {source_index: 3, source_kind: dotenv, stage: acquire})\n");
  input["config_snapshot"] = {{"dotenv_unavailable", true}};
  check_result(
      "err(\"config-source-unavailable\", {source_index: 3, source_kind: dotenv, stage: "
      "acquire})\n");
  input = {{"source", lookup}};
  check_result("some(\"outer\")\n");
}
REGISTER_TEST_CASE(fixture_scope, "C3 eval restores the previous configuration host");

/// Reject all F5 field and combination errors before the supplied program executes.
void fixture_refusals() {
  json input{{"source", "1"}, {"fixtures", {"config_snapshot"}}};
  auto refuse = [&] { CHECK_THROWS_AS(snapshot_request(input), SnapshotSetupError); };
  const std::string nul("a\0b", 3);
  for (const json& seed :
       std::vector<json>{nullptr,
                         json::array(),
                         {{"extra", 1}},
                         {{"environment_unavailable", 1}},
                         {{"dotenv_unavailable", "false"}},
                         {{"read_fail", "file"}},
                         {{"read_fail", {1}}},
                         {{"read_fail", {""}}},
                         {{"read_fail", {nul}}},
                         {{"read_fail", {"a", "a"}}},
                         {{"environment_unavailable", true}, {"environment", json::object()}},
                         {{"files", {{"a", ""}}}, {"file_bytes", {{"a", ""}}}},
                         {{"files", {{"a", ""}}}, {"read_fail", {"a"}}},
                         {{"file_bytes", {{"a", ""}}}, {"read_fail", {"a"}}}}) {
    input["config_snapshot"] = seed;
    refuse();
  }
  for (auto key : {"environment", "files", "file_bytes"}) {
    for (const json& bad : std::vector<json>{json::array(), {{"", ""}}, {{nul, ""}}, {{"a", 1}}}) {
      input["config_snapshot"] = {{key, bad}};
      refuse();
    }
  }
  for (auto hex : {"0", "AA", "gg", " 0"}) {
    input["config_snapshot"] = {{"file_bytes", {{"a", hex}}}};
    refuse();
  }
  for (auto key : {"files", "file_bytes", "read_fail"}) {
    input["config_snapshot"] = {
        {"dotenv_unavailable", true},
        {key, std::string(key) == "read_fail" ? json::array() : json::object()}};
    refuse();
  }
  input["config_snapshot"] = json::object();
  input["modules"] = json::object();
  refuse();
  input.erase("modules");
  input["datastore_seed"] = json::object();
  refuse();
  input.erase("datastore_seed");
  input["fixtures"].push_back("r25_concurrency");
  refuse();
  input["fixtures"][1] = "config_snapshot";
  refuse();
  input.erase("fixtures");
  refuse();
}
REGISTER_TEST_CASE(fixture_refusals, "C3 malformed seeds are adapter setup errors");
}  // namespace
