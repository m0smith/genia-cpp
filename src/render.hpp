// Canonical rendering for the E24-2..E24-4 vertical slice: the
// auto-display format command mode writes for a program's final result
// (matching genia-2026's `_emit_result`, which uses the debug/display
// representation followed by a single trailing newline). Verified
// directly against the reference host for each kind this slice
// supports: Integer/Boolean render bare (`42`, `true`); String renders
// double-quoted; List renders bracketed with ", " between elements,
// recursively rendering each element the same way (e.g.
// `[["a", 1], ["b", 2]]`).
#pragma once

#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>

#include "bignum.hpp"
#include "utf8.hpp"
#include "value.hpp"

namespace genia::render {

// Render a printable value recursively; return nullopt for unsupported kinds.
inline std::optional<std::string> display(const value::Value& value, bool human = false);

inline std::string render_float64(double number) {
  if (std::isnan(number)) return "float64(nan)";
  if (std::isinf(number)) return number < 0 ? "float64(-inf)" : "float64(inf)";
  if (number == 0.0) return std::signbit(number) ? "float64(-0.0)" : "float64(0.0)";
  char buffer[64];
  auto [end, error] = std::to_chars(buffer, buffer + sizeof(buffer), number);
  if (error != std::errc()) return "";
  std::string inner(buffer, end);
  auto e = inner.find('e');
  if (e == std::string::npos) {
    if (inner.find('.') == std::string::npos) inner += ".0";
  } else {
    if (inner.find('.', 0) == std::string::npos || inner.find('.') > e) inner.insert(e++, ".0");
    if (e + 1 < inner.size() && inner[e + 1] != '+' && inner[e + 1] != '-')
      inner.insert(e + 1, "+");
    size_t exponent_digits = e + 2;
    while (exponent_digits + 1 < inner.size() && inner[exponent_digits] == '0') {
      inner.erase(exponent_digits, 1);
    }
  }
  return "float64(" + inner + ")";
}

// Canonical Decimal display/debug atom, R23 section 2.2, verified
// directly against genia-2026's src/genia/numeric_runtime.py
// `_canonical_decimal_text` (the same function it reuses for Float64's
// inner spelling). `coefficient`/`exponent` must already be canonical
// (R22 section 2): zero is exactly coefficient 0/exponent 0, and a
// nonzero coefficient's magnitude has no trailing base-10 zeros.
inline std::string render_decimal(const bignum::Integer& coefficient, int64_t exponent) {
  const std::string full = coefficient.to_decimal_string();
  const bool negative = !full.empty() && full[0] == '-';
  const std::string digits = negative ? full.substr(1) : full;
  const std::string sign = negative ? "-" : "";
  const int64_t n = static_cast<int64_t>(digits.size());
  const int64_t adjusted_exponent = n + exponent - 1;
  if (adjusted_exponent >= -6 && adjusted_exponent <= 20) {
    const int64_t point_pos = n + exponent;
    std::string body;
    if (point_pos <= 0) {
      body = "0." + std::string(static_cast<size_t>(-point_pos), '0') + digits;
    } else if (point_pos >= n) {
      body = digits + std::string(static_cast<size_t>(point_pos - n), '0') + ".0";
    } else {
      body = digits.substr(0, static_cast<size_t>(point_pos)) + "." +
             digits.substr(static_cast<size_t>(point_pos));
    }
    return sign + body;
  }
  const std::string rest = digits.substr(1);
  const std::string mantissa = digits.substr(0, 1) + "." + (rest.empty() ? "0" : rest);
  const std::string exp_sign = adjusted_exponent >= 0 ? "+" : "-";
  const int64_t abs_adjusted = adjusted_exponent >= 0 ? adjusted_exponent : -adjusted_exponent;
  return sign + mantissa + "e" + exp_sign + std::to_string(abs_adjusted);
}

// A map-literal key renders bare when it is a legal Genia identifier
// (matching genia-2026's src/genia/utf8.py `_format_map_key`'s
// `_GENIA_IDENT_RE` check -- this slice's map-literal keys are always
// produced from a bare identifier or plain string, which already
// satisfies that pattern whenever the string looks identifier-shaped),
// otherwise quoted via the ordinary string debug rendering.
inline bool looks_like_identifier(const std::string& text) {
  if (text.empty()) {
    return false;
  }
  const unsigned char first = static_cast<unsigned char>(text[0]);
  if (!(std::isalpha(first) || first == '_' || first == '$')) {
    return false;
  }
  for (char c : text) {
    const unsigned char uc = static_cast<unsigned char>(c);
    if (!(std::isalnum(uc) || c == '_' || c == '?' || c == '!' || c == '.' || c == '-' ||
          c == '$')) {
      return false;
    }
  }
  return true;
}

// Returns std::nullopt for anything this slice cannot honestly render
// (Bytes and Closure have no pinned evidence requiring a rendered form;
// Opaque never should reach a final program result) -- never a
// placeholder string.
inline std::optional<std::string> display(const value::Value& value, bool human) {
  switch (value.kind) {
    case value::Kind::Integer:
      return value.integer.to_decimal_string();
    case value::Kind::Decimal:
      return render_decimal(value.decimal_coefficient, value.decimal_exponent);
    case value::Kind::Rational:
      // R23 section 2.3: "<numerator>/<denominator>" with no spaces --
      // denominator is always positive after canonicalization (sign
      // carried by the numerator), so no separate sign handling is
      // needed here (unlike Decimal's render_decimal).
      return value.rational_numerator.to_decimal_string() + "/" +
             value.rational_denominator.to_decimal_string();
    case value::Kind::Float64:
      return render_float64(value.float64);
    case value::Kind::Boolean:
      return value.boolean ? "true" : "false";
    case value::Kind::Symbol:
      return value.text;
    case value::Kind::String: {
      if (human) return value.text;
      // R19 U3 deterministic debug escaping (verified directly against
      // src/genia/utf8.py's `_escape_for_debug`): the five short
      // escapes, every other C0 control, DEL, and every C1 control
      // render as `\uXXXX` (four lowercase hex digits); every other
      // scalar renders literally. Reachable now that R26-2's `\uXXXX`
      // string-literal escape (parser.hpp) can construct such content.
      std::string quoted = "\"";
      const auto* data = reinterpret_cast<const unsigned char*>(value.text.data());
      const size_t n = value.text.size();
      size_t i = 0;
      while (i < n) {
        auto decoded = utf8::decode_one_permissive(data, i, n);
        if (!decoded.has_value()) {
          // Structurally malformed byte (should not occur for a
          // well-formed Genia string): pass through verbatim rather
          // than guessing at a replacement.
          quoted.push_back(value.text[i]);
          ++i;
          continue;
        }
        const std::uint32_t cp = decoded->codepoint;
        switch (cp) {
          case '\\':
            quoted += "\\\\";
            break;
          case '"':
            quoted += "\\\"";
            break;
          case '\n':
            quoted += "\\n";
            break;
          case '\r':
            quoted += "\\r";
            break;
          case '\t':
            quoted += "\\t";
            break;
          default:
            if (cp <= 0x1F || cp == 0x7F || (cp >= 0x80 && cp <= 0x9F)) {
              constexpr char hex[] = "0123456789abcdef";
              quoted += "\\u";
              quoted.push_back(hex[(cp >> 12) & 0xF]);
              quoted.push_back(hex[(cp >> 8) & 0xF]);
              quoted.push_back(hex[(cp >> 4) & 0xF]);
              quoted.push_back(hex[cp & 0xF]);
            } else {
              quoted.append(value.text, i, decoded->length);
            }
        }
        i += decoded->length;
      }
      quoted.push_back('"');
      return quoted;
    }
    case value::Kind::List: {
      std::string rendered = "[";
      bool first = true;
      for (const auto& item : *value.list_items) {
        auto item_rendered = display(item, human);
        if (!item_rendered.has_value()) {
          return std::nullopt;
        }
        if (!first) {
          rendered += ", ";
        }
        first = false;
        rendered += *item_rendered;
      }
      rendered += "]";
      return rendered;
    }
    case value::Kind::Map: {
      std::string rendered = "{";
      bool first = true;
      for (const auto& [key, mapped_value] : value.map->items()) {
        auto value_rendered = display(mapped_value, human);
        if (!value_rendered.has_value()) {
          return std::nullopt;
        }
        if (!first) {
          rendered += ", ";
        }
        first = false;
        if (key.kind != value::Kind::String && key.kind != value::Kind::Symbol) {
          return std::nullopt;
        }
        if (key.kind == value::Kind::Symbol || looks_like_identifier(key.text)) {
          rendered += key.text;
        } else {
          auto key_rendered = display(key, human);
          if (!key_rendered.has_value()) {
            return std::nullopt;
          }
          rendered += *key_rendered;
        }
        rendered += ": ";
        rendered += *value_rendered;
      }
      rendered += "}";
      return rendered;
    }
    case value::Kind::Sheet: {
      std::string text = "sheet([";
      bool first_column = true;
      for (const auto& column : value.sheet->columns) {
        auto name = display(column.name);
        if (!name) return std::nullopt;
        if (!first_column) text += ", ";
        first_column = false;
        text += "[" + *name + ", [";
        bool first = true;
        for (const auto& cell : *column.cells) {
          auto rendered = display(cell);
          if (!rendered) return std::nullopt;
          if (!first) text += ", ";
          first = false;
          text += *rendered;
        }
        text += "]]";
      }
      return text + "])";
    }
    case value::Kind::Outcome: {
      if (value.outcome_is_none) {
        auto reason = display(*value.outcome_reason);
        if (!reason.has_value()) return std::nullopt;
        if (value.outcome_context == nullptr) return "none(" + *reason + ")";
        auto context = display(*value.outcome_context, human);
        if (!context.has_value()) return std::nullopt;
        return "none(" + *reason + ", " + *context + ")";
      }
      if (!value.outcome_is_err) {
        auto inner = display(*value.outcome_value, human);
        if (!inner.has_value()) return std::nullopt;
        if (value.outcome_context == nullptr) return "some(" + *inner + ")";
        // The reference renders a present context after the payload, like none and err.
        auto context = display(*value.outcome_context, human);
        if (!context.has_value()) return std::nullopt;
        return "some(" + *inner + ", " + *context + ")";
      }
      auto reason_rendered = display(*value.outcome_reason);
      if (!reason_rendered.has_value()) {
        return std::nullopt;
      }
      std::string rendered = "err(" + *reason_rendered;
      if (value.outcome_context != nullptr) {
        auto context_rendered = display(*value.outcome_context, human);
        if (!context_rendered.has_value()) {
          return std::nullopt;
        }
        rendered += ", " + *context_rendered;
      }
      rendered += ")";
      return rendered;
    }
    case value::Kind::Represented:
      return std::string("<represented>");
    case value::Kind::Bytes:
      // R26-2 bytes_utf8 contract (genia-2026 issue #1024,
      // docs/design/r26-cpp-data-bridge-contract.md section 2): `<bytes N>`
      // where N is the exact byte count, matching the reference host's
      // GeniaBytes.__repr__ (src/genia/values.py) verbatim.
      return "<bytes " + std::to_string(value.text.size()) + ">";
    case value::Kind::Nil:
      return std::string("none(\"nil\")");
    case value::Kind::Protected:
      return value.secret->display();
    case value::Kind::ConfigProvider:
      return std::string("<config-provider>");
    case value::Kind::Closure:
    case value::Kind::Ref:
    case value::Kind::Cell:
    case value::Kind::Process:
    case value::Kind::Flow:
    case value::Kind::StdinSource:
    case value::Kind::Opaque:
      return std::nullopt;
  }
  return std::nullopt;
}

}  // namespace genia::render
