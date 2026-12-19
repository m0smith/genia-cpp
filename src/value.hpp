// Runtime values for the E24-2..E24-7 vertical slice.
//
// Kinds: exact Integer, exact Decimal (E24-7: R22 section 2's
// coefficient/exponent value; literal construction and unary negation
// only at this point in the slice -- Decimal arithmetic/comparison and
// Rational/Float64 remain further E24-7 increments), Boolean, String,
// Bytes (from utf8_encode), List, Map (the native in-house
// insertion-ordered map), Outcome (E24-4: the `err(reason)`/
// `err(reason, context)` recoverable-failure constructor only --
// `some`/`none` remain unimplemented, no pinned evidence needs them),
// Closure (E24-4: a lambda or named-function value -- either a single
// ordinary body evaluated after positional-pattern parameter binding,
// or a local case/pattern-dispatch body tried clause by clause), and an
// opaque placeholder for a known-but-not-yet-callable global binding
// (see global_env.hpp). Float64 is the explicit boxed binary64 domain;
// its arithmetic/comparison integration remains later E24-7 work. This
// is deliberately not a general Genia value representation yet.
#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "bignum.hpp"
#include "config_snapshot.hpp"
#include "pattern.hpp"

namespace genia::lifecycle {
// Forward declaration for the weak state token carried by opaque handles.
struct ScopeState;
}  // namespace genia::lifecycle

namespace genia::core_ir {
struct Node;
}  // namespace genia::core_ir

namespace genia::evaluator {
class Environment;
}  // namespace genia::evaluator

namespace genia::value {

// Discriminator for runtime payloads. Symbol and String share text storage
// with independent equality, map key identity, and rendering rules.
enum class Kind : std::uint8_t {
  Integer,
  Decimal,
  Rational,
  Float64,
  Boolean,
  String,
  Symbol,
  Bytes,
  List,
  Map,
  Sheet,
  Outcome,
  Represented,
  Closure,
  Ref,
  Cell,
  Process,
  // R27 E27-1 Flow phase 1: a lazy, pull-based, single-use Flow, and the
  // process-stdin source `lines` adapts into one.
  Flow,
  StdinSource,
  // The reference host's `None`: what `run(...)` returns. Command mode
  // displays nothing for it (unlike the `none("nil")` Outcome, which does
  // display).
  Nil,
  ConfigProvider,
  Protected,
  Opaque
};

class OrderedMap;
class Ref;
class Cell;
class Process;
class Flow;
// Runtime payload used by value containers and evaluator operations.
struct Value;
// Forward declaration for the immutable column storage owned by runtime Values.
struct Sheet;

// One clause of a local case/pattern-dispatch function body (E24-4's
// `pattern_case_dispatch` category): tried in source order against the
// call's argument list (see pattern_match.hpp's `match`); the first
// clause whose pattern matches supplies the result expression.
struct CaseClause {
  pattern::Pattern pattern;
  std::shared_ptr<core_ir::Node> result;
  std::shared_ptr<core_ir::Node> guard;  // absent means unconditional pattern match
};

// A lambda or named-function value. Exactly one of the case arms or
// `params` is meaningful for a given closure (never both): a
// case-bodied function (e.g. `map_acc`) carries case arms; an ordinary
// named grouped definition also binds `header_names` positionally before arm
// bindings. Explicit-open definitions bind only their arm patterns.
// An ordinary function/lambda
// (e.g. `inc(x) = x + 1`, or `([a, b]) -> a + b`) carries one
// positional pattern per parameter and a single `body` expression.
struct Closure {
  std::vector<pattern::Pattern>
      params;  // one pattern per positional parameter; empty when case arms are used
  std::shared_ptr<core_ir::Node> body;  // populated only when there are no case arms
  std::shared_ptr<evaluator::Environment> captured_env;
  std::string name;  // the bound name for a named function; empty for an anonymous lambda
  // Non-empty for a first-class reference to a native callable (for example
  // `map(upper)` passing `upper` by name): invocation dispatches to the
  // native function of this name instead of evaluating `body`.
  std::string native_name;
  // A native reference that stands in for a prelude body resolving names in
  // the session root keeps that root weakly, so a root binding it does not cycle.
  std::weak_ptr<evaluator::Environment> native_root;
  // Named ordinary definitions retain a shared identity across arities.
  // Each additional definition owns its body/environment; aliases share this
  // closure and observe later arities. No self-pointer is stored here.
  bool is_named_definition = false;
  bool is_template = false;  // A named matcher must return an Outcome.
  bool is_open = false;
  std::vector<std::string> header_names;
  // These declaration fields are mutable after publication. The writer holds
  // the session lock before taking this lock, then a selected record's lock
  // if it is adding a same-arity clause. Readers release before evaluating.
  mutable std::recursive_mutex group_mutex;
  std::vector<std::shared_ptr<Closure>> overloads;
  std::optional<std::string> docstring;
  // Pattern-headed records and later records in this fixed-arity stratum.
  std::optional<pattern::Pattern> header_pattern;
  std::vector<std::shared_ptr<Closure>> same_arity_clauses;
  int declaration_line = 0;

  // Retain the published arm list after unlocking, including across extension.
  std::shared_ptr<const std::vector<CaseClause>> case_arms() const {
    auto lock = std::unique_lock(group_mutex);
    return case_arms_;
  }

  // Publish a complete arm list. Allocation failure leaves the prior list intact.
  void set_case_arms(std::vector<CaseClause> arms) {
    auto snapshot = std::make_shared<const std::vector<CaseClause>>(std::move(arms));
    auto lock = std::unique_lock(group_mutex);
    case_arms_.swap(snapshot);
  }

  // Retain the additional arities for dispatch without holding the group lock.
  std::vector<std::shared_ptr<Closure>> additional_arities() const {
    auto lock = std::unique_lock(group_mutex);
    return overloads;
  }

  // Retain the added records for this arity in declaration order.
  std::vector<std::shared_ptr<Closure>> additional_clauses() const {
    auto lock = std::unique_lock(group_mutex);
    return same_arity_clauses;
  }

  // Return this record's fixed arity without matching or running its body.
  size_t fixed_arity() const {
    return header_pattern ? header_pattern->items.size() : header_names.size();
  }

 private:
  std::shared_ptr<const std::vector<CaseClause>> case_arms_;
};

// A tagged runtime payload. The kind selects which fields callers may read.
struct Value {
  Kind kind = Kind::Opaque;
  // Opaque lifecycle aliases observe expiry without retaining scope resources.
  std::weak_ptr<const lifecycle::ScopeState> scope;
  // A weak owner identity survives expiry and distinguishes a retained handle
  // from other opaque values such as empty_env().
  bool is_scope_handle() const {
    const decltype(scope) empty;
    return kind == Kind::Opaque && (scope.owner_before(empty) || empty.owner_before(scope));
  }

  std::shared_ptr<const config::Snapshot::Secret> secret;   // Opaque carrier shared by aliases.
  std::shared_ptr<const config::Snapshot> config_provider;  // Identity survives value copies.
  bignum::Integer integer;                                  // valid when kind == Integer
  // valid when kind == Decimal (R22 section 2): value is
  // decimal_coefficient * 10^decimal_exponent, canonicalized (zero is
  // exactly coefficient 0/exponent 0; a nonzero coefficient's magnitude
  // has no trailing base-10 zeros -- see parser.hpp's
  // `canonicalize_decimal_literal`).
  bignum::Integer decimal_coefficient;
  int64_t decimal_exponent = 0;
  // valid when kind == Rational (R22 section 3): a *surviving* Rational
  // (one that was not collapsed to Integer at construction time, see
  // rational.hpp's `construct_rational`) always has
  // rational_denominator > 1, sign carried by rational_numerator.
  bignum::Integer rational_numerator;
  bignum::Integer rational_denominator;
  double float64 = 0.0;  // valid when kind == Float64; preserves the exact binary64 bits
  bool boolean = false;  // valid when kind == Boolean
  std::string text;      // String content, Symbol name, or raw Bytes
  std::shared_ptr<std::vector<Value>> list_items;  // valid when kind == List
  std::shared_ptr<OrderedMap> map;                 // valid when kind == Map

  std::shared_ptr<const Sheet> sheet;  // valid when kind == Sheet

  // Outcome (`err(reason)` / `err(reason, context)`): `outcome_context`
  // is nullptr when the 1-argument form was used.
  std::shared_ptr<Value> outcome_reason;
  std::shared_ptr<Value> outcome_context;
  std::shared_ptr<Value> outcome_value;
  bool outcome_is_err = true;
  bool outcome_is_none = false;

  std::string represented_facet;
  std::shared_ptr<Value> represented_value;

  std::shared_ptr<Closure> closure;  // valid when kind == Closure
  std::shared_ptr<Ref> ref;          // valid when kind == Ref
  std::shared_ptr<Cell> cell;        // valid when kind == Cell
  std::shared_ptr<Process> process;  // valid when kind == Process
  std::shared_ptr<Flow> flow;        // valid when kind == Flow

  static Value make_integer(bignum::Integer v) {
    Value value;
    value.kind = Kind::Integer;
    value.integer = std::move(v);
    return value;
  }

  // `coefficient`/`exponent` must already be canonical (R22 section 2)
  // -- this constructor does not re-canonicalize, matching how
  // `make_integer` trusts its caller. The parser's
  // `canonicalize_decimal_literal` (parser.hpp) is the only producer of
  // canonical coefficient/exponent pairs at this slice's scope; negating
  // one (unary minus) preserves canonical form trivially.
  static Value make_decimal(bignum::Integer coefficient, int64_t exponent) {
    Value value;
    value.kind = Kind::Decimal;
    value.decimal_coefficient = std::move(coefficient);
    value.decimal_exponent = exponent;
    return value;
  }

  // `numerator`/`denominator` must already be canonical (R22 section 3:
  // reduced by their positive gcd, denominator positive, denominator
  // never 1 for a surviving Rational) -- this constructor does not
  // re-canonicalize, matching `make_decimal`. `rational.hpp`'s
  // `construct_rational` is the only producer of canonical pairs.
  static Value make_rational(bignum::Integer numerator, bignum::Integer denominator) {
    Value value;
    value.kind = Kind::Rational;
    value.rational_numerator = std::move(numerator);
    value.rational_denominator = std::move(denominator);
    return value;
  }

  static Value make_float64(double v) {
    Value value;
    value.kind = Kind::Float64;
    value.float64 = v;
    return value;
  }

  static Value make_boolean(bool v) {
    Value value;
    value.kind = Kind::Boolean;
    value.boolean = v;
    return value;
  }

  static Value make_string(std::string v) {
    Value value;
    value.kind = Kind::String;
    value.text = std::move(v);
    return value;
  }

  // Create a Symbol from its exact name. The caller supplies parsed identifier text.
  static Value make_symbol(std::string name) {
    Value value;
    value.kind = Kind::Symbol;
    value.text = std::move(name);
    return value;
  }

  static Value make_bytes(std::string v) {
    Value value;
    value.kind = Kind::Bytes;
    value.text = std::move(v);
    return value;
  }

  static Value make_list(std::vector<Value> items) {
    Value value;
    value.kind = Kind::List;
    value.list_items = std::make_shared<std::vector<Value>>(std::move(items));
    return value;
  }

  static Value make_map(std::shared_ptr<OrderedMap> m) {
    Value value;
    value.kind = Kind::Map;
    value.map = std::move(m);
    return value;
  }

  /// Own one opaque carrier. Copies of the Value retain the same identity.
  static Value make_protected(config::Snapshot::Secret secret) {
    Value result;
    result.kind = Kind::Protected;
    result.secret = std::make_shared<const config::Snapshot::Secret>(std::move(secret));
    return result;
  }

  // Own the supplied reason and any non-null context. Missing context has no slot.
  static Value make_outcome_err(Value reason, std::optional<Value> context) {
    Value value;
    value.kind = Kind::Outcome;
    value.outcome_reason = std::make_shared<Value>(std::move(reason));
    // A missing pattern slot binds host null. Explicit Genia nil is an
    // Outcome and must retain its position as a supplied context.
    if (context && context->kind != Kind::Nil) {
      value.outcome_context = std::make_shared<Value>(std::move(*context));
    }
    return value;
  }

  static Value make_outcome_some(Value inner, std::optional<Value> context = std::nullopt) {
    Value value;
    value.kind = Kind::Outcome;
    value.outcome_is_err = false;
    value.outcome_value = std::make_shared<Value>(std::move(inner));
    if (context.has_value()) {
      value.outcome_context = std::make_shared<Value>(std::move(*context));
    }
    return value;
  }

  static Value make_outcome_none(Value reason, Value context) {
    Value value;
    value.kind = Kind::Outcome;
    value.outcome_is_err = false;
    value.outcome_is_none = true;
    value.outcome_reason = std::make_shared<Value>(std::move(reason));
    value.outcome_context = std::make_shared<Value>(std::move(context));
    return value;
  }

  static Value make_outcome_none(Value reason) {
    Value value;
    value.kind = Kind::Outcome;
    value.outcome_is_err = false;
    value.outcome_is_none = true;
    value.outcome_reason = std::make_shared<Value>(std::move(reason));
    return value;
  }

  static Value make_represented(std::string facet, Value inner) {
    Value value;
    value.kind = Kind::Represented;
    value.represented_facet = std::move(facet);
    value.represented_value = std::make_shared<Value>(std::move(inner));
    return value;
  }

  static Value make_closure(std::shared_ptr<Closure> c) {
    Value value;
    value.kind = Kind::Closure;
    value.closure = std::move(c);
    return value;
  }

  static Value make_ref(std::shared_ptr<Ref> r) {
    Value value;
    value.kind = Kind::Ref;
    value.ref = std::move(r);
    return value;
  }

  static Value make_cell(std::shared_ptr<Cell> c) {
    Value value;
    value.kind = Kind::Cell;
    value.cell = std::move(c);
    return value;
  }

  static Value make_process(std::shared_ptr<Process> p) {
    Value value;
    value.kind = Kind::Process;
    value.process = std::move(p);
    return value;
  }

  static Value make_flow(std::shared_ptr<Flow> f) {
    Value value;
    value.kind = Kind::Flow;
    value.flow = std::move(f);
    return value;
  }

  static Value make_nil() {
    Value value;
    value.kind = Kind::Nil;
    return value;
  }

  static Value make_stdin_source() {
    Value value;
    value.kind = Kind::StdinSource;
    return value;
  }

  static Value make_native_ref(std::string name) {
    auto closure = std::make_shared<Closure>();
    closure->native_name = std::move(name);
    return make_closure(std::move(closure));
  }

  static Value make_opaque() {
    Value value;
    value.kind = Kind::Opaque;
    return value;
  }
};

// Ordered column storage with an independent row count. A published Sheet is const;
// shared cell sequences retain exact Value handles across projections and attachments.
struct Sheet {
  // Keep the original name, its canonical Map identity and immutable cell storage.
  struct Column {
    Value name;
    std::string key;
    std::shared_ptr<const std::vector<Value>> cells;
  };

  std::vector<Column> columns;
  size_t row_count;
};

// The native in-house insertion-ordered map primitive (per
// docs/design/r24/dependency-toolchain-policy.md: a vector of pairs
// plus a hash index, never std::map/std::unordered_map, which do not
// preserve insertion order). Key legality/equivalence follows R18
// exactly (docs/design/r18-portable-value-equality-contract.md "Legal
// map keys and key equivalence"): key identity is exactly Genia `==`,
// so lookup never falls back to a host container's own key rules --
// see equality.hpp's `map_key_encoding`, which this type uses
// exclusively for its hash index.
class OrderedMap {
 public:
  // Returns the index of an existing entry for `key_encoding`, or
  // appends a fresh entry and returns its index.
  size_t put(const std::string& key_encoding, Value key, Value mapped_value) {
    auto it = index_.find(key_encoding);
    if (it != index_.end()) {
      entries_[it->second].first = std::move(key);
      entries_[it->second].second = std::move(mapped_value);
      return it->second;
    }
    const size_t new_index = entries_.size();
    entries_.emplace_back(std::move(key), std::move(mapped_value));
    index_.emplace(key_encoding, new_index);
    return new_index;
  }

  bool has(const std::string& key_encoding) const { return index_.count(key_encoding) > 0; }

  const Value* get(const std::string& key_encoding) const {
    auto it = index_.find(key_encoding);
    if (it == index_.end()) {
      return nullptr;
    }
    return &entries_[it->second].second;
  }

  void remove(const std::string& key_encoding) {
    auto it = index_.find(key_encoding);
    if (it == index_.end()) {
      return;
    }
    const size_t removed_index = it->second;
    entries_.erase(entries_.begin() + static_cast<long>(removed_index));
    index_.erase(it);
    for (auto& pair_entry : index_) {
      if (pair_entry.second > removed_index) {
        --pair_entry.second;
      }
    }
  }

  size_t count() const { return entries_.size(); }

  const std::vector<std::pair<Value, Value>>& items() const { return entries_; }

 private:
  std::vector<std::pair<Value, Value>> entries_;
  std::unordered_map<std::string, size_t> index_;
};

/// Inspect only transport containers, never closures, references or lazy sources.
/// Borrow nodes for the duration of the scan and visit shared subtrees once.
inline bool contains_protected(const Value& root) {
  std::vector<const Value*> pending{&root};
  std::set<const Value*> seen;
  while (!pending.empty()) {
    auto node = pending.back();
    pending.pop_back();
    if (!node || !seen.insert(node).second) continue;
    switch (node->kind) {
      case Kind::Protected:
        return true;
      case Kind::Outcome:
        pending.push_back(node->outcome_value.get());
        pending.push_back(node->outcome_reason.get());
        pending.push_back(node->outcome_context.get());
        break;
      case Kind::Represented:
        pending.push_back(node->represented_value.get());
        break;
      case Kind::List:
        for (const auto& item : *node->list_items) pending.push_back(&item);
        break;
      case Kind::Map:
        for (const auto& [key, item] : node->map->items()) {
          pending.push_back(&key);
          pending.push_back(&item);
        }
        break;
      case Kind::Sheet:
        for (const auto& column : node->sheet->columns) {
          pending.push_back(&column.name);
          for (const auto& item : *column.cells) pending.push_back(&item);
        }
        break;
      default:
        break;
    }
  }
  return false;
}

}  // namespace genia::value
