// Pattern matching for the E24-4 vertical slice, mirroring
// genia-2026's src/genia/pattern_match.py `match_pattern`/
// `match_pattern_atom` exactly for the pattern kinds this slice
// implements (Bind/Wildcard/Rest/List/Map/Tuple).
//
// Two entry points, matching the reference host's own split:
//   - `match_atom`: matches one pattern against one value.
//   - `match`: matches a pattern against a full call-argument list -- a
//     Tuple pattern matches elementwise (arity must match exactly); any
//     other pattern requires exactly one argument and matches it
//     directly. This is genia-2026's real rule (a case clause or lambda
//     parameter list with N>1 positions is always an explicit Tuple
//     pattern; a bare single-position pattern only ever matches a
//     single argument).
//
// A Map pattern is intentionally "partial": it only requires the listed
// keys to be present (matching pattern-map-partial.yaml's name/verified
// behavior in pattern_match.py's IrPatMap case) -- extra keys in the
// candidate map are never rejected.
#pragma once

#include <optional>
#include <utility>
#include <vector>

#include "bignum.hpp"
#include "equality.hpp"
#include "pattern.hpp"
#include "value.hpp"

namespace genia::pattern_match {

using Bindings = std::vector<std::pair<std::string, value::Value>>;

// Merges `from` into `into`, matching genia-2026's real
// src/genia/pattern_match.py `_merge_bindings`: a name bound in both
// with UNEQUAL values (per Genia `==`) is a genuine pattern-match
// conflict, so the whole match fails (returns false) rather than one
// binding silently overwriting the other -- e.g. `([x, x]) -> true`
// against `[7, 8]` must NOT match (x can't be both 7 and 8), so that
// clause correctly falls through to the next one.
inline bool merge_bindings(Bindings& into, Bindings&& from) {
  for (auto& binding : std::move(from)) {
    for (const auto& existing : into) {
      if (existing.first == binding.first &&
          !equality::structural_equal(existing.second, binding.second)) {
        return false;
      }
    }
    into.push_back(std::move(binding));
  }
  return true;
}

// Check structural matching before publication. Only ordinary case arms support
// the one-argument err(r) and some(x) spellings.
// The evaluator handles top-level named arms separately.
inline bool is_executable(const pattern::Pattern& pattern, bool case_arm = false) {
  if (pattern.kind == pattern::Kind::Named) return false;
  if ((pattern.kind == pattern::Kind::Err || pattern.kind == pattern::Kind::Some) &&
      !pattern.has_context && !case_arm)
    return false;
  for (const auto& item : pattern.items) {
    if (!is_executable(item, case_arm)) return false;
  }
  for (const auto& entry : pattern.map_items) {
    if (!is_executable(entry.value, case_arm)) return false;
  }
  return true;
}

// True when every pattern in `patterns` is executable (see is_executable).
inline bool all_executable(const std::vector<pattern::Pattern>& patterns) {
  for (const auto& pattern : patterns) {
    if (!is_executable(pattern)) return false;
  }
  return true;
}

// Find an explicit absence pattern through supported destructuring containers.
inline bool handles_none(const pattern::Pattern& pat) {
  if (pat.kind == pattern::Kind::None) return true;
  if (pat.kind == pattern::Kind::Err) return false;
  for (const auto& item : pat.items) {
    if (handles_none(item)) return true;
  }
  for (const auto& entry : pat.map_items) {
    if (handles_none(entry.value)) return true;
  }
  return false;
}

// Find an explicit Some pattern through supported destructuring containers and the
// reason/context slots of an absence pattern. An Err pattern is not Some handling.
// Mirrors the reference `pattern_explicitly_handles_some`; pure, no allocation.
inline bool handles_some(const pattern::Pattern& pat) {
  if (pat.kind == pattern::Kind::Some) return true;
  if (pat.kind == pattern::Kind::Err) return false;
  for (const auto& item : pat.items) {
    if (handles_some(item)) return true;
  }
  for (const auto& entry : pat.map_items) {
    if (handles_some(entry.value)) return true;
  }
  return false;
}

// Determine whether a pattern handles either branch of Option. Context on
// Some is not part of the None-awareness rule; Some itself suffices here.
inline bool handles_option(const pattern::Pattern& pat) {
  if (pat.kind == pattern::Kind::None || pat.kind == pattern::Kind::Some) return true;
  if (pat.kind == pattern::Kind::Err) return false;
  for (const auto& item : pat.items) {
    if (handles_option(item)) return true;
  }
  for (const auto& entry : pat.map_items) {
    if (handles_option(entry.value)) return true;
  }
  return false;
}

// Matches one pattern against `arg`; nullopt on mismatch. Throws
// value::UnsupportedError for carriers this host lowers but never matches.
inline std::optional<Bindings> match_atom(const pattern::Pattern& pattern,
                                          const value::Value& arg) {
  switch (pattern.kind) {
    case pattern::Kind::Wildcard:
      return Bindings{};
    case pattern::Kind::Bind:
      return Bindings{{pattern.name, arg}};
    case pattern::Kind::Rest:
      if (pattern.name.empty()) {
        return Bindings{};
      }
      return Bindings{{pattern.name, arg}};
    case pattern::Kind::List: {
      if (arg.kind != value::Kind::List) {
        return std::nullopt;
      }
      const auto& elements = *arg.list_items;
      std::optional<size_t> rest_index;
      for (size_t i = 0; i < pattern.items.size(); ++i) {
        if (pattern.items[i].kind == pattern::Kind::Rest) {
          rest_index = i;
          break;
        }
      }
      Bindings result;
      if (!rest_index.has_value()) {
        if (pattern.items.size() != elements.size()) {
          return std::nullopt;
        }
        for (size_t i = 0; i < pattern.items.size(); ++i) {
          auto sub = match_atom(pattern.items[i], elements[i]);
          if (!sub.has_value()) {
            return std::nullopt;
          }
          if (!merge_bindings(result, std::move(*sub))) {
            return std::nullopt;
          }
        }
        return result;
      }
      const size_t prefix_len = *rest_index;
      if (elements.size() < prefix_len) {
        return std::nullopt;
      }
      for (size_t i = 0; i < prefix_len; ++i) {
        auto sub = match_atom(pattern.items[i], elements[i]);
        if (!sub.has_value()) {
          return std::nullopt;
        }
        if (!merge_bindings(result, std::move(*sub))) {
          return std::nullopt;
        }
      }
      std::vector<value::Value> remainder(elements.begin() + static_cast<long>(prefix_len),
                                          elements.end());
      auto rest_sub =
          match_atom(pattern.items[prefix_len], value::Value::make_list(std::move(remainder)));
      if (!rest_sub.has_value()) {
        return std::nullopt;
      }
      if (!merge_bindings(result, std::move(*rest_sub))) {
        return std::nullopt;
      }
      return result;
    }
    case pattern::Kind::Map: {
      if (arg.kind != value::Kind::Map) {
        return std::nullopt;
      }
      Bindings result;
      for (const auto& [key, value_pattern] : pattern.map_items) {
        const std::string key_encoding = equality::map_key_encoding(value::Value::make_string(key));
        const value::Value* found = arg.map->get(key_encoding);
        if (found == nullptr) {
          return std::nullopt;
        }
        auto sub = match_atom(value_pattern, *found);
        if (!sub.has_value()) {
          return std::nullopt;
        }
        if (!merge_bindings(result, std::move(*sub))) {
          return std::nullopt;
        }
      }
      return result;
    }
    case pattern::Kind::Tuple:
      // A Tuple pattern only ever appears at the top level of a
      // case-clause/lambda-parameter match (see `match` below), never
      // nested inside another pattern -- no pinned evidence needs a
      // nested tuple.
      return std::nullopt;
    case pattern::Kind::Literal: {
      // "A literal pattern matches exactly when the literal and the
      // candidate are Genia-equal" (R18, mirrored from
      // pattern_match.py's IrPatLiteral case) -- reusing the one
      // canonical equality relation rather than a separate comparison,
      // so a kind mismatch (e.g. matching an Integer literal against a
      // Boolean) is correctly never a match.
      if (pattern.literal_is_bool) {
        if (!equality::structural_equal(value::Value::make_boolean(pattern.name == "true"), arg))
          return std::nullopt;
        return Bindings{};
      }
      if (pattern.literal_is_string) {
        if (!equality::structural_equal(value::Value::make_string(pattern.name), arg))
          return std::nullopt;
        return Bindings{};
      }
      if (pattern.literal_is_decimal) {
        auto coefficient =
            bignum::Integer::from_unsigned_decimal(pattern.decimal_coefficient_digits);
        if (!coefficient.has_value()) return std::nullopt;
        const auto literal_value =
            value::Value::make_decimal(*coefficient, pattern.decimal_exponent);
        if (!equality::structural_equal(literal_value, arg)) return std::nullopt;
        return Bindings{};
      }
      auto literal_integer = bignum::Integer::from_unsigned_decimal(pattern.name);
      if (!literal_integer.has_value()) {
        return std::nullopt;
      }
      const value::Value literal_value = value::Value::make_integer(*literal_integer);
      if (!equality::structural_equal(literal_value, arg)) {
        return std::nullopt;
      }
      return Bindings{};
    }
    case pattern::Kind::Named:
      // Only the evaluator can resolve a top-level named arm in its captured scope.
      throw value::UnsupportedError{};
    case pattern::Kind::None: {
      if (arg.kind != value::Kind::Outcome || !arg.outcome_is_none || !arg.outcome_reason)
        return std::nullopt;
      if (pattern.items.empty()) return Bindings{};
      auto bindings = match_atom(pattern.items[0], *arg.outcome_reason);
      if (!bindings || !pattern.has_context) return bindings;
      const auto missing_context = value::Value::make_nil();
      auto context = match_atom(pattern.items[1],
                                arg.outcome_context ? *arg.outcome_context : missing_context);
      if (!context || !merge_bindings(*bindings, std::move(*context))) return std::nullopt;
      return bindings;
    }
    case pattern::Kind::Err: {
      if (arg.kind != value::Kind::Outcome || !arg.outcome_is_err ||
          arg.outcome_reason == nullptr) {
        return std::nullopt;
      }
      auto reason = match_atom(pattern.items[0], *arg.outcome_reason);
      if (!pattern.has_context) return reason;
      const auto missing_context = value::Value::make_nil();
      auto context = match_atom(pattern.items[1],
                                arg.outcome_context ? *arg.outcome_context : missing_context);
      if (!reason.has_value() || !context.has_value()) return std::nullopt;
      if (!merge_bindings(*reason, std::move(*context))) return std::nullopt;
      return reason;
    }
    case pattern::Kind::Some: {
      if (arg.kind != value::Kind::Outcome || arg.outcome_is_err || arg.outcome_is_none ||
          arg.outcome_value == nullptr) {
        return std::nullopt;
      }
      auto value_binding = match_atom(pattern.items[0], *arg.outcome_value);
      if (!pattern.has_context || !value_binding) return value_binding;
      // A 1-argument `some(value)` has no context; match its second slot
      // against the internal null, the reference host's absent-context sentinel
      // (a bound name then holds that null, which the call boundary and
      // `unwrap_or` treat as the reference host's host-null).
      const value::Value context_value =
          arg.outcome_context != nullptr ? *arg.outcome_context : value::Value::make_nil();
      auto context_binding = match_atom(pattern.items[1], context_value);
      if (!context_binding.has_value()) return std::nullopt;
      if (!merge_bindings(*value_binding, std::move(*context_binding))) return std::nullopt;
      return value_binding;
    }
  }
  return std::nullopt;
}

inline std::optional<Bindings> match(const pattern::Pattern& pattern,
                                     const std::vector<value::Value>& args) {
  if (pattern.kind == pattern::Kind::Tuple) {
    if (pattern.items.size() != args.size()) {
      return std::nullopt;
    }
    Bindings result;
    for (size_t i = 0; i < pattern.items.size(); ++i) {
      auto sub = match_atom(pattern.items[i], args[i]);
      if (!sub.has_value()) {
        return std::nullopt;
      }
      if (!merge_bindings(result, std::move(*sub))) {
        return std::nullopt;
      }
    }
    return result;
  }
  if (args.size() != 1) {
    return std::nullopt;
  }
  return match_atom(pattern, args[0]);
}

}  // namespace genia::pattern_match
