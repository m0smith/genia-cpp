// Exercise the R31 relational Sheet boundary through native callbacks and the adapter.
#include <algorithm>
#include <functional>
#include <iostream>
#include <limits>
#include <set>
#include <string>
#include <vector>

#include "../src/adapter.hpp"
#include "../src/sheet.hpp"

namespace {
using genia::flow::Invoke;
using genia::protocol::json;
using genia::sheet::Kind;
using genia::sheet::Value;
using genia::value::FlowError;
using genia::value::UnsupportedError;

// Report each independent check so that RED failures and controls are visible.
bool check(bool condition, std::string_view description) {
  std::cout << (condition ? "PASS " : "FAIL ") << description << '\n';
  return condition;
}

// Create an exact nonnegative Integer for the synthetic fixtures.
Value integer(size_t number) {
  return Value::make_integer(genia::bignum::Integer::from_u64(number));
}

// Build a valid one-column Sheet through the existing native constructor.
Value one_column(std::string name, std::vector<Value> cells) {
  return genia::sheet::construct(Value::make_list({Value::make_list(
      {Value::make_string(std::move(name)), Value::make_list(std::move(cells))})}));
}

// Exercise the selected fixed-arity Sheet native with an injectable raw invoker.
Value call(std::string_view name, const std::vector<Value>& args, const Invoke& invoke = Invoke{}) {
  return genia::sheet::dispatch(name, name, args, invoke);
}

// Run a check without letting one native failure skip subsequent observations.
bool native_check(std::string_view description, const std::function<bool()>& test) {
  try {
    return check(test(), description);
  } catch (const FlowError& error) {
    std::cout << "  Observed error: " << error.message << '\n';
  } catch (const UnsupportedError&) {
    std::cout << "  Observed unsupported\n";
  }
  return check(false, description);
}

// Verify exact diagnostics and the mark that survives an enclosing pipeline.
bool marked_error(std::string_view name, const std::vector<Value>& args, std::string_view message,
                  const Invoke& invoke = Invoke{}) {
  try {
    (void)call(name, args, invoke);
  } catch (const FlowError& error) {
    if (error.preserve_pipeline && error.message == message) return true;
    std::cout << "  Observed error: " << error.message << " (marked=" << error.preserve_pipeline
              << ")\n";
  } catch (const UnsupportedError&) {
    std::cout << "  Observed unsupported\n";
  }
  return false;
}

// Replay source through ordinary protocol admission. Successful fixtures display
// one value and the adapter terminates its output with a newline.
bool eval(std::string_view description, std::string_view source, std::string_view output,
          std::string_view error = "") {
  const json request = {{"protocol_version", "1"},
                        {"case_id", description},
                        {"operation", "eval"},
                        {"input", {{"source", source}, {"stdin", nullptr}, {"argv", nullptr}}}};
  const auto response = genia::adapter::handle_request(request.dump());
  const std::string stdout_text = output.empty() ? "" : std::string(output) + "\n";
  const json expected = {
      {"stdout", stdout_text}, {"stderr", error}, {"exit_code", error.empty() ? 0 : 1}};
  const bool matches =
      response && (*response)["status"] == "ok" && (*response)["result"] == expected;
  if (!matches) std::cout << "  Observed response: " << response.value_or(nullptr) << '\n';
  return check(matches, description);
}

// Confirm that both retained row containers and every retained pair are unique.
// Every submitted cell must still be the exact Outcome object from the source.
bool raw_comparator(const Value& fn) {
  const auto cell = Value::make_outcome_none(Value::make_string("raw"));
  const auto source = one_column("id", {cell, cell, cell, cell, cell});
  std::vector<Value> retained;
  std::set<const std::vector<Value>*> containers;
  bool valid = true;
  const Invoke observe = [&](const Value& callee, const std::vector<Value>& args) {
    valid &= callee.closure == fn.closure && args.size() == 2;
    for (const auto& row : args) {
      const auto& pair = row.list_items->at(0);
      const auto& received = pair.list_items->at(1);
      valid &= containers.insert(row.list_items.get()).second;
      valid &= containers.insert(pair.list_items.get()).second;
      valid &= received.outcome_is_none && received.outcome_reason == cell.outcome_reason;
      retained.push_back(row);
    }
    return Value::make_boolean(false);
  };
  const auto result = call("sort_rows", {fn, source}, observe);
  return valid && !retained.empty() && result.sheet != source.sheet &&
         result.sheet->row_count == source.sheet->row_count &&
         result.sheet->columns[0].cells->at(0).outcome_reason == cell.outcome_reason;
}

// Sort well beyond the evaluator recursion bound with a non-irreflexive comparator.
// Check the permutation and finite completion without requiring an invocation schedule.
bool bounded_permutation(const Value& fn) {
  constexpr size_t count = 1025;
  std::vector<Value> cells;
  for (size_t i = 0; i < count; ++i) cells.push_back(integer(i));
  const auto source = one_column("id", cells);
  size_t calls = 0;
  const Invoke always_before = [&](const Value&, const std::vector<Value>&) {
    if (++calls > count * count) throw FlowError{"unbounded comparator calls"};
    return Value::make_boolean(true);
  };
  const auto result = call("sort_rows", {fn, source}, always_before);
  if (calls == 0 || result.sheet->row_count != count) return false;
  std::set<std::string> seen;
  for (const auto& item : *result.sheet->columns[0].cells) {
    if (item.kind != Kind::Integer) return false;
    seen.insert(item.integer.to_decimal_string());
  }
  return seen.size() == count && std::all_of(cells.begin(), cells.end(), [&](const Value& item) {
           return seen.contains(item.integer.to_decimal_string());
         });
}

// Observe signed infinities and nested legal keys that share the canonical map relation.
bool numeric_join() {
  const auto positive = Value::make_float64(std::numeric_limits<double>::infinity());
  const auto negative = Value::make_float64(-std::numeric_limits<double>::infinity());
  const auto nested = Value::make_list({Value::make_list({integer(1), Value::make_symbol("k")})});
  const auto equivalent =
      Value::make_list({Value::make_list({Value::make_float64(1), Value::make_symbol("k")})});
  const auto left = one_column("left", {positive, negative, nested, Value::make_boolean(true)});
  const auto right = one_column("right", {negative, equivalent, positive, integer(1), equivalent});
  const auto result =
      call("inner_join", {Value::make_string("left"), Value::make_string("right"), right, left});
  const auto& keys = *result.sheet->columns[0].cells;
  return result.sheet->row_count == 4 && result.sheet->columns.size() == 1 &&
         keys[0].float64 == positive.float64 && keys[1].float64 == negative.float64 &&
         keys[2].list_items == nested.list_items && keys[3].list_items == nested.list_items;
}

// Compare marked errors from native sort and join before any callbacks or matching.
bool validation(const Value& fn, const Value& source) {
  const auto id = Value::make_string("id");
  const auto missing = Value::make_string("missing");
  const auto wrong_name = Value::make_map(std::make_shared<genia::value::OrderedMap>());
  const auto empty = one_column("id", {});
  const auto illegal = one_column(
      "id", {Value::make_list({Value::make_float64(std::numeric_limits<double>::quiet_NaN())})});
  const Invoke outcome = [](const Value&, const std::vector<Value>&) {
    return Value::make_outcome_none(Value::make_string("nonboolean"));
  };
  bool ok = check(marked_error("sort_rows", {wrong_name, wrong_name}, "sort_rows expected a Sheet"),
                  "sort checks Sheet before callable");
  ok &= check(marked_error("sort_rows", {wrong_name, empty}, "sort_rows expected a function"),
              "sort rejects a non-callable on an empty Sheet");
  ok &= check(marked_error("sort_rows", {fn, source},
                           "sort_rows expected comparator to return boolean", outcome),
              "raw Outcome return is a marked comparator error");
  ok &= check(marked_error("inner_join", {wrong_name, wrong_name, source, wrong_name},
                           "inner_join expected two Sheets"),
              "join checks both Sheets before names");
  ok &= check(marked_error("inner_join", {missing, wrong_name, source, illegal},
                           "inner_join could not find left key column"),
              "left lookup precedes right name validation");
  ok &= check(marked_error("inner_join", {id, missing, source, illegal},
                           "inner_join could not find right key column"),
              "right lookup precedes cell validation");
  ok &= check(marked_error("inner_join", {id, id, illegal, illegal},
                           "inner_join expected a legal key at left row 0"),
              "recursive illegal left key precedes right cells");
  ok &= check(marked_error("inner_join", {id, id, illegal, empty},
                           "inner_join expected a legal key at right row 0"),
              "right keys validate even when the left is empty");
  return ok;
}
}  // namespace

// Keep wire and native RED observations independent and return nonzero on any mismatch.
int main() {
  const auto fn = Value::make_closure(std::make_shared<genia::value::Closure>());
  const auto source = one_column("id", {integer(2), integer(1)});
  bool ok = native_check("fresh comparator rows, pairs, and exact cells",
                         [&] { return raw_comparator(fn); });
  ok &= native_check("bounded inconsistent comparator permutation",
                     [&] { return bounded_permutation(fn); });
  ok &=
      native_check("signed infinities, recursive exact keys, Boolean distinction, exact left cells",
                   numeric_join);
  ok &= validation(fn, source);
  ok &= eval("stable ties and alias in a pipeline",
             R"(s = sheet([["k", [2, 1, 2, 1]], ["v", ["a", "b", "c", "d"]]])
ord = sort_rows
column("v", s |> ord((a, b) -> row_get(a, "k") < row_get(b, "k"))))",
             "[\"b\", \"d\", \"a\", \"c\"]");
  ok &= eval("zero-column rows and no comparator arity check below two rows",
             R"(empty = sheet([["k", []]])
one = sheet([["k", [1]]])
zero_cols = select([], sheet([["k", [1, 2]]]))
[columns(sort_rows((a) -> a, empty)), rows(sort_rows((a) -> a, one)), rows(sort_rows((a, b) -> false, zero_cols))])",
             "[[\"k\"], [[[\"k\", 1]]], [[], []]]");
  ok &= eval("raw comparator argument arity", R"(sort_rows((a) -> a, sheet([["id", [2, 1]]])))", "",
             "Error: lambda expected 1 args, got 2\n");
  ok &= eval("raw comparator failure", R"(sort_rows((a, b) -> 1 / 0, sheet([["id", [2, 1]]])))", "",
             "Error: exact division by zero\n");
  ok &= eval("join duplicate multiplicity, order and alias",
             R"(l = sheet([["id", [1, 1]], ["a", ["x", "y"]]])
r = sheet([["key", [1.0, 1]], ["b", [3, 4]]])
j = inner_join
[column("id", j("id", "key", r, l)), column("a", j("id", "key", r, l)), column("b", j("id", "key", r, l))])",
             "[[1, 1, 1, 1], [\"x\", \"x\", \"y\", \"y\"], [3, 4, 3, 4]]");
  ok &= eval("join empty schema",
             R"(l = sheet([["id", []], ["a", []]])
r = sheet([["key", [1]], ["b", [3]]])
columns(l |> inner_join("id", "key", r)))",
             "[\"id\", \"a\", \"b\"]");
  ok &= eval("join collision precedes illegal cells",
             R"(s = sheet([["id", [{}]], ["v", [1]]])
s |> inner_join("id", "id", s))",
             "", "Error: inner_join expected distinct output column names\n");
  ok &= eval(
      "ordinary outer none finds the first argument",
      R"([sort_rows(none("first"), none("second")), inner_join(1, none("first"), none("second"), 0)])",
      "[none(\"first\"), none(\"first\")]");
  ok &=
      eval("reserved sort name before annotation effects",
           "@meta ({m: print(\"sentinel\")})\nsort_rows(x) =: x", "",
           "Error: Cannot declare immutable binding sort_rows: name is reserved by the runtime\n");
  ok &=
      eval("reserved join name", "inner_join(x) =: x", "",
           "Error: Cannot declare immutable binding inner_join: name is reserved by the runtime\n");
  const auto capabilities = genia::protocol::build_capabilities_response("relational-check")
                                .at("result")
                                .at("capabilities");
  ok &= check(capabilities.value("sheet_relational", "") != "supported" ||
                  capabilities.value("sheet_values", "") == "supported",
              "relational support implies Sheet values support");
  ok &= check(capabilities.value("sheet_relational", "") == "supported",
              "protocol advertises the verified relational capability");
  return ok ? 0 : 1;
}
