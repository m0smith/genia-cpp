// Unit tests for the E24-2 vertical slice's parse/lower/eval pipeline
// (src/engine.hpp and friends). These exercise the same behavior the
// pinned genia-2026 bootstrap-cases.json evidence requires, plus the
// deliberate "unsupported, never wrong" boundary this slice must hold
// for anything outside its grammar.
#include <bit>
#include <limits>

#include "../src/adapter.hpp"
#include "../src/ast_projection.hpp"
#include "../src/engine.hpp"
#include "../src/float64.hpp"
#include "../src/ir_projection.hpp"
#include "../src/native_functions.hpp"
#include "../src/render.hpp"
#include "../third_party/catch2/catch.hpp"

using genia::engine::try_lower;
using genia::engine::try_parse;
using genia::engine::try_run;

TEST_CASE("parse: a bare integer literal projects as {kind: Literal, value: N}") {
  auto ast = try_parse("42");
  REQUIRE(ast.has_value());
  CHECK((*ast)["kind"] == "Literal");
  CHECK((*ast)["value"] == 42);
}

TEST_CASE("parse: 1 2 3 is three independent top-level statements, not one") {
  auto ast = try_parse("1 2 3");
  REQUIRE(ast.has_value());
  REQUIRE(ast->is_array());
  REQUIRE(ast->size() == 3);
  CHECK((*ast)[0]["value"] == 1);
  CHECK((*ast)[1]["value"] == 2);
  CHECK((*ast)[2]["value"] == 3);
}

TEST_CASE("parse: 40 + 2 projects as a single Binary node") {
  auto ast = try_parse("40 + 2");
  REQUIRE(ast.has_value());
  CHECK((*ast)["kind"] == "Binary");
  CHECK((*ast)["op"] == "+");
  CHECK((*ast)["left"]["value"] == 40);
  CHECK((*ast)["right"]["value"] == 2);
}

TEST_CASE("parse: print 123 is a Var reference followed by a Literal") {
  auto ast = try_parse("print 123");
  REQUIRE(ast.has_value());
  REQUIRE(ast->is_array());
  REQUIRE(ast->size() == 2);
  CHECK((*ast)[0]["kind"] == "Var");
  CHECK((*ast)[0]["name"] == "print");
  CHECK((*ast)[1]["kind"] == "Literal");
  CHECK((*ast)[1]["value"] == 123);
}

TEST_CASE("parse: parenthesized grouping and lambdas are supported as of E24-4") {
  // Regression: parenthesized grouping (`(expr)`) and lambda literals
  // (`(params) -> body`) were unsupported through E24-3; both are now
  // real grammar (see parser.hpp's `try_parse_lambda`/general-grouping
  // fallback).
  auto grouped = try_parse("(1 + 2)");
  REQUIRE(grouped.has_value());
  CHECK((*grouped)["kind"] == "Binary");

  auto lambda = try_parse("(x) -> x");
  REQUIRE(lambda.has_value());
}

TEST_CASE(
    "parse: unary minus and Decimal literals are supported as of E24-7; guard clauses remain "
    "unsupported") {
  auto negated = try_parse("-5");
  REQUIRE(negated.has_value());
  CHECK((*negated)["kind"] == "Unary");

  auto decimal = try_parse("1.5");
  REQUIRE(decimal.has_value());
  CHECK((*decimal)["kind"] == "Literal");
  CHECK((*decimal)["value"] == 1.5);

  CHECK_FALSE(try_parse("x ? true -> x")
                  .has_value());  // case-clause guards are out of this slice's grammar
}

TEST_CASE("parse: string and list literals are supported as of E24-3") {
  auto string_ast = try_parse("\"hello\"");
  REQUIRE(string_ast.has_value());
  CHECK((*string_ast)["kind"] == "String");

  auto list_ast = try_parse("[1, 2]");
  REQUIRE(list_ast.has_value());
  CHECK((*list_ast)["kind"] == "List");
}

TEST_CASE("lower: a literal lowers to a tagged IrLiteral payload wrapped in IrExprStmt") {
  auto ir = try_lower("42");
  REQUIRE(ir.has_value());
  REQUIRE(ir->is_array());
  REQUIRE(ir->size() == 1);
  const auto& stmt = (*ir)[0];
  CHECK(stmt["node"] == "IrExprStmt");
  const auto& node = stmt["expr"];
  CHECK(node["node"] == "IrLiteral");
  CHECK(node["value"]["kind"] == "integer");
  CHECK(node["value"]["digits"] == "42");
}

TEST_CASE("lower: a binary expression lowers to IrBinary with token-name op") {
  auto ir = try_lower("40 + 2");
  REQUIRE(ir.has_value());
  REQUIRE(ir->size() == 1);
  const auto& node = (*ir)[0]["expr"];
  CHECK(node["node"] == "IrBinary");
  CHECK(node["op"] == "PLUS");
  CHECK(node["left"]["node"] == "IrLiteral");
  CHECK(node["right"]["node"] == "IrLiteral");
}

TEST_CASE("lower: top-level statements are wrapped in IrExprStmt, matching genia-2026 evidence") {
  // Regression for the r21-integer-literal-tagged-payload.yaml /
  // r21-slash-remains-ordinary-binary.yaml shared cases, which expect
  // every top-level statement wrapped, never a bare top-level node.
  auto ir = try_lower("10 / 2");
  REQUIRE(ir.has_value());
  REQUIRE(ir->size() == 1);
  CHECK((*ir)[0]["node"] == "IrExprStmt");
  CHECK((*ir)[0]["expr"]["node"] == "IrBinary");
  CHECK((*ir)[0]["expr"]["op"] == "SLASH");
}

TEST_CASE(
    "parse: a digit run immediately followed by 'e' or '.' is a single Decimal literal, never "
    "split (E24-7)") {
  // Regression: "1e3"/"100e-2" are single Decimal-literal source
  // attempts in genia-2026's real grammar (R21), never an Integer
  // token immediately followed by an unrelated bare identifier.
  auto exp_only = try_parse("1e3");
  REQUIRE(exp_only.has_value());
  CHECK((*exp_only)["value"] == 1000.0);

  auto exp_form = try_parse("100e-2");
  REQUIRE(exp_form.has_value());
  CHECK((*exp_form)["value"] == 1.0);

  // A malformed exponent (no digits after the marker/sign) remains
  // genuinely invalid, never guessed at.
  CHECK_FALSE(try_parse("1e").has_value());
  CHECK_FALSE(try_parse("1e+").has_value());

  auto dotted = try_parse("1.5");
  REQUIRE(dotted.has_value());
  CHECK((*dotted)["value"] == 1.5);

  auto run_result = try_run("1e3");
  REQUIRE(run_result.has_value());
  CHECK(run_result->stdout_text == "1000.0\n");
}

TEST_CASE(
    "parse: none/some/nil remain unsupported; any other identifier is an ordinary Var (E24-4)") {
  // Regression: genia-2026 keywords like `none` lower to their own Core
  // IR node (IrOptionNone), never IrVar -- accepting them as an
  // ordinary Var reference would silently misparse them; this slice
  // still does not implement Option at all (see
  // parser.hpp's `is_reserved_option_keyword`). As of E24-4, whether an
  // identifier is *bound* is purely a runtime concern (see
  // error-undefined-name.yaml's evidence) -- parsing no longer
  // restricts which bare names are accepted, matching genia-2026's real
  // grammar.
  CHECK_FALSE(try_parse("none").has_value());
  CHECK_FALSE(try_parse("some").has_value());
  CHECK_FALSE(try_parse("nil").has_value());
  CHECK(try_parse("print").has_value());
  auto undefined_ast = try_parse("undefined_name_xyz");
  REQUIRE(undefined_ast.has_value());
  CHECK((*undefined_ast)["kind"] == "Var");
}

TEST_CASE("run: arithmetic-basic.yaml -- 40 + 2 produces stdout 42\\n") {
  auto result = try_run("40 + 2");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "42\n");
  CHECK(result->stderr_text.empty());
  CHECK(result->exit_code == 0);
}

TEST_CASE("run: integer-arithmetic-large-magnitude-no-overflow.yaml exact product") {
  auto result = try_run("99999999999999999999999999999999 * 99999999999999999999999999999999");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text ==
        "9999999999999999999999999999999800000000000000000000000000000001\n");
}

TEST_CASE("run: print 123 -- the Var reference is inert, only the literal is displayed") {
  auto result = try_run("print 123");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "123\n");
  CHECK(result->exit_code == 0);
}

TEST_CASE("run: error-undefined-name.yaml -- a deterministic runtime error, not unsupported") {
  // Superseded by E24-4's deterministic_runtime_error_behavior evidence:
  // genia-2026's real reference host normalizes any undefined-name
  // reference to this exact stderr text and exit code (see
  // evaluator.hpp's UndefinedNameError / engine.hpp's try_run) -- a
  // genuine "ok" result, never "unsupported".
  auto result = try_run("undefined_name_xyz");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text.empty());
  CHECK(result->stderr_text == "Error: Undefined name: undefined_name_xyz\n");
  CHECK(result->exit_code == 1);
}

TEST_CASE("run: non-evenly-dividing Integer/Integer division produces an exact Rational") {
  // R22 section 7: Integer/Integer division that is not evenly divisible
  // produces Rational, never Decimal -- superseded by E24-7 increment 3
  // (arithmetic.hpp), which no longer treats this as unsupported now
  // that Rational division is implemented.
  auto result = try_run("1 / 2");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "1/2\n");
}

TEST_CASE("run: evenly-dividing division produces an exact Integer") {
  auto result = try_run("6 / 3");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "2\n");
}

TEST_CASE("run: division by zero is unsupported, never a crash or a fabricated error") {
  CHECK_FALSE(try_run("1 / 0").has_value());
}

TEST_CASE("run: unary minus negates an Integer or Decimal literal (E24-7)") {
  auto negated_integer = try_run("-5");
  REQUIRE(negated_integer.has_value());
  CHECK(negated_integer->stdout_text == "-5\n");

  auto negated_decimal = try_run("-1.25");
  REQUIRE(negated_decimal.has_value());
  CHECK(negated_decimal->stdout_text == "-1.25\n");

  auto double_negated = try_run("--5");
  REQUIRE(double_negated.has_value());
  CHECK(double_negated->stdout_text == "5\n");

  auto binary_minus_unaffected = try_run("5 - 3");
  REQUIRE(binary_minus_unaffected.has_value());
  CHECK(binary_minus_unaffected->stdout_text == "2\n");

  auto negated_operand_of_binary = try_run("1 + -5");
  REQUIRE(negated_operand_of_binary.has_value());
  CHECK(negated_operand_of_binary->stdout_text == "-4\n");
}

TEST_CASE("E24-7 Float64 explicit conversions preserve the exact domain boundary") {
  auto result = try_run("[float64(2), float64(rational(1, 3)), exact(float64(0.1))]");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text ==
        "[float64(2.0), float64(0.3333333333333333), "
        "0.1000000000000000055511151231257827021181583404541015625]\n");

  CHECK(try_run("1 + float64(2)").has_value());
  CHECK(try_run("float64(2) + 1").has_value());
}

TEST_CASE("E24-7 Float64 conversion rounds ties to even and rejects overflow") {
  auto tie_down = try_run("float64(rational(9007199254740993, 1))");
  REQUIRE(tie_down.has_value());
  CHECK(tie_down->stdout_text == "float64(9007199254740992.0)\n");

  auto tie_up = try_run("float64(rational(9007199254740995, 1))");
  REQUIRE(tie_up.has_value());
  CHECK(tie_up->stdout_text == "float64(9007199254740996.0)\n");

  auto overflow = try_run(
      "float64(100000000000000000000000000000000000000000000000000000000000000000000000"
      "000000000000000000000000000000000000000000000000000000000000000000000000"
      "000000000000000000000000000000000000000000000000000000000000000000000000"
      "000000000000000000000000000000000000000000000000000000000000000000000000"
      "00000000000000000000000000000000000000000000000000000000000000000000000)");
  REQUIRE(overflow.has_value());
  CHECK(overflow->stderr_text ==
        "Error: float64: exact magnitude exceeds the largest finite binary64 value\n");
  CHECK(overflow->exit_code == 1);

  const auto max_significand = genia::bignum::Integer::from_u64((uint64_t{1} << 53) - 1);
  const auto just_above_max =
      max_significand.shift_left(971).add(genia::bignum::Integer::from_u64(1));
  CHECK_THROWS_AS(
      genia::native_functions::call("float64", {genia::value::Value::make_integer(just_above_max)}),
      genia::float64::MagnitudeOverflowError);
}

TEST_CASE("E24-7 exact(Float64) handles signed zero, exact 0.1, and non-finite rejection") {
  using genia::native_functions::call;
  using genia::value::Value;
  auto positive_zero = call("exact", {Value::make_float64(0.0)});
  auto negative_zero = call("exact", {Value::make_float64(-0.0)});
  REQUIRE(positive_zero.has_value());
  REQUIRE(negative_zero.has_value());
  CHECK(genia::render::display(*positive_zero) == "0.0");
  CHECK(genia::render::display(*negative_zero) == "0.0");
  CHECK(genia::render::display(Value::make_float64(0.0)) == "float64(0.0)");
  CHECK(genia::render::display(Value::make_float64(-0.0)) == "float64(-0.0)");
  const uint64_t identity_bits = 0x3fd5555555555555u;
  auto identity = call("float64", {Value::make_float64(std::bit_cast<double>(identity_bits))});
  REQUIRE(identity.has_value());
  CHECK(std::bit_cast<uint64_t>(identity->float64) == identity_bits);
  CHECK_FALSE(
      call("exact", {Value::make_float64(std::numeric_limits<double>::infinity())}).has_value());
  CHECK_FALSE(
      call("exact", {Value::make_float64(std::numeric_limits<double>::quiet_NaN())}).has_value());
}

TEST_CASE("E24-7 Float64 arithmetic is IEEE binary64 with floor remainder") {
  auto arithmetic = try_run(
      "[float64(1) + float64(2), float64(3) - float64(1), "
      "float64(2) * float64(3), float64(5) / float64(2), "
      "float64(5) % float64(2), -float64(1)]");
  REQUIRE(arithmetic.has_value());
  CHECK(arithmetic->stdout_text ==
        "[float64(3.0), float64(2.0), float64(6.0), float64(2.5), "
        "float64(1.0), float64(-1.0)]\n");

  auto negative_dividend = try_run("float64(-5) % float64(2)");
  REQUIRE(negative_dividend.has_value());
  CHECK(negative_dividend->stdout_text == "float64(1.0)\n");
  auto negative_divisor = try_run("float64(5) % float64(-2)");
  REQUIRE(negative_divisor.has_value());
  CHECK(negative_divisor->stdout_text == "float64(-1.0)\n");
}

TEST_CASE("E24-7 Float64 division and remainder by either signed zero are normalized misuse") {
  for (const std::string& source : {"float64(1) / float64(0)", "float64(1) / -float64(0)"}) {
    auto result = try_run(source);
    REQUIRE(result.has_value());
    CHECK(result->stderr_text == "Error: float64 division by zero\n");
    CHECK(result->exit_code == 1);
  }
  for (const std::string& source : {"float64(1) % float64(0)", "float64(1) % -float64(0)"}) {
    auto result = try_run(source);
    REQUIRE(result.has_value());
    CHECK(result->stderr_text == "Error: float64 remainder by zero\n");
    CHECK(result->exit_code == 1);
  }
}

TEST_CASE("E24-7 rejects every mixed exact and Float64 arithmetic combination") {
  const std::vector<std::string> exact_values = {"1", "1.5", "rational(1, 2)"};
  const std::vector<std::string> operators = {"+", "-", "*", "/", "%"};
  for (const auto& exact : exact_values) {
    for (const auto& op : operators) {
      CHECK(try_run("float64(2) " + op + " " + exact).has_value());
      CHECK(try_run(exact + " " + op + " float64(2)").has_value());
    }
  }
}

TEST_CASE("E24-7 shared mixed-domain evidence returns normalized none outcomes") {
  auto result = try_run(
      "[1 + float64(2), float64(2) + 1, 1.5 - float64(2), "
      "rational(1, 2) * float64(2), float64(2) / rational(1, 2)]");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text ==
        "[none(\"type-error\", {source: \"+\", left: \"int\", right: \"float\"}), "
        "none(\"type-error\", {source: \"+\", left: \"float\", right: \"int\"}), "
        "none(\"type-error\", {source: \"-\", left: \"decimal\", right: \"float\"}), "
        "none(\"type-error\", {source: \"*\", left: \"rational\", right: \"float\"}), "
        "none(\"type-error\", {source: \"/\", left: \"float\", right: \"rational\"})]\n");
}

TEST_CASE("E24-7 shared cross-surface quote and numeric-pattern evidence passes") {
  auto result = try_run(
      "classify(x) =\n"
      "  1.0 -> \"matched\" |\n"
      "  _ -> \"no-match\"\n"
      "[quote(1.5) == 1.5, quasiquote(1.5) == 1.5, "
      "eval(quote(1.5), empty_env()) == 1.5, classify(1)]\n");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "[true, true, true, \"matched\"]\n");
}

TEST_CASE("run: an empty program is unsupported") { CHECK_FALSE(try_run("").has_value()); }

TEST_CASE("run: standard precedence -- multiplication binds tighter than addition") {
  auto result = try_run("2 + 3 * 4");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "14\n");
}

// --- E24-3: lists, ordered maps, equality, file mode ------------------

TEST_CASE("run: list-literal-construction-and-equality.yaml") {
  auto result = try_run("[1, 2] == [1, 2]");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "true\n");
}

TEST_CASE("run: map-items.yaml") {
  auto result = try_run(
      "m = map_put(map_put(map_new(), \"a\", 1), \"b\", 2)\n"
      "map_items(m)\n");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "[[\"a\", 1], [\"b\", 2]]\n");
}

TEST_CASE("run: map-put-replace-existing-key-preserves-order-via-items.yaml") {
  auto result = try_run(
      "m = map_put(map_put(map_put(map_new(), \"a\", 1), \"b\", 2), \"c\", 3)\n"
      "map_items(map_put(m, \"a\", 99))\n");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "[[\"a\", 99], [\"b\", 2], [\"c\", 3]]\n");
}

TEST_CASE("run: r18-structural-equality-bytes-and-lists.yaml") {
  auto result = try_run(
      "a = utf8_encode(\"hi\")\n"
      "b = utf8_encode(\"hi\")\n"
      "c = utf8_encode(\"no\")\n"
      "[a == b, a == c, [a] == [b], [1, 2] == [1, 2], [1, 2] == [1, 2, 3], [] == []]\n");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "[true, false, true, true, false, true]\n");
}

TEST_CASE("run: r19-unicode-utf8-encode-decode-roundtrip.yaml (bytes_utf8)") {
  // Pinned shared evidence: this is the exact source
  // spec/eval/r19-unicode-utf8-encode-decode-roundtrip.yaml exercises,
  // the sole requires: [bytes_utf8] case (genia-2026 issue #1024).
  auto result = try_run("utf8_decode(utf8_encode(\"hello 漢字 😀\"))");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "\"hello 漢字 😀\"\n");
}

// This slice's string-literal grammar supports no escape sequences at all
// (see parser.hpp) -- a backslash makes the whole program unsupported --
// so multi-byte scalars are embedded here as literal UTF-8 source bytes,
// exactly like the file's already-pinned "hello 漢字 😀" case above.
TEST_CASE("run: utf8_decode round-trips an empty string (bytes_utf8)") {
  auto result = try_run("utf8_decode(utf8_encode(\"\"))");
  REQUIRE(result.has_value());
  CHECK(result->exit_code == 0);
}

TEST_CASE("run: utf8_decode round-trips an ascii-only string (bytes_utf8)") {
  auto result = try_run("utf8_decode(utf8_encode(\"ascii only\"))");
  REQUIRE(result.has_value());
  CHECK(result->exit_code == 0);
}

TEST_CASE("run: utf8_decode round-trips a 2-byte scalar (bytes_utf8)") {
  auto result = try_run("utf8_decode(utf8_encode(\"é\"))");
  REQUIRE(result.has_value());
  CHECK(result->exit_code == 0);
}

TEST_CASE("run: utf8_decode round-trips a 3-byte scalar (bytes_utf8)") {
  auto result = try_run("utf8_decode(utf8_encode(\"漢字\"))");
  REQUIRE(result.has_value());
  CHECK(result->exit_code == 0);
}

TEST_CASE("run: bytes display renders <bytes N> with the exact byte count (bytes_utf8)") {
  auto ascii = try_run("utf8_encode(\"hi\")");
  REQUIRE(ascii.has_value());
  CHECK(ascii->stdout_text == "<bytes 2>\n");

  // "é" is one Unicode scalar but two UTF-8 bytes -- the count must be
  // bytes, not codepoints or characters.
  auto multibyte = try_run("utf8_encode(\"é\")");
  REQUIRE(multibyte.has_value());
  CHECK(multibyte->stdout_text == "<bytes 2>\n");

  auto empty = try_run("utf8_encode(\"\")");
  REQUIRE(empty.has_value());
  CHECK(empty->stdout_text == "<bytes 0>\n");
}

TEST_CASE("run: utf8_decode on a non-Bytes argument is honestly unsupported (bytes_utf8)") {
  // Matches utf8_encode's own existing non-String-argument convention:
  // no fabricated diagnostic without pinned evidence for the error path.
  auto result = try_run("utf8_decode(\"not bytes\")");
  CHECK_FALSE(result.has_value());
}

TEST_CASE("run: utf8_decode on malformed UTF-8 bytes is honestly unsupported (bytes_utf8)") {
  // genia-2026 contract section 6 (docs/design/r26-cpp-data-bridge-
  // contract.md): the malformed-input error path has no shared evidence
  // yet, since Genia source cannot construct arbitrary invalid UTF-8
  // bytes today. Exercised here directly against native_functions::call
  // with a hand-built invalid Bytes value, since no Genia-source-level
  // expression can produce one.
  using genia::native_functions::call;
  using genia::value::Value;
  std::vector<Value> args = {Value::make_bytes(std::string("\xff\xfe"))};
  auto result = call("utf8_decode", args);
  CHECK_FALSE(result.has_value());
}

TEST_CASE("run: r18-legal-key-kind-separation-integer-string.yaml") {
  auto result = try_run(
      "bools = map_put(map_put(map_new(), true, \"bool\"), 1, \"int\")\n"
      "kinds = map_put(map_put(map_new(), \"1\", \"string\"), 1, \"int\")\n"
      "[map_count(bools), map_get(bools, true), map_get(bools, 1), map_count(kinds), "
      "map_get(kinds, \"1\"), map_get(kinds, 1)]\n");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "[2, \"bool\", \"int\", 2, \"string\", \"int\"]\n");
}

TEST_CASE("run: file_mode_basic.genia's source (print 42) still works via the shared pipeline") {
  auto result = try_run("print 42");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "42\n");
}

TEST_CASE("run: assignment introduces a binding visible to later statements only") {
  auto result = try_run("x = 5\nx + 1\n");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "6\n");
}

TEST_CASE("run: referencing an undefined name is the same deterministic error (E24-4)") {
  auto result = try_run("y");
  REQUIRE(result.has_value());
  CHECK(result->stderr_text == "Error: Undefined name: y\n");
  CHECK(result->exit_code == 1);
}

TEST_CASE("run: boolean literals render as true/false, distinct kind from Integer") {
  auto result = try_run("[true, false, true == 1, 1 == true]");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "[true, false, false, false]\n");
}

TEST_CASE("run: map_get on a legal key with no matching entry is unsupported, not a crash") {
  CHECK_FALSE(try_run("map_get(map_new(), \"missing\")").has_value());
}

TEST_CASE("run: map_put/map_get round trip through a native ordered map") {
  auto result = try_run("map_get(map_put(map_new(), \"k\", 7), \"k\")");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "7\n");
}

TEST_CASE("run: string escapes are supported (R26-2 JSON string-escape support)") {
  // Genia source: "a\"b" -- a string literal containing an escaped
  // quote. R26-2's strict JSON string grammar needs the lexer to
  // support standard escapes (see parser.hpp's string-literal escape
  // handling), so this is no longer honestly unsupported.
  auto result = try_run("\"a\\\"b\"");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "\"a\\\"b\"\n");
}

// --- E24-4: Outcomes, lambdas, pattern/case dispatch, pipelines -------

TEST_CASE("run: outcome-err-render.yaml") {
  auto result = try_run("err(\"parse-error\")");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "err(\"parse-error\")\n");
  CHECK(result->exit_code == 0);
}

TEST_CASE("run: outcome-pipeline-err-short-circuit.yaml") {
  auto result = try_run("err(\"bad-number\", {field: \"age\"}) |> ((x) -> x + 1)");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "err(\"bad-number\", {field: \"age\"})\n");
  CHECK(result->exit_code == 0);
}

TEST_CASE("run: lambda-pattern-list-param.yaml") {
  auto result = try_run("map(([a, b]) -> a + b, [[1, 2], [3, 4]])");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "[3, 7]\n");
}

TEST_CASE("run: pattern-map-partial.yaml") {
  auto result = try_run(
      "get_name(r) =\n"
      "  {name} -> name |\n"
      "  _ -> \"unknown\"\n"
      "get_name({name: \"Genia\", version: 1})\n");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "\"Genia\"\n");
}

TEST_CASE("run: pattern-map-partial.yaml -- the wildcard fallback clause") {
  auto result = try_run(
      "get_name(r) = {name} -> name | _ -> \"unknown\"\n"
      "get_name(42)\n");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "\"unknown\"\n");
}

TEST_CASE("run: pipeline-call-shape-basic.yaml") {
  auto result = try_run("inc(x) = x + 1\n1 |> inc\n");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "2\n");
}

TEST_CASE("run: pipeline-map-sum.yaml") {
  auto result = try_run("[1, 2, 3] |> map((x) -> x + 1) |> sum");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "9\n");
}

TEST_CASE("run: error-undefined-name.yaml") {
  auto result = try_run("undefined_name");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text.empty());
  CHECK(result->stderr_text == "Error: Undefined name: undefined_name\n");
  CHECK(result->exit_code == 1);
}

TEST_CASE("run: a user-defined function recurses via a list-rest pattern, like map_acc") {
  // Not one of the pinned cases directly, but exercises the same
  // recursive case-dispatch/list-rest-pattern mechanism global_env.hpp's
  // `map`/`map_acc` relies on, with an ordinary (non-prelude) FuncDef.
  auto result = try_run(
      "sum_list(xs) = [] -> 0 | [x, ..rest] -> x + sum_list(rest)\n"
      "sum_list([1, 2, 3])\n");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "6\n");
}

TEST_CASE("run: a lambda called with the wrong arity is unsupported, never a crash") {
  CHECK_FALSE(try_run("((x) -> x)(1, 2)").has_value());
}

TEST_CASE("run: a case-dispatch function with no matching clause is unsupported") {
  auto result = try_run(
      "only_zero(n) = 0 -> \"zero\"\n"
      "only_zero(5)\n");
  CHECK_FALSE(result.has_value());
}

TEST_CASE("run: map literal with a string key renders identically to an identifier key") {
  auto result = try_run("{\"a\": 1}");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "{a: 1}\n");
}

TEST_CASE("run: a lambda is not itself renderable as a final program result") {
  CHECK_FALSE(try_run("(x) -> x").has_value());
}

// --- E24-6: R20 local open functions -----------------------------------

TEST_CASE("run: r20-gcd-repeated-clauses.yaml -- repeated bare clauses merge into one interface") {
  auto result = try_run(
      "open gcd(a, 0) = a\n"
      "gcd(a, b) = gcd(b, a % b)\n"
      "\n"
      "gcd(48, 18)");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "6\n");
  CHECK(result->exit_code == 0);
}

TEST_CASE(
    "run: r20-gcd-grouped-clause-equivalent.yaml -- the grouped spelling dispatches identically") {
  auto result = try_run(
      "open gcd(a, b) = (a, 0) -> a | (a, b) -> gcd(b, a % b)\n"
      "\n"
      "gcd(48, 18)");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "6\n");
}

TEST_CASE("parse: parse-r20-open-repeated-clauses.yaml -- merges into one OpenFuncDef") {
  auto ast = try_parse(
      "open gcd(a, 0) = a\n"
      "gcd(a, b) = gcd(b, a % b)");
  REQUIRE(ast.has_value());
  CHECK((*ast)["kind"] == "OpenFuncDef");
  CHECK((*ast)["name"] == "gcd");
  CHECK((*ast)["clause_count"] == 2);
}

TEST_CASE("parse: parse-r20-ordinary-funcdef-unaffected.yaml -- an ordinary def stays FuncDef") {
  auto ast = try_parse("square(x) = x * x");
  REQUIRE(ast.has_value());
  CHECK((*ast)["kind"] == "FuncDef");
}

TEST_CASE("lower: r20-open-repeated-clauses.yaml -- lowers to one IrOpenFuncDef") {
  auto ir = try_lower(
      "open gcd(a, 0) = a\n"
      "gcd(a, b) = gcd(b, a % b)");
  REQUIRE(ir.has_value());
  REQUIRE(ir->is_array());
  REQUIRE(ir->size() == 1);
  CHECK((*ir)[0]["node"] == "IrOpenFuncDef");
  CHECK((*ir)[0]["name"] == "gcd");
  CHECK((*ir)[0]["clauses"].size() == 2);
}

TEST_CASE("parse: open-function-redeclaration is unsupported, never a silent second interface") {
  CHECK_FALSE(try_parse("open gcd(a, 0) = a\n"
                        "open gcd(a, b) = a")
                  .has_value());
}

TEST_CASE("parse: a nested open declaration inside a block is unsupported") {
  CHECK_FALSE(try_parse("f(x) = {\n"
                        "  open gcd(a, 0) = a\n"
                        "  gcd(x, 1)\n"
                        "}")
                  .has_value());
}

TEST_CASE("parse: extend/use remain unsupported, never silently misparsed as bare identifiers") {
  // R20 cross-module `extend`/`use` require `multi_file_eval`, out of
  // R24 scope -- these must never succeed as some other, wrong program
  // (e.g. a sequence of bare Var references).
  CHECK_FALSE(try_parse("extend base.get(Database(db), key) = db_get(db, key)").has_value());
  CHECK_FALSE(try_parse("use get from base with db_ext, cache_ext").has_value());
  CHECK_FALSE(try_parse("use get from base").has_value());
}

TEST_CASE("run: a call to an open function with no matching clause is unsupported") {
  CHECK_FALSE(try_run("open f(1) = \"one\"\n"
                      "f(2)")
                  .has_value());
}

TEST_CASE("run: a duplicate open-function clause is unsupported, never silently shadowed") {
  // No diagnostic is implemented for open-function-duplicate-clause; the
  // program still has no renderable final result (the last statement
  // defines a Closure, which display() cannot render), so this stays
  // honestly unsupported rather than a wrong "ok".
  CHECK_FALSE(try_run("open f(0) = 1\n"
                      "f(0) = 2")
                  .has_value());
}

TEST_CASE("run: an ordinary call to an open name is never misparsed as a failed clause attempt") {
  auto result = try_run(
      "open gcd(a, 0) = a\n"
      "gcd(a, b) = gcd(b, a % b)\n"
      "gcd(9, 6)\n"
      "gcd(48, 18)");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "6\n");
}

TEST_CASE("lower: a bare top-level varargs rest pattern is unsupported, not misparsed") {
  CHECK_FALSE(try_lower("open total(x, ..rest) = x").has_value());
}

// --- E24-7: R21 Decimal literal classification + unary minus ----------

TEST_CASE("parse: r21-decimal-dotted-classification.yaml") {
  auto ast = try_parse("1.25");
  REQUIRE(ast.has_value());
  CHECK((*ast)["kind"] == "Literal");
  CHECK((*ast)["value"] == 1.25);
}

TEST_CASE("parse: r21-decimal-equivalent-spelling-exponent-form.yaml") {
  auto dotted = try_parse("1.00");
  auto exponent_form = try_parse("100e-2");
  REQUIRE(dotted.has_value());
  REQUIRE(exponent_form.has_value());
  CHECK((*dotted)["value"] == 1.0);
  CHECK((*exponent_form)["value"] == 1.0);
}

TEST_CASE("parse: r21-huge-integer-source-classification.yaml is unaffected by Decimal support") {
  auto ast = try_parse("123456789012345678901234567890");
  CHECK_FALSE(ast.has_value());  // still unsupported: no safe int64 JSON projection
}

TEST_CASE("parse: leading-dot and trailing-dot forms are rejected, never split") {
  CHECK_FALSE(try_parse("5.").has_value());
  CHECK_FALSE(try_parse(".5").has_value());
}

TEST_CASE("parse: malformed exponents are rejected deterministically") {
  CHECK_FALSE(try_parse("1e").has_value());
  CHECK_FALSE(try_parse("1e+").has_value());
}

TEST_CASE("lower: r21-decimal-dotted-literal-tagged-payload.yaml") {
  auto ir = try_lower("1.25");
  REQUIRE(ir.has_value());
  REQUIRE(ir->size() == 1);
  const auto& value = (*ir)[0]["expr"]["value"];
  CHECK(value["kind"] == "decimal");
  CHECK(value["coefficient"] == "125");
  CHECK(value["exponent"] == "-2");
}

TEST_CASE("lower: r21-decimal-equivalent-spellings-identical-payload.yaml") {
  auto ir = try_lower("1.00\n100e-2");
  REQUIRE(ir.has_value());
  REQUIRE(ir->size() == 2);
  for (const auto& stmt : *ir) {
    CHECK(stmt["expr"]["value"]["coefficient"] == "1");
    CHECK(stmt["expr"]["value"]["exponent"] == "0");
  }
}

TEST_CASE("lower: r21-unary-negative-decimal-tagged-payload.yaml") {
  auto ir = try_lower("-1.25");
  REQUIRE(ir.has_value());
  const auto& expr = (*ir)[0]["expr"];
  CHECK(expr["node"] == "IrUnary");
  CHECK(expr["op"] == "MINUS");
  CHECK(expr["expr"]["value"]["coefficient"] == "125");
  CHECK(expr["expr"]["value"]["exponent"] == "-2");
}

TEST_CASE("lower: r21-slash-remains-ordinary-binary.yaml is unaffected") {
  auto ir = try_lower("10 / 2");
  REQUIRE(ir.has_value());
  CHECK((*ir)[0]["expr"]["node"] == "IrBinary");
  CHECK((*ir)[0]["expr"]["op"] == "SLASH");
}

void check_run_stdout(const std::string& source, const std::string& expected_stdout) {
  auto result = genia::engine::try_run(source);
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == expected_stdout);
}

TEST_CASE("run: canonical Decimal rendering matches R23 section 2.2 fixed/scientific boundary") {
  check_run_stdout("1.25", "1.25\n");
  check_run_stdout("1e3", "1000.0\n");
  check_run_stdout("100e-2", "1.0\n");
  check_run_stdout("5.00001", "5.00001\n");
  check_run_stdout("0.000001", "0.000001\n");  // adjusted_exponent == -6: still fixed
  check_run_stdout("0.0000001", "1.0e-7\n");   // adjusted_exponent == -7: scientific
  check_run_stdout("123456789012345678901.5",
                   "123456789012345678901.5\n");  // adjusted_exponent == 20: still fixed
  check_run_stdout("1234567890123456789012.5",
                   "1.2345678901234567890125e+21\n");  // adjusted_exponent == 21: scientific
}

TEST_CASE("run: unary minus negates an Integer or Decimal literal") {
  check_run_stdout("-5", "-5\n");
  check_run_stdout("-1.25", "-1.25\n");
  check_run_stdout("--5", "5\n");
  check_run_stdout("5 - 3", "2\n");    // binary minus unaffected
  check_run_stdout("1 + -5", "-4\n");  // unary minus as a binary operand
}

TEST_CASE("run: r18-equality-exact-int-float-bridge.yaml -- Integer/Decimal numeric equality") {
  // Regression: enabling Decimal literals without this bridge silently
  // turned this previously-unsupported case into a wrong `ok` result
  // (every cross-kind comparison returning false) -- caught by running
  // genia-2026's full shared spec corpus, not just this slice's own
  // pinned evidence.
  auto result = try_run(
      "exact = 9007199254740993\n"
      "nearby = 9007199254740992.0\n"
      "[1 == 1.0, 1.0 == 1, 1 == 1.5, 1.5 == 1, 2 == 2.0, exact == nearby, nearby == exact, "
      "9007199254740992 == nearby]");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "[true, true, false, false, true, false, false, true]\n");
}

TEST_CASE("run: r18-map-structural-equality.yaml's Integer/Decimal mapped-value case") {
  auto result = try_run("{\"k\": 1} == {\"k\": 1.0}");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "true\n");
}

// --- E24-7 increment 2: Rational construction + `!=` --------------------

TEST_CASE("run: r22-rational-construction.yaml") {
  auto result = try_run(
      "[rational(2, 4), rational(-2, -4), rational(2, -4), rational(2, 2), "
      "rational(2, 2) == 1]");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "[1/2, 1/2, -1/2, 1, true]\n");
}

TEST_CASE("run: rational(...) with a zero denominator is unsupported, never a crash") {
  CHECK_FALSE(try_run("rational(1, 0)").has_value());
}

TEST_CASE("run: rational(...) requires Integer arguments") {
  CHECK_FALSE(try_run("rational(1.5, 2)").has_value());
}

TEST_CASE("run: r22-exact-family-equality.yaml -- Integer/Decimal/Rational mathematical equality") {
  auto result =
      try_run("[1 == 1.0, 1.0 == 1.00, 1 == rational(2, 2), rational(1, 2) == 0.5, 1 != 2]");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "[true, true, true, true, true]\n");
}

TEST_CASE("run: != is the logical negation of ==, verified directly against the reference host") {
  auto result = try_run("[1 != 2, 1 != 1, 1 != 1.0]");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "[true, false, false]\n");
}

TEST_CASE("run: r22-exact-arithmetic-promotion-lattice.yaml") {
  auto result = try_run(
      "[1 + 2, 1.5 + 0.5, rational(1, 2) + rational(1, 3), rational(1, 2) + rational(1, 2), "
      "1 + rational(1, 2), -rational(1, 2)]");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "[3, 2.0, 5/6, 1, 3/2, -1/2]\n");
}

TEST_CASE("run: r22-exact-division-required-proofs.yaml") {
  auto result = try_run("[6 / 3, 1 / 2, 1 / 3, 1.0 / 2, 1.0 / 3, (1 / 3) * 3]");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "[2, 1/2, 1/3, 0.5, 1/3, 1]\n");
}

TEST_CASE("run: r22-exact-floor-remainder.yaml stays Integer for Integer/Integer operands") {
  auto result = try_run("[7 % 3, -7 % 3, 7 % -3, -7 % -3, 6 % 3, -6 % 3]");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "[1, 2, -2, -1, 0, 0]\n");
}

TEST_CASE("run: Decimal-only +/-/* retains Decimal even for an integral result") {
  auto result = try_run("[2.0 * 3, 1.25 - 0.05, 2 - 2.0]");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "[6.0, 1.2, 0.0]\n");
}

TEST_CASE("run: Decimal division producing a non-terminating quotient falls back to Rational") {
  auto result = try_run("1.0 / 7");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "1/7\n");
}

TEST_CASE("run: Rational division and floor-remainder") {
  auto result = try_run("[rational(1, 2) / rational(1, 3), rational(7, 2) % 2]");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "[3/2, 3/2]\n");
}

TEST_CASE("run: exact division/remainder by zero is unsupported, never a crash") {
  CHECK_FALSE(try_run("1 / 0").has_value());
  CHECK_FALSE(try_run("1 % 0").has_value());
  CHECK_FALSE(try_run("1.0 / 0").has_value());
  CHECK_FALSE(try_run("rational(1, 2) / 0").has_value());
}

TEST_CASE("run: r22-exact-family-and-float64-ordering.yaml's exact-family <, <=, >, >= cases") {
  // The pinned yaml case also exercises float64(...), a further E24-7
  // increment; this covers exactly its Integer/Decimal/Rational subset.
  auto result = try_run(
      "[1 < rational(3, 2), rational(1, 2) <= rational(1, 2), "
      "rational(2, 3) > rational(1, 2), 1.5 >= 1]");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "[true, true, true, true]\n");
}

TEST_CASE(
    "run: ordered comparison across Integer/Decimal/Rational compares by mathematical value") {
  auto result = try_run("[1.5 < 2, 2 < 1.5, 1.5 <= 1.5, 1 < 1, 1 <= 1, rational(1, 3) < 0.34]");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "[true, false, true, false, true, true]\n");
}

TEST_CASE("run: comparison operators are unsupported for non-exact-family operands") {
  CHECK_FALSE(try_run("true < false").has_value());
  CHECK_FALSE(try_run("\"a\" < \"b\"").has_value());
}

// --- E24-7 increment 7: Float64 comparison + numeric map keys --------

TEST_CASE("run: Float64 equality uses one exact mathematical-value relation") {
  check_run_stdout(
      "[float64(1) == float64(1), float64(1) != float64(2), "
      "float64(1) == 1, 1 == float64(1), float64(1.5) == 1, "
      "float64(0.1) == 0.1, float64(0.5) == rational(1, 2)]",
      "[true, true, true, true, false, false, true]\n");
}

TEST_CASE("run: Float64 ordering bridges exact operands symmetrically without rounding") {
  check_run_stdout(
      "[float64(1) < 2, 2 > float64(1), rational(1, 2) < float64(1), "
      "float64(1) >= rational(1, 2), float64(0.5) <= 0.5, "
      "0.1 < float64(0.1), float64(0.1) > 0.1]",
      "[true, true, true, true, true, true, true]\n");
}

TEST_CASE("run: Float64 signed zero has IEEE value equality and ordering") {
  check_run_stdout(
      "[float64(0) == -float64(0), -float64(0) == 0, "
      "float64(0) <= -float64(0), float64(0) >= -float64(0), "
      "float64(0) < -float64(0), float64(0) > -float64(0)]",
      "[true, true, true, true, false, false]\n");
}

TEST_CASE("unit: Float64 NaN is unequal and unordered, including against itself") {
  using genia::value::Value;
  const Value nan = Value::make_float64(std::numeric_limits<double>::quiet_NaN());
  const Value one = Value::make_integer(genia::bignum::Integer::from_u64(1));
  CHECK_FALSE(genia::equality::structural_equal(nan, nan));
  CHECK_FALSE(genia::equality::structural_equal(nan, one));
  CHECK_FALSE(genia::equality::structural_equal(one, nan));
  CHECK(genia::equality::numeric_compare(nan, nan) == genia::equality::NumericOrder::Unordered);
  CHECK(genia::equality::numeric_compare(nan, one) == genia::equality::NumericOrder::Unordered);
  CHECK(genia::equality::numeric_compare(one, nan) == genia::equality::NumericOrder::Unordered);
}

TEST_CASE("unit: Float64 infinities use IEEE value equality and ordering") {
  using genia::equality::NumericOrder;
  using genia::value::Value;
  const Value positive = Value::make_float64(std::numeric_limits<double>::infinity());
  const Value negative = Value::make_float64(-std::numeric_limits<double>::infinity());
  const Value one = Value::make_integer(genia::bignum::Integer::from_u64(1));
  CHECK(genia::equality::structural_equal(positive, positive));
  CHECK(genia::equality::structural_equal(negative, negative));
  CHECK_FALSE(genia::equality::structural_equal(positive, negative));
  CHECK(genia::equality::numeric_compare(negative, one) == NumericOrder::Less);
  CHECK(genia::equality::numeric_compare(one, positive) == NumericOrder::Less);
}

TEST_CASE("run: equal cross-kind numeric map keys share every operation and preserve order") {
  check_run_stdout(
      "m = map_put(map_put(map_new(), 1, \"one\"), \"b\", \"two\")\n"
      "replaced = map_put(m, float64(1), \"ONE\")\n"
      "removed = map_remove(replaced, 1.0)\n"
      "[map_get(m, 1.0), map_get(m, rational(2, 2)), map_has?(m, float64(1)), "
      "map_count(replaced), map_items(replaced), map_count(removed), map_has?(removed, 1)]",
      "[\"one\", \"one\", true, 2, [[float64(1.0), \"ONE\"], [\"b\", \"two\"]], 1, false]\n");
}

TEST_CASE("run: unequal nearby exact and Float64 map keys remain distinct") {
  check_run_stdout(
      "m = map_put(map_put(map_new(), 0.1, \"exact\"), float64(0.1), \"binary\")\n"
      "[map_count(m), map_get(m, 0.1), map_get(m, float64(0.1))]",
      "[2, \"exact\", \"binary\"]\n");
}

TEST_CASE("unit: NaN is not a legal map key") {
  const auto nan = genia::value::Value::make_float64(std::numeric_limits<double>::quiet_NaN());
  CHECK_FALSE(genia::equality::map_key_encoding_checked(nan).has_value());
}

TEST_CASE("run: `+`/`-` bind tighter than `<`/`<=`/`>`/`>=`, which bind tighter than `==`/`!=`") {
  // Verified directly against genia-2026's src/genia/parser.py
  // PRECEDENCE table (EQEQ/NE=30 < LT/LE/GT/GE=40 < PLUS/MINUS=50).
  auto result = try_run("[1 + 1 < 3, 1 < 2 == true, 1 == 2 + 3, 1 == 1 + 0]");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "[true, true, false, true]\n");
}

// --- E24-7 increment 8: R23 numeric field-format specs ------------

TEST_CASE("run: numeric alignment uses the full canonical rendered atom") {
  check_run_stdout(
      "[format(\"{n:<8}\", {n: 3.5}), format(\"{n:>8}\", {n: 3/4}), "
      "format(\"{n:^14}\", {n: float64(1.5)}), format(\"{n:<3}\", {n: 3/4})]",
      "[\"3.5     \", \"     3/4\", \" float64(1.5) \", \"3/4\"]\n");
}

TEST_CASE("run: zero-padding is sign-aware and limited to plain numeral atoms") {
  check_run_stdout("[format(\"{n:06}\", {n: 3.5}), format(\"{n:06}\", {n: -3.5})]",
                   "[\"0003.5\", \"-003.5\"]\n");

  for (const std::string& source : {
           "format(\"{n:06}\", {n: 3/4})",
           "format(\"{n:010}\", {n: float64(1.5)})",
           "format(\"{n:030}\", {n: 12345678901234567890123.5})",
       }) {
    auto result = try_run(source);
    REQUIRE(result.has_value());
    CHECK(result->stdout_text.empty());
    CHECK(result->stderr_text.find("Error: format-error:") == 0);
    CHECK(result->exit_code == 1);
  }
}

TEST_CASE("run: grouping affects only the integer portion of plain numeral atoms") {
  check_run_stdout("format(\"{n:,}\", {n: 1234.5})", "\"1,234.5\"\n");

  for (const std::string& source : {
           "format(\"{n:,}\", {n: 12345/7})",
           "format(\"{n:,}\", {n: float64(1234.5)})",
           "format(\"{n:,}\", {n: 12345678901234567890123.5})",
       }) {
    auto result = try_run(source);
    REQUIRE(result.has_value());
    CHECK(result->stderr_text.find("Error: format-error:") == 0);
    CHECK(result->exit_code == 1);
  }
}

TEST_CASE("run: Decimal precision uses exact coefficient/exponent half-up rounding") {
  check_run_stdout(
      "[format(\"{n:.2}\", {n: 1.005}), format(\"{n:.0}\", {n: -12.5}), "
      "format(\"{n:.0}\", {n: 12.5}), format(\"{n:.4}\", {n: 3.5})]",
      "[\"1.01\", \"-13\", \"13\", \"3.5000\"]\n");
}

TEST_CASE("run: Rational precision rounds the exact mathematical ratio") {
  check_run_stdout(
      "[format(\"{n:.2}\", {n: 1/3}), format(\"{n:.2}\", {n: 1/8}), "
      "format(\"{n:.2}\", {n: -7/4}), format(\"{n:.0}\", {n: 5/2})]",
      "[\"0.33\", \"0.13\", \"-1.75\", \"3\"]\n");
}

TEST_CASE("run: Float64 precision rounds the exact represented dyadic value") {
  check_run_stdout(
      "[format(\"{n:.2}\", {n: float64(2.675)}), "
      "format(\"{n:.2}\", {n: float64(0.875)})]",
      "[\"2.67\", \"0.88\"]\n");
}

TEST_CASE("unit: precision rejects non-finite Float64 with a normalized format diagnostic") {
  using genia::value::Value;
  auto fields = std::make_shared<genia::value::OrderedMap>();
  const Value key = Value::make_string("n");
  const auto key_encoding = genia::equality::map_key_encoding_checked(key);
  REQUIRE(key_encoding.has_value());
  fields->put(*key_encoding, key, Value::make_float64(std::numeric_limits<double>::quiet_NaN()));
  CHECK_THROWS(genia::native_functions::call(
      "format", {Value::make_string("{n:.2}"), Value::make_map(fields)}));
}

TEST_CASE("run: Integer formatting remains correct and canonical numeric display is unchanged") {
  check_run_stdout(
      "[format(\"{n:06}\", {n: -12}), format(\"{n:,}\", {n: 1234567}), "
      "format(\"{n:.2}\", {n: 12}), 3.5, 3/4, float64(1.5)]",
      "[\"-00012\", \"1,234,567\", \"12.00\", 3.5, 3/4, float64(1.5)]\n");
}

// --- E24-7 increment 9: R23 strict JSON numeric boundary -----------

TEST_CASE("run: R23 stable Decimal encodes as its exact canonical JSON number", "[e24-7-json]") {
  // spec/eval/r23-json-encode-decimal-stable.yaml
  check_run_stdout("unwrap_or(\"\", json_encode(0.1))", "\"0.1\"\n");
}

TEST_CASE("run: R23 unstable Decimal JSON encoding returns the normalized range reason",
          "[e24-7-json]") {
  // spec/eval/r23-json-encode-decimal-unstable-rejected.yaml
  check_run_stdout(
      "reason(result) =\n"
      "  err(why, _) -> display(why) |\n"
      "  _ -> \"unexpected\"\n"
      "reason(json_encode(0.1000000000000000000001))",
      "\"json_number_out_of_range\"\n");
}

TEST_CASE("run: R23 finite Float64 JSON encoding uses canonical shortest-roundtrip text",
          "[e24-7-json]") {
  // spec/eval/r23-json-encode-float64-finite.yaml
  check_run_stdout("unwrap_or(\"\", json_encode(float64(-123.456)))", "\"-123.456\"\n");
}

TEST_CASE("run: R23 non-terminating Rational JSON encoding is rejected without approximation",
          "[e24-7-json]") {
  // spec/eval/r23-json-encode-rational-nonterminating-rejected.yaml
  check_run_stdout(
      "reason(result) =\n"
      "  err(why, _) -> display(why) |\n"
      "  _ -> \"unexpected\"\n"
      "reason(json_encode(1 / 3))",
      "\"unsupported_json_value\"\n");
}

TEST_CASE("run: R23 terminating stable Rational encodes as an exact JSON Decimal number",
          "[e24-7-json]") {
  // spec/eval/r23-json-encode-rational-terminating.yaml
  check_run_stdout("unwrap_or(\"\", json_encode(1 / 4))", "\"0.25\"\n");
}

TEST_CASE("run: R23 terminating Rational JSON round trip decodes to an equal Decimal",
          "[e24-7-json]") {
  // spec/eval/r23-json-round-trip-rational-terminating-cross-kind-equality.yaml
  check_run_stdout(
      "encoded = unwrap_or(\"\", json_encode(3 / 8))\n"
      "decoded = unwrap_or(0, json_decode(encoded)) |> representation_match(\"json\") |> "
      "unwrap_or(0)\n"
      "[encoded, decoded, decoded == 3 / 8]",
      "[\"0.375\", 0.375, true]\n");
}

TEST_CASE("unit: R23 strict JSON enforces the safe Integer interval", "[e24-7-json]") {
  using genia::strict_json::Error;
  using genia::value::Value;
  auto boundary = genia::bignum::Integer::from_unsigned_decimal("9007199254740991");
  auto outside = genia::bignum::Integer::from_unsigned_decimal("9007199254740992");
  REQUIRE(boundary.has_value());
  REQUIRE(outside.has_value());
  CHECK(genia::strict_json::encode_value(Value::make_integer(*boundary)).value.has_value());
  CHECK(
      genia::strict_json::encode_value(Value::make_integer(boundary->negate())).value.has_value());
  CHECK(genia::strict_json::encode_value(Value::make_integer(*outside)).failure.error ==
        Error::NumberOutOfRange);
  CHECK(genia::strict_json::decode_number("-9007199254740992").failure.error ==
        Error::NumberOutOfRange);
}

TEST_CASE("unit: R23 strict JSON decodes fraction tokens lexically as exact Decimal",
          "[e24-7-json]") {
  using genia::strict_json::Error;
  auto decoded = genia::strict_json::decode_number("0.1");
  REQUIRE(decoded.value.has_value());
  CHECK(decoded.value->kind == genia::value::Kind::Decimal);
  CHECK(decoded.value->decimal_coefficient.to_decimal_string() == "1");
  CHECK(decoded.value->decimal_exponent == -1);
  CHECK(genia::strict_json::decode_number("0.1000000000000000000001").failure.error ==
        Error::NumberOutOfRange);
}

TEST_CASE("unit: R23 strict JSON rejects non-finite Float64 values", "[e24-7-json]") {
  using genia::strict_json::Error;
  using genia::value::Value;
  for (double number :
       {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(),
        -std::numeric_limits<double>::infinity()}) {
    CHECK(genia::strict_json::encode_value(Value::make_float64(number)).failure.error ==
          Error::NumberOutOfRange);
  }
}

// --- R26-2: full json_strict decode/encode (objects, arrays, strings,
// Unicode, limits, layout) -------------------------------------------

TEST_CASE("unit: R26-2 json_strict decodes objects/arrays/booleans/null", "[r26-2-json]") {
  auto decoded = genia::strict_json::decode_document(R"({"a":1,"b":[true,false,null]})");
  REQUIRE(decoded.value.has_value());
  REQUIRE(decoded.value->kind == genia::value::Kind::Map);
  const auto* a = decoded.value->map->get(
      genia::equality::map_key_encoding(genia::value::Value::make_string("a")));
  REQUIRE(a != nullptr);
  CHECK(a->kind == genia::value::Kind::Integer);
  const auto* b = decoded.value->map->get(
      genia::equality::map_key_encoding(genia::value::Value::make_string("b")));
  REQUIRE(b != nullptr);
  REQUIRE(b->kind == genia::value::Kind::List);
  CHECK(b->list_items->size() == 3);
  CHECK((*b->list_items)[0].boolean == true);
  CHECK((*b->list_items)[1].boolean == false);
  CHECK((*b->list_items)[2].kind == genia::value::Kind::Outcome);
  CHECK((*b->list_items)[2].outcome_is_none);
}

TEST_CASE("unit: R26-2 json_strict rejects a leading BOM", "[r26-2-json]") {
  using genia::strict_json::Error;
  auto decoded = genia::strict_json::decode_document("\xEF\xBB\xBF{}");
  CHECK(decoded.failure.error == Error::InvalidJson);
}

TEST_CASE("unit: R26-2 json_strict rejects duplicate object keys with the key in context",
          "[r26-2-json]") {
  using genia::strict_json::Error;
  auto decoded = genia::strict_json::decode_document(R"({"a":1,"a":2})");
  CHECK(decoded.failure.error == Error::DuplicateKey);
  CHECK(decoded.failure.key == "a");
}

TEST_CASE("unit: R26-2 json_strict rejects a lone surrogate scalar in a string", "[r26-2-json]") {
  using genia::strict_json::Error;
  auto decoded = genia::strict_json::decode_document(R"("\ud800")");
  CHECK(decoded.failure.error == Error::InvalidUnicode);
  auto paired = genia::strict_json::decode_document(R"("😀")");
  REQUIRE(paired.value.has_value());
  CHECK(paired.value->text == "\xF0\x9F\x98\x80");
}

TEST_CASE("unit: R26-2 json_strict decode/encode nesting is bounded at 128 containers",
          "[r26-2-json]") {
  using genia::strict_json::Error;
  std::string n128(128, '[');
  n128 += "1";
  n128.append(128, ']');
  auto ok128 = genia::strict_json::decode_document(n128);
  CHECK(ok128.value.has_value());
  const std::string n129 = "[" + n128 + "]";
  auto fail129 = genia::strict_json::decode_document(n129);
  CHECK(fail129.failure.error == Error::NestingTooDeep);
}

TEST_CASE("unit: R26-2 json_strict encode sorts keys by code point and indents 2 spaces",
          "[r26-2-json]") {
  auto map = std::make_shared<genia::value::OrderedMap>();
  for (const auto& key : {"b", "a", "Z", "z", "A"}) {
    auto key_value = genia::value::Value::make_string(key);
    map->put(genia::equality::map_key_encoding(key_value), key_value,
             genia::value::Value::make_integer(genia::bignum::Integer::from_u64(1)));
  }
  auto encoded = genia::strict_json::encode_value(genia::value::Value::make_map(map));
  REQUIRE(encoded.value.has_value());
  CHECK(encoded.value->text ==
        "{\n  \"A\": 1,\n  \"Z\": 1,\n  \"a\": 1,\n  \"b\": 1,\n  \"z\": 1\n}");
}

TEST_CASE("unit: R26-2 json_strict encode escapes control characters but not '/'", "[r26-2-json]") {
  auto encoded =
      genia::strict_json::encode_value(genia::value::Value::make_string(std::string("a\tb\nc\001"
                                                                                    "d/e")));
  REQUIRE(encoded.value.has_value());
  CHECK(encoded.value->text == "\"a\\tb\\nc\\u0001d/e\"");
}

TEST_CASE("R10 literal snapshots preserve identity, precedence, empty and missing") {
  auto result = try_run(
      R"genia(p = config_provider([{kind: quote(values), values: {K: "", X: "x"}}, {kind: quote(values), values: {K: "shadow"}}]) |> unwrap_or(none)
[display(p), debug_repr(p), p == p, config_get(p, "K"), config_get(p, "X"), config_get(p, "Y")])genia");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text ==
        "[\"<config-provider>\", \"<config-provider>\", true, some(\"\"), some(\"x\"), "
        "none(\"config-missing\")]\n");
}

TEST_CASE("R10 config_get, config_provider and config_view raise reference misuse errors") {
  struct Case {
    const char* source;
    const char* stderr_text;
  };
  const Case cases[] = {
      {"provider = config_provider([]) |> unwrap_or(none)\nconfig_get(provider, \"SENSITIVE\\u0000KEY\")",
       "Error: config_get expected a non-empty configuration key string without NUL, received string\n"},
      {"config_provider([{kind: quote(values), values: {SENSITIVE_KEY: 42}}])",
       "Error: config_provider expected valid string keys and string values at source index 0\n"},
      {"provider = config_provider([]) |> unwrap_or(none)\nconfig_view(provider, \"PREFIX_SENTINEL\\u0000HIDDEN\")",
       "Error: config_view expected a prefix string without NUL, received string\n"},
      {"provider = config_provider([]) |> unwrap_or(none)\nconfig_get_or(provider, \"MISSING\", 42)",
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

TEST_CASE("R10 config_get_or calls the fallback only when the key is missing") {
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

TEST_CASE("R10 config_view captures provider and exact prefix as an ordinary callable") {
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

TEST_CASE("Postfix calls apply to a call result, including config_view lookups") {
  // A named function returning a lambda is not yet callable through its result
  // in this host (even via an intermediate binding), so chain lambdas instead.
  auto result = try_run(R"genia(provider = config_provider([{kind: quote(values), values: {SERVER_PORT: "8080"}}]) |> unwrap_or(none)
[((a) -> (b) -> (c) -> a + b + c)(1)(2)(3), config_view(provider, "SERVER_")("PORT")])genia");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "[6, some(\"8080\")]\n");
}

TEST_CASE("R13 config_args normalizes pairs and rejects collisions atomically") {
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

TEST_CASE("R13 config_args receives command arguments after the CLI separator") {
  auto response = genia::adapter::handle_cli(
      "args",
      {{"argv",
        {"-c", "config_args(argv())", "--", "--server-port", "8080", "--", "input.jsonl"}}});
  REQUIRE(response);
  CHECK(response->dump().find("SERVER_PORT") != std::string::npos);
}

TEST_CASE("R13 config_standard rejects malformed arguments before acquisition") {
  auto result = try_run(R"(config_standard({}, ["--bad_name", "value"]))");
  REQUIRE(result);
  CHECK(result->stdout_text ==
        "err(\"config-source-invalid\", {source_kind: arguments, stage: parse})\n");
  auto invalid = try_run(R"(config_standard({}, ["--bad_name"], ""))");
  REQUIRE(invalid);
  CHECK(invalid->stderr_text ==
        "Error: config_standard expected a non-empty dotenv path string without NUL\n");
}

#include <unistd.h>

#include <fstream>

#include "../src/config_host.hpp"

namespace {
/// Isolate configuration from process state and restore callbacks on assertion failure.
struct ConfigFixture {
  genia::config::Host saved = genia::config::host;
  int environments = 0, reads = 0;
  std::string bytes, path;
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
  ~ConfigFixture() { genia::config::host = saved; }

  /// Assert exact observable output including absence of diagnostics.
  void output(const std::string& source, const std::string& expected) {
    auto result = try_run(source);
    REQUIRE(result);
    CHECK(result->stderr_text.empty());
    CHECK(result->exit_code == 0);
    CHECK(result->stdout_text == expected + "\n");
  }
  const std::string standard = R"(config_standard({}, []))";
};
}  // namespace

TEST_CASE_METHOD(ConfigFixture, "R13 snapshots precedence and exact path") {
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

TEST_CASE_METHOD(ConfigFixture, "R13 snapshots temporary dotenv grammar") {
  char file[] = "/tmp/genia-env-XXXXXX";
  int fd = mkstemp(file);
  REQUIRE(fd >= 0);
  close(fd);
  struct Cleanup {
    const char* file;
    ~Cleanup() { unlink(file); }
  } cleanup{file};
  std::ofstream(file, std::ios::binary)
      << "\xEF\xBB\xBF \t# ignored\r\n\t\r\n _1 \t= plain text \t# ignored\r\n"
         "A=' \\n# ' #tail\na=\"\\\\\\\"\\n\\r\\t\"#tail\nB=#comment\nC=\nD=${A}";
  genia::config::host.dotenv = [&](const std::string& name) {
    if (name != ".env") throw std::runtime_error("unexpected");
    std::ifstream in(file, std::ios::binary);
    return std::optional(std::string(std::istreambuf_iterator<char>(in), {}));
  };
  output(
      R"(p=config_provider([{kind:quote(dotenv),path:".env",required:true}]) |> unwrap_or(none)
[config_get(p,"_1"),config_get(p,"A"),config_get(p,"a"),config_get(p,"B"),config_get(p,"C"),config_get(p,"D")])",
      R"([some("plain text"), some(" \\n# "), some("\\\"\n\r\t"), some(""), some(""), some("${A}")])");
}

TEST_CASE_METHOD(ConfigFixture, "R13 snapshots reject invalid grammar without disclosure") {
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

TEST_CASE_METHOD(ConfigFixture, "R13 snapshots validate before acquiring") {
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

TEST_CASE_METHOD(ConfigFixture, "R13 snapshots normalize missing and failed sources") {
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

TEST_CASE_METHOD(ConfigFixture, "R13 pipe constructs a local provider in the map lambda") {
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

namespace {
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
}  // namespace

TEST_CASE("R10 protected rendering and rejection") {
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

TEST_CASE("R10 protected purpose and view validation") {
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

TEST_CASE("R10 protected identity matching and transport") {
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

TEST_CASE("R10 protected defaults are lazy and preserve Outcomes") {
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

TEST_CASE("R10 protected rejection precedence and diagnostics") {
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

TEST_CASE("R10 protected Sheet key precedence and CSV") {
  check_protected(R"(render_csv(sheet([["k",[t]]])))",
                  "protected-value: render-csv cell at row 0, column 0", true);
  check_protected("sheet([[t,[1]]])", "protected values cannot be Sheet column names", true);
  check_protected(R"(inner_join("k","k",sheet([["k",[]]]),sheet([["k",[[a]]]])))",
                  "protected-value: inner-join key at left row 0", true);
  check_protected(R"(inner_join("k","k",sheet([["k",[t]]]),sheet([["k",[nil]]])))",
                  "inner_join expected a legal key at left row 0", true);
}

TEST_CASE("E32 Templates lift conversions and preserve contextual Outcomes") {
  check_protected(
      R"(pattern Port(value) = refinement_match((n) -> n > 0 && n <= 65535, value)
[some("8080",{k:1}) |> parse_int |> Port, some(0) |> Port, some(2,{k:1}) |> ((n)->n+1), none("x",{k:1}) |> upper, err("e",{k:1}) |> upper, some(1) |> some?])",
      R"gen([some(8080), none("refinement-mismatch"), some(3, {k: 1}), none("x", {k: 1}), err("e", {k: 1}), true])gen");
  check_protected(R"(some(["8080"]) |> each((x)->x) |> collect)", R"(["8080"])");
}

TEST_CASE("E32 Templates preserve protected identity and case fallthrough") {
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

TEST_CASE("E32 Templates reject non-boolean predicates") {
  check_protected("refinement_match((x)->x,1)",
                  "refinement_match predicate must return bool, received int", true);
  check_protected("refinement_match((x)->x,t)",
                  "refinement_match predicate must return bool, received protected", true);
}

TEST_CASE("E32 Templates collect ordered record diagnostics") {
  check_protected(
      R"(v(r)=validate_record(r,{name:(x)->validate_required("name",x)})
c=validate_each([{name:"Ada"},none("blank_line"),{id:9}],v) |> collect_validated
[c("clean"),c("diagnostics")])",
      R"gen([[{name: "Ada"}], [{index: 1, kind: skipped, reason: "blank_line", context: none("nil")}, {index: 2, kind: error, reason: record_validation_failed, context: some({diagnostics: [{field: "name", status: error, reason: "missing required field", context: {field: "name", reason: "missing required field"}}]})}]])gen");
}

TEST_CASE("E32 Templates keep protected record fields and lift map entries") {
  check_protected(R"(v(r)=validate_record(r,{name:(x)->validate_required("name",x)})
{clean:v({name:t}), matched:protected_match("secret",t) |> some?})",
                  "{clean: some({name: <protected>}), matched: true}");
}

TEST_CASE("E32 Templates dispatch context-free Outcome patterns inside list arms") {
  check_protected(R"(f(x)=[some(v),err(e)] -> [v,e] | _ -> 0
f([some(1,{k:2}),err("e",{k:1})]))",
                  R"([1, "e"])");
}

TEST_CASE("A call never continues across a newline, matching the reference") {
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

TEST_CASE("Configuration views are distinct identity-bearing callables") {
  auto result = try_run(R"genia(p = config_provider([{kind: quote(values), values: {A_X: "1", B_X: "2"}}]) |> unwrap_or(none)
a = config_view(p, "A_")
[a == a, a == config_view(p, "A_"), a == config_view(p, "B_"), a == secret_view(p, "A_", quote(use)), print == print])genia");
  REQUIRE(result.has_value());
  CHECK(result->stdout_text == "[true, false, false, false, true]\n");
}

TEST_CASE_METHOD(ConfigFixture, "Environment snapshots with malformed UTF-8 answer unsupported") {
  // The reference decodes such entries with surrogate escapes, and later
  // behaviour is host-specific (replacement output, internal length errors),
  // so this host refuses the snapshot rather than approximate it.
  for (auto entry : {genia::config::Source{{"A", "ok"}, {"B", "a\xff" "b"}},
                     genia::config::Source{{"A", "ok"}, {"B\xfe", "v"}},
                     genia::config::Source{{"A", "ok"}, {"B", "\xed\xa0\x80"}}}) {
    genia::config::host.environment = [entry] { return entry; };
    CHECK_FALSE(try_run(R"(p = config_provider([{kind: quote(environment)}]) |> unwrap_or(none)
config_get(p, "A"))").has_value());
    CHECK_FALSE(try_run(R"(config_standard({}, []) |> unwrap_or(none) |> ((p) -> config_get(p, "A")))")
                    .has_value());
  }
  genia::config::host.environment = [] { return genia::config::Source{{"A", "ok"}}; };
  output(R"(p = config_provider([{kind: quote(environment)}]) |> unwrap_or(none)
config_get(p, "A"))", R"(some("ok"))");
}
