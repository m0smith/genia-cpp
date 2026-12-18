// Implement the bounded Sheet bindings with immutable column storage and
// reference-compatible misuse diagnostics. Callback execution and finite Flow
// consumption use the evaluator and Flow hooks supplied by this host.
#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <numeric>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "equality.hpp"
#include "flow.hpp"
#include "render.hpp"
#include "value.hpp"

namespace genia::sheet {

using value::Kind;
using value::Sheet;
using value::Value;
using Columns = std::vector<Sheet::Column>;

// Fixed arities for the runtime-public Sheet groups.
inline constexpr std::array<std::pair<std::string_view, size_t>, 15> bindings{{
    std::pair<std::string_view, size_t>{"sheet", 1},
    {"shape", 1},
    {"columns", 1},
    {"rows", 1},
    {"collect_sheet", 1},
    {"render_csv", 1},
    {"sheet_records", 1},
    {"select", 2},
    {"where", 2},
    {"row_get", 2},
    {"column", 2},
    {"derive", 3},
    {"with_column", 3},
    {"sort_rows", 2},
    {"inner_join", 4},
}};

// Identify the fixed arity of a Sheet native, or zero for unrelated names.
inline size_t arity(std::string_view name) {
  for (const auto& [binding, count] : bindings) {
    if (name == binding) return count;
  }
  return 0;
}

// Raise a structural misuse error without allowing an enclosing pipeline to rewrite it.
[[noreturn]] inline void misuse(std::string message) {
  throw value::FlowError{std::move(message), true};
}

// Publish validated ordered columns. The immutable outer storage owns shared,
// immutable cell sequences and retains every cell's existing handle.
inline Value publish(Columns columns, size_t row_count) {
  Value result;
  result.kind = Kind::Sheet;
  result.sheet = std::make_shared<const Sheet>(Sheet{std::move(columns), row_count});
  return result;
}

// Borrow a validated Sheet for this operation. Wrong types raise marked misuse.
inline const Sheet& require(const Value& value, std::string_view operation) {
  if (value.kind != Kind::Sheet) misuse(std::string(operation) + " expected a Sheet");
  return *value.sheet;
}

// Obtain an owned name key using the Map relation. Legal structural key families
// that the C++ Map kernel cannot encode keep their existing unsupported boundary,
// as do illegal names whose reference class this host cannot identify.
inline std::string name_key(const Value& name) {
  if (name.kind == Kind::Protected) misuse("protected values cannot be Sheet column names");
  if (equality::protected_key(name))
    misuse("sheet expected a legal column name: protected values cannot be map keys");
  if (auto encoded = equality::map_key_encoding_checked(name)) return *encoded;
  std::string reason;
  switch (name.kind) {
    case Kind::List:
      for (const auto& item : *name.list_items) (void)name_key(item);
      throw value::UnsupportedError{};
    case Kind::Float64:
      reason = "map key must equal itself; NaN is not a legal map key";
      break;
    case Kind::Bytes:
      reason = "bytes cannot be a map key";
      break;
    case Kind::Map:
      reason = "map key type is not supported: GeniaMap";
      break;
    case Kind::Outcome:
      reason = "map key type is not supported: ";
      if (name.outcome_is_none)
        reason += "GeniaOptionNone";
      else
        reason += name.outcome_is_err ? "GeniaOptionErr" : "GeniaOptionSome";
      break;
    case Kind::Sheet:
      reason = "map key type is not supported: GeniaSheet";
      break;
    case Kind::Ref:
      reason = "map key type is not supported: GeniaRef";
      break;
    case Kind::Cell:
      reason = "map key type is not supported: GeniaCell";
      break;
    case Kind::Process:
      reason = "map key type is not supported: GeniaProcess";
      break;
    case Kind::Flow:
      reason = "map key type is not supported: GeniaFlow";
      break;
    case Kind::StdinSource:
      reason = "map key type is not supported: GeniaStdinSource";
      break;
    case Kind::Closure:
      if (name.closure->is_open) {
        reason = "map key type is not supported: GeniaOpenFunction";
        break;
      }
      if (name.closure->is_named_definition || arity(name.closure->native_name) != 0) {
        reason = "map key type is not supported: GeniaFunctionGroup";
        break;
      }
      throw value::UnsupportedError{};
    default:
      throw value::UnsupportedError{};
  }
  misuse("sheet expected a legal column name: " + reason);
}

// CSV uses the host scalar Float64 spelling: Python switches to scientific
// notation below 1e-4 and from 1e16, with a signed, at least two-digit exponent.
inline std::string csv_float(double number) {
  if (std::isnan(number)) return "nan";
  if (std::isinf(number)) return std::signbit(number) ? "-inf" : "inf";
  const double magnitude = std::abs(number);
  const bool scientific = magnitude != 0.0 && (magnitude < 1e-4 || magnitude >= 1e16);
  char buffer[64];
  const auto [end, error] =
      std::to_chars(buffer, buffer + sizeof(buffer), number,
                    scientific ? std::chars_format::scientific : std::chars_format::fixed);
  if (error != std::errc()) throw value::UnsupportedError{};
  // Copy the formatted characters before the temporary buffer expires.
  std::string text(buffer, end);
  if (!scientific && text.find('.') == std::string::npos) text += ".0";
  return text;
}

// Format a previously validated column name for diagnostics, without inspecting cells.
inline std::string display_name(const Value& name) {
  if (name.kind == Kind::String || name.kind == Kind::Symbol) return name.text;
  if (name.kind == Kind::Boolean) return name.boolean ? "True" : "False";
  if (name.kind == Kind::Float64) return csv_float(name.float64);
  return render::display(name).value_or("");
}

// Copy validated C++ List storage into immutable columns. Invalid structure and
// duplicate canonical names fail before publication. C++ has no authority carrier.
inline Value construct(const Value& source) {
  constexpr auto invalid = "sheet expected a list of [name, values] column pairs";
  if (source.kind != Kind::List) misuse(invalid);
  Columns columns;
  std::unordered_set<std::string> seen;
  size_t count = 0;
  for (const auto& pair : *source.list_items) {
    if (pair.kind != Kind::List || pair.list_items->size() != 2) misuse(invalid);
    const auto& name = pair.list_items->at(0);
    const auto& cells = pair.list_items->at(1);
    auto key = name_key(name);
    if (!seen.insert(key).second) misuse("sheet expected unique column names");
    if (cells.kind != Kind::List) misuse("sheet expected column values to be lists");
    if (columns.empty()) count = cells.list_items->size();
    if (cells.list_items->size() != count)
      misuse("sheet expected all columns to have equal length");
    columns.push_back(
        {name, std::move(key), std::make_shared<const std::vector<Value>>(*cells.list_items)});
  }
  return publish(std::move(columns), count);
}

// Borrow the named column for the caller's Sheet lifetime; absence is nullptr.
inline const Sheet::Column* find(const Sheet& source, const std::string& key) {
  for (const auto& column : source.columns) {
    if (column.key == key) return &column;
  }
  return nullptr;
}

// Build fresh row and pair Lists with exact name and cell handles at a valid index.
inline Value row(const Sheet& source, size_t index) {
  std::vector<Value> pairs;
  pairs.reserve(source.columns.size());
  for (const auto& column : source.columns) {
    pairs.push_back(Value::make_list({column.name, (*column.cells)[index]}));
  }
  return Value::make_list(std::move(pairs));
}

// Materialize fresh rows or distinct ordered Maps, including retained empty rows.
inline Value materialize(const Sheet& source, bool records) {
  std::vector<Value> result;
  result.reserve(source.row_count);
  for (size_t index = 0; index < source.row_count; ++index) {
    if (records) {
      auto record = std::make_shared<value::OrderedMap>();
      for (const auto& column : source.columns)
        record->put(column.key, column.name, (*column.cells)[index]);
      result.push_back(Value::make_map(std::move(record)));
    } else {
      result.push_back(row(source, index));
    }
  }
  return Value::make_list(std::move(result));
}

// Scan only the visited row entries. Return the exact first matching cell.
inline Value row_get(const Value& input, const Value& name) {
  constexpr auto expected = "row_get expected a row (list of [name, value] pairs)";
  if (input.kind != Kind::List) misuse(expected);
  const auto key = name_key(name);
  size_t index = 0;
  for (const auto& pair : *input.list_items) {
    if (pair.kind != Kind::List || pair.list_items->size() != 2)
      misuse(std::string(expected) + "; malformed entry at index " + std::to_string(index));
    if (name_key(pair.list_items->at(0)) == key) return pair.list_items->at(1);
    ++index;
  }
  misuse("row_get could not find column " + display_name(name));
}

// Project in requested order with requested raw names and shared cell sequences.
inline Value select(const Value& names, const Sheet& source) {
  if (names.kind != Kind::List) misuse("select expected a list of column names");
  Columns columns;
  std::unordered_set<std::string> seen;
  for (const auto& name : *names.list_items) {
    auto key = name_key(name);
    if (!seen.insert(key).second) misuse("select expected unique column names");
    const auto* column = find(source, key);
    if (!column) misuse("select could not find column " + display_name(name));
    columns.push_back({name, std::move(key), column->cells});
  }
  return publish(std::move(columns), source.row_count);
}

// Append an already validated column, sharing the existing immutable sequences.
inline Value append(const Sheet& source, const Value& name, std::string key,
                    std::vector<Value> cells) {
  Columns columns = source.columns;
  columns.push_back(
      {name, std::move(key), std::make_shared<const std::vector<Value>>(std::move(cells))});
  return publish(std::move(columns), source.row_count);
}

// Invoke the evaluator's raw closure hook exactly once for this fresh row.
// Callback exceptions keep their existing diagnostic and preceding effects.
inline Value call_row(const flow::Invoke& invoke, const Value& fn, const Sheet& source,
                      size_t index) {
  auto result = invoke(fn, {row(source, index)});
  if (!result) throw value::UnsupportedError{};
  return std::move(*result);
}

// Copy cell handles in the selected row order, retaining the exact stored values
// and name identity. The new immutable sequence owns the copied handles.
inline Sheet::Column gather_column(const Sheet::Column& column,
                                   const std::vector<size_t>& indices) {
  std::vector<Value> cells;
  cells.reserve(indices.size());
  for (auto index : indices) cells.push_back((*column.cells)[index]);
  return {column.name, column.key, std::make_shared<const std::vector<Value>>(std::move(cells))};
}

// Run the strict Boolean predicate in row order and copy retained cells into new columns.
inline Value where(const Value& fn, const Sheet& source, const flow::Invoke& invoke) {
  if (fn.kind != Kind::Closure) misuse("where expected a function");
  std::vector<size_t> kept;
  for (size_t index = 0; index < source.row_count; ++index) {
    auto keep = call_row(invoke, fn, source, index);
    if (keep.kind != Kind::Boolean) misuse("where expected predicate to return boolean");
    if (keep.boolean) kept.push_back(index);
  }
  Columns columns;
  for (const auto& column : source.columns) columns.push_back(gather_column(column, kept));
  return publish(std::move(columns), kept.size());
}

// Stably merge row indices using raw calls with two fresh rows per comparison.
// Each step consumes an index even for an inconsistent comparator. Call failures
// escape through the existing evaluator path before any result can be published.
inline Value sort_rows(const Value& before, const Sheet& source, const flow::Invoke& invoke) {
  if (before.kind != Kind::Closure) misuse("sort_rows expected a function");
  const size_t count = source.row_count;
  if (count < 2) return publish(source.columns, count);

  // Source row indices in the current run order.
  std::vector<size_t> order(count);
  std::iota(order.begin(), order.end(), size_t{0});
  // Reusable destination for one full merge pass.
  std::vector<size_t> merged(count);
  for (size_t width = 1; width < count;) {
    for (size_t begin = 0; begin < count;) {
      const size_t middle = begin + std::min(width, count - begin);
      const size_t end = middle + std::min(width, count - middle);
      size_t left = begin;
      size_t right = middle;
      size_t output = begin;
      while (left < middle && right < end) {
        auto result = invoke(before, {row(source, order[right]), row(source, order[left])});
        if (!result) throw value::UnsupportedError{};
        if (result->kind != Kind::Boolean)
          misuse("sort_rows expected comparator to return boolean");
        // Prefer the earlier run on ties to preserve its input order.
        merged[output++] = result->boolean ? order[right++] : order[left++];
      }
      while (left < middle) merged[output++] = order[left++];
      while (right < end) merged[output++] = order[right++];
      begin = end;
    }
    order.swap(merged);
    if (width >= count - width) break;
    width *= 2;
  }
  Columns columns;
  columns.reserve(source.columns.size());
  for (const auto& column : source.columns) columns.push_back(gather_column(column, order));
  return publish(std::move(columns), count);
}

// Validate one key column in row order and return owned canonical Map-key encodings.
// The current host has no protected carrier. Illegal values produce a marked
// side-and-row error without rendering any cell data.
inline std::vector<std::string> join_keys(const Sheet::Column& column, std::string_view side) {
  std::vector<std::string> keys;
  keys.reserve(column.cells->size());
  for (const auto& cell : *column.cells) {
    if (value::contains_protected(cell))
      misuse("protected-value: inner-join key at " + std::string(side) + " row " +
             std::to_string(keys.size()));
    auto key = equality::map_key_encoding_checked(cell);
    if (!key)
      misuse("inner_join expected a legal key at " + std::string(side) + " row " +
             std::to_string(keys.size()));
    keys.push_back(std::move(*key));
  }
  return keys;
}

// Validate both operands, names, output columns, and all key cells in contract
// order, including empty inputs. Match without coercing or mutating either Sheet.
inline Value inner_join(const Value& left_name, const Value& right_name, const Value& right_value,
                        const Value& left_value) {
  if (left_value.kind != Kind::Sheet || right_value.kind != Kind::Sheet)
    misuse("inner_join expected two Sheets");
  const auto& left = *left_value.sheet;
  const auto& right = *right_value.sheet;
  const auto* left_key = find(left, name_key(left_name));
  if (!left_key) misuse("inner_join could not find left key column");
  const auto* right_key = find(right, name_key(right_name));
  if (!right_key) misuse("inner_join could not find right key column");

  for (const auto& column : right.columns) {
    if (&column != right_key && find(left, column.key))
      misuse("inner_join expected distinct output column names");
  }

  const auto left_keys = join_keys(*left_key, "left");
  auto right_keys = join_keys(*right_key, "right");
  std::unordered_map<std::string, std::vector<size_t>> by_key;
  for (size_t index = 0; index < right_keys.size(); ++index)
    by_key[std::move(right_keys[index])].push_back(index);

  std::vector<size_t> left_rows;
  std::vector<size_t> right_rows;
  for (size_t index = 0; index < left_keys.size(); ++index) {
    const auto matches = by_key.find(left_keys[index]);
    if (matches == by_key.end()) continue;
    for (const auto match : matches->second) {
      left_rows.push_back(index);
      right_rows.push_back(match);
    }
  }

  Columns columns;
  columns.reserve(left.columns.size() + right.columns.size() - 1);
  for (const auto& column : left.columns) columns.push_back(gather_column(column, left_rows));
  for (const auto& column : right.columns) {
    if (&column != right_key) columns.push_back(gather_column(column, right_rows));
  }
  return publish(std::move(columns), left_rows.size());
}

// Fully consume supported Flow inputs before validating records, matching the
// reference's observable effect order. Lists are read without changing their storage.
inline Value collect_records(const Value& input) {
  if (input.kind != Kind::List && input.kind != Kind::Flow)
    flow::seq_compatible_error("collect_sheet", input);
  const Value records = input.kind == Kind::Flow ? flow::collect(input) : input;
  const auto& items = *records.list_items;
  if (items.empty()) return publish({}, 0);
  Columns columns;
  std::vector<std::vector<Value>> cells;
  for (size_t index = 0; index < items.size(); ++index) {
    const auto& item = items[index];
    if (item.kind != Kind::Map)
      misuse("collect_sheet expected map records; received " + flow::runtime_type_name(item) +
             " at index " + std::to_string(index));
    if (index == 0) {
      for (const auto& [name, cell] : item.map->items()) {
        columns.push_back({name, name_key(name), nullptr});
        cells.push_back({cell});
      }
      continue;
    }
    for (size_t column = 0; column < columns.size(); ++column) {
      const auto* cell = item.map->get(columns[column].key);
      if (!cell)
        misuse("collect_sheet expected column " + display_name(columns[column].name) + " at row " +
               std::to_string(index));
      cells[column].push_back(*cell);
    }
    if (item.map->count() != columns.size()) {
      for (const auto& [name, cell] : item.map->items()) {
        if (!items.front().map->has(name_key(name)))
          misuse(
              "collect_sheet expected only column(s) from the first record; found unexpected "
              "column " +
              display_name(name) + " at row " + std::to_string(index));
      }
    }
  }
  for (size_t column = 0; column < columns.size(); ++column)
    columns[column].cells = std::make_shared<const std::vector<Value>>(std::move(cells[column]));
  return publish(std::move(columns), items.size());
}

// Format one field, retaining whitespace and rejecting unsupported cells by type
// and position. No text leaves the function until the full CSV is valid.
inline std::string csv_field(const Value& cell, const std::string& location) {
  std::string text;
  if (value::contains_protected(cell)) misuse("protected-value: render-csv " + location);
  if (cell.kind == Kind::String || cell.kind == Kind::Symbol) {
    text = cell.text;
  } else if (cell.kind == Kind::Float64) {
    text = csv_float(cell.float64);
  } else if (equality::is_numeric_kind(cell.kind) || cell.kind == Kind::Boolean) {
    text = *render::display(cell);
  } else if (cell.kind != Kind::Outcome || !cell.outcome_is_none || !cell.outcome_reason ||
             cell.outcome_reason->kind != Kind::String || cell.outcome_reason->text != "nil" ||
             cell.outcome_context) {
    misuse("render_csv expected CSV scalar " + location + "; received " +
           flow::runtime_type_name(cell));
  }
  if (text.find_first_of(",\"\r\n") == std::string::npos) return text;
  std::string quoted = "\"";
  for (const char character : text) {
    if (character == '"') quoted += '"';
    quoted += character;
  }
  return quoted + '"';
}

// Render the header followed by each row, adding one LF after every record.
inline Value csv(const Sheet& source) {
  std::string text;
  if (source.columns.empty()) return Value::make_string(std::move(text));
  for (size_t column = 0; column < source.columns.size(); ++column) {
    if (column != 0) text += ',';
    text += csv_field(source.columns[column].name, "header at column " + std::to_string(column));
  }
  text += '\n';
  for (size_t index = 0; index < source.row_count; ++index) {
    for (size_t column = 0; column < source.columns.size(); ++column) {
      if (column != 0) text += ',';
      text +=
          csv_field((*source.columns[column].cells)[index],
                    "cell at row " + std::to_string(index) + ", column " + std::to_string(column));
    }
    text += '\n';
  }
  return Value::make_string(std::move(text));
}

// Dispatch a recognized fixed-arity native after evaluator argument admission.
// Only the callback and supported Flow paths can execute user effects.
inline Value dispatch(std::string_view name, std::string_view call_name,
                      const std::vector<Value>& args, const flow::Invoke& invoke) {
  const size_t expected = arity(name);
  if (args.size() != expected)
    throw value::FlowError{"No matching function: " + std::string(call_name) + "/" +
                           std::to_string(args.size()) + ". Available: " + std::string(call_name) +
                           "/" + std::to_string(expected)};
  if (name == "sheet") return construct(args.front());
  if (name == "row_get") return row_get(args[0], args[1]);
  if (name == "collect_sheet") return collect_records(args.front());
  if (name == "inner_join") return inner_join(args[0], args[1], args[2], args[3]);
  const auto& source = require(args.back(), name);
  if (name == "shape") {
    auto dimension = [](std::string label, size_t count) {
      return Value::make_list({Value::make_symbol(std::move(label)),
                               Value::make_integer(bignum::Integer::from_u64(count))});
    };
    return Value::make_list(
        {dimension("rows", source.row_count), dimension("columns", source.columns.size())});
  }
  if (name == "columns") {
    std::vector<Value> names;
    names.reserve(source.columns.size());
    for (const auto& column : source.columns) names.push_back(column.name);
    return Value::make_list(std::move(names));
  }
  if (name == "rows" || name == "sheet_records")
    return materialize(source, name == "sheet_records");
  if (name == "render_csv") return csv(source);
  if (name == "select") return select(args.front(), source);
  if (name == "where") return where(args.front(), source, invoke);
  if (name == "sort_rows") return sort_rows(args.front(), source, invoke);

  const auto& column_name = args.front();
  if (name == "derive" && args[1].kind != Kind::Closure) misuse("derive expected a function");
  auto key = name_key(column_name);
  const auto* column = find(source, key);
  if (name == "column") {
    if (!column) misuse("column could not find column");
    return Value::make_list(*column->cells);
  }
  if (name == "with_column") {
    if (column) misuse("with_column expected a new column name");
    if (args[1].kind != Kind::List) misuse("with_column expected column values to be a List");
    const auto& cells = *args[1].list_items;
    if (cells.size() != source.row_count)
      misuse("with_column expected " + std::to_string(source.row_count) + " values; received " +
             std::to_string(cells.size()));
    return append(source, column_name, std::move(key), cells);
  }
  if (column)
    misuse("derive expected a new column name; " + display_name(column_name) + " already exists");
  std::vector<Value> cells;
  cells.reserve(source.row_count);
  for (size_t index = 0; index < source.row_count; ++index)
    cells.push_back(call_row(invoke, args[1], source, index));
  return append(source, column_name, std::move(key), std::move(cells));
}

}  // namespace genia::sheet
