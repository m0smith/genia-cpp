// Native callable primitives for the E24-2..E24-7 vertical slice.
//
// map_new/map_get/map_put/map_has?/map_remove/map_count/map_items are,
// in genia-2026's real prelude (src/genia/std/prelude/map.genia), each
// a trivial single-clause, positional-parameter pass-through to a
// native primitive of the same shape (e.g.
// `map_put(map, key, value) = _map_put(map, key, value)`) -- see
// docs/design/r24/native-primitive-inventory.md's "Explicitly NOT
// native" section, which reserves prelude-sourced interpretation for
// list/map helpers in general. `err` is the same trivial-wrapper case
// (`err(..args) = _err(..args)`), except its wrapper needs a variadic
// rest parameter this slice does not otherwise implement -- see
// global_env.hpp's header comment. `_sum`/`_seq_type_error` are
// genuinely native in the real host too (no prelude wrapper at all);
// `sum`'s own trivial wrapper (`sum(xs) = _sum(xs)`) IS interpreted from
// real Genia source (the math unit), like `map`/`map_acc` (the list
// unit; see global_env.hpp), since it
// needs no variadic parameter and costs nothing extra to source
// genuinely. This project implements these wrappers natively rather
// than interpreting their prelude source text because doing so is
// behaviorally IDENTICAL (each wrapper adds no logic beyond the
// argument pass-through, or -- for `err` -- would need scope this slice
// has no other reason to add). Genuine prelude-source interpretation
// for non-trivial prelude functions (real recursion/pattern dispatch,
// e.g. `map`/`map_acc`) is real as of E24-4 -- see global_env.hpp.
//
// utf8_encode is a native Python builtin in the reference host too
// (env.set, not register_autoload) -- native here matches, not departs
// from, the reference host's own architecture.
#pragma once

#include <optional>
#include <vector>

#include "cell.hpp"
#include "config_host.hpp"
#include "equality.hpp"
#include "float64.hpp"
#include "flow.hpp"
#include "format.hpp"
#include "json.hpp"
#include "process.hpp"
#include "rational.hpp"
#include "ref.hpp"
#include "render.hpp"
#include "runtime_io.hpp"
#include "utf8.hpp"
#include "value.hpp"

namespace genia::native_functions {

using value::Value;

/// Return a descriptor field by its string key, or nullptr when absent.
inline const Value* descriptor_field(const Value& descriptor, const std::string& name) {
  for (const auto& [field, item] : descriptor.map->items()) {
    if (field.kind == value::Kind::String && field.text == name) return &item;
  }
  return nullptr;
}

/// A configuration key is a non-empty string without NUL (reference `_valid_key`).
inline bool valid_config_key(const Value& key) {
  return key.kind == value::Kind::String && !key.text.empty() &&
         key.text.find('\0') == std::string::npos;
}

/// Insert an owned value under a string key into a fresh descriptor or context.
inline void put_string_field(Value& map, const std::string& name, Value item) {
  auto key = Value::make_string(name);
  map.map->put(equality::map_key_encoding(key), key, std::move(item));
}

/// Return only the portable parse context, discarding all supplied argument data.
inline Value config_args_error() {
  auto context = Value::make_map(std::make_shared<value::OrderedMap>());
  put_string_field(context, "source_kind", Value::make_symbol("arguments"));
  put_string_field(context, "stage", Value::make_symbol("parse"));
  return Value::make_outcome_err(Value::make_string("config-source-invalid"), context);
}

/// Construct a public failure without carrying host data or exceptions.
inline Value source_error(size_t index, const std::string& reason, const std::string& stage = "") {
  auto context = Value::make_map(std::make_shared<value::OrderedMap>());
  put_string_field(context, "source_index", Value::make_integer(bignum::Integer::from_u64(index)));
  if (!stage.empty()) {
    put_string_field(context, "source_kind", Value::make_symbol("dotenv"));
    put_string_field(context, "stage", Value::make_symbol(stage));
  }
  return Value::make_outcome_err(Value::make_string(reason), context);
}

/// Borrow validated descriptors until construction returns. Only external
/// sources need callbacks. Each callback runs once, in descriptor order.
/// Stop at the first failure and discard every partially populated source.
inline Value acquire_sources(const Value& descriptors, std::vector<config::Source>& sources) {
  const auto& host = config::host;
  for (size_t i = 0; i < sources.size(); ++i) {
    const auto& descriptor = (*descriptors.list_items)[i];
    const auto& kind = descriptor_field(descriptor, "kind")->text;
    if (kind == "values") continue;
    if (kind == "environment") {
      if (!host.environment) return source_error(i, "config-source-unavailable");
      try {
        sources[i] = host.environment();
      } catch (...) {
        return source_error(i, "config-provider-failure");
      }
      for (const auto& [key, item] : sources[i]) {
        if (key.empty() || key.find('\0') != key.npos)
          return source_error(i, "config-provider-failure");
        // The reference decodes malformed entries with surrogate escapes and
        // then behaves host-specifically, so refuse rather than approximate.
        if (!utf8::is_well_formed(key) || !utf8::is_well_formed(item))
          throw value::UnsupportedError{};
      }
      continue;
    }
    if (!host.dotenv) return source_error(i, "config-source-unavailable", "acquire");
    std::optional<std::string> bytes;
    try {
      bytes = host.dotenv(descriptor_field(descriptor, "path")->text);
    } catch (...) {
      return source_error(i, "config-provider-failure", "acquire");
    }
    if (!bytes) {
      if (!descriptor_field(descriptor, "required")->boolean) continue;
      return source_error(i, "config-provider-failure", "acquire");
    }
    if (!utf8::is_well_formed(*bytes)) return source_error(i, "config-source-invalid", "decode");
    auto parsed = config::parse_dotenv(*bytes);
    if (!parsed) return source_error(i, "config-source-invalid", "parse");
    sources[i] = std::move(*parsed);
  }
  Value result;
  result.kind = value::Kind::ConfigProvider;
  result.config_provider = std::make_shared<const config::Snapshot>(sources);
  return Value::make_outcome_some(result);
}

/// Validate every descriptor before host access. Misuse throws FlowError
/// in descriptor order. Successful construction owns all snapshot data.
inline Value config_provider(const Value& descriptors) {
  using value::Kind;
  if (descriptors.kind != Kind::List)
    throw value::FlowError{"config_provider expected a list of source descriptors, received " +
                           flow::runtime_type_name(descriptors)};
  std::vector<config::Source> sources;

  for (const auto& descriptor : *descriptors.list_items) {
    const auto at = std::to_string(sources.size());
    if (descriptor.kind != Kind::Map)
      throw value::FlowError{"config_provider expected a source descriptor map at index " + at +
                             ", received " + flow::runtime_type_name(descriptor)};
    const Value* kind = descriptor_field(descriptor, "kind");
    if (!kind)
      throw value::FlowError{"config_provider expected a source kind symbol at index " + at +
                             ", received none"};
    if (kind->kind != Kind::Symbol)
      throw value::FlowError{"config_provider expected a source kind symbol at index " + at +
                             ", received " + flow::runtime_type_name(*kind)};
    auto& source = sources.emplace_back();
    if (kind->text == "environment") continue;
    if (kind->text == "dotenv") {
      const auto* path = descriptor_field(descriptor, "path");
      const auto* required = descriptor_field(descriptor, "required");
      size_t fields = 0;
      for (const auto& [key, item] : descriptor.map->items())
        if (key.kind == Kind::String) ++fields;
      if (fields != 3 || !path || !valid_config_key(*path) || !required ||
          required->kind != Kind::Boolean)
        throw value::FlowError{
            "config_provider expected a valid dotenv descriptor at source index " + at};
      continue;
    }
    if (kind->text != "values")
      throw value::FlowError{"config_provider received unsupported source kind at index " + at};
    const Value* entries = descriptor_field(descriptor, "values");
    if (!entries)
      throw value::FlowError{"config_provider expected a values map at index " + at +
                             ", received none"};
    if (entries->kind != Kind::Map)
      throw value::FlowError{"config_provider expected a values map at index " + at +
                             ", received " + flow::runtime_type_name(*entries)};

    for (const auto& [key, item] : entries->map->items()) {
      if (!valid_config_key(key) || item.kind != Kind::String)
        throw value::FlowError{
            "config_provider expected valid string keys and string values at source index " + at};
      source.emplace(key.text, item.text);
    }
  }
  return acquire_sources(descriptors, sources);
}

/// Validate borrowed inputs before parsing. Misuse raises FlowError, syntax errors
/// return an atomic Outcome. Only valid standard calls acquire external sources.
inline std::optional<Value> config_arguments(const std::vector<Value>& args, bool standard) {
  using value::Kind;
  if (standard) {
    if (args[0].kind != Kind::Map)
      throw value::FlowError{"config_standard expected an overrides map, received " +
                             flow::runtime_type_name(args[0])};
    for (const auto& [key, item] : args[0].map->items())
      if (!valid_config_key(key) || item.kind != Kind::String)
        throw value::FlowError{
            "config_standard expected valid string keys and string values in overrides"};
  }
  const auto& input = args[standard ? 1 : 0];
  const std::string expected =
      standard ? "config_standard expected an argument list" : "config_args expected a list";
  if (input.kind != Kind::List)
    throw value::FlowError{expected + " of strings, received " + flow::runtime_type_name(input)};
  const auto& tokens = *input.list_items;
  for (const auto& token : tokens)
    if (token.kind != Kind::String) throw value::FlowError{expected + " containing only strings"};
  if (args.size() == 3 && !valid_config_key(args[2]))
    throw value::FlowError{"config_standard expected a non-empty dotenv path string without NUL"};

  auto values = Value::make_map(std::make_shared<value::OrderedMap>());
  for (size_t i = 0; i < tokens.size(); i += 2) {
    const auto& option = tokens[i].text;
    if (option == "--") break;
    if (!option.starts_with("--") || i + 1 == tokens.size()) return config_args_error();
    std::string key;
    bool initial = true;
    for (size_t j = 2; j < option.size(); ++j) {
      char c = option[j];
      if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
      if (c >= 'A' && c <= 'Z')
        initial = false;
      else if (!initial && c == '-') {
        c = '_';
        initial = true;
      } else if (initial || c < '0' || c > '9')
        return config_args_error();
      key += c;
    }
    if (initial || values.map->has(equality::map_key_encoding(Value::make_string(key))))
      return config_args_error();
    put_string_field(values, key, tokens[i + 1]);
  }
  auto descriptor = Value::make_map(std::make_shared<value::OrderedMap>());
  put_string_field(descriptor, "kind", Value::make_symbol("values"));
  put_string_field(descriptor, "values", values);
  if (!standard) return Value::make_outcome_some(descriptor);
  auto overrides = Value::make_map(std::make_shared<value::OrderedMap>());
  put_string_field(overrides, "kind", Value::make_symbol("values"));
  put_string_field(overrides, "values", args[0]);
  auto environment = Value::make_map(std::make_shared<value::OrderedMap>());
  put_string_field(environment, "kind", Value::make_symbol("environment"));
  auto dotenv = Value::make_map(std::make_shared<value::OrderedMap>());
  put_string_field(dotenv, "kind", Value::make_symbol("dotenv"));
  put_string_field(dotenv, "path", args.size() == 3 ? args[2] : Value::make_string(".env"));
  put_string_field(dotenv, "required", Value::make_boolean(args.size() == 3));
  return config_provider(Value::make_list({overrides, descriptor, environment, dotenv}));
}

/// Validate purposes before secret_get lookup and after secret_view prefix checks.
/// The symbol text stays host-side and is never included in diagnostics.
inline void check_purpose(const Value& purpose, const std::string& operation) {
  if (purpose.kind != value::Kind::Symbol || purpose.text.empty())
    throw value::FlowError{operation + " expected a non-empty purpose symbol"};
}

/// Look up one key with the reference `_get_configuration` validation order:
/// provider, then key. Misuse names `operation` and never includes key text.
inline Value config_lookup(const Value& provider, const Value& key, const std::string& operation,
                           const Value* purpose = nullptr) {
  if (provider.kind != value::Kind::ConfigProvider)
    throw value::FlowError{operation + " expected a configuration provider, received " +
                           flow::runtime_type_name(provider)};
  if (!valid_config_key(key))
    throw value::FlowError{operation +
                           " expected a non-empty configuration key string without NUL, received " +
                           flow::runtime_type_name(key)};
  if (purpose) {
    auto secret = provider.config_provider->secret(key.text, purpose->text);
    if (!secret) return Value::make_outcome_none(Value::make_string("config-missing"));
    return Value::make_outcome_some(Value::make_protected(std::move(*secret)));
  }
  auto found = provider.config_provider->get(key.text);
  if (found) return Value::make_outcome_some(Value::make_string(*found));
  return Value::make_outcome_none(Value::make_string("config-missing"));
}

// Names that may be passed around as first-class function values (for
// example `map(upper)`, or a bare `lines`/`collect` pipeline stage).
inline bool is_first_class(const std::string& name) {
  return name == "lifecycle_require" || name == "lifecycle_repeat" || name == "lifecycle_child" ||
         name == "lifecycle_scope" || name == "lifecycle_context" || name == "lines" ||
         name == "collect" || name == "run" || name == "keep_some" || name == "_pipe_run" ||
         name == "upper" || name == "trim" || name == "parse_int" || name == "some?" ||
         name == "print" || name == "length" || name == "map_keys" || name == "map_values";
}

inline bool is_ascii(const std::string& text) {
  for (const unsigned char c : text) {
    if (c >= 0x80) return false;
  }
  return true;
}

// The ASCII whitespace set Python's `str.strip()`/`str.isspace()` uses.
inline bool is_ascii_space(unsigned char c) {
  return c == ' ' || (c >= '\t' && c <= '\r') || (c >= 0x1c && c <= 0x1f);
}

inline std::string ascii_strip(const std::string& text) {
  size_t begin = 0;
  size_t end = text.size();
  while (begin < end && is_ascii_space(static_cast<unsigned char>(text[begin]))) ++begin;
  while (end > begin && is_ascii_space(static_cast<unsigned char>(text[end - 1]))) --end;
  return text.substr(begin, end - begin);
}

// `parse_int(text)`: base-10 `int(text.strip())` parsing, the reference host's
// `parse_int_fn`. Only ASCII input is decided here (Unicode whitespace and
// digits are not implemented, so such input is unsupported by the caller).
inline Value parse_int_result(const std::string& text) {
  const std::string stripped = ascii_strip(text);
  bool valid = !stripped.empty();
  size_t index = 0;
  bool negative = false;
  if (valid && (stripped[0] == '+' || stripped[0] == '-')) {
    negative = stripped[0] == '-';
    index = 1;
  }
  std::string digits;
  bool previous_underscore = true;  // rejects a leading underscore
  for (; valid && index < stripped.size(); ++index) {
    const char c = stripped[index];
    if (c >= '0' && c <= '9') {
      digits.push_back(c);
      previous_underscore = false;
    } else if (c == '_' && !previous_underscore) {
      previous_underscore = true;
    } else {
      valid = false;
    }
  }
  if (valid && (digits.empty() || previous_underscore)) valid = false;
  if (valid) {
    auto magnitude = bignum::Integer::from_unsigned_decimal(digits);
    if (magnitude.has_value()) {
      return Value::make_outcome_some(
          Value::make_integer(negative ? magnitude->negate() : *magnitude));
    }
  }
  auto context = std::make_shared<value::OrderedMap>();
  const std::vector<std::pair<std::string, Value>> entries = {
      {"source", Value::make_string("parse_int")},
      {"expected", Value::make_string("integer_string")},
      {"received", Value::make_string(text)},
      {"base", Value::make_integer(*bignum::Integer::from_unsigned_decimal("10"))}};
  for (const auto& [key, mapped] : entries) {
    auto key_value = Value::make_string(key);
    context->put(equality::map_key_encoding(key_value), key_value, mapped);
  }
  return Value::make_outcome_none(Value::make_string("parse-error"), Value::make_map(context));
}

// R27 E27-1 string and output natives used by the first-wave Flow cases.
// Each decides only ASCII input; any non-ASCII string is left unsupported
// rather than guessing Unicode case mapping or whitespace classification.
inline std::optional<Value> call_flow_support(const std::string& name,
                                              const std::vector<Value>& args) {
  // A Flow reaching a per-item string function is the reference host's
  // `<name> expected a string, received flow` TypeError; pipe mode turns it
  // into "Pipe mode passes a Flow through each stage" guidance. Only the
  // Flow-argument case is decided here; other non-string arguments stay
  // unsupported.
  if ((name == "upper" || name == "trim" || name == "parse_int") && args.size() == 1 &&
      args[0].kind == value::Kind::Flow) {
    throw value::FlowError{name + " expected a string, received flow"};
  }
  if (name == "contains" && args.size() == 2 &&
      ((args[0].kind == value::Kind::Flow &&
        (args[1].kind == value::Kind::String || args[1].kind == value::Kind::Flow)) ||
       (args[1].kind == value::Kind::Flow && args[0].kind == value::Kind::String))) {
    throw value::FlowError{"contains expected a string, received flow"};
  }
  if (name == "argv" && args.empty() && runtime_io::g_argv.has_value()) {
    std::vector<Value> items;
    for (const auto& arg : *runtime_io::g_argv) items.push_back(Value::make_string(arg));
    return Value::make_list(std::move(items));
  }
  if (name == "upper" && args.size() == 1 && args[0].kind == value::Kind::String &&
      is_ascii(args[0].text)) {
    std::string upper = args[0].text;
    for (auto& c : upper) {
      if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }
    return Value::make_string(std::move(upper));
  }
  if (name == "trim" && args.size() == 1 && args[0].kind == value::Kind::String &&
      is_ascii(args[0].text)) {
    return Value::make_string(ascii_strip(args[0].text));
  }
  if (name == "concat" && args.size() == 2 && args[0].kind == value::Kind::String &&
      args[1].kind == value::Kind::String) {
    return Value::make_string(args[0].text + args[1].text);
  }
  if (name == "contains" && args.size() == 2 && args[0].kind == value::Kind::String &&
      args[1].kind == value::Kind::String) {
    // Byte search over well-formed UTF-8 is exactly code-point substring search.
    return Value::make_boolean(args[0].text.find(args[1].text) != std::string::npos);
  }
  if (name == "parse_int" && args.size() == 1 && args[0].kind == value::Kind::String &&
      is_ascii(args[0].text)) {
    return parse_int_result(args[0].text);
  }
  if (name == "print" && args.size() == 1) {
    // `print(x)` writes display(x) + newline and returns x. Only the kinds
    // whose display form is evidenced are handled.
    std::optional<std::string> rendered;
    if (args[0].kind == value::Kind::String) {
      rendered = args[0].text;
    } else if (args[0].kind == value::Kind::Outcome && args[0].outcome_value &&
               args[0].outcome_value->kind == value::Kind::String && !args[0].outcome_context) {
      // Qualified lookups print their successful string payload in display mode.
      rendered = render::display(args[0], true);
    } else if (equality::is_numeric_kind(args[0].kind) || args[0].kind == value::Kind::Boolean ||
               args[0].kind == value::Kind::Symbol) {
      rendered = render::display(args[0]);
    } else if (args[0].kind == value::Kind::List) {
      // A list displays as its elements' display forms; only elements whose
      // display equals their debug form (numbers, Booleans and Symbols) are supported.
      bool decided = true;
      for (const auto& item : *args[0].list_items) {
        decided =
            decided && (equality::is_numeric_kind(item.kind) || item.kind == value::Kind::Boolean ||
                        item.kind == value::Kind::Symbol);
      }
      if (decided) rendered = render::display(args[0]);
    }
    if (!rendered.has_value()) return std::nullopt;
    value::WorkerRun::write_line(*rendered);
    return args[0];
  }
  return std::nullopt;
}

// Construct the shared map lookup miss and retain the original typed key.
inline Value missing_map_key(const Value& key) {
  auto context = std::make_shared<value::OrderedMap>();
  auto field = Value::make_string("key");
  context->put(equality::map_key_encoding(field), field, key);
  return Value::make_outcome_none(Value::make_string("missing-key"), Value::make_map(context));
}

// The reference `map_items` contract: the entries of a Map as `[key, value]` pairs
// in insertion order, with the original key values. Any other value is the
// programmer-misuse diagnostic naming the received type (also raised by map_keys
// and map_values, which the reference prelude defines over map_items). Throws
// FlowError for misuse and UnsupportedError for an unnamed internal kind.
inline std::vector<Value> map_entry_pairs(const Value& candidate) {
  if (candidate.kind != value::Kind::Map) {
    throw value::FlowError{"map_items expected a map as first argument, received " +
                           flow::runtime_type_name(candidate)};
  }
  std::vector<Value> pairs;
  pairs.reserve(candidate.map->count());
  for (const auto& [key, mapped_value] : candidate.map->items()) {
    pairs.push_back(Value::make_list({key, mapped_value}));
  }
  return pairs;
}

// Returns std::nullopt when `name`/arity is not one of this slice's
// native callables, or when a call's arguments are shaped in a way
// this slice cannot honestly evaluate (e.g. a map key of a kind that
// is not yet a legal key -- see equality.hpp's map_key_encoding_checked).
// Callers must treat std::nullopt as "this case is unsupported", never
// attempt a fallback value.
inline std::optional<Value> call(const std::string& name, const std::vector<Value>& args) {
  using value::Kind;
  if (name == "secret_get" && args.size() == 3) {
    check_purpose(args[2], name);
    return config_lookup(args[0], args[1], name, &args[2]);
  }
  if (name == "protected_match" && args.size() == 2) {
    if (args[0].kind != Kind::String)
      throw value::FlowError{"protected_match expected a non-empty facet string, received " +
                             flow::runtime_type_name(args[0])};
    if (args[0].text.empty())
      throw value::FlowError{"protected_match expected a non-empty facet string"};
    if (args[0].text != "secret")
      throw value::FlowError{"protected_match expected reserved protected facet \"secret\""};
    if (args[1].kind == Kind::Protected) return Value::make_outcome_some(args[1]);
    return Value::make_outcome_none(Value::make_string("representation-mismatch"));
  }
  if ((name == "strip_representation" || name == "represent" || name == "representation_match") &&
      args.size() == 2 && args[0].kind == Kind::String && args[0].text == "secret")
    throw value::FlowError{name + " cannot use reserved protected facet \"secret\""};
  // inspect and trace delegate to log in the reference prelude.
  if ((name == "inspect" && args.size() == 1) || (name == "trace" && args.size() == 2))
    for (const auto& arg : args)
      if (value::contains_protected(arg)) throw value::FlowError{"protected-value: log"};
  if (name == "print" || name == "log")
    for (const auto& arg : args)
      if (value::contains_protected(arg)) throw value::FlowError{"protected-value: " + name};
  // Strict JSON rejects non-json outer facets before inspecting the payload.
  if (name == "json_encode" && args.size() == 1 &&
      (args[0].kind != Kind::Represented || args[0].represented_facet == "json") &&
      value::contains_protected(args[0])) {
    auto context = Value::make_map(std::make_shared<value::OrderedMap>());
    put_string_field(context, "operation", Value::make_string("json-encode"));
    return Value::make_outcome_err(Value::make_string("protected-value"), context);
  }
  if (name == "debug_repr" && args.size() == 1 && value::contains_protected(args[0])) {
    auto text = render::display(args[0]);
    if (!text) return std::nullopt;
    return Value::make_string(*text);
  }
  if (name == "assert_eq" && args.size() == 2 &&
      (value::contains_protected(args[0]) || value::contains_protected(args[1]))) {
    if (!equality::structural_equal(args[0], args[1])) throw value::FlowError{"assert_eq failed"};
    return Value::make_outcome_none(Value::make_string("nil"));
  }
  if ((name == "upper" || name == "trim" || name == "parse_int" || name == "utf8_encode") &&
      args.size() == 1 && args[0].kind == Kind::Protected)
    throw value::FlowError{name + " expected a string, received protected"};
  if ((name == "concat" || name == "contains") && args.size() == 2 &&
      (args[0].kind == Kind::Protected ||
       (args[0].kind == Kind::String && args[1].kind == Kind::Protected)))
    throw value::FlowError{name + " expected a string, received protected"};
  if ((name == "map_put" || name == "map_get" || name == "map_has?" || name == "map_remove") &&
      args.size() == (name == "map_put" ? 3u : 2u) && args[0].kind == Kind::Map &&
      equality::protected_key(args[1]))
    throw value::FlowError{"protected values cannot be map keys"};
  if (name == "config_args" && args.size() == 1) return config_arguments(args, false);
  if (name == "config_standard" && (args.size() == 2 || args.size() == 3))
    return config_arguments(args, true);
  if (name == "config_provider" && args.size() == 1) return config_provider(args[0]);
  if (name == "debug_repr" && args.size() == 1 && args[0].kind == value::Kind::ConfigProvider)
    return Value::make_string("<config-provider>");
  if (name == "config_get" && args.size() == 2)
    return config_lookup(args[0], args[1], "config_get");
  if (auto support = call_flow_support(name, args); support.has_value()) return support;
  if (name == "some") {
    // `some(value[, context])`; the reference rejects any other argument count at
    // call time. Absence payloads are wrapped, never propagated (some is aware).
    if (args.size() == 1) return Value::make_outcome_some(args[0]);
    if (args.size() == 2) {
      // The internal null (a missing absence context) means no context, not a none.
      if (args[1].kind == value::Kind::Nil) return Value::make_outcome_some(args[0]);
      return Value::make_outcome_some(args[0], args[1]);
    }
    throw value::FlowError{"some(...) expects 1 or 2 arguments"};
  }
  if (name == "length" && args.size() == 1) {
    // The reference prelude counts through `length_acc(xs, 0)` whose clauses accept
    // only a list; any other value fails with that helper's no-match diagnostic.
    if (args[0].kind == value::Kind::List) {
      return Value::make_integer(bignum::Integer::from_u64(args[0].list_items->size()));
    }
    if (equality::nesting_exceeds(args[0], 1000)) return std::nullopt;
    auto rendered =
        render::display(Value::make_list({args[0], Value::make_integer(bignum::Integer())}));
    if (!rendered.has_value()) return std::nullopt;
    throw value::FlowError{"No matching case for function length_acc/2 with arguments " +
                           *rendered};
  }
  // The evaluator calls this projection only while root `map/2` is the List
  // unit's own declaration (evaluator.hpp `call_map_projection`).
  if ((name == "map_keys" || name == "map_values") && args.size() == 1) {
    std::vector<Value> selected;
    const size_t index = name == "map_keys" ? 0 : 1;
    for (const auto& pair : map_entry_pairs(args[0])) selected.push_back((*pair.list_items)[index]);
    return Value::make_list(std::move(selected));
  }
  if (name == "none" && args.size() == 1) return Value::make_outcome_none(args[0]);
  if (name == "none" && args.size() == 2 && args[0].kind == value::Kind::String &&
      args[1].kind == value::Kind::Map)
    return Value::make_outcome_none(args[0], args[1]);
  if (name == "cell" && args.size() == 1) return Value::make_cell(value::Cell::create(args[0]));
  if (name == "cell_with_state" && args.size() == 1 && args[0].kind == value::Kind::Ref)
    return Value::make_cell(value::Cell::create_with_state(args[0].ref));
  if ((name == "cell_get" || name == "cell_state") && args.size() == 1 &&
      args[0].kind == value::Kind::Cell)
    return args[0].cell->get(true);
  if (name == "cell_status" && args.size() == 1 && args[0].kind == value::Kind::Cell) {
    const auto status = args[0].cell->status();
    return Value::make_string(status == value::Cell::Status::Ready     ? "ready"
                              : status == value::Cell::Status::Stopped ? "stopped"
                                                                       : "failed");
  }
  if ((name == "cell_alive?" || name == "cell_failed?") && args.size() == 1 &&
      args[0].kind == value::Kind::Cell) {
    const auto status = args[0].cell->status();
    return Value::make_boolean(name == "cell_alive?" ? status == value::Cell::Status::Ready
                                                     : status == value::Cell::Status::Failed);
  }
  if (name == "cell_error" && args.size() == 1 && args[0].kind == value::Kind::Cell) {
    auto error = args[0].cell->error();
    if (error.has_value()) return Value::make_outcome_some(Value::make_string(*error));
    return Value::make_outcome_none(Value::make_string("nil"));
  }
  if (name == "cell_stop" && args.size() == 1 && args[0].kind == value::Kind::Cell) {
    args[0].cell->stop();
    return args[0];
  }
  if (name == "restart_cell" && args.size() == 2 && args[0].kind == value::Kind::Cell) {
    args[0].cell->restart(args[1]);
    return args[0];
  }
  if (name == "_r25_await_idle" && args.empty() && value::g_r25_fixture_enabled) {
    value::R25Quiescence::await_idle();
    return Value::make_boolean(true);
  }
  if ((name == "process_alive?" || name == "process_failed?") && args.size() == 1 &&
      args[0].kind == value::Kind::Process)
    return Value::make_boolean(name == "process_alive?" ? args[0].process->alive()
                                                        : args[0].process->failed());
  if (name == "process_error" && args.size() == 1 && args[0].kind == value::Kind::Process) {
    auto error = args[0].process->error();
    if (error.has_value()) return Value::make_outcome_some(Value::make_string(*error));
    return Value::make_outcome_none(Value::make_string("nil"));
  }
  if (name == "append" && args.size() == 2 && args[0].kind == value::Kind::List &&
      args[1].kind == value::Kind::List) {
    std::vector<Value> items = *args[0].list_items;
    items.insert(items.end(), args[1].list_items->begin(), args[1].list_items->end());
    return Value::make_list(std::move(items));
  }
  if ((name == "some?" || name == "is_some?") && args.size() == 1)
    return Value::make_boolean(args[0].kind == value::Kind::Outcome && !args[0].outcome_is_err &&
                               !args[0].outcome_is_none);
  if (name == "ref" && args.empty()) {
    return Value::make_ref(std::make_shared<value::Ref>());
  }
  if (name == "ref" && args.size() == 1) {
    return Value::make_ref(std::make_shared<value::Ref>(args[0]));
  }
  if (name == "ref_get" && args.size() == 1 && args[0].kind == value::Kind::Ref) {
    return args[0].ref->get();
  }
  if (name == "ref_set" && args.size() == 2 && args[0].kind == value::Kind::Ref) {
    return args[0].ref->set(args[1]);
  }
  if (name == "ref_is_set" && args.size() == 1 && args[0].kind == value::Kind::Ref) {
    return Value::make_boolean(args[0].ref->is_set());
  }
  if (name == "json_encode" && args.size() == 1) {
    auto encoded = strict_json::encode_value(args[0]);
    if (encoded.value.has_value()) {
      return Value::make_outcome_some(*encoded.value,
                                      strict_json::success_context("encode", "encoded"));
    }
    return Value::make_outcome_err(Value::make_symbol(strict_json::reason(encoded.failure)),
                                   strict_json::build_context("encode", "error", encoded.failure));
  }
  // Argument-kind validation (String or Bytes) happens in evaluator.hpp
  // before this native is ever reached -- a non-String/Bytes argument is
  // a `StatefulRuntimeError` (contract: programmer misuse, not a
  // recoverable Outcome), matching `error-json-decode-input-type.yaml`.
  if (name == "json_decode" && args.size() == 1 &&
      (args[0].kind == value::Kind::String || args[0].kind == value::Kind::Bytes)) {
    std::string text;
    if (args[0].kind == value::Kind::Bytes) {
      if (!utf8::is_well_formed(args[0].text)) {
        strict_json::Failure failure{strict_json::Error::InvalidJson};
        // No dedicated `invalid_json_utf8` Error enumerator is needed
        // yet -- no pinned evidence constructs malformed UTF-8 bytes for
        // this path (contract section 6), so this is an honest,
        // conservative fallback rather than a fabricated distinct code
        // path.
        return Value::make_outcome_err(Value::make_string("invalid_json_utf8"),
                                       strict_json::build_context("decode", "error", failure));
      }
      text = args[0].text;
    } else {
      text = args[0].text;
    }
    auto decoded = strict_json::decode_document(text);
    if (decoded.value.has_value()) {
      return Value::make_outcome_some(Value::make_represented("json", *decoded.value),
                                      strict_json::success_context("decode", "decoded"));
    }
    return Value::make_outcome_err(Value::make_symbol(strict_json::reason(decoded.failure)),
                                   strict_json::build_context("decode", "error", decoded.failure));
  }
  if (name == "represent" && args.size() == 2 && args[0].kind == value::Kind::String) {
    return Value::make_represented(args[0].text, args[1]);
  }
  if (name == "nth" && args.size() == 2 && args[0].kind == value::Kind::Integer &&
      args[1].kind == value::Kind::List) {
    // src/genia/std/prelude/list.genia's `nth(n, xs)`: `some(value)` for
    // an in-range zero-based index, else
    // `none("index-out-of-bounds", {index, length})`.
    static const bignum::Integer zero = bignum::Integer::from_u64(0);
    const auto& items = *args[1].list_items;
    const bool negative = bignum::Integer::compare(args[0].integer, zero) < 0;
    bool in_range = false;
    size_t index = 0;
    if (!negative) {
      auto index_u64 = args[0].integer.to_u64();
      if (index_u64.has_value() && *index_u64 < items.size()) {
        in_range = true;
        index = static_cast<size_t>(*index_u64);
      }
    }
    if (in_range) return Value::make_outcome_some(items[index]);
    auto context = std::make_shared<value::OrderedMap>();
    auto put = [&](const std::string& key, Value val) {
      auto key_value = Value::make_string(key);
      context->put(equality::map_key_encoding(key_value), key_value, std::move(val));
    };
    put("index", args[0]);
    put("length", Value::make_integer(bignum::Integer::from_u64(items.size())));
    return Value::make_outcome_none(Value::make_string("index-out-of-bounds"),
                                    Value::make_map(context));
  }
  if (name == "none?" && args.size() == 1) {
    return Value::make_boolean(args[0].kind == value::Kind::Outcome && !args[0].outcome_is_err &&
                               args[0].outcome_is_none);
  }
  if (name == "get" && args.size() == 2 && args[1].kind == value::Kind::Map) {
    // src/genia/std/prelude/option.genia's `get(key, target)`: `some(value)`
    // for a present legal key, else `none("missing-key", {key})`.
    auto key_encoding = equality::map_key_encoding_checked(args[0]);
    if (!key_encoding.has_value()) return std::nullopt;
    const Value* found = args[1].map->get(*key_encoding);
    if (found != nullptr) return Value::make_outcome_some(*found);
    return missing_map_key(args[0]);
  }
  if (name == "unwrap_or" && args.size() == 2) {
    // `unwrap_or(default, option)`: a some payload, or the default for an absence
    // Outcome. Anything else, including the internal null a missing absence context
    // binds, is the reference misuse error.
    const Value& option = args[1];
    if (option.kind == value::Kind::Outcome && option.outcome_is_none && !option.outcome_is_err) {
      return args[0];
    }
    if (option.kind == value::Kind::Outcome && !option.outcome_is_err &&
        option.outcome_value != nullptr) {
      return *option.outcome_value;
    }
    throw value::FlowError{"unwrap_or expected an option value, received " +
                           flow::runtime_type_name(option)};
  }
  if (name == "representation_match" && args.size() == 2 && args[0].kind == value::Kind::String) {
    if (args[1].kind == value::Kind::Represented && args[0].text == args[1].represented_facet) {
      return Value::make_outcome_some(*args[1].represented_value);
    }
    // genia-2026's real `representation_match` returns
    // `none("representation-mismatch")` for any non-matching value
    // (unrepresented, or represented under a different facet) --
    // src/genia/builtins.py's `representation_match_fn` -- rather than
    // being honestly unsupported outside the exact-match case.
    return Value::make_outcome_none(Value::make_string("representation-mismatch"));
  }
  if (name == "display" && args.size() == 1) {
    // Explicit display leaves nested text unquoted. Command results use debug rendering.
    auto rendered = render::display(args[0], true);
    if (!rendered.has_value()) return std::nullopt;
    return Value::make_string(*rendered);
  }
  if (name == "format" && args.size() == 2) {
    if (args[0].kind != value::Kind::String || args[1].kind != value::Kind::Map)
      return std::nullopt;
    auto rendered = format::render_template(args[0].text, *args[1].map);
    if (!rendered.has_value()) return std::nullopt;
    return Value::make_string(std::move(*rendered));
  }
  if (name == "float64" && args.size() == 1) {
    return float64::from_exact(args[0]);
  }
  if (name == "exact" && args.size() == 1) {
    return float64::to_exact(args[0]);
  }
  if (name == "rational" && args.size() == 2) {
    // R22 section 3: both arguments must be Integers; a zero
    // denominator is deterministic numeric misuse (this slice has no
    // diagnostic-worthy error path yet -- see rational.hpp's
    // `construct_rational` -- so it is honestly unsupported rather than
    // a fabricated diagnostic, matching `1 / 0`'s own convention).
    if (args[0].kind != value::Kind::Integer || args[1].kind != value::Kind::Integer) {
      return std::nullopt;
    }
    return rational::construct_rational(args[0].integer, args[1].integer);
  }
  if (name == "map_new" && args.empty()) {
    return Value::make_map(std::make_shared<value::OrderedMap>());
  }
  if (name == "map_put" && args.size() == 3) {
    if (args[0].kind != value::Kind::Map) {
      return std::nullopt;
    }
    auto key_encoding = equality::map_key_encoding_checked(args[1]);
    if (!key_encoding.has_value()) {
      return std::nullopt;
    }
    // map_put returns a NEW map (source unchanged) per its @doc
    // contract; this slice's OrderedMap has no structural sharing yet,
    // so a full copy is the honest (if not optimized) way to preserve
    // that "returned unchanged" guarantee for the original binding.
    auto new_map = std::make_shared<value::OrderedMap>(*args[0].map);
    new_map->put(*key_encoding, args[1], args[2]);
    return Value::make_map(new_map);
  }
  if (name == "map_get" && args.size() == 2) {
    if (args[0].kind != value::Kind::Map) {
      return std::nullopt;
    }
    auto key_encoding = equality::map_key_encoding_checked(args[1]);
    if (!key_encoding.has_value()) {
      return std::nullopt;
    }
    const Value* found = args[0].map->get(*key_encoding);
    // A miss for any legal key is the shared typed Outcome (the same mechanism as
    // `get`), carrying the exact original key. Illegal keys returned unsupported above.
    if (found == nullptr) return missing_map_key(args[1]);
    return *found;
  }
  if (name == "map_has?" && args.size() == 2) {
    if (args[0].kind != value::Kind::Map) {
      return std::nullopt;
    }
    auto key_encoding = equality::map_key_encoding_checked(args[1]);
    if (!key_encoding.has_value()) {
      return std::nullopt;
    }
    return Value::make_boolean(args[0].map->has(*key_encoding));
  }
  if (name == "map_remove" && args.size() == 2) {
    if (args[0].kind != value::Kind::Map) {
      return std::nullopt;
    }
    auto key_encoding = equality::map_key_encoding_checked(args[1]);
    if (!key_encoding.has_value()) {
      return std::nullopt;
    }
    auto new_map = std::make_shared<value::OrderedMap>(*args[0].map);
    new_map->remove(*key_encoding);
    return Value::make_map(new_map);
  }
  if (name == "map_count" && args.size() == 1) {
    if (args[0].kind != value::Kind::Map) {
      return std::nullopt;
    }
    return Value::make_integer(bignum::Integer::from_u64(args[0].map->count()));
  }
  if (name == "map_items" && args.size() == 1) {
    return Value::make_list(map_entry_pairs(args[0]));
  }
  if (name == "err" && (args.size() == 1 || args.size() == 2)) {
    // The real prelude wrapper is `err(..args) = _err(..args)` -- a
    // trivial pass-through (see global_env.hpp's header comment for why
    // this one, unlike `map`, is implemented natively rather than
    // parsed: it needs a variadic rest parameter this slice does not
    // otherwise implement).
    std::optional<Value> context;
    if (args.size() == 2) {
      context = args[1];
    }
    return Value::make_outcome_err(args[0], context);
  }
  if (name == "_sum" && args.size() == 1 && args[0].kind == value::Kind::Flow) {
    throw value::FlowError{"sum expected a list, received flow"};
  }
  if (name == "_sum" && args.size() == 1) {
    if (args[0].kind != value::Kind::List) {
      return std::nullopt;
    }
    bignum::Integer total = bignum::Integer::from_u64(0);
    for (const auto& item : *args[0].list_items) {
      if (item.kind != value::Kind::Integer) {
        // Real `sum` also accepts Float64; this slice has no Float64
        // yet (E24-7 scope), so a non-Integer item is unsupported
        // rather than silently coerced.
        return std::nullopt;
      }
      total = total.add(item.integer);
    }
    return Value::make_integer(total);
  }
  if (name == "_seq_type_error") {
    // Real `_seq_type_error` raises a diagnostic-worthy TypeError; this
    // slice does not yet normalize arbitrary runtime errors (E24-5
    // scope -- only the one deterministic undefined-name case is
    // wired, see evaluator.hpp), and no pinned evidence ever reaches
    // this native (it is map_acc's non-list-argument error arm), so it
    // is honestly unsupported rather than a fabricated diagnostic.
    return std::nullopt;
  }
  if (name == "utf8_encode" && args.size() == 1) {
    if (args[0].kind != value::Kind::String) {
      return std::nullopt;
    }
    // The reference host's utf8_encode encodes a Unicode string into
    // its UTF-8 byte sequence. This slice already stores string
    // literals as their raw UTF-8 source bytes (no escape processing
    // beyond plain text -- see parser.hpp), so encoding is exactly
    // that stored byte content reinterpreted as Bytes.
    return Value::make_bytes(args[0].text);
  }
  if (name == "utf8_decode" && args.size() == 1) {
    // R26-2 bytes_utf8 contract (genia-2026 issue #1024,
    // docs/design/r26-cpp-data-bridge-contract.md section 2): well-formed
    // input only. A non-Bytes argument, or genuinely malformed UTF-8
    // bytes, is honestly `unsupported` here -- this slice does not yet
    // normalize either into a diagnostic-worthy error (matching
    // `utf8_encode`'s own existing non-String-argument convention just
    // above), and no shared evidence pins the malformed-input error path
    // (contract section 6: Genia source cannot construct arbitrary
    // invalid UTF-8 bytes today, so the error path cannot be honestly
    // evidenced yet either).
    if (args[0].kind != value::Kind::Bytes) {
      return std::nullopt;
    }
    if (!utf8::is_well_formed(args[0].text)) {
      return std::nullopt;
    }
    return Value::make_string(args[0].text);
  }
  return std::nullopt;
}

}  // namespace genia::native_functions
