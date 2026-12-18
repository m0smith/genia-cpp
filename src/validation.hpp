// CPP-5 validation primitives for the shared validation prelude. List
// callbacks run synchronously; derived Flows own their upstream and callback
// until consumed. Programmer misuse propagates through the adapter's normal
// runtime diagnostic path, and generated diagnostics retain source order.
#pragma once

#include "equality.hpp"
#include "flow.hpp"
#include "native_functions.hpp"

namespace genia::validation {

using value::Kind;
using value::Value;

// Insert a diagnostic field in reference order using ordinary Map key identity.
inline void put(value::OrderedMap& map, const std::string& name, Value item) {
  auto key = Value::make_string(name);
  map.put(equality::map_key_encoding(key), key, std::move(item));
}

// Return a borrowed field from the record. Exact keys take priority over
// dotted paths; an invalid path or missing segment returns nullptr.
inline const Value* field_value(const value::OrderedMap& record, const Value& field) {
  auto key = equality::map_key_encoding_checked(field);
  if (!key) throw value::UnsupportedError{};
  if (auto found = record.get(*key)) return found;
  if (field.kind != Kind::String || field.text.find('.') == std::string::npos) return nullptr;
  const value::OrderedMap* current = &record;
  size_t start = 0;
  while (true) {
    const auto end = field.text.find('.', start);
    const auto segment = field.text.substr(start, end - start);
    if (segment.empty()) return nullptr;
    const auto item = current->get(equality::map_key_encoding(Value::make_string(segment)));
    if (!item || end == std::string::npos) return item;
    if (item->kind != Kind::Map) return nullptr;
    current = item->map.get();
    start = end + 1;
  }
}

// Recognize reference callback categories before invoking or checking arity.
inline bool is_callable(const Value& value) {
  return value.kind == Kind::Closure || value.kind == Kind::Map || value.kind == Kind::String;
}

// Invoke exactly once with the original field, including Outcomes. The
// diagnostic owns its context and retains the original record on success.
inline Value field(const std::vector<Value>& args, const flow::Invoke& invoke) {
  const auto& predicate = args[1];
  const auto& record = args[3];
  if (!is_callable(predicate))
    throw value::FlowError{"validate_field expected predicate to be callable"};
  if (record.kind != Kind::Map)
    throw value::FlowError{"validate_field expected a record map, received " +
                           flow::runtime_type_name(record)};
  const auto actual = field_value(*record.map, args[0]);
  if (actual) {
    const auto result = invoke(predicate, {*actual});
    if (!result) throw value::UnsupportedError{};
    const auto& verdict = *result;
    if ((verdict.kind == Kind::Boolean && verdict.boolean) ||
        (verdict.kind == Kind::Integer && verdict.integer.to_decimal_string() == "1") ||
        (verdict.kind == Kind::Float64 && verdict.float64 == 1.0))
      return Value::make_outcome_some(record);
  }
  auto context = std::make_shared<value::OrderedMap>();
  if (auto row = record.map->get(equality::map_key_encoding(Value::make_string("row"))))
    put(*context, "row", *row);
  put(*context, "field", args[0]);
  if (actual) {
    put(*context, "expected", args[2]);
    put(*context, "actual", *actual);
  }
  auto reason = Value::make_string(actual ? "invalid field" : "missing required field");
  put(*context, "reason", reason);
  return Value::make_outcome_err(std::move(reason), Value::make_map(std::move(context)));
}

// Return the original record on success. A missing path retains the optional
// row number and field in a newly owned diagnostic without rendering values.
inline Value required(const Value& field, const Value& record) {
  if (record.kind != Kind::Map)
    throw value::FlowError{"validate_required expected a record map, received " +
                           flow::runtime_type_name(record)};
  if (field_value(*record.map, field)) return Value::make_outcome_some(record);
  auto context = std::make_shared<value::OrderedMap>();
  if (auto row = record.map->get(equality::map_key_encoding(Value::make_string("row"))))
    put(*context, "row", *row);
  put(*context, "field", field);
  auto reason = Value::make_string("missing required field");
  put(*context, "reason", reason);
  return Value::make_outcome_err(reason, Value::make_map(context));
}

// Run validators in map order on the same record. Keep clean fields only
// when all validators succeed or skip. Callback misuse aborts immediately.
inline Value record(const Value& input, const Value& validators, const flow::Invoke& invoke) {
  if (input.kind != Kind::Map)
    throw value::FlowError{"validate_record expected a record map, received " +
                           flow::runtime_type_name(input)};
  if (validators.kind != Kind::Map)
    throw value::FlowError{"validate_record expected validators to be a map, received " +
                           flow::runtime_type_name(validators)};
  auto clean = std::make_shared<value::OrderedMap>();
  std::vector<Value> errors;
  for (const auto& [key, validator] : validators.map->items()) {
    if (key.kind != Kind::String || !is_callable(validator)) throw value::UnsupportedError{};
    auto result = invoke(validator, {input});
    if (!result || result->kind != Kind::Outcome) throw value::UnsupportedError{};
    if (result->outcome_is_none) continue;
    if (result->outcome_is_err) {
      auto diagnostic = std::make_shared<value::OrderedMap>();
      put(*diagnostic, "field", key);
      put(*diagnostic, "status", Value::make_symbol("error"));
      put(*diagnostic, "reason", *result->outcome_reason);
      put(*diagnostic, "context",
          result->outcome_context ? *result->outcome_context
                                  : Value::make_outcome_none(Value::make_string("nil")));
      errors.push_back(Value::make_map(diagnostic));
      continue;
    }
    const Value* item = result->outcome_value.get();
    if (item->kind == Kind::Map && item->map == input.map)
      if (auto selected = field_value(*input.map, key)) item = selected;
    put(*clean, key.text, *item);
  }
  if (errors.empty()) return Value::make_outcome_some(Value::make_map(clean));
  auto context = std::make_shared<value::OrderedMap>();
  put(*context, "diagnostics", Value::make_list(std::move(errors)));
  return Value::make_outcome_err(Value::make_symbol("record_validation_failed"),
                                 Value::make_map(context));
}

// Pass through absence/error, unwrap one Some, and invoke the validator raw.
// A non-Outcome callback result raises with its original source index.
inline Value one(const Value& item, size_t index, const Value& validator,
                 const flow::Invoke& invoke) {
  if (item.kind == Kind::Outcome && (item.outcome_is_err || item.outcome_is_none)) return item;
  const auto& target = item.kind == Kind::Outcome ? *item.outcome_value : item;
  auto result = invoke(validator, {target});
  if (!result) throw value::UnsupportedError{};
  auto outcome = std::move(*result);
  if (outcome.kind != Kind::Outcome)
    throw value::FlowError{"validate_each expected validator to return an Outcome, received " +
                           flow::runtime_type_name(outcome) + " at index " + std::to_string(index)};
  return outcome;
}

// Validate Lists immediately and Flows on demand using the existing single-use
// pull model. The returned Flow owns the callback and an upstream reference.
inline Value each(const Value& source, const Value& validator, const flow::Invoke& invoke) {
  if (source.kind != Kind::List && source.kind != Kind::Flow)
    throw value::FlowError{"validate_each expected a list or Flow source, received " +
                           flow::runtime_type_name(source)};
  if (!is_callable(validator))
    throw value::FlowError{"validate_each expected validator to be callable"};
  if (source.kind == Kind::Flow) {
    return flow::make_flow([upstream = source.flow, validator, invoke]() -> flow::Pull {
      return flow::lazy([upstream, validator, invoke]() -> flow::Pull {
        return [pull = upstream->consume(), validator, invoke,
                index = size_t{0}]() mutable -> std::optional<Value> {
          auto item = pull();
          if (!item) return std::nullopt;
          return one(*item, index++, validator, invoke);
        };
      });
    });
  }
  std::vector<Value> outcomes;
  outcomes.reserve(source.list_items->size());
  for (const auto& item : *source.list_items)
    outcomes.push_back(one(item, outcomes.size(), validator, invoke));
  return Value::make_list(std::move(outcomes));
}

// Consume one List or Flow in source order, splitting Some payloads from
// indexed absence and error diagnostics. Stop at the first non-Outcome.
inline Value collect(const Value& source) {
  std::vector<Value> clean;
  std::vector<Value> diagnostics;
  size_t index = 0;
  const auto append = [&](const Value& item) {
    if (item.kind != Kind::Outcome)
      throw value::FlowError{"collect_validated expected Outcome items, received " +
                             flow::runtime_type_name(item) + " at index " + std::to_string(index)};
    if (!item.outcome_is_err && !item.outcome_is_none) {
      clean.push_back(*item.outcome_value);
    } else {
      auto diagnostic = std::make_shared<value::OrderedMap>();
      put(*diagnostic, "index",
          Value::make_integer(*bignum::Integer::from_unsigned_decimal(std::to_string(index))));
      put(*diagnostic, "kind", Value::make_symbol(item.outcome_is_err ? "error" : "skipped"));
      put(*diagnostic, "reason", *item.outcome_reason);
      put(*diagnostic, "context",
          item.outcome_context ? Value::make_outcome_some(*item.outcome_context)
                               : Value::make_outcome_none(Value::make_string("nil")));
      diagnostics.push_back(Value::make_map(std::move(diagnostic)));
    }
    ++index;
  };
  if (source.kind == Kind::List) {
    for (const auto& item : *source.list_items) append(item);
  } else if (source.kind == Kind::Flow) {
    auto pull = source.flow->consume();
    while (auto item = pull()) append(*item);
  } else {
    flow::seq_compatible_error("collect_validated", source);
  }
  auto report = std::make_shared<value::OrderedMap>();
  put(*report, "clean", Value::make_list(std::move(clean)));
  put(*report, "diagnostics", Value::make_list(std::move(diagnostics)));
  return Value::make_map(std::move(report));
}

}  // namespace genia::validation
