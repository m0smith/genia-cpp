// Parser AST for the E24-2..E24-4 vertical slice: integer/string/boolean
// literals, list literals, bare-name references, assignment, function
// calls, and `+ - * / ==` binary expressions only.
//
// This is the host-local parser-AST layer (layer 2 of
// docs/architecture/core-ir-portability.md's four-layer model in
// genia-2026) -- NOT the portable Core IR boundary. It exists only to
// mirror the shape genia-2026's own `parse` category cases compare
// against (see hosts/python/parse_adapter.py's normalize_ast, which is
// this project's authoritative source for that wire shape). It is
// deliberately a tiny subset: any source outside this grammar must be
// rejected by the parser (see parser.hpp), never guessed at.
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "pattern.hpp"

namespace genia::ast {

// Node kinds; Model B Slice A adds parse/lower-only carriers at the end.
enum class Kind : std::uint8_t {
  Literal,
  StringLiteral,
  BoolLiteral,
  Var,
  Binary,
  List,
  Block,
  Assign,
  Call,
  // E24-4 additions. A pipeline (`|>`) is a Binary node with op "|>",
  // matching genia-2026's own AST layer (src/genia/ast_nodes.py's
  // `Binary(op="PIPE_FWD")`, flattened into a dedicated IR node only at
  // lowering time -- see lowering.hpp).
  Lambda,
  FuncDef,
  Map,
  Spread,
  // E24-6 (m0smith/genia-2026#958->959 R20 local open functions):
  // reuses FuncDef's case-body shape verbatim (name/case_patterns/
  // case_results) -- see docs/design/r20-open-functions-syntax-ir-
  // design.md section 4, which lowers OpenFuncDef 1:1 from the same
  // CaseClause list a case-body FuncDef already carries. This is its
  // own Kind (not a FuncDef flag) only because the parse-category wire
  // shape distinguishes `kind: "OpenFuncDef"` from `kind: "FuncDef"`
  // (hosts/python/parse_adapter.py's normalize_ast) -- runtime
  // evaluation is otherwise identical to a case-body FuncDef.
  OpenFuncDef,
  // E24-7 (R21 numeric source classification): a Decimal source literal
  // (`1.25`, `1e3`, `1.25e-2`, ...). Its own Kind, not a Literal flag,
  // because the two carry different payload fields (coefficient digits
  // + exponent vs a bare integer digit string) and project to different
  // wire shapes at both layers (parse-category plain numeric `value`
  // vs the R21 tagged `{kind:"decimal", coefficient, exponent}`
  // Core IR payload -- docs/design/r21-numeric-source-portable-
  // representation-contract.md section 4.2).
  DecimalLiteral,
  // E24-7: unary minus (`-<expr>`), genia-2026's real `Unary` AST node
  // (src/genia/ast_nodes.py) -- source sign is never part of a numeric
  // literal itself (R21 section 2: "-1.25 is unary minus applied to the
  // positive Decimal literal"), so negating a literal is this slice's
  // first real use of this node.
  Unary,
  Quote,
  QuasiQuote,
  // R31 CPP-3: the bare `nil` literal. The reference host evaluates it to the
  // absence `none("nil")`; parse projection reports the reference `Nil` kind.
  Nil,
  // Model B Slice A carriers (genia-2026 core-ir-portability.md "Model B
  // declaration carriers"). Parsed and lowered only: evaluation is
  // unsupported because this host declares none of immutable_bindings,
  // default_open_functions or closed_functions.
  ImmutableBind,   // name, left = initializer, annotations
  PatternFuncDef,  // name, header (full tuple), guard (optional), left = body, annotations
  ClosedFuncDef,   // name, items = ordered FuncDef/PatternFuncDef declarations
};

struct MapEntry;
// Prefix annotation record (`@name value`), defined after Node.
struct Annotation;

// Host-local AST node owning its children and optional function metadata.
// Only fields selected by kind are meaningful; docstrings never form a body.
struct Node {
  Node();
  ~Node();
  Node(const Node&);
  Node(Node&&) noexcept;
  Node& operator=(const Node&);
  Node& operator=(Node&&) noexcept;

  Kind kind = Kind::Literal;

  // Literal: unsigned decimal digit text (sign is never part of a
  // literal -- R21 keeps sign outside as a unary operator, which this
  // slice's grammar does not include at all).
  std::string integer_digits;

  // DecimalLiteral: canonical unsigned coefficient digit text (no
  // leading zeros except a lone "0") and the paired exponent, per R21
  // section 4.2's canonicalization rule -- value is
  // `decimal_coefficient_digits * 10^decimal_exponent`. Sign is never
  // part of a Decimal literal either (same rule as Integer); a negative
  // Decimal source form is Unary(MINUS, DecimalLiteral(...)).
  std::string decimal_coefficient_digits;
  int64_t decimal_exponent = 0;

  // StringLiteral: decoded UTF-8 text (escape processing is minimal --
  // see parser.hpp).
  std::string string_value;

  // BoolLiteral
  bool bool_value = false;

  // Var: bare identifier name. Assign: the name being assigned. Call:
  // the callee name, or empty when left carries a parenthesized lambda.
  std::string name;
  // Host-local 1-based source line of a Var/Call's identifier token (0 when
  // unknown). Never projected; used only for the Flow stage diagnostic span.
  int line = 0;

  // Binary: symbolic operator ("+", "-", "*", "/", "==", matching the
  // parse AST projection's op_symbol_map spelling) plus operands.
  // Unary: the same symbolic operator ("-") plus the single operand
  // (reuses `left`; `right` is unused).
  std::string op;
  std::shared_ptr<Node> left;
  std::shared_ptr<Node> right;

  // Binary only: set for genia-2026's "named access" sugar (`x.y`
  // desugars to `Binary(x, "/", y, named_access=True)` -- parser.py's
  // `parse_dotted_identifier_expr`). `right` stays an ordinary `Var`
  // node even though it is never looked up as a binding -- the
  // evaluator reads its `name` directly instead (see evaluator.hpp).
  bool named_access = false;

  // List: element expressions (an element may itself be Kind::Spread).
  // Call: argument expressions. Assign: the single value expression
  // (reuses `left`).
  std::vector<Node> items;

  // Lambda/FuncDef: one positional-parameter pattern per parameter.
  // Empty when `is_case_body` is true.
  std::vector<pattern::Pattern> params;

  // FuncDef only: the literal header parameter names (`name(a, b) = ...`),
  // kept independently of `params`/`case_patterns` because genia-2026's
  // real parse/lower wire shapes carry these plain names regardless of
  // whether the body is a case-dispatch expression (see
  // hosts/python/parse_adapter.py's FuncDef handler and
  // src/genia/lowering.py's IrFuncDef construction, both of which always
  // use the header's `node.params`, never anything derived from the
  // body).
  std::vector<std::string> header_param_names;
  // Optional inline documentation; never an evaluated body expression.
  std::optional<std::string> docstring;

  // Lambda/FuncDef: true when the body is a local case/pattern-dispatch
  // expression (`pat -> result | pat -> result | ...`) rather than a
  // single ordinary expression -- see parser.hpp's case-clause grammar.
  bool is_case_body = false;
  // NamedPatternDef shares unary function storage but has distinct execution semantics.
  bool is_template = false;
  std::vector<pattern::Pattern> case_patterns;
  std::vector<Node> case_results;
  // Parallel optional guards; an empty vector means all clauses are unguarded.
  std::vector<std::shared_ptr<Node>> case_guards;

  // Lambda/FuncDef (ordinary body): the body expression (reuses
  // `left`). Spread: the spread expression (reuses `left`).

  // Map: key -> value-expression entries, in source order.
  std::vector<MapEntry> map_entries;

  // Model B Slice A fields (see Kind). `annotations` holds prefix
  // annotations on FuncDef/PatternFuncDef/ImmutableBind; `rest_param` is a
  // legacy FuncDef varargs name (`f(..xs) = ...`); `header` and `guard`
  // belong to PatternFuncDef only.
  std::vector<Annotation> annotations;
  std::optional<std::string> rest_param;
  pattern::Pattern header;
  std::shared_ptr<Node> guard;

  static Node literal(std::string digits) {
    Node n;
    n.kind = Kind::Literal;
    n.integer_digits = std::move(digits);
    return n;
  }

  static Node decimal_literal(std::string coefficient_digits, int64_t exponent) {
    Node n;
    n.kind = Kind::DecimalLiteral;
    n.decimal_coefficient_digits = std::move(coefficient_digits);
    n.decimal_exponent = exponent;
    return n;
  }

  static Node unary(std::string op_symbol, Node operand) {
    Node n;
    n.kind = Kind::Unary;
    n.op = std::move(op_symbol);
    n.left = std::make_shared<Node>(std::move(operand));
    return n;
  }

  static Node quote(Node inner, bool quasi) {
    Node n;
    n.kind = quasi ? Kind::QuasiQuote : Kind::Quote;
    n.left = std::make_shared<Node>(std::move(inner));
    return n;
  }

  // Construct the bare `nil` literal node.
  static Node nil() {
    Node n;
    n.kind = Kind::Nil;
    return n;
  }

  static Node string_literal(std::string value) {
    Node n;
    n.kind = Kind::StringLiteral;
    n.string_value = std::move(value);
    return n;
  }

  static Node bool_literal(bool value) {
    Node n;
    n.kind = Kind::BoolLiteral;
    n.bool_value = value;
    return n;
  }

  static Node var(std::string identifier) {
    Node n;
    n.kind = Kind::Var;
    n.name = std::move(identifier);
    return n;
  }

  static Node binary(std::string op_symbol, Node lhs, Node rhs) {
    Node n;
    n.kind = Kind::Binary;
    n.op = std::move(op_symbol);
    n.left = std::make_shared<Node>(std::move(lhs));
    n.right = std::make_shared<Node>(std::move(rhs));
    return n;
  }

  static Node list(std::vector<Node> elements) {
    Node n;
    n.kind = Kind::List;
    n.items = std::move(elements);
    return n;
  }

  static Node block(std::vector<Node> expressions) {
    Node n;
    n.kind = Kind::Block;
    n.items = std::move(expressions);
    return n;
  }

  static Node assign(std::string target_name, Node value) {
    Node n;
    n.kind = Kind::Assign;
    n.name = std::move(target_name);
    n.left = std::make_shared<Node>(std::move(value));
    return n;
  }

  static Node call(std::string callee_name, std::vector<Node> args) {
    Node n;
    n.kind = Kind::Call;
    n.name = std::move(callee_name);
    n.items = std::move(args);
    return n;
  }

  static Node lambda(std::vector<pattern::Pattern> parameter_patterns, Node body) {
    Node n;
    n.kind = Kind::Lambda;
    n.params = std::move(parameter_patterns);
    n.left = std::make_shared<Node>(std::move(body));
    return n;
  }

  static Node func_def(std::string func_name, std::vector<std::string> header_names,
                       std::vector<pattern::Pattern> parameter_patterns, Node body) {
    Node n;
    n.kind = Kind::FuncDef;
    n.name = std::move(func_name);
    n.header_param_names = std::move(header_names);
    n.params = std::move(parameter_patterns);
    n.left = std::make_shared<Node>(std::move(body));
    return n;
  }

  static Node func_def_case(std::string func_name, std::vector<std::string> header_names,
                            std::vector<pattern::Pattern> clause_patterns,
                            std::vector<Node> clause_results) {
    Node n;
    n.kind = Kind::FuncDef;
    n.name = std::move(func_name);
    n.header_param_names = std::move(header_names);
    n.is_case_body = true;
    n.case_patterns = std::move(clause_patterns);
    n.case_results = std::move(clause_results);
    return n;
  }

  // R20 local open function: `name`, in declaration order, one
  // IrCaseClause-equivalent pair per clause -- whether those clauses
  // came from a single grouped case-with-`|` body or from repeated
  // bare top-level statements merged by the parser (see parser.hpp's
  // `try_parse_open_related_toplevel`) is not observable here, matching
  // the design doc's "grouped/repeated equivalence is a lowering
  // property" rule (section 3).
  static Node open_func_def(std::string func_name, std::vector<pattern::Pattern> clause_patterns,
                            std::vector<Node> clause_results) {
    Node n;
    n.kind = Kind::OpenFuncDef;
    n.name = std::move(func_name);
    n.is_case_body = true;
    n.case_patterns = std::move(clause_patterns);
    n.case_results = std::move(clause_results);
    return n;
  }

  static Node map_literal(std::vector<MapEntry> entries);

  static Node spread(Node inner) {
    Node n;
    n.kind = Kind::Spread;
    n.left = std::make_shared<Node>(std::move(inner));
    return n;
  }
};

struct MapEntry {
  std::string key;
  Node value;
};

// One prefix annotation `@name value`; the value is an ordinary expression.
struct Annotation {
  std::string name;
  Node value;
};

inline Node::Node() = default;
inline Node::~Node() = default;
inline Node::Node(const Node&) = default;
inline Node::Node(Node&&) noexcept = default;
inline Node& Node::operator=(const Node&) = default;
inline Node& Node::operator=(Node&&) noexcept = default;

inline Node Node::map_literal(std::vector<MapEntry> entries) {
  Node n;
  n.kind = Kind::Map;
  n.map_entries = std::move(entries);
  return n;
}

// A program is a sequence of independent top-level expressions -- Genia
// programs are not newline- or separator-delimited at this level; one
// maximal expression is parsed, then the next token (if any) begins a
// new top-level expression (verified directly against genia-2026's
// reference host: `1 2 3` parses as three top-level Literal nodes, not
// one).
using Program = std::vector<Node>;

}  // namespace genia::ast
