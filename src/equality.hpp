// R18 portable value equality for the E24-2..E24-7 vertical slice's
// supported kinds (Integer, Decimal, Rational, Boolean, String, Symbol, Bytes,
// List; Map is compared structurally too though no pinned evidence
// exercises it).
//
// docs/design/r18-portable-value-equality-contract.md: equality is ONE
// relation (==, !=), implemented as a single internal dispatch over
// Genia semantic kinds -- never falling back to host-language equality
// for a kind this dispatch does not recognize, and never letting a host
// container's own key rules decide map-key identity (see
// map_key_encoding below, which every OrderedMap operation in
// evaluator.hpp routes through). Different kinds compare unequal,
// except R22 section 10.1's "Exact family" bridge (Integer/Decimal/
// Rational compare by mathematical value in every pairing -- see
// `exact_family_equal` below), which extends R18's own pre-R22
// Integer/"float" numeric-equality bridge ("Numeric equality" table).
// This was required as soon as Decimal literals parse at all (E24-7
// increment 1 discovered this the hard way: enabling Decimal literals
// without it turned two previously-honestly-`unsupported`
// spec/eval/r18-*.yaml cases into wrong `ok` results). Increment 7 extends
// that same relation to Float64 comparison and numeric map-key identity.
#pragma once

#include <bit>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

#include "bignum.hpp"
#include "flow.hpp"
#include "value.hpp"

namespace genia::equality {

// R22 section 10.1 "Exact family": Integer, Decimal, and Rational
// compare by mathematical value for `==`/`!=`, in every pairing --
// extending R18's own pre-R22 Integer/"float" numeric-equality bridge
// ("Numeric equality" table; R22 section 14: "R18 owns equality/key
// architecture; R22 extends only the numeric cases inside that
// architecture"). Every exact-family value has a unique exact
// numerator/denominator representation (Integer I -> I/1; Decimal
// coefficient*10^exponent -> coefficient/1 when exponent >= 0,
// otherwise coefficient/10^-exponent; Rational is already
// numerator/denominator), so two exact-family values are mathematically
// equal exactly when their numerator/denominator pairs are equal after
// cross-multiplication (`n1*d2 == n2*d1`) -- this never rounds either
// operand through a host binary float, matching the contract's explicit
// prohibition on lossy integer/Decimal-to-float conversion.
inline bool is_exact_family_kind(value::Kind kind) {
  return kind == value::Kind::Integer || kind == value::Kind::Decimal ||
         kind == value::Kind::Rational;
}

// Recognize the exact family and boxed Float64, excluding Boolean even though
// some host languages treat it as numeric. This performs no value conversion.
inline bool is_numeric_kind(value::Kind kind) {
  return is_exact_family_kind(kind) || kind == value::Kind::Float64;
}

// Return owned exact numerator/positive denominator for a valid exact-family
// Value. Callers must exclude other kinds and supply canonical Rational data
// and representable Decimal exponents; this does not validate those invariants
// or enforce the Python numeric resource limit. Decimal powers allocate/iterate
// with exponent magnitude, so no unbounded exponent or host-parity claim applies.
inline std::pair<bignum::Integer, bignum::Integer> exact_family_numerator_denominator(
    const value::Value& v) {
  const bignum::Integer one = bignum::Integer::from_u64(1);
  if (v.kind == value::Kind::Integer) {
    return {v.integer, one};
  }
  if (v.kind == value::Kind::Rational) {
    return {v.rational_numerator, v.rational_denominator};
  }
  // Decimal: coefficient * 10^exponent, as an exact fraction.
  const bignum::Integer ten = bignum::Integer::from_u64(10);
  if (v.decimal_exponent >= 0) {
    bignum::Integer numerator = v.decimal_coefficient;
    for (int64_t i = 0; i < v.decimal_exponent; ++i) {
      numerator = numerator.mul(ten);
    }
    return {numerator, one};
  }
  bignum::Integer denominator = one;
  for (int64_t i = 0; i < -v.decimal_exponent; ++i) {
    denominator = denominator.mul(ten);
  }
  return {v.decimal_coefficient, denominator};
}

// Compare two valid exact-family Values by integer cross-products without
// floating conversion. Fraction-helper preconditions and allocation costs apply;
// operands are not mutated and bignum allocation failures propagate.
inline bool exact_family_equal(const value::Value& a, const value::Value& b) {
  const auto [numerator_a, denominator_a] = exact_family_numerator_denominator(a);
  const auto [numerator_b, denominator_b] = exact_family_numerator_denominator(b);
  return bignum::Integer::compare(numerator_a.mul(denominator_b), numerator_b.mul(denominator_a)) ==
         0;
}

// R22 section 10.1: "Integer, Decimal, and Rational compare by
// mathematical value for ==, !=, <, <=, >, and >=." Same
// numerator/denominator-pair + cross-multiplication technique as
// `exact_family_equal`, extended to ordering: since
// `exact_family_numerator_denominator` always produces a strictly
// positive denominator for every exact-family kind (Integer: 1;
// Decimal: a positive power of 10; Rational: positive by
// canonicalization), `n_a/d_a` compares to `n_b/d_b` exactly as
// `n_a*d_b` compares to `n_b*d_a`, with no sign-flip caveat. Returns a
// negative/zero/positive int mirroring `bignum::Integer::compare`.
inline int exact_family_compare(const value::Value& a, const value::Value& b) {
  const auto [numerator_a, denominator_a] = exact_family_numerator_denominator(a);
  const auto [numerator_b, denominator_b] = exact_family_numerator_denominator(b);
  return bignum::Integer::compare(numerator_a.mul(denominator_b), numerator_b.mul(denominator_a));
}

// Exact numerator/denominator for a finite IEEE-754 binary64 value.
// This decodes the represented dyadic value directly from its bits;
// the exact operand in a mixed comparison is never converted to double.
inline std::pair<bignum::Integer, bignum::Integer> finite_float64_numerator_denominator(double v) {
  const uint64_t bits = std::bit_cast<uint64_t>(v);
  const uint64_t fraction = bits & ((uint64_t{1} << 52) - 1);
  const int biased = static_cast<int>((bits >> 52) & 0x7ffu);
  if (biased == 0 && fraction == 0) {
    return {bignum::Integer(), bignum::Integer::from_u64(1)};
  }
  const uint64_t significand = biased == 0 ? fraction : ((uint64_t{1} << 52) | fraction);
  const int exponent2 = biased == 0 ? -1074 : biased - 1023 - 52;
  bignum::Integer numerator = bignum::Integer::from_u64(significand);
  bignum::Integer denominator = bignum::Integer::from_u64(1);
  if (exponent2 >= 0) {
    numerator = numerator.shift_left(static_cast<size_t>(exponent2));
  } else {
    denominator = denominator.shift_left(static_cast<size_t>(-exponent2));
  }
  if ((bits >> 63) != 0) numerator = numerator.negate();
  return {numerator, denominator};
}

// Numeric relation result; Unordered also represents a non-numeric input, not
// an exception or a fabricated ordering for NaN.
enum class NumericOrder : std::uint8_t { Less, Equal, Greater, Unordered };

// Compare numeric Values exactly, decoding finite Float64 to its represented
// dyadic ratio rather than rounding exact operands. NaN or non-numeric input is
// Unordered; signed zeros compare equal, infinities order by sign. Canonical
// exact-family preconditions apply and allocations may throw; no mutation occurs.
inline NumericOrder numeric_compare(const value::Value& a, const value::Value& b) {
  if (!is_numeric_kind(a.kind) || !is_numeric_kind(b.kind)) return NumericOrder::Unordered;
  if ((a.kind == value::Kind::Float64 && std::isnan(a.float64)) ||
      (b.kind == value::Kind::Float64 && std::isnan(b.float64))) {
    return NumericOrder::Unordered;
  }
  if (a.kind == value::Kind::Float64 && std::isinf(a.float64)) {
    if (b.kind == value::Kind::Float64 && std::isinf(b.float64) &&
        std::signbit(a.float64) == std::signbit(b.float64)) {
      return NumericOrder::Equal;
    }
    return std::signbit(a.float64) ? NumericOrder::Less : NumericOrder::Greater;
  }
  if (b.kind == value::Kind::Float64 && std::isinf(b.float64)) {
    return std::signbit(b.float64) ? NumericOrder::Greater : NumericOrder::Less;
  }
  const auto [numerator_a, denominator_a] = a.kind == value::Kind::Float64
                                                ? finite_float64_numerator_denominator(a.float64)
                                                : exact_family_numerator_denominator(a);
  const auto [numerator_b, denominator_b] = b.kind == value::Kind::Float64
                                                ? finite_float64_numerator_denominator(b.float64)
                                                : exact_family_numerator_denominator(b);
  const int comparison =
      bignum::Integer::compare(numerator_a.mul(denominator_b), numerator_b.mul(denominator_a));
  if (comparison < 0) return NumericOrder::Less;
  if (comparison > 0) return NumericOrder::Greater;
  return NumericOrder::Equal;
}

// One canonical identity for every legal numeric key. Reducing the
// exact fraction makes Integer/Decimal/Rational/finite-Float64 keys
// collide iff the ordinary numeric equality relation says they are equal.
inline std::optional<std::string> numeric_map_key_encoding(const value::Value& key) {
  if (key.kind == value::Kind::Float64) {
    if (std::isnan(key.float64)) return std::nullopt;
    if (std::isinf(key.float64)) return std::signbit(key.float64) ? "N:-inf" : "N:+inf";
  }
  auto [numerator, denominator] = key.kind == value::Kind::Float64
                                      ? finite_float64_numerator_denominator(key.float64)
                                      : exact_family_numerator_denominator(key);
  const bignum::Integer divisor = bignum::Integer::gcd(numerator, denominator);
  auto reduced_numerator = numerator.exact_divide(divisor);
  auto reduced_denominator = denominator.exact_divide(divisor);
  if (!reduced_numerator.has_value() || !reduced_denominator.has_value()) return std::nullopt;
  numerator = std::move(*reduced_numerator);
  denominator = std::move(*reduced_denominator);
  return "N:" + numerator.to_decimal_string() + "/" + denominator.to_decimal_string();
}

// Return an owned legal-key identity for numbers, Boolean, String, Symbol and recursive Lists;
// reject NaN and all other kinds with nullopt. Numeric cross-kind equality shares one reduced
// fraction identity; Boolean keys remain distinct. No caller diagnostic is raised.
inline std::optional<std::string> map_key_encoding_checked(const value::Value& key) {
  if (is_numeric_kind(key.kind)) return numeric_map_key_encoding(key);
  switch (key.kind) {
    case value::Kind::Boolean:
      return std::string("B:") + (key.boolean ? "1" : "0");
    case value::Kind::String:
      return "S:" + key.text;
    case value::Kind::Symbol:
      return "Y:" + key.text;
    case value::Kind::List: {
      std::string encoding = "L:";
      for (const auto& item : *key.list_items) {
        auto child = map_key_encoding_checked(item);
        if (!child) return std::nullopt;
        encoding += std::to_string(child->size()) + ":" + *child;
      }
      return encoding;
    }
    default:
      return std::nullopt;
  }
}

// Check for a protected key in canonicalization order. Stop at an earlier
// unsupported component to avoid replacing its diagnostic with a later one.
inline bool protected_key(const value::Value& key) {
  if (key.kind == value::Kind::Protected) return true;
  if (key.kind == value::Kind::Represented) return protected_key(*key.represented_value);
  if (key.kind == value::Kind::List)
    for (const auto& item : *key.list_items)
      if (!map_key_encoding_checked(item)) return protected_key(item);
  return false;
}

// Return a legal key identity, or an empty string sentinel for an illegal key.
// Callers must enforce key legality; this helper does not throw a misuse diagnostic.
// An empty String key is still legal and encodes as "S:". Allocation errors propagate.
inline std::string map_key_encoding(const value::Value& key) {
  auto encoding = map_key_encoding_checked(key);
  return encoding.value_or(std::string());
}

// Compare this host's bounded Value subset without reading Ref/Cell/Process/Flow
// contents: those handles compare by entity identity. Numbers use numeric_compare;
// lists compare recursively in order and maps by encoded keys/recursive values,
// independent of insertion order. Outcomes compare by constructor kind, payload or
// reason and context; Represented values by facet and payload. Mismatched
// non-numeric kinds are false. Scope handles compare by owner identity even
// after expiry. Other opaque values and StdinSource compare unequal. Require
// valid acyclic containers and handles. Recursion and allocation have no
// additional bound here.
inline bool structural_equal(const value::Value& a, const value::Value& b);

// Recursion bound for structural_equal. The reference host fails on very deep values
// with a recursion error, so a bounded refusal is honest; the native stack is not.
constexpr int kMaxEqualityDepth = 10000;
// Per-thread nesting counter for structural_equal.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
inline thread_local int g_equality_depth = 0;

// True when `candidate` nests containers or Outcomes deeper than `limit` levels. The
// walk stops at `limit`, so its own recursion is bounded by that limit. Pure.
inline bool nesting_exceeds(const value::Value& candidate, int limit) {
  if (limit < 0) return true;
  auto exceeds = [&](const std::shared_ptr<value::Value>& child) {
    return child != nullptr && nesting_exceeds(*child, limit - 1);
  };
  switch (candidate.kind) {
    case value::Kind::List:
      for (const auto& item : *candidate.list_items) {
        if (nesting_exceeds(item, limit - 1)) return true;
      }
      return false;
    case value::Kind::Map:
      for (const auto& [key, mapped] : candidate.map->items()) {
        if (nesting_exceeds(key, limit - 1) || nesting_exceeds(mapped, limit - 1)) return true;
      }
      return false;
    case value::Kind::Sheet:
      for (const auto& column : candidate.sheet->columns) {
        if (nesting_exceeds(column.name, limit - 1)) return true;
        for (const auto& cell : *column.cells) {
          if (nesting_exceeds(cell, limit - 1)) return true;
        }
      }
      return false;
    case value::Kind::Outcome:
      return exceeds(candidate.outcome_value) || exceeds(candidate.outcome_reason) ||
             exceeds(candidate.outcome_context);
    case value::Kind::Represented:
      return exceeds(candidate.represented_value);
    default:
      return false;
  }
}

// Compare two optional shared payload slots: both absent are equal, one absent is
// unequal, otherwise the pointed-to Values compare structurally. No mutation.
inline bool optional_slot_equal(const std::shared_ptr<value::Value>& left,
                                const std::shared_ptr<value::Value>& right) {
  if (left == nullptr || right == nullptr) return left == nullptr && right == nullptr;
  return structural_equal(*left, *right);
}

// Outcomes compare by exact constructor kind first, so some, none and err never
// equal one another because their contents resemble. Some compares its payload,
// none and err their reason; every kind then compares its context, where an
// absent context equals only another absent one (never an empty Map).
inline bool outcome_equal(const value::Value& a, const value::Value& b) {
  if (a.outcome_is_err != b.outcome_is_err || a.outcome_is_none != b.outcome_is_none) return false;
  const bool is_some = !a.outcome_is_err && !a.outcome_is_none;
  const bool payload_equal = is_some ? optional_slot_equal(a.outcome_value, b.outcome_value)
                                     : optional_slot_equal(a.outcome_reason, b.outcome_reason);
  return payload_equal && optional_slot_equal(a.outcome_context, b.outcome_context);
}

// The comparison itself; see structural_equal for the contract. Recursive calls go
// through structural_equal so every nesting level is counted against the bound.
inline bool structural_equal_unbounded(const value::Value& a, const value::Value& b) {
  if (is_numeric_kind(a.kind) && is_numeric_kind(b.kind)) {
    return numeric_compare(a, b) == NumericOrder::Equal;
  }
  if (a.kind != b.kind) {
    return false;
  }
  switch (a.kind) {
    case value::Kind::Integer:
    case value::Kind::Decimal:
    case value::Kind::Rational:
      return exact_family_equal(a, b);  // unreachable: handled above, kept for switch coverage
    case value::Kind::Float64:
      return false;  // unreachable: all numeric pairs are handled above
    case value::Kind::Boolean:
      return a.boolean == b.boolean;
    case value::Kind::String:
    case value::Kind::Symbol:
    case value::Kind::Bytes:
      return a.text == b.text;
    case value::Kind::List: {
      const auto& left_items = *a.list_items;
      const auto& right_items = *b.list_items;
      if (left_items.size() != right_items.size()) {
        return false;
      }
      for (size_t i = 0; i < left_items.size(); ++i) {
        if (!structural_equal(left_items[i], right_items[i])) {
          return false;
        }
      }
      return true;
    }
    case value::Kind::Map: {
      if (a.map->count() != b.map->count()) {
        return false;
      }
      for (const auto& [key, mapped_value] : a.map->items()) {
        const std::string encoding = map_key_encoding(key);
        const value::Value* other_value = b.map->get(encoding);
        if (other_value == nullptr || !structural_equal(mapped_value, *other_value)) {
          return false;
        }
      }
      return true;
    }
    case value::Kind::Sheet: {
      const auto& left = *a.sheet;
      const auto& right = *b.sheet;
      if (left.row_count != right.row_count || left.columns.size() != right.columns.size())
        return false;
      for (size_t i = 0; i < left.columns.size(); ++i) {
        const auto& first = left.columns[i];
        const auto& second = right.columns[i];
        if (first.key != second.key) return false;
        for (size_t row = 0; row < left.row_count; ++row) {
          if (!structural_equal((*first.cells)[row], (*second.cells)[row])) return false;
        }
      }
      return true;
    }
    case value::Kind::Outcome:
      return outcome_equal(a, b);
    case value::Kind::Represented:
      // Representation layers stay ordered: facet identity plus the carried value.
      return a.represented_facet == b.represented_facet &&
             optional_slot_equal(a.represented_value, b.represented_value);
    case value::Kind::Closure:
      // R18: functions are identity-bearing; one closure entity equals itself. Every
      // reference to the same native binding denotes that one entity in the reference
      // host, while this host materializes a closure per reference, so references
      // with the same native name compare equal.
      // A native that captures state (a configuration view) is a distinct entity
      // per construction, so only capture-free native references share identity.
      return a.closure == b.closure ||
             (!a.closure->native_name.empty() && !a.closure->captured_env &&
              !b.closure->captured_env && a.closure->native_name == b.closure->native_name);
    case value::Kind::Ref:
      return a.ref == b.ref;
    case value::Kind::Cell:
      return a.cell == b.cell;
    case value::Kind::Process:
      return a.process == b.process;
    case value::Kind::Flow:
      return a.flow == b.flow;
    case value::Kind::Nil:
      return true;  // Two internal nulls compare equal, distinct from Outcome none.
    case value::Kind::Protected:
      return *a.secret == *b.secret;
    case value::Kind::ConfigProvider:
      return a.config_provider == b.config_provider;
    case value::Kind::Opaque:
      return a.is_scope_handle() && b.is_scope_handle() && !a.scope.owner_before(b.scope) &&
             !b.scope.owner_before(a.scope);
    case value::Kind::StdinSource:
      return false;
  }
  return false;
}

// Definition of structural_equal (declared above, where its contract is documented):
// counts one nesting level, refusing with UnsupportedError past kMaxEqualityDepth, and
// restores the count on every exit including exceptions.
inline bool structural_equal(const value::Value& a, const value::Value& b) {
  if (++g_equality_depth > kMaxEqualityDepth) {
    --g_equality_depth;
    throw value::UnsupportedError{};
  }
  try {
    const bool equal = structural_equal_unbounded(a, b);
    --g_equality_depth;
    return equal;
  } catch (...) {
    --g_equality_depth;
    throw;
  }
}

}  // namespace genia::equality
