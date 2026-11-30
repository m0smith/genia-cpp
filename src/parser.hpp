// Lexer + recursive-descent parser for the E24-2..E24-4 vertical slice.
//
// Grammar (deliberately minimal -- see genia-cpp AGENTS.md / issue
// scope):
//
//   program    := statement*
//   statement  := func_def | assignment | pipeline_expr
//   func_def   := IDENT '(' (IDENT (',' IDENT)*)? ')' '=' func_body
//   func_body  := case_clauses | pipeline_expr
//   case_clauses := case_clause ('|' case_clause)*
//   case_clause  := (pattern_tuple | pattern_atom) ('?' pipeline_expr)? '->' pipeline_expr
//   assignment := IDENT '=' pipeline_expr
//   pipeline_expr := expr ('|>' expr)*
//   expr       := equality
//   equality   := comparison (('==' | '!=') comparison)*
//   comparison := additive (('<' | '<=' | '>' | '>=') additive)*
//   additive   := term (('+' | '-') term)*
//   term       := factor (('*' | '/' | '%') factor)*
//   factor     := INTEGER | STRING | 'true' | 'false' | list | map_literal
//               | lambda | '(' pipeline_expr ')' | call | IDENT
//   lambda     := '(' (pattern_atom (',' pattern_atom)*)? ')' '->' expr
//   list       := '[' (list_item (',' list_item)*)? ']'
//   list_item  := '..' expr | expr
//   map_literal:= '{' ((IDENT | STRING) ':' expr (',' (IDENT | STRING) ':' expr)*)? '}'
//   call       := IDENT '(' (expr (',' expr)*)? ')'
//   pattern_tuple := '(' (pattern_atom (',' pattern_atom)*)? ')'
//   pattern_atom  := IDENT | '_' | '[' list_pattern_items? ']' | '{' map_pattern_items? '}'
//
// Guard expressions use the existing bounded expression grammar; ordinary
// pattern/guard headers, varargs and module linking remain unsupported. Any token or
// arrangement outside this grammar makes the whole source
// unrepresentable in this slice; `parse_program` returns std::nullopt in
// that case, and callers must treat that as "unsupported" (a
// protocol-level adapter response), never as a language-level parse
// error -- this project does not yet implement genia-2026's actual
// diagnostic contract for real syntax errors (that is E24-5's job) and
// must not guess at it.
#pragma once

#include <cctype>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "ast.hpp"
#include "bignum.hpp"
#include "header_capture.hpp"
#include "pattern.hpp"
#include "utf8.hpp"

namespace genia::parser {

// Lexical categories; semicolons delimit statements without being expressions.
enum class TokenKind : std::uint8_t {
  Integer,
  Decimal,
  String,
  Ident,
  Plus,
  Minus,
  Star,
  Slash,
  Percent,
  EqEq,
  NotEq,
  Lt,
  Le,
  Gt,
  Ge,
  Eq,
  LBracket,
  RBracket,
  LParen,
  RParen,
  LBrace,
  RBrace,
  Comma,
  Colon,
  Arrow,
  PipeFwd,
  Pipe,
  DotDot,
  Semicolon,
  Question,
  EqColon,  // `=:` (Model B immutable binding / closed declaration)
  At,       // `@` prefix-annotation marker
  End,
};

struct Token {
  TokenKind kind;
  std::string text;
  // 1-based source line of the token's first character. Host-local
  // bookkeeping only (never projected into `parse`/`lower` output); the
  // Flow pipeline-stage diagnostic needs it for its `[<command>:N]` span.
  int line = 1;
};

// Tokenizes `source`. Returns std::nullopt if any character sequence
// does not belong to this slice's minimal token vocabulary, or if a
// string literal is unterminated or contains an unsupported escape.
// Outside strings, # comments extend to the next newline or end of source.
inline std::optional<std::vector<Token>> tokenize(const std::string& source) {
  std::vector<Token> tokens;
  size_t i = 0;
  const size_t n = source.size();
  size_t stamped = 0;
  size_t line_pos = 0;
  int line_no = 1;
  int iteration_line = 1;
  auto line_at = [&](size_t offset) {
    while (line_pos < offset) {
      if (source[line_pos] == '\n') ++line_no;
      ++line_pos;
    }
    return line_no;
  };
  while (i < n) {
    // Tokens pushed by the previous iteration start on that iteration's line.
    for (; stamped < tokens.size(); ++stamped) tokens[stamped].line = iteration_line;
    iteration_line = line_at(i);
    const unsigned char c = static_cast<unsigned char>(source[i]);
    if (c == ';') {
      tokens.push_back({TokenKind::Semicolon, ";"});
      ++i;
      continue;
    }
    if (std::isspace(c)) {
      ++i;
      continue;
    }
    if (c == '#') {
      while (i < n && source[i] != '\n') ++i;
      continue;
    }
    if (std::isdigit(c)) {
      size_t start = i;
      while (i < n && std::isdigit(static_cast<unsigned char>(source[i]))) {
        ++i;
      }
      // R21 numeric source classification (docs/design/r21-numeric-
      // source-portable-representation-contract.md section 2):
      //   integer          := DIGIT+
      //   decimal-dotted   := DIGIT+ "." DIGIT+
      //   decimal-exp      := DIGIT+ exponent
      //   decimal-dot-exp  := DIGIT+ "." DIGIT+ exponent
      //   exponent         := ("e"|"E") ("+"|"-")? DIGIT+
      // A dot not immediately followed by a digit is a trailing-dot
      // form ("5."), not part of this literal -- the dot is left
      // unconsumed for the main loop, which has no token for a bare
      // '.' and correctly fails tokenization (matching genia-2026's
      // real "Unexpected character" rejection without reproducing that
      // diagnostic text). A leading-dot form (".5") never reaches this
      // branch at all (isdigit(c) is false for '.'), so it fails the
      // same way. An exponent marker with no digit after it (optional
      // sign included) is a malformed exponent -- e.g. "1e", "1e+" --
      // and fails tokenization outright, never guessed at.
      bool is_decimal = false;
      if (i < n && source[i] == '.' && i + 1 < n &&
          std::isdigit(static_cast<unsigned char>(source[i + 1]))) {
        is_decimal = true;
        ++i;  // '.'
        while (i < n && std::isdigit(static_cast<unsigned char>(source[i]))) {
          ++i;
        }
      }
      if (i < n && (source[i] == 'e' || source[i] == 'E')) {
        ++i;  // 'e'/'E'
        if (i < n && (source[i] == '+' || source[i] == '-')) {
          ++i;
        }
        const size_t exponent_digits_start = i;
        while (i < n && std::isdigit(static_cast<unsigned char>(source[i]))) {
          ++i;
        }
        if (i == exponent_digits_start) {
          return std::nullopt;
        }
        is_decimal = true;
      }
      tokens.push_back(
          {is_decimal ? TokenKind::Decimal : TokenKind::Integer, source.substr(start, i - start)});
      continue;
    }
    if (std::isalpha(c) || c == '_') {
      size_t start = i;
      while (i < n && (std::isalnum(static_cast<unsigned char>(source[i])) || source[i] == '_')) {
        ++i;
      }
      // '?' may terminate an identifier (e.g. `map_has?`), matching
      // genia-2026's real identifier grammar, but only directly
      // adjacent -- never as its own token.
      if (i < n && source[i] == '?') {
        ++i;
      }
      // A single embedded '.' immediately followed by another
      // identifier continues the same token (genia-2026's lexer.py:
      // '.' is in ALLOWED_SYMBOL_PUNCTUATION, so `root.items` lexes as
      // one IDENT "root.items", later split by
      // parse_dotted_identifier_expr into named-map/module access --
      // see this file's primary-expression Ident handling). Two dots
      // in a row is the unrelated ".." rest-spread token and must not
      // be absorbed here.
      while (i < n && source[i] == '.' && i + 1 < n && source[i + 1] != '.' &&
             (std::isalpha(static_cast<unsigned char>(source[i + 1])) || source[i + 1] == '_')) {
        ++i;  // '.'
        while (i < n && (std::isalnum(static_cast<unsigned char>(source[i])) || source[i] == '_')) {
          ++i;
        }
        if (i < n && source[i] == '?') {
          ++i;
        }
      }
      tokens.push_back({TokenKind::Ident, source.substr(start, i - start)});
      continue;
    }
    if (c == '"') {
      // Byte-transparent: each byte between the quotes is copied
      // through unexamined (multi-byte UTF-8 sequences pass correctly
      // since every continuation byte is >= 0x80, never '"' or '\\').
      // This is not yet genuine codepoint-aware UTF-8 handling (no
      // codepoint counting/indexing) -- see
      // docs/design/r24/native-primitive-inventory.md's "UTF-8
      // decode/code-point iteration" primitive; that becomes necessary
      // once a string-indexing/length function is in scope, which no
      // pinned evidence requires yet.
      size_t start = i;
      ++i;
      std::string decoded;
      bool closed = false;
      while (i < n) {
        const unsigned char sc = static_cast<unsigned char>(source[i]);
        if (sc == '"') {
          closed = true;
          ++i;
          break;
        }
        if (sc == '\\') {
          // Mirrors genia-2026's src/genia/lexer.py `parse_string_literal`
          // exactly for the escapes it supports: \n \r \t \\ \" \' and
          // \uXXXX (a bare `chr(int(hex, 16))` -- no surrogate-pair
          // combination on the Python side, since Python str is a
          // sequence of code points, not UTF-16 units). This host stores
          // strings as UTF-8 bytes, so a `\uXXXX` naming a high surrogate
          // immediately followed by a low-surrogate `\uXXXX` is combined
          // into one proper 4-byte scalar encoding (the common,
          // well-formed case); an unpaired surrogate is still encoded
          // (WTF-8-style, via utf8::encode_codepoint) so the resulting
          // string is bit-for-bit constructible at all -- json_decode's
          // own `invalid_json_unicode` scalar validation (json.hpp) is
          // what rejects it as JSON content, not the lexer.
          ++i;
          if (i >= n) {
            return std::nullopt;
          }
          const char esc = source[i];
          switch (esc) {
            case 'n':
              decoded.push_back('\n');
              ++i;
              break;
            case 'r':
              decoded.push_back('\r');
              ++i;
              break;
            case 't':
              decoded.push_back('\t');
              ++i;
              break;
            case '\\':
              decoded.push_back('\\');
              ++i;
              break;
            case '"':
              decoded.push_back('"');
              ++i;
              break;
            case '\'':
              decoded.push_back('\'');
              ++i;
              break;
            case 'u': {
              ++i;
              if (i + 4 > n) {
                return std::nullopt;
              }
              auto parse_hex4 = [&](size_t pos) -> std::optional<std::uint32_t> {
                std::uint32_t value = 0;
                for (size_t k = 0; k < 4; ++k) {
                  const char hc = source[pos + k];
                  value <<= 4;
                  if (hc >= '0' && hc <= '9') {
                    value |= static_cast<std::uint32_t>(hc - '0');
                  } else if (hc >= 'a' && hc <= 'f') {
                    value |= static_cast<std::uint32_t>(hc - 'a' + 10);
                  } else if (hc >= 'A' && hc <= 'F') {
                    value |= static_cast<std::uint32_t>(hc - 'A' + 10);
                  } else {
                    return std::nullopt;
                  }
                }
                return value;
              };
              auto first = parse_hex4(i);
              if (!first.has_value()) {
                return std::nullopt;
              }
              i += 4;
              std::uint32_t codepoint = *first;
              if (codepoint >= 0xD800 && codepoint <= 0xDBFF && i + 6 <= n && source[i] == '\\' &&
                  source[i + 1] == 'u') {
                auto second = parse_hex4(i + 2);
                if (second.has_value() && *second >= 0xDC00 && *second <= 0xDFFF) {
                  codepoint = 0x10000 + ((codepoint - 0xD800) << 10) + (*second - 0xDC00);
                  i += 6;
                }
              }
              utf8::encode_codepoint(codepoint, decoded);
              break;
            }
            default:
              // No other escape sequence is in this slice's grammar; an
              // unrecognized escape makes the source unsupported rather
              // than guessing at semantics.
              return std::nullopt;
          }
          continue;
        }
        decoded.push_back(source[i]);
        ++i;
      }
      if (!closed) {
        return std::nullopt;
      }
      (void)start;
      tokens.push_back({TokenKind::String, decoded});
      continue;
    }
    if (c == '-' && i + 1 < n && source[i + 1] == '>') {
      tokens.push_back({TokenKind::Arrow, "->"});
      i += 2;
      continue;
    }
    if (c == '|' && i + 1 < n && source[i + 1] == '>') {
      tokens.push_back({TokenKind::PipeFwd, "|>"});
      i += 2;
      continue;
    }
    if (c == '.' && i + 1 < n && source[i + 1] == '.') {
      tokens.push_back({TokenKind::DotDot, ".."});
      i += 2;
      continue;
    }
    switch (c) {
      case '+':
        tokens.push_back({TokenKind::Plus, "+"});
        ++i;
        continue;
      case '-':
        tokens.push_back({TokenKind::Minus, "-"});
        ++i;
        continue;
      case '*':
        tokens.push_back({TokenKind::Star, "*"});
        ++i;
        continue;
      case '/':
        tokens.push_back({TokenKind::Slash, "/"});
        ++i;
        continue;
      case '%':
        tokens.push_back({TokenKind::Percent, "%"});
        ++i;
        continue;
      case '[':
        tokens.push_back({TokenKind::LBracket, "["});
        ++i;
        continue;
      case ']':
        tokens.push_back({TokenKind::RBracket, "]"});
        ++i;
        continue;
      case '(':
        tokens.push_back({TokenKind::LParen, "("});
        ++i;
        continue;
      case ')':
        tokens.push_back({TokenKind::RParen, ")"});
        ++i;
        continue;
      case '{':
        tokens.push_back({TokenKind::LBrace, "{"});
        ++i;
        continue;
      case '}':
        tokens.push_back({TokenKind::RBrace, "}"});
        ++i;
        continue;
      case ',':
        tokens.push_back({TokenKind::Comma, ","});
        ++i;
        continue;
      case '?':
        tokens.push_back({TokenKind::Question, "?"});
        ++i;
        break;
      case ':':
        tokens.push_back({TokenKind::Colon, ":"});
        ++i;
        continue;
      case '|':
        tokens.push_back({TokenKind::Pipe, "|"});
        ++i;
        continue;
      case '=':
        if (i + 1 < n && source[i + 1] == '=') {
          tokens.push_back({TokenKind::EqEq, "=="});
          i += 2;
          continue;
        }
        // Longest match: `==` above, then `=:`, then `=`.
        if (i + 1 < n && source[i + 1] == ':') {
          tokens.push_back({TokenKind::EqColon, "=:"});
          i += 2;
          continue;
        }
        tokens.push_back({TokenKind::Eq, "="});
        ++i;
        continue;
      case '@':
        tokens.push_back({TokenKind::At, "@"});
        ++i;
        continue;
      case '!':
        // `!=` only -- this slice does not implement bare `!` (boolean
        // not, genia-2026's own BANG token), no pinned evidence needs
        // it, so a lone `!` is genuinely unsupported rather than
        // guessed at.
        if (i + 1 < n && source[i + 1] == '=') {
          tokens.push_back({TokenKind::NotEq, "!="});
          i += 2;
          continue;
        }
        return std::nullopt;
      case '<':
        if (i + 1 < n && source[i + 1] == '=') {
          tokens.push_back({TokenKind::Le, "<="});
          i += 2;
          continue;
        }
        tokens.push_back({TokenKind::Lt, "<"});
        ++i;
        continue;
      case '>':
        if (i + 1 < n && source[i + 1] == '=') {
          tokens.push_back({TokenKind::Ge, ">="});
          i += 2;
          continue;
        }
        tokens.push_back({TokenKind::Gt, ">"});
        ++i;
        continue;
      default:
        return std::nullopt;
    }
  }
  for (; stamped < tokens.size(); ++stamped) tokens[stamped].line = iteration_line;
  tokens.push_back({TokenKind::End, ""});
  return tokens;
}

// One canonical R21 Decimal literal payload: value is
// `coefficient_digits * 10^exponent` (section 4.2's tagged Core IR
// payload shape, computed once here so both the parse-category and
// lower-category wire projections derive from the identical canonical
// form -- exactly how an Integer literal's `integer_digits` is already
// shared between the two).
struct DecimalLiteralValue {
  std::string coefficient_digits;
  int64_t exponent = 0;
};

// Canonicalizes a raw Decimal token's source text (already validated by
// the tokenizer to match `DIGIT+ ("." DIGIT+)? (("e"|"E") ("+"|"-")?
// DIGIT+)?`) per R21 section 4.2 / R22 section 2's canonicalization
// rule: zero -> ("0", 0); otherwise strip every trailing base-10 zero
// from the absolute coefficient and increase the exponent by the count
// removed. Returns std::nullopt only if the exponent text's magnitude
// does not fit an int64_t (adversarially large source text -- no pinned
// evidence needs one this large; this is the same overflow-safety
// convention as ast_projection.hpp's `digits_to_safe_int64`).
inline std::optional<DecimalLiteralValue> canonicalize_decimal_literal(const std::string& raw) {
  size_t i = 0;
  const size_t n = raw.size();
  const size_t int_start = i;
  while (i < n && std::isdigit(static_cast<unsigned char>(raw[i]))) {
    ++i;
  }
  const std::string int_part = raw.substr(int_start, i - int_start);
  std::string frac_part;
  if (i < n && raw[i] == '.') {
    ++i;
    const size_t frac_start = i;
    while (i < n && std::isdigit(static_cast<unsigned char>(raw[i]))) {
      ++i;
    }
    frac_part = raw.substr(frac_start, i - frac_start);
  }
  int64_t exponent_from_marker = 0;
  if (i < n && (raw[i] == 'e' || raw[i] == 'E')) {
    ++i;
    bool negative_exponent = false;
    if (i < n && (raw[i] == '+' || raw[i] == '-')) {
      negative_exponent = raw[i] == '-';
      ++i;
    }
    const size_t exp_digits_start = i;
    while (i < n && std::isdigit(static_cast<unsigned char>(raw[i]))) {
      ++i;
    }
    const std::string exp_digits = raw.substr(exp_digits_start, i - exp_digits_start);
    try {
      size_t consumed = 0;
      const long long parsed = std::stoll(exp_digits, &consumed);
      if (consumed != exp_digits.size()) {
        return std::nullopt;
      }
      exponent_from_marker = negative_exponent ? -parsed : parsed;
    } catch (const std::exception&) {
      return std::nullopt;
    }
  }
  const std::string raw_digits = int_part + frac_part;
  auto magnitude = bignum::Integer::from_unsigned_decimal(raw_digits);
  if (!magnitude.has_value()) {
    return std::nullopt;
  }
  // Moving the decimal point right past `frac_part`'s digits requires
  // subtracting its length from the exponent the source's own marker
  // contributed. `frac_part.size()` is bounded by the source text's own
  // length, physically nowhere near int64_t's range, so this never
  // overflows in practice.
  const int64_t exponent = exponent_from_marker - static_cast<int64_t>(frac_part.size());
  if (magnitude->is_zero()) {
    return DecimalLiteralValue{"0", 0};
  }
  std::string digits = magnitude->to_decimal_string();  // canonical, no leading zeros, no sign
  int64_t trimmed_exponent = exponent;
  size_t keep = digits.size();
  while (keep > 1 && digits[keep - 1] == '0') {
    --keep;
    ++trimmed_exponent;
  }
  digits.resize(keep);
  return DecimalLiteralValue{std::move(digits), trimmed_exponent};
}

// Identifiers genia-2026 treats as dedicated keywords/special forms,
// never an ordinary bindable name: `none`/`some`/`nil` lower to their
// own Core IR node (R21/R18, Option support this slice does not
// implement); `import` is its own top-level statement grammar
// production (src/genia/parser.py's `try_parse_import_stmt`), never an
// expression; `quote`/`delay`/`quasiquote`/`unquote`/`unquote_splicing`
// are call-shaped special forms that do NOT evaluate their argument the
// way an ordinary function call does (they lower to their own dedicated
// Core IR node -- IrQuote/IrDelay/IrQuasiQuote/IrUnquote/
// IrUnquoteSplicing -- per docs/architecture/core-ir-portability.md).
// None of these are implemented by this slice; accepting any of them as
// an ordinary Var reference or an ordinary Call would silently misparse
// them into a different, wrong program instead of honestly reporting
// the source as unsupported -- caught by running genia-2026's full
// shared spec corpus (not just this slice's own pinned evidence)
// against this build, e.g. `quote(x)` was parsing as an ordinary
// `Call("quote", [Var("x")])` and then failing on `x` being undefined,
// rather than being rejected outright.
inline bool is_reserved_keyword(const std::string& name) {
  return name == "none" || name == "some" || name == "nil" || name == "import" || name == "quote" ||
         name == "delay" || name == "quasiquote" || name == "unquote" || name == "unquote_splicing";
}

// A contract-defined SyntaxError (genia-cpp#50). Thrown only at the Model B
// Slice A decision points whose diagnostics the shared cases pin; every other
// rejection stays an unsupported `std::nullopt`. Never escapes this header:
// `parse_program` maps it to nullopt and `parse_program_checked` reports it.
struct SyntaxError {
  std::string message;
};

// Recursive-descent parser over the token stream of one source text.
//
// Inputs: the tokens produced by the tokenizer. Output: `parse_program()`
// returns the program's AST, or `std::nullopt` when the source lies outside
// this host's grammar or would need a diagnostic this host does not produce
// (the adapter then reports the case unsupported; nothing is guessed). That
// includes, per R20 contract section 3.3, a grouped open clause whose arm
// captures a header name. Instances are single-use and not thread-safe; no
// I/O or global state is touched.
class Parser {
  // A parsed clause owns its pattern, result and optional guard expression.
  struct ParsedClause {
    pattern::Pattern first;
    ast::Node second;
    std::shared_ptr<ast::Node> guard;
  };

 public:
  explicit Parser(std::vector<Token> tokens) : tokens_(std::move(tokens)) {}

  // Parses statements in lexical order, consuming semicolon separators and
  // merging contiguous open clauses without losing original clause lines.
  // Returns nullopt for unsupported or incomplete input; never evaluates it.
  std::optional<ast::Program> parse_program() {
    ast::Program program;
    while (peek().kind != TokenKind::End) {
      if (peek().kind == TokenKind::Semicolon) {
        advance();
        continue;
      }
      std::optional<ast::Node> stmt;
      if (peek().kind == TokenKind::At) {
        stmt = parse_annotated_statement();
      } else {
        stmt = parse_statement();
      }
      if (!stmt.has_value()) {
        return std::nullopt;
      }
      if (merge_model_b_toplevel(program, *stmt)) continue;
      // R20: a contiguous run of top-level clauses for the same open
      // interface merges into one AST node so grouped and repeated
      // local clause syntax normalize identically (design doc section
      // 4's "merge into one IrOpenFuncDef.clauses list happens during
      // AST lowering ... before any node becomes a separate top-level
      // IR statement" -- this project's AST layer is where genia-2026's
      // own parser performs that merge, per its `_merge_open_toplevel`,
      // so this mirrors that exactly). Only the immediately preceding
      // top-level node is eligible: any intervening statement closes
      // the run for further un-annotated repetition.
      if (!program.empty() && stmt->kind == ast::Kind::OpenFuncDef &&
          program.back().kind == ast::Kind::OpenFuncDef && program.back().name == stmt->name) {
        for (size_t i = 0; i < stmt->case_patterns.size(); ++i) {
          program.back().case_patterns.push_back(std::move(stmt->case_patterns[i]));
          program.back().case_results.push_back(std::move(stmt->case_results[i]));
          program.back().case_guards.push_back(stmt->case_guards[i]);
        }
        continue;
      }
      program.push_back(std::move(*stmt));
    }
    return program;
  }

 private:
  std::vector<Token> tokens_;
  size_t pos_ = 0;
  // >0 while parsing a `{ ... }` function block body.
  int block_depth_ = 0;

  // Model B grouping participants: ordinary, pattern and closed declarations.
  static bool is_function_declaration(ast::Kind kind) {
    return kind == ast::Kind::FuncDef || kind == ast::Kind::PatternFuncDef ||
           kind == ast::Kind::ClosedFuncDef;
  }

  // GENIA_STATE.md "Model B declarations": consecutive same-name `=:` clauses
  // form one ordered closed group; a same-name `=`/`=:` neighbour pair raises
  // `mixed-function-declaration-operators`. Only the immediately preceding
  // top-level statement participates (comments are not tokens; any other
  // statement ends the group). Returns true when `stmt` was merged.
  bool merge_model_b_toplevel(ast::Program& program, ast::Node& stmt) {
    if (program.empty() || !is_function_declaration(stmt.kind)) return false;
    ast::Node& previous = program.back();
    if (!is_function_declaration(previous.kind) || previous.name != stmt.name) return false;
    const bool closed = stmt.kind == ast::Kind::ClosedFuncDef;
    if (closed != (previous.kind == ast::Kind::ClosedFuncDef)) {
      throw SyntaxError{"mixed-function-declaration-operators"};
    }
    if (!closed) return false;
    for (auto& declaration : stmt.items) previous.items.push_back(std::move(declaration));
    return true;
  }

  // `@name value` lines followed by their target. Annotations attach to an
  // immutable binding or to the closed-group child they precede; any other
  // annotated target is outside this host's bounded grammar (unsupported).
  // Each value must end at a newline or `;` before the target.
  std::optional<ast::Node> parse_annotated_statement() {
    std::vector<ast::Annotation> annotations;
    while (peek().kind == TokenKind::At) {
      advance();
      if (peek().kind != TokenKind::Ident) return std::nullopt;
      std::string name = advance().text;
      auto value = parse_expr();
      if (!value) return std::nullopt;
      const int value_end_line = tokens_[pos_ - 1].line;
      if (peek().kind == TokenKind::Semicolon) {
        advance();
      } else if (peek().kind == TokenKind::End || peek().line <= value_end_line) {
        return std::nullopt;
      }
      annotations.push_back(ast::Annotation{std::move(name), std::move(*value)});
    }
    auto target = parse_statement();
    if (!target) return std::nullopt;
    if (target->kind == ast::Kind::ImmutableBind) {
      target->annotations = std::move(annotations);
      return target;
    }
    if (target->kind == ast::Kind::ClosedFuncDef && target->items.size() == 1) {
      target->items[0].annotations = std::move(annotations);
      return target;
    }
    return std::nullopt;
  }

  // E24-6: names declared `open` earlier in this parse, for
  // redeclaration detection and for recognizing a bare repeated clause
  // as belonging to that interface -- mirrors genia-2026's real
  // src/genia/parser.py `Parser._open_names` set exactly (verified
  // directly against that source). Cross-module `extend`/`use` targets
  // are out of this slice's scope (require `multi_file_eval`), so only
  // local `open` names are tracked here.
  std::vector<std::string> open_names_;

  bool is_open_name(const std::string& name) const {
    for (const auto& existing : open_names_) {
      if (existing == name) {
        return true;
      }
    }
    return false;
  }

  // E24-5 (m0smith/genia-2026#959) diagnostic-normalization hardening:
  // recursive-descent nesting (parenthesized grouping, lambdas, nested
  // list/map literals or patterns) recurses through several mutually
  // recursive parse functions per source-level nesting level. A C++
  // stack overflow is undefined behavior, uncatchable by any try/catch,
  // so pathologically deep (or simply very deep) nesting would
  // otherwise segfault the whole adapter process -- verified
  // empirically: a few thousand levels of nested parens reliably
  // segfaults this parser without this guard. This limit is deliberately
  // far below that measured crash threshold and changes no observable
  // behavior for any source shallower than it.
  static constexpr int kMaxNestingDepth = 300;
  int nesting_depth_ = 0;

  struct NestingGuard {
    explicit NestingGuard(int& depth) : depth_(depth) { ++depth_; }
    ~NestingGuard() { --depth_; }
    NestingGuard(const NestingGuard&) = delete;
    NestingGuard& operator=(const NestingGuard&) = delete;
    NestingGuard(NestingGuard&&) = delete;
    NestingGuard& operator=(NestingGuard&&) = delete;
    int& depth_;
  };

  const Token& peek() const { return tokens_[pos_]; }
  const Token& peek_at(size_t offset) const {
    const size_t index = pos_ + offset;
    return index < tokens_.size() ? tokens_[index] : tokens_.back();
  }
  Token advance() { return tokens_[pos_++]; }

  // ---- Statements --------------------------------------------------

  // Parses one statement, backtracking only before a declaration header is
  // committed. A failed declaration body must not drop its prefix and accept
  // a later expression as the whole program. Unsupported forms return nullopt.
  std::optional<ast::Node> parse_statement() {
    // A top-level statement starting with the literal identifier
    // "pattern" is always genia-2026's NamedPatternDef production
    // (`pattern name(param) = body`) -- src/genia/parser.py's
    // `try_parse_named_pattern_def` never falls through to ordinary
    // expression parsing here, it raises a SyntaxError on any other
    // shape. This slice does not implement NamedPatternDef, so this
    // whole source is unsupported; without this check, "pattern" would
    // otherwise parse as an ordinary bare Var, silently misparsing the
    // statement (caught by running genia-2026's full shared spec corpus
    // -- see is_reserved_keyword's comment for the sibling bug this
    // shares a root cause with).
    if (peek().kind == TokenKind::Ident && peek().text == "pattern") {
      return std::nullopt;
    }
    // R20 cross-module `extend`/`use` require `multi_file_eval`
    // (docs/design/r24/capability-floor.json's
    // generic_manifest_optional_capabilities_explicitly_out_of_r24_scope),
    // which is out of this slice's scope entirely -- no parsing support
    // is implemented for either. genia-2026's real parser sometimes
    // backtracks "extend"/"use" back to an ordinary bare identifier
    // when the full statement shape isn't present (src/genia/parser.py's
    // `try_parse_open_related_toplevel`); this slice deliberately does
    // not replicate that nuance (real SyntaxError conditions exist deep
    // inside those productions this slice has no diagnostic for), and
    // unconditionally rejects the whole program instead of risking a
    // silent misparse into a different, wrong AST -- the same
    // ambiguity-stop rule as the "pattern" keyword just above.
    if (peek().kind == TokenKind::Ident && (peek().text == "extend" || peek().text == "use")) {
      return std::nullopt;
    }
    const size_t declaration_start = pos_;
    auto open_related = try_parse_open_related_toplevel();
    if (open_related.has_value()) {
      return open_related;
    }
    if (pos_ != declaration_start) return std::nullopt;
    auto func_def = try_parse_func_def();
    if (func_def.has_value()) {
      return func_def;
    }
    if (pos_ != declaration_start) return std::nullopt;
    if (peek().kind == TokenKind::Ident && peek_at(1).kind == TokenKind::EqColon) {
      const Token target = advance();
      advance();  // '=:'
      if (target.text.find('.') != std::string::npos) {
        throw SyntaxError{"Assignment target must be a simple name"};
      }
      if (peek().kind == TokenKind::End) {
        throw SyntaxError{"Unexpected end of input after '=:'"};
      }
      auto value = parse_pipeline_expr();
      if (!value) return std::nullopt;
      ast::Node bind;
      bind.kind = ast::Kind::ImmutableBind;
      bind.name = target.text;
      bind.line = target.line;
      bind.left = std::make_shared<ast::Node>(std::move(*value));
      return bind;
    }
    if (peek().kind == TokenKind::Ident && peek_at(1).kind == TokenKind::Eq) {
      const std::string name = advance().text;
      advance();  // '='
      auto value = parse_pipeline_expr();
      if (!value.has_value()) {
        return std::nullopt;
      }
      return ast::Node::assign(name, std::move(*value));
    }
    auto expression = parse_pipeline_expr();
    if (expression && peek().kind == TokenKind::EqColon) {
      // Any non-name expression before `=:` is an invalid binding target.
      throw SyntaxError{"Assignment target must be a simple name"};
    }
    return expression;
  }

  // `name(p1, p2, ...) = body` -- a real top-level grammar production,
  // distinct from an ordinary call-expression statement (`foo(1)`).
  // Backtracks (restoring `pos_`) and returns std::nullopt for anything
  // that is not this exact shape, so an ordinary call statement falls
  // through to `parse_pipeline_expr` unaffected.
  std::optional<ast::Node> try_parse_func_def() {
    if (!(peek().kind == TokenKind::Ident && peek_at(1).kind == TokenKind::LParen)) {
      return std::nullopt;
    }
    const size_t save = pos_;
    const Token name_token = advance();
    std::string func_name = name_token.text;
    advance();  // '('
    // Header items reuse the ordinary pattern grammar plus a final `..rest`.
    // Anything else (e.g. `f(1 + 2)`) is not a header: restore and let the
    // statement parse as an ordinary call expression.
    std::vector<pattern::Pattern> items;
    if (peek().kind != TokenKind::RParen) {
      while (true) {
        if (!items.empty() && items.back().kind == pattern::Kind::Rest) {
          pos_ = save;
          return std::nullopt;  // rest must be final (diagnostic not claimed)
        }
        if (peek().kind == TokenKind::DotDot) {
          advance();
          std::string rest_name;
          if (peek().kind == TokenKind::Ident) {
            rest_name = advance().text;
            if (rest_name == "_") rest_name.clear();
          }
          items.push_back(pattern::Pattern::rest(rest_name));
        } else {
          auto item = parse_pattern_atom();
          if (!item.has_value()) {
            pos_ = save;
            return std::nullopt;
          }
          items.push_back(std::move(*item));
        }
        if (peek().kind == TokenKind::Comma) {
          advance();
          continue;
        }
        break;
      }
    }
    if (peek().kind != TokenKind::RParen) {
      pos_ = save;
      return std::nullopt;
    }
    advance();  // ')'
    const bool block_after_header =
        peek().kind == TokenKind::LBrace && peek().line == tokens_[pos_ - 1].line &&
        peek_at(1).kind != TokenKind::RBrace && peek_at(2).kind != TokenKind::Colon;
    const TokenKind after = peek().kind;
    if (after != TokenKind::Eq && after != TokenKind::EqColon && after != TokenKind::Arrow &&
        after != TokenKind::Question && !block_after_header) {
      pos_ = save;
      return std::nullopt;
    }

    // From here the statement is a declaration (no backtracking).
    std::shared_ptr<ast::Node> guard;
    if (peek().kind == TokenKind::Question) {
      advance();
      auto expression = parse_pipeline_expr();
      if (!expression) return std::nullopt;
      guard = std::make_shared<ast::Node>(std::move(*expression));
    }
    // An identifier-only header (optionally ending in a named rest) with no
    // guard is the legacy IrFuncDef form; anything else is a full pattern
    // header lowering to IrPatternFuncDef (GENIA_STATE.md Model B).
    bool legacy = guard == nullptr;
    std::vector<std::string> param_names;
    std::optional<std::string> rest_param;
    for (const auto& item : items) {
      if (item.kind == pattern::Kind::Bind) {
        param_names.push_back(item.name);
      } else if (item.kind == pattern::Kind::Rest && !item.name.empty()) {
        rest_param = item.name;
      } else {
        legacy = false;
      }
    }
    const bool closed = peek().kind == TokenKind::EqColon;
    if (func_name.find('.') != std::string::npos && (closed || !legacy)) {
      throw SyntaxError{"Function declaration target must be a simple name"};
    }
    if (closed && block_depth_ > 0) {
      // Function declarations are not block statements; `f(x) =:` there is an
      // invalid binding target, exactly like any other non-name expression.
      throw SyntaxError{"Assignment target must be a simple name"};
    }
    auto make_declaration = [&](ast::Node body) {
      ast::Node node;
      if (legacy) {
        std::vector<pattern::Pattern> patterns;
        for (const auto& name : param_names) patterns.push_back(pattern::Pattern::bind(name));
        node = ast::Node::func_def(func_name, param_names, std::move(patterns), std::move(body));
        node.rest_param = rest_param;
      } else {
        node.kind = ast::Kind::PatternFuncDef;
        node.name = func_name;
        node.header = pattern::Pattern::tuple(items);
        node.header.source_line = name_token.line;
        node.guard = guard;
        node.left = std::make_shared<ast::Node>(std::move(body));
      }
      return node;
    };
    auto finish = [&](ast::Node declaration) -> std::optional<ast::Node> {
      if (!closed) return declaration;
      ast::Node group;
      group.kind = ast::Kind::ClosedFuncDef;
      group.name = func_name;
      group.items.push_back(std::move(declaration));
      return group;
    };

    // `name(params) -> expr` is the same FuncDef production as
    // `name(params) = expr`; the arrow form takes a single expression body.
    if (peek().kind == TokenKind::Arrow) {
      if (!legacy) throw SyntaxError{"pattern/guard function headers cannot use ->"};
      advance();  // '->'
      auto arrow_body = parse_pipeline_expr();
      if (!arrow_body.has_value()) {
        return std::nullopt;
      }
      return finish(make_declaration(std::move(*arrow_body)));
    }
    // `name(params) { ... }`: the historical block-body form without `=`.
    if (peek().kind == TokenKind::LBrace) {
      auto block = parse_function_block();
      if (!block) return std::nullopt;
      return finish(make_declaration(std::move(*block)));
    }
    if (peek().kind != TokenKind::Eq && peek().kind != TokenKind::EqColon) {
      return std::nullopt;  // e.g. a guard not followed by `=`
    }
    advance();  // '=' or '=:'
    if (closed && peek().kind == TokenKind::End) {
      throw SyntaxError{"Unexpected end of input after '=:'"};
    }

    // A leading string is metadata only when another body follows on the
    // same line. A string-only function retains its ordinary string body.
    // Pattern/guard headers never take a docstring: their string is a body.
    std::optional<std::string> docstring;
    const auto next = peek_at(1).kind;
    const bool body_follows_string = next == TokenKind::Ident || next == TokenKind::Integer ||
                                     next == TokenKind::Decimal || next == TokenKind::String ||
                                     next == TokenKind::LParen || next == TokenKind::LBracket ||
                                     next == TokenKind::LBrace;
    if (legacy && peek().kind == TokenKind::String && peek_at(1).line == peek().line &&
        body_follows_string && !looks_like_case_clause_start()) {
      docstring = advance().text;
    }

    if (looks_like_case_clause_start()) {
      if (!legacy) {
        throw SyntaxError{"pattern/guard function header cannot have a grouped case body"};
      }
      auto clauses = parse_case_clauses();
      if (!clauses.has_value()) {
        return std::nullopt;
      }
      std::vector<pattern::Pattern> patterns;
      std::vector<ast::Node> results;
      patterns.reserve(clauses->size());
      results.reserve(clauses->size());
      for (auto& clause : *clauses) {
        patterns.push_back(std::move(clause.first));
        results.push_back(std::move(clause.second));
      }
      auto node =
          ast::Node::func_def_case(func_name, param_names, std::move(patterns), std::move(results));
      for (const auto& clause : *clauses) node.case_guards.push_back(clause.guard);
      node.docstring = std::move(docstring);
      node.rest_param = rest_param;
      return finish(std::move(node));
    }

    const bool block_body = peek().kind == TokenKind::LBrace &&
                            peek_at(1).kind != TokenKind::RBrace &&
                            peek_at(2).kind != TokenKind::Colon;
    auto body = block_body ? parse_function_block() : parse_pipeline_expr();
    if (!body.has_value()) {
      return std::nullopt;
    }
    auto node = make_declaration(std::move(*body));
    node.docstring = std::move(docstring);
    return finish(std::move(node));
  }

  // Parses the existing named block-body form, with or without metadata. Statements
  // evaluate in order; incomplete/unsupported bodies return nullopt.
  std::optional<ast::Node> parse_function_block() {
    // Block bodies can contain statements, and statement parsing speculatively
    // recognizes declaration headers before rejecting nested declarations below.
    // Count that descent in the same budget as expression/pattern nesting so a
    // chain of nested declaration bodies cannot overflow the C++ stack before
    // the outer block gets a chance to reject the nested FuncDef.
    NestingGuard guard(nesting_depth_);
    if (nesting_depth_ > kMaxNestingDepth) {
      return std::nullopt;
    }
    advance();  // '{'
    ++block_depth_;
    // Restores block_depth_ on every exit path of this block parse.
    struct BlockDepthGuard {
      int& depth;
      // Leaves the block scope.
      ~BlockDepthGuard() { --depth; }
    } block_guard{block_depth_};
    std::vector<ast::Node> expressions;
    while (peek().kind != TokenKind::RBrace) {
      if (peek().kind == TokenKind::End) return std::nullopt;
      if (peek().kind == TokenKind::Semicolon) {
        advance();
        continue;
      }
      // Nested declarations are outside the bounded grammar, especially R20
      // open interfaces, which must never acquire local-scope semantics.
      if (peek().kind == TokenKind::Ident && peek().text == "open") return std::nullopt;
      auto expression = parse_statement();
      if (!expression.has_value() || expression->kind == ast::Kind::FuncDef ||
          expression->kind == ast::Kind::OpenFuncDef ||
          expression->kind == ast::Kind::PatternFuncDef ||
          expression->kind == ast::Kind::ClosedFuncDef)
        return std::nullopt;
      expressions.push_back(std::move(*expression));
    }
    advance();
    if (expressions.empty()) return std::nullopt;
    return ast::Node::block(std::move(expressions));
  }

  // ---- R20 open functions (local scope only) ------------------------
  //
  // Recognizes exactly the two top-level productions
  // docs/design/r20-open-functions-syntax-ir-design.md section 2.1
  // describes for LOCAL clause syntax: `open name(<pattern>, ...) =
  // <body>` (the first clause of a new open interface) and a bare
  // `name(<pattern>, ...) = <body>` for a name already declared open
  // (a repeated clause, merged into the same interface only when it
  // immediately follows -- see `parse_program`'s merge loop below).
  // Cross-module `extend`/`use` require `multi_file_eval`
  // (docs/design/r24/capability-floor.json's
  // generic_manifest_optional_capabilities_explicitly_out_of_r24_scope),
  // so they are out of this slice's scope and not recognized at all --
  // `extend`/`use` remain ordinary identifiers, falling through to
  // ordinary expression parsing exactly like any other non-keyword.
  //
  // Mirrors src/genia/parser.py's `try_parse_open_related_toplevel`/
  // `_parse_open_pattern_clause`/`_header_looks_like_open_clause`
  // exactly for these two shapes (verified directly against that
  // source). Once a header has been confirmed via lookahead to be an
  // open/repeated clause, any further parse failure is a genuine
  // failure of this slice's supported grammar -- it is never
  // backtracked to be reinterpreted as some other statement shape,
  // matching `try_parse_func_def`'s own post-'=' commit behavior above.
  std::optional<ast::Node> try_parse_open_related_toplevel() {
    if (peek().kind == TokenKind::Ident && peek().text == "open") {
      const size_t save = pos_;
      advance();  // 'open'
      if (!(peek().kind == TokenKind::Ident && peek_at(1).kind == TokenKind::LParen)) {
        pos_ = save;
        return std::nullopt;
      }
      return parse_open_pattern_clause(/*is_open_decl=*/true);
    }
    if (peek().kind == TokenKind::Ident && peek_at(1).kind == TokenKind::LParen &&
        is_open_name(peek().text)) {
      if (!header_looks_like_open_clause()) {
        return std::nullopt;
      }
      return parse_open_pattern_clause(/*is_open_decl=*/false);
    }
    return std::nullopt;
  }

  // Speculative lookahead, always restoring `pos_`: confirms
  // `name(...)` is followed by `=` before committing to clause parsing,
  // so an ordinary call statement for an open name (e.g. `gcd(48, 18)`)
  // is never misparsed as a failed repeated-clause attempt. This slice
  // recognizes optional guard syntax for existing local explicit-open clauses;
  // an ordinary call still cannot be mistaken for a declaration.
  bool header_looks_like_open_clause() {
    const size_t save = pos_;
    advance();  // name
    advance();  // '('
    int depth = 1;
    while (depth > 0) {
      if (peek().kind == TokenKind::End) {
        pos_ = save;
        return false;
      }
      if (peek().kind == TokenKind::LParen) {
        ++depth;
      } else if (peek().kind == TokenKind::RParen) {
        --depth;
      }
      advance();
    }
    const bool result = peek().kind == TokenKind::Eq || peek().kind == TokenKind::Question;
    pos_ = save;
    return result;
  }

  // Parse a local R20 clause with its optional bounded guard. Grouped arms keep
  // header-capture refusal; repeated clauses retain source order and provenance.
  std::optional<ast::Node> parse_open_pattern_clause(bool is_open_decl) {
    const std::string name = advance().text;
    if (is_open_decl) {
      if (is_open_name(name)) {
        // open-function-redeclaration: this slice implements no
        // diagnostic for it (no pinned evidence needs one), so the
        // whole program is honestly unsupported rather than silently
        // reinterpreted as a second, independent interface.
        return std::nullopt;
      }
      open_names_.push_back(name);
    }
    auto clauses = parse_open_clause_list();
    if (!clauses.has_value()) {
      return std::nullopt;
    }
    std::vector<pattern::Pattern> patterns;
    std::vector<ast::Node> results;
    patterns.reserve(clauses->size());
    results.reserve(clauses->size());
    for (auto& clause : *clauses) {
      patterns.push_back(std::move(clause.first));
      results.push_back(std::move(clause.second));
    }
    auto node = ast::Node::open_func_def(name, std::move(patterns), std::move(results));
    for (const auto& clause : *clauses) node.case_guards.push_back(clause.guard);
    return node;
  }

  // Shared header parsing for an open/repeated clause: `(<pattern>,
  // ...) = body`, where `<pattern>` reuses the existing per-argument
  // pattern grammar (`parse_pattern_atom`) verbatim -- R20 adds no new
  // pattern grammar (design doc section 1). A grouped case-with-`|`
  // body flattens into one clause per arm, exactly like
  // `try_parse_func_def`'s existing grouped-clause handling above, so
  // grouped and repeated local clause syntax normalize to the identical
  // ordered clause list (design doc section 3).
  std::optional<std::vector<ParsedClause>> parse_open_clause_list() {
    if (peek().kind != TokenKind::LParen) {
      return std::nullopt;
    }
    const int header_line = tokens_[pos_ - 1].line;
    advance();  // '('
    std::vector<pattern::Pattern> header_patterns;
    if (peek().kind != TokenKind::RParen) {
      while (true) {
        auto item = parse_pattern_atom();
        if (!item.has_value()) {
          return std::nullopt;
        }
        header_patterns.push_back(std::move(*item));
        if (peek().kind == TokenKind::Comma) {
          advance();
          continue;
        }
        break;
      }
    }
    if (peek().kind != TokenKind::RParen) {
      return std::nullopt;
    }
    advance();  // ')'
    std::shared_ptr<ast::Node> guard;
    if (peek().kind == TokenKind::Question) {
      advance();
      auto expression = parse_pipeline_expr();
      if (!expression) return std::nullopt;
      guard = std::make_shared<ast::Node>(std::move(*expression));
    }
    if (peek().kind != TokenKind::Eq) return std::nullopt;
    advance();  // '='

    if (looks_like_case_clause_start()) {
      if (guard) return std::nullopt;
      auto arms = parse_case_clauses();
      if (!arms.has_value()) {
        return std::nullopt;
      }
      // R20 contract section 3.3: header names are not bindings, so an arm
      // that refers freely to one its pattern does not bind would capture an
      // outer name. This host cannot diagnose that, so it refuses the whole
      // program (unsupported) instead of running it with a guessed meaning.
      for (const auto& arm : *arms) {
        if (header_capture::arm_captures_header_name(header_patterns, arm.first, arm.second) ||
            (arm.guard &&
             header_capture::arm_captures_header_name(header_patterns, arm.first, *arm.guard))) {
          return std::nullopt;
        }
      }
      return arms;
    }

    auto body = parse_pipeline_expr();
    if (!body.has_value()) {
      return std::nullopt;
    }
    std::vector<ParsedClause> clauses;
    auto header = pattern::Pattern::tuple(std::move(header_patterns));
    header.source_line = header_line;
    clauses.push_back({std::move(header), std::move(*body), std::move(guard)});
    return clauses;
  }

  // ---- Patterns ------------------------------------------------------

  // Parses one pattern atom: literals, binds, `_`, lists, maps, err/some with
  // or without context, and `Name(inner)` named-pattern references. Returns
  // nullopt for anything else; never reports a SyntaxError.
  std::optional<pattern::Pattern> parse_pattern_atom() {
    NestingGuard guard(nesting_depth_);
    if (nesting_depth_ > kMaxNestingDepth) {
      return std::nullopt;
    }
    if (peek().kind == TokenKind::String) {
      return pattern::Pattern::string_literal(advance().text);
    }
    if (peek().kind == TokenKind::Integer) {
      return pattern::Pattern::integer_literal(advance().text);
    }
    if (peek().kind == TokenKind::Decimal) {
      auto canonical = canonicalize_decimal_literal(advance().text);
      if (!canonical.has_value()) return std::nullopt;
      return pattern::Pattern::decimal_literal(std::move(canonical->coefficient_digits),
                                               canonical->exponent);
    }
    if (peek().kind == TokenKind::Ident) {
      const std::string text = peek().text;
      advance();
      if (text == "_") {
        return pattern::Pattern::wildcard();
      }
      if (text == "none" || text == "nil") {
        if (peek().kind != TokenKind::LParen)
          return text == "none" ? pattern::Pattern::any_none()
                                : pattern::Pattern::none(pattern::Pattern::string_literal("nil"));
        if (text == "nil") return std::nullopt;
        advance();
        auto reason = parse_pattern_atom();
        if (!reason) return std::nullopt;
        std::optional<pattern::Pattern> context;
        if (peek().kind == TokenKind::Comma) {
          advance();
          context = parse_pattern_atom();
          if (!context) return std::nullopt;
        }
        if (peek().kind != TokenKind::RParen) return std::nullopt;
        advance();
        return context ? pattern::Pattern::none(std::move(*reason), std::move(*context))
                       : pattern::Pattern::none(std::move(*reason));
      }
      if (text == "true" || text == "false") {
        // Boolean literals are literal patterns, never identifier binds.
        if (peek().kind == TokenKind::LParen) return std::nullopt;
        return pattern::Pattern::bool_literal(text == "true");
      }
      if ((text == "err" || text == "some") && peek().kind == TokenKind::LParen) {
        advance();
        auto first = parse_pattern_atom();
        if (!first.has_value()) return std::nullopt;
        if (peek().kind == TokenKind::RParen) {
          // One-argument spelling: the context is absent (portable IR carries
          // `context: null` for err; matching it is not implemented here).
          advance();
          return text == "err" ? pattern::Pattern::err_without_context(std::move(*first))
                               : pattern::Pattern::some_without_context(std::move(*first));
        }
        if (peek().kind != TokenKind::Comma) return std::nullopt;
        advance();
        auto context = parse_pattern_atom();
        if (!context.has_value() || peek().kind != TokenKind::RParen) return std::nullopt;
        advance();
        return text == "err" ? pattern::Pattern::err(std::move(*first), std::move(*context))
                             : pattern::Pattern::some(std::move(*first), std::move(*context));
      }
      if (peek().kind == TokenKind::LParen) {
        // `Name(inner)`: a named-pattern reference (IrPatNamed). Reserved
        // constructor/literal names and dotted names are not named patterns.
        if (is_reserved_keyword(text) || text == "true" || text == "false" ||
            text.find('.') != std::string::npos)
          return std::nullopt;
        advance();
        auto inner = parse_pattern_atom();
        if (!inner.has_value() || peek().kind != TokenKind::RParen) return std::nullopt;
        advance();
        return pattern::Pattern::named(text, std::move(*inner));
      }
      return pattern::Pattern::bind(text);
    }
    if (peek().kind == TokenKind::LBracket) {
      advance();
      std::vector<pattern::Pattern> items;
      bool saw_rest = false;
      if (peek().kind != TokenKind::RBracket) {
        while (true) {
          if (saw_rest) {
            return std::nullopt;  // "..rest must be the final item in a list pattern"
          }
          if (peek().kind == TokenKind::DotDot) {
            advance();
            std::string rest_name;
            if (peek().kind == TokenKind::Ident) {
              rest_name = advance().text;
              if (rest_name == "_") {
                rest_name.clear();
              }
            }
            items.push_back(pattern::Pattern::rest(rest_name));
            saw_rest = true;
          } else {
            auto item = parse_pattern_atom();
            if (!item.has_value()) {
              return std::nullopt;
            }
            items.push_back(std::move(*item));
          }
          if (peek().kind == TokenKind::Comma) {
            advance();
            continue;
          }
          break;
        }
      }
      if (peek().kind != TokenKind::RBracket) {
        return std::nullopt;
      }
      advance();
      return pattern::Pattern::list(std::move(items));
    }
    if (peek().kind == TokenKind::LBrace) {
      advance();
      std::vector<pattern::PatternMapEntry> items;
      if (peek().kind != TokenKind::RBrace) {
        while (true) {
          if (peek().kind != TokenKind::Ident) {
            return std::nullopt;
          }
          std::string key = advance().text;
          pattern::Pattern value_pattern = pattern::Pattern::bind(key);
          if (peek().kind == TokenKind::Colon) {
            advance();
            auto inner = parse_pattern_atom();
            if (!inner.has_value()) {
              return std::nullopt;
            }
            value_pattern = std::move(*inner);
          }
          items.push_back(pattern::PatternMapEntry{std::move(key), std::move(value_pattern)});
          if (peek().kind == TokenKind::Comma) {
            advance();
            continue;
          }
          break;
        }
      }
      if (peek().kind != TokenKind::RBrace) {
        return std::nullopt;
      }
      advance();
      return pattern::Pattern::map(std::move(items));
    }
    return std::nullopt;
  }

  std::optional<pattern::Pattern> parse_pattern_tuple() {
    if (peek().kind != TokenKind::LParen) {
      return std::nullopt;
    }
    advance();
    std::vector<pattern::Pattern> items;
    if (peek().kind != TokenKind::RParen) {
      while (true) {
        auto item = parse_pattern_atom();
        if (!item.has_value()) {
          return std::nullopt;
        }
        items.push_back(std::move(*item));
        if (peek().kind == TokenKind::Comma) {
          advance();
          continue;
        }
        break;
      }
    }
    if (peek().kind != TokenKind::RParen) {
      return std::nullopt;
    }
    advance();
    return pattern::Pattern::tuple(std::move(items));
  }

  std::optional<pattern::Pattern> parse_case_clause_pattern() {
    if (peek().kind == TokenKind::LParen) {
      return parse_pattern_tuple();
    }
    return parse_pattern_atom();
  }

  // A pure lookahead: attempts to parse one case-clause pattern
  // followed by '->' without committing (always restores `pos_`).
  bool looks_like_case_clause_start() {
    const size_t save = pos_;
    auto pattern = parse_case_clause_pattern();
    const bool matched = pattern.has_value() &&
                         (peek().kind == TokenKind::Arrow || peek().kind == TokenKind::Question);
    pos_ = save;
    return matched;
  }

  // Parses ordered pattern/result arms and records each pattern header line.
  // Guards are optional bounded expressions; unsupported children fail the clause.
  std::optional<std::vector<ParsedClause>> parse_case_clauses() {
    std::vector<ParsedClause> clauses;
    while (true) {
      const int clause_line = peek().line;
      auto clause_pattern = parse_case_clause_pattern();
      if (!clause_pattern.has_value()) {
        return std::nullopt;
      }
      std::shared_ptr<ast::Node> guard;
      if (peek().kind == TokenKind::Question) {
        advance();
        auto expression = parse_pipeline_expr();
        if (!expression) return std::nullopt;
        guard = std::make_shared<ast::Node>(std::move(*expression));
      }
      if (peek().kind != TokenKind::Arrow) return std::nullopt;
      advance();
      auto result = parse_pipeline_expr();
      if (!result.has_value()) {
        return std::nullopt;
      }
      clause_pattern->source_line = clause_line;
      clauses.push_back({std::move(*clause_pattern), std::move(*result), std::move(guard)});
      if (peek().kind == TokenKind::Pipe) {
        advance();
        continue;
      }
      break;
    }
    return clauses;
  }

  // ---- Expressions -----------------------------------------------

  std::optional<ast::Node> parse_pipeline_expr() {
    auto left = parse_expr();
    if (!left.has_value()) {
      return std::nullopt;
    }
    ast::Node result = std::move(*left);
    while (peek().kind == TokenKind::PipeFwd) {
      advance();
      auto right = parse_expr();
      if (!right.has_value()) {
        return std::nullopt;
      }
      result = ast::Node::binary("|>", std::move(result), std::move(*right));
    }
    return result;
  }

  // Precedence-climbing chain matching genia-2026's real
  // src/genia/parser.py PRECEDENCE table exactly: EQEQ/NE=30 <
  // LT/LE/GT/GE=40 < PLUS/MINUS=50 < STAR/SLASH/PERCENT=60 (higher binds
  // tighter). Prior to this slice, `parse_expr` flattened PLUS/MINUS and
  // EQEQ/NOTEQ into one level -- a latent conformance bug relative to
  // that table (e.g. `1 == 2 + 3` must group as `1 == (2 + 3)`, not
  // `(1 == 2) + 3`) that happened to never surface as a silently wrong
  // *value* (a Boolean/Integer arithmetic mix like `(1 == 2) + 3` is
  // itself unsupported by this slice's exact-family-only arithmetic, so
  // the bug only ever manifested as an honest `unsupported`, never a
  // wrong `ok` result) -- fixed here while adding the new comparison
  // tier, verified directly against `src/genia/parser.py`'s own table,
  // not guessed at.
  std::optional<ast::Node> parse_expr() { return parse_equality(); }

  std::optional<ast::Node> parse_equality() {
    auto lhs = parse_comparison();
    if (!lhs.has_value()) {
      return std::nullopt;
    }
    ast::Node result = std::move(*lhs);
    while (peek().kind == TokenKind::EqEq || peek().kind == TokenKind::NotEq) {
      const std::string op = advance().text;
      auto rhs = parse_comparison();
      if (!rhs.has_value()) {
        return std::nullopt;
      }
      result = ast::Node::binary(op, std::move(result), std::move(*rhs));
    }
    return result;
  }

  std::optional<ast::Node> parse_comparison() {
    auto lhs = parse_additive();
    if (!lhs.has_value()) {
      return std::nullopt;
    }
    ast::Node result = std::move(*lhs);
    while (peek().kind == TokenKind::Lt || peek().kind == TokenKind::Le ||
           peek().kind == TokenKind::Gt || peek().kind == TokenKind::Ge) {
      const std::string op = advance().text;
      auto rhs = parse_additive();
      if (!rhs.has_value()) {
        return std::nullopt;
      }
      result = ast::Node::binary(op, std::move(result), std::move(*rhs));
    }
    return result;
  }

  std::optional<ast::Node> parse_additive() {
    auto lhs = parse_term();
    if (!lhs.has_value()) {
      return std::nullopt;
    }
    ast::Node result = std::move(*lhs);
    while (peek().kind == TokenKind::Plus || peek().kind == TokenKind::Minus) {
      const std::string op = advance().text;
      auto rhs = parse_term();
      if (!rhs.has_value()) {
        return std::nullopt;
      }
      result = ast::Node::binary(op, std::move(result), std::move(*rhs));
    }
    return result;
  }

  // Wraps `parse_factor` with a check for a leftover, unconsumed '('
  // immediately following a factor that was NOT an identifier-based
  // call (Call already consumes its own trailing '(' args ')' inside
  // `parse_factor`, so this can only fire for a Literal/List/
  // MapLiteral/Lambda/general-grouping result). genia-2026's real
  // grammar treats that as a general postfix call application (e.g.
  // `config_view(...)("PORT")`, or an immediately-invoked lambda
  // literal `((x) -> x)(1)`) -- a real feature this slice does not
  // implement. Refusing here (returning std::nullopt, which propagates
  // all the way up through parse_program) keeps this honestly
  // unsupported; without this check, the caller would otherwise treat
  // the leftover '(...)' as the START of an unrelated new top-level
  // statement, silently misparsing the source into a different, wrong
  // program instead -- caught by running genia-2026's full shared spec
  // corpus against this build (see is_reserved_keyword's comment for
  // the sibling bug this shares a root cause with).
  std::optional<ast::Node> parse_factor_checked() {
    auto factor = parse_factor();
    if (!factor.has_value()) {
      return std::nullopt;
    }
    if (peek().kind == TokenKind::LParen) {
      return std::nullopt;
    }
    return factor;
  }

  std::optional<ast::Node> parse_term() {
    auto lhs = parse_factor_checked();
    if (!lhs.has_value()) {
      return std::nullopt;
    }
    ast::Node result = std::move(*lhs);
    while (peek().kind == TokenKind::Star || peek().kind == TokenKind::Slash ||
           peek().kind == TokenKind::Percent) {
      const std::string op = advance().text;
      auto rhs = parse_factor_checked();
      if (!rhs.has_value()) {
        return std::nullopt;
      }
      result = ast::Node::binary(op, std::move(result), std::move(*rhs));
    }
    return result;
  }

  // Parses a comma-separated sequence of call-argument expressions
  // until `closing` is reached (consuming `closing`). Never accepts a
  // spread item -- spread is only meaningful inside a list literal (see
  // `parse_list_items`); accepting it here would let a spread argument
  // silently pass the whole spread list as one ordinary argument value
  // instead of splicing it (a wrong result, not an honest "unsupported"
  // one), so it is simply not part of this grammar production.
  std::optional<std::vector<ast::Node>> parse_call_args(TokenKind closing) {
    std::vector<ast::Node> items;
    if (peek().kind == closing) {
      advance();
      return items;
    }
    while (true) {
      auto item = parse_expr();
      if (!item.has_value()) {
        return std::nullopt;
      }
      items.push_back(std::move(*item));
      if (peek().kind == TokenKind::Comma) {
        advance();
        if (peek().kind == closing) {
          advance();
          return items;
        }
        continue;
      }
      if (peek().kind == closing) {
        advance();
        return items;
      }
      return std::nullopt;
    }
  }

  // List-literal items, which (unlike call arguments) may be spread
  // (`..expr`) -- needed by this project's own embedded prelude source
  // (see global_env.hpp's `map_acc`, which builds its accumulator via
  // `[..acc, apply_raw(f, [x])]`).
  std::optional<std::vector<ast::Node>> parse_list_items() {
    std::vector<ast::Node> items;
    if (peek().kind == TokenKind::RBracket) {
      advance();
      return items;
    }
    while (true) {
      if (peek().kind == TokenKind::DotDot) {
        advance();
        auto inner = parse_expr();
        if (!inner.has_value()) {
          return std::nullopt;
        }
        items.push_back(ast::Node::spread(std::move(*inner)));
      } else {
        auto item = parse_pipeline_expr();
        if (!item.has_value()) {
          return std::nullopt;
        }
        items.push_back(std::move(*item));
      }
      if (peek().kind == TokenKind::Comma) {
        advance();
        if (peek().kind == TokenKind::RBracket) {
          advance();
          return items;
        }
        continue;
      }
      if (peek().kind == TokenKind::RBracket) {
        advance();
        return items;
      }
      return std::nullopt;
    }
  }

  std::optional<ast::Node> parse_map_literal() {
    advance();  // '{'
    std::vector<ast::MapEntry> entries;
    if (peek().kind != TokenKind::RBrace) {
      while (true) {
        if (peek().kind != TokenKind::Ident && peek().kind != TokenKind::String) {
          return std::nullopt;
        }
        std::string key = advance().text;
        if (peek().kind != TokenKind::Colon) {
          return std::nullopt;
        }
        advance();
        auto value = parse_expr();
        if (!value.has_value()) {
          return std::nullopt;
        }
        entries.push_back(ast::MapEntry{std::move(key), std::move(*value)});
        if (peek().kind == TokenKind::Comma) {
          advance();
          continue;
        }
        break;
      }
    }
    if (peek().kind != TokenKind::RBrace) {
      return std::nullopt;
    }
    advance();
    return ast::Node::map_literal(std::move(entries));
  }

  // Tries `(pattern_atom, ...) -> expr` (a lambda); on any mismatch,
  // restores `pos_` and returns std::nullopt so the caller can fall back
  // to ordinary parenthesized grouping.
  std::optional<ast::Node> try_parse_lambda() {
    const size_t save = pos_;
    advance();  // '('
    std::vector<pattern::Pattern> params;
    bool ok = true;
    if (peek().kind != TokenKind::RParen) {
      while (true) {
        auto item = parse_pattern_atom();
        if (!item.has_value()) {
          ok = false;
          break;
        }
        params.push_back(std::move(*item));
        if (peek().kind == TokenKind::Comma) {
          advance();
          continue;
        }
        break;
      }
    }
    if (ok && peek().kind == TokenKind::RParen) {
      advance();
      if (peek().kind == TokenKind::Arrow) {
        advance();
        if (peek().kind == TokenKind::LBrace) {
          advance();
          std::vector<ast::Node> expressions;
          while (peek().kind != TokenKind::RBrace) {
            auto expression = parse_expr();
            if (!expression.has_value()) {
              pos_ = save;
              return std::nullopt;
            }
            expressions.push_back(std::move(*expression));
          }
          advance();
          if (!expressions.empty()) {
            return ast::Node::lambda(std::move(params), ast::Node::block(std::move(expressions)));
          }
        }
        auto body = parse_expr();
        if (body.has_value()) {
          return ast::Node::lambda(std::move(params), std::move(*body));
        }
      }
    }
    pos_ = save;
    return std::nullopt;
  }

  // Parse an atomic expression within the nesting budget. Quote forms
  // retain identifier and scalar literal syntax for conversion to data.
  std::optional<ast::Node> parse_factor() {
    NestingGuard guard(nesting_depth_);
    if (nesting_depth_ > kMaxNestingDepth) {
      return std::nullopt;
    }
    if (peek().kind == TokenKind::Minus) {
      // Unary minus (R21 section 2: source sign is never part of a
      // numeric literal itself -- "-1.25 is unary minus applied to the
      // positive Decimal literal"). Binds to the immediately following
      // factor, tighter than `* / %`, so `-2 * 3` is `(-2) * 3` and
      // `--5` is `-(-5)`.
      advance();
      auto operand = parse_factor();
      if (!operand.has_value()) {
        return std::nullopt;
      }
      return ast::Node::unary("-", std::move(*operand));
    }
    if (peek().kind == TokenKind::Integer) {
      return ast::Node::literal(advance().text);
    }
    if (peek().kind == TokenKind::Decimal) {
      auto canonical = canonicalize_decimal_literal(advance().text);
      if (!canonical.has_value()) {
        return std::nullopt;
      }
      return ast::Node::decimal_literal(std::move(canonical->coefficient_digits),
                                        canonical->exponent);
    }
    if (peek().kind == TokenKind::String) {
      return ast::Node::string_literal(advance().text);
    }
    if (peek().kind == TokenKind::LBracket) {
      advance();
      auto items = parse_list_items();
      if (!items.has_value()) {
        return std::nullopt;
      }
      return ast::Node::list(std::move(*items));
    }
    if (peek().kind == TokenKind::LBrace) {
      return parse_map_literal();
    }
    if (peek().kind == TokenKind::LParen) {
      auto lambda = try_parse_lambda();
      if (lambda.has_value()) {
        return lambda;
      }
      advance();  // '('
      auto inner = parse_pipeline_expr();
      if (!inner.has_value()) {
        return std::nullopt;
      }
      if (peek().kind != TokenKind::RParen) {
        return std::nullopt;
      }
      advance();
      return inner;
    }
    if (peek().kind == TokenKind::Ident) {
      const std::string name = peek().text;
      if (name == "true") {
        advance();
        return ast::Node::bool_literal(true);
      }
      if (name == "false") {
        advance();
        return ast::Node::bool_literal(false);
      }
      if ((name == "quote" || name == "quasiquote") && peek_at(1).kind == TokenKind::LParen) {
        advance();
        advance();
        // Bare special-form names are identifiers in quoted data. The
        // literal names nil and none still follow the literal parser.
        const bool quoted_name =
            peek().kind == TokenKind::Ident && peek_at(1).kind == TokenKind::RParen &&
            is_reserved_keyword(peek().text) && peek().text != "nil" && peek().text != "none";
        auto inner = quoted_name ? std::optional{ast::Node::var(advance().text)} : parse_expr();
        if (!inner.has_value() || peek().kind != TokenKind::RParen) return std::nullopt;
        advance();
        // Quote supports identifier and scalar literal data. Compound
        // syntax needs the portable Pair and tagged application shapes.
        switch (inner->kind) {
          case ast::Kind::Var:
          case ast::Kind::Literal:
          case ast::Kind::DecimalLiteral:
          case ast::Kind::StringLiteral:
          case ast::Kind::BoolLiteral:
            break;
          default:
            return std::nullopt;
        }
        return ast::Node::quote(std::move(*inner), name == "quasiquote");
      }
      // R31 CPP-3: `some(...)` is an ordinary call (the reference prelude's
      // `some(..args) = _some(..args)`) and a bare `nil` is the absence
      // literal. Every other reserved word, and `nil(...)`, stays unsupported.
      if (name == "nil" && peek_at(1).kind != TokenKind::LParen) {
        advance();
        return ast::Node::nil();
      }
      if (is_reserved_keyword(name) &&
          !((name == "none" || name == "some") && peek_at(1).kind == TokenKind::LParen)) {
        return std::nullopt;
      }
      if (peek_at(1).kind == TokenKind::LParen) {
        const int name_line = advance().line;  // name
        advance();                             // '('
        auto args = parse_call_args(TokenKind::RParen);
        if (!args.has_value()) {
          return std::nullopt;
        }
        auto call_node = ast::Node::call(name, std::move(*args));
        call_node.line = name_line;
        return call_node;
      }
      // A dotted identifier (`root.items`) is genia-2026's real
      // "named access" sugar (parser.py's `parse_dotted_identifier_expr`:
      // `x.y` desugars to a `SLASH`-with-`named_access` binary node
      // resolved at eval time against a Map's own key or a module
      // export). This slice has no module system, so only the Map-field
      // case applies; it is lowered here directly to a call of the
      // native `_named_access(map, key)` helper (native_functions.hpp)
      // rather than adding a new AST/Core IR node, since it is observably
      // equivalent and this project's grammar has no general binary
      // "named access" operator otherwise.
      if (const auto dot = name.find('.'); dot != std::string::npos) {
        const std::string left = name.substr(0, dot);
        const std::string right = name.substr(dot + 1);
        if (left.empty() || right.empty() || right.find('.') != std::string::npos) {
          return std::nullopt;
        }
        advance();
        auto node = ast::Node::binary("/", ast::Node::var(left), ast::Node::var(right));
        node.named_access = true;
        return node;
      }
      // Any other bare identifier is an ordinary Var reference; whether
      // it is actually bound is a runtime concern (see evaluator.hpp's
      // undefined-name handling), never a parse-time restriction --
      // matching genia-2026's real grammar, where identifier acceptance
      // does not depend on binding status.
      auto var_node = ast::Node::var(name);
      var_node.line = advance().line;
      return var_node;
    }
    return std::nullopt;
  }
};

// Result of a parse that distinguishes a contract SyntaxError from an
// unsupported source. Exactly one of `program` / `syntax_error` is set when
// the source is in scope; both are empty when it is unsupported.
struct ParseOutcome {
  std::optional<ast::Program> program;
  std::optional<std::string> syntax_error;
};

// Tokenizes and parses `source`, reporting a contract SyntaxError separately
// from an unsupported source. Pure; no evaluation or I/O.
inline ParseOutcome parse_program_checked(const std::string& source) {
  auto tokens = tokenize(source);
  if (!tokens.has_value()) {
    return {};
  }
  Parser parser(std::move(*tokens));
  try {
    return {parser.parse_program(), std::nullopt};
  } catch (const SyntaxError& error) {
    return {std::nullopt, error.message};
  }
}

// Parses for lowering/evaluation. A SyntaxError is reported as nullopt
// (unsupported) here: only the `parse` operation reports its diagnostic.
inline std::optional<ast::Program> parse_program(const std::string& source) {
  return parse_program_checked(source).program;
}

}  // namespace genia::parser
