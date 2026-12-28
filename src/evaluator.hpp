// Core IR evaluator for the E24-2..E24-7 vertical slice: exact
// Integer/Decimal/Rational arithmetic (see arithmetic.hpp for the R22
// section 6-8 promotion/division/remainder rules), structural equality,
// list/map construction, assignment, lambdas, named-function
// definitions (ordinary and local case/pattern-dispatch bodies),
// pipelines, the `err(...)` Outcome constructor, and calls to this
// slice's native functions plus the prelude-sourced functions that
// global_env.hpp's bounded source units load on first use.
//
// Returns std::nullopt whenever the specific IR node cannot be honestly
// evaluated by this slice (a non-numeric arithmetic operand, mixed
// Float64/exact arithmetic this slice does not implement, an
// unrecognized call, a case/pattern-dispatch with no matching clause,
// ...). Callers must treat std::nullopt as "this case is unsupported",
// never attempt a fallback value or a best-effort diagnostic: this
// project's ambiguity-stop rule applies as much to runtime behavior as
// to parsing.
//
// The one deliberate exception is `UndefinedNameError` (E24-4's
// `deterministic_runtime_error_behavior` evidence): referencing a name
// that is genuinely unbound is not "unsupported" -- genia-2026's real
// reference host normalizes it to a specific, deterministic
// `Error: Undefined name: <name>` diagnostic (exit code 1), verified
// directly against src/genia/environment.py's `NameError` and
// src/genia/interpreter.py's command-mode error handling -- so this is
// a real, evidenced behavior, not a guess. See engine.hpp for where it
// is caught and turned into that exact ok-result.
#pragma once

#include <algorithm>
#include <exception>
#include <memory>
#include <mutex>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <variant>
#include <vector>

#include "arithmetic.hpp"
#include "bignum.hpp"
#include "core_ir.hpp"
#include "dispatch_key.hpp"
#include "environment.hpp"
#include "equality.hpp"
#include "flow.hpp"
#include "genia2026_known_globals.hpp"
#include "global_env.hpp"
#include "host_bindings.hpp"
#include "lifecycle.hpp"
#include "lowering.hpp"
#include "native_functions.hpp"
#include "parser.hpp"
#include "pattern_match.hpp"
#include "render.hpp"
#include "runtime_io.hpp"
#include "sheet.hpp"
#include "validation.hpp"
#include "value.hpp"

namespace genia::evaluator {

struct UndefinedNameError {
  std::string name;
};

struct StatefulRuntimeError {
  std::string message;
};

// Extract the uncaught Genia message before CLI decoration. The caller
// supplies an active exception. Unsupported and unknown faults pass through.
inline value::FlowError language_error(std::exception_ptr raised) {
  try {
    std::rethrow_exception(raised);
  } catch (const value::FlowError& error) {
    return error;
  } catch (const UndefinedNameError& error) {
    return {"Undefined name: " + error.name};
  } catch (const StatefulRuntimeError& error) {
    return {error.message};
  } catch (const format::FormatError& error) {
    return {error.message};
  } catch (const float64::MagnitudeOverflowError&) {
    return {"float64: exact magnitude exceeds the largest finite binary64 value"};
  } catch (const arithmetic::DivisionByZeroError&) {
    return {arithmetic::DivisionByZeroError::message};
  } catch (const float64::DivisionByZeroError&) {
    return {"float64 division by zero"};
  } catch (const float64::RemainderByZeroError&) {
    return {"float64 remainder by zero"};
  }
}

// Copy the top-level message, or genia.eval.unclassified for an empty one: this host has no R33
// codes yet (genia-2026 #1280, C5). Unknown exceptions
// escape language_error and are relayed to the evaluation thread.
inline std::optional<std::string> worker_language_raise(std::exception_ptr error) {
  try {
    auto message = language_error(error).message;
    return message.empty() ? "genia.eval.unclassified" : std::move(message);
  } catch (const value::UnsupportedError&) {
    return std::nullopt;
  }
}

// Run one synchronous callback. Preserve every returned Value, including
// Outcomes. Monostate signals refusal. Internal faults escape to the host.
inline std::variant<std::monostate, value::Value, value::FlowError> capture_callback(
    const std::function<std::optional<value::Value>()>& invoke) {
  try {
    if (auto result = invoke()) return std::move(*result);
  } catch (const value::UnsupportedError&) {
    return std::monostate{};
  } catch (...) {
    auto error = language_error(std::current_exception());
    if (error.uncertain_tail && !error.nested_context) return std::monostate{};
    return error;
  }
  return std::monostate{};
}

// E24-5 (m0smith/genia-2026#959) diagnostic-normalization hardening:
// each Genia-level function/lambda call recurses through several C++
// stack frames (invoke_closure -> eval_node -> ... -> invoke_closure).
// A C++ stack overflow is undefined behavior -- it cannot be caught by
// any try/catch, so an adversarial (or simply long) recursive Genia
// program would otherwise segfault the whole adapter process, an
// unconditional crash and a forbidden-text risk far worse than an
// honest "unsupported" (verified empirically: a valid, non-adversarial
// ~1000-deep recursive `sum_list`-shaped program reliably segfaults this
// adapter without this guard). This limit is deliberately far below
// that measured crash threshold, with comfortable margin, and changes
// no observable behavior for any program shallower than it -- this is
// hardening against a crash, not a new capability or a new Genia
// semantics decision.
constexpr int kMaxCallDepth = 300;
// A per-thread recursion counter is the only reasonable shape for this
// guard in a header-only, free-function evaluator (threading an extra
// parameter through every mutually recursive eval_node/invoke_closure
// call site for one bookkeeping value would be a far more invasive
// change for no behavioral benefit).
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
inline thread_local int g_call_depth = 0;

struct CallDepthGuard {
  CallDepthGuard() { ++g_call_depth; }
  ~CallDepthGuard() { --g_call_depth; }
  CallDepthGuard(const CallDepthGuard&) = delete;
  CallDepthGuard& operator=(const CallDepthGuard&) = delete;
  CallDepthGuard(CallDepthGuard&&) = delete;
  CallDepthGuard& operator=(CallDepthGuard&&) = delete;
};

// Evaluates supported IR in env, mutating bindings and capturing explicit IO.
// Named declarations validate before installation; normalized runtime errors
// throw to the engine, while unsupported operations return nullopt.
inline std::optional<value::Value> eval_node(const core_ir::Node& node, const EnvPtr& env,
                                             bool named_tail = false);
// Evaluate a user callable's body and normalize a returned host null at the
// callable boundary. Raw invocation still delivers its input values unchanged.
inline std::optional<value::Value> eval_callable_body(const core_ir::Node& body, const EnvPtr& env,
                                                      bool named_tail) {
  auto result = eval_node(body, env, named_tail);
  if (result && result->kind == value::Kind::Nil)
    return value::Value::make_outcome_none(value::Value::make_string("nil"));
  return result;
}

// Invokes a closure in a fresh child of its captured environment. Ordinary
// groups select fixed arity and bind headers before arm locals; explicit-open
// groups bind only arm patterns. Arity/pattern misses return nullopt, runtime
// failures propagate; the call-depth guard prevents unbounded native recursion.
inline std::optional<value::Value> invoke_closure(const value::Closure& closure,
                                                  const std::vector<value::Value>& args,
                                                  bool sheet_callback = false);
// Evaluate a supported stage with its positional pipeline input.
inline std::optional<value::Value> eval_pipeline_stage(const core_ir::Node& stage,
                                                       const value::Value& stage_value,
                                                       const EnvPtr& env);

template <typename Closure>
// Resolve the fixed-arity ordinary record without running a clause. An added
// record is never removed, so the caller's group keeps the returned record alive.
inline Closure* fixed_stratum(Closure& group, size_t arity) {
  if (group.fixed_arity() == arity) return &group;
  std::lock_guard lock(group.group_mutex);
  for (const auto& overload : group.overloads) {
    if (overload->fixed_arity() == arity) return overload.get();
  }
  return nullptr;
}

// Ordinary duplicates have stable arity diagnostics. Pattern duplicates share
// the R20 key and preserve the source lines of both declarations.
inline void check_pattern_duplicate(const value::Closure& existing, const value::Closure& added) {
  if (!existing.header_pattern || !added.header_pattern ||
      dispatch_key::clause_key(*existing.header_pattern, nullptr) !=
          dispatch_key::clause_key(*added.header_pattern, nullptr))
    return;
  if (runtime_io::g_source_name.empty()) throw value::UnsupportedError{};
  const std::string& source = runtime_io::g_source_name;
  throw StatefulRuntimeError{"open-function-duplicate-clause: " + added.name +
                             " in unit 'base' has two clauses with an identical "
                             "dispatch key shape=('fixed', " +
                             std::to_string(added.fixed_arity()) + ") (first at " + source + ":" +
                             std::to_string(existing.declaration_line) + ", duplicate at " +
                             source + ":" + std::to_string(added.declaration_line) + ")"};
}

// Mirror the pinned reference callable.py public Option-awareness set.
inline bool public_handles_none(const std::string& name) {
  static const std::unordered_set<std::string> names = {"_apply_match_procedure",
                                                        "_compound_body",
                                                        "_compound_env",
                                                        "_compound_params",
                                                        "_compound_procedure?",
                                                        "_eval_guarded_branch",
                                                        "_eval_match_branch",
                                                        "_eval_match_branch_result",
                                                        "_eval_match_branches",
                                                        "_match_env",
                                                        "_match_expr",
                                                        "_match_procedure?",
                                                        "absence_context",
                                                        "absence_meta",
                                                        "absence_reason",
                                                        "application_expr?",
                                                        "apply",
                                                        "apply_dispatch",
                                                        "assignment_expr?",
                                                        "assignment_name",
                                                        "assignment_value",
                                                        "block_expr?",
                                                        "block_expressions",
                                                        "branch_body",
                                                        "branch_body_from_size",
                                                        "branch_guard",
                                                        "branch_guard_from_size",
                                                        "branch_has_guard?",
                                                        "branch_pattern",
                                                        "car",
                                                        "cdr",
                                                        "cli_option",
                                                        "cli_option_or",
                                                        "cons",
                                                        "define",
                                                        "diagnostic_error",
                                                        "diagnostic_skipped",
                                                        "empty_env",
                                                        "eval",
                                                        "eval_assignment",
                                                        "eval_block",
                                                        "eval_dispatch",
                                                        "eval_operands",
                                                        "eval_sequence",
                                                        "extend",
                                                        "flat_map_some",
                                                        "flush",
                                                        "get",
                                                        "get?",
                                                        "inspect",
                                                        "is_none?",
                                                        "is_some?",
                                                        "lambda_body",
                                                        "lambda_expr?",
                                                        "lambda_params",
                                                        "lookup",
                                                        "make_function",
                                                        "make_matcher",
                                                        "map_put",
                                                        "map_some",
                                                        "match_branches",
                                                        "match_expr?",
                                                        "nil?",
                                                        "none?",
                                                        "null?",
                                                        "operands",
                                                        "operator",
                                                        "or_else",
                                                        "or_else_with",
                                                        "pair?",
                                                        "quasiquoted_expr?",
                                                        "quoted_expr?",
                                                        "reduce",
                                                        "self_evaluating?",
                                                        "set",
                                                        "some",
                                                        "some?",
                                                        "symbol_expr?",
                                                        "syntax_expect_match_branch",
                                                        "syntax_expect_tagged",
                                                        "syntax_match_branch_size",
                                                        "syntax_match_branch_size_checked",
                                                        "syntax_pair_nth",
                                                        "syntax_pair_nth_from",
                                                        "syntax_pair_rest",
                                                        "syntax_pair_rest_from",
                                                        "syntax_proper_list_length",
                                                        "tagged_list?",
                                                        "tagged_list_impl",
                                                        "tap",
                                                        "text_of_quotation",
                                                        "then_find",
                                                        "then_first",
                                                        "then_get",
                                                        "then_nth",
                                                        "trace",
                                                        "unwrap_or",
                                                        "write",
                                                        "writeln"};
  return names.contains(name);
}

// Reference bootstrap registrations carrying either of the Option-awareness
// flags consulted for final-expression delegation. Read-only membership check.
inline bool registered_handles_none(const std::string& name) {
  static const std::unordered_set<std::string> names = {"_absence_context",
                                                        "_absence_meta",
                                                        "_absence_reason",
                                                        "_cli_option_or",
                                                        "_cli_spec",
                                                        "_err",
                                                        "_flat_map_some",
                                                        "_flush",
                                                        "_http_send",
                                                        "_is_none?",
                                                        "_is_some?",
                                                        "_json_decode",
                                                        "_json_encode",
                                                        "_json_schema",
                                                        "_map_put",
                                                        "_map_some",
                                                        "_meta_define",
                                                        "_meta_eval_error",
                                                        "_meta_extend",
                                                        "_meta_host_apply",
                                                        "_meta_lookup",
                                                        "_meta_match_error",
                                                        "_meta_match_pattern_env",
                                                        "_meta_set",
                                                        "_none?",
                                                        "_or_else",
                                                        "_or_else_with",
                                                        "_send_annotated",
                                                        "_some",
                                                        "_some?",
                                                        "_syntax_error",
                                                        "_syntax_self_evaluating",
                                                        "_syntax_symbol_expr",
                                                        "_unwrap_or",
                                                        "_write",
                                                        "_writeln",
                                                        "car",
                                                        "cdr",
                                                        "cons",
                                                        "debug_repr",
                                                        "display",
                                                        "lifecycle_require",
                                                        "null?",
                                                        "pair?"};
  return names.contains(name);
}

// These native fallbacks realize Option syntax or already-aware wrappers.
// They accept none directly without implying Option-aware user delegation.
inline bool direct_native_handles_none(const std::string& name) {
  return public_handles_none(name) || registered_handles_none(name) || name == "none" ||
         name == "err" || name == "json_encode" || name == "json_decode" || name == "represent" ||
         name == "representation_match" || name == "_seq_reduce";
}

// Natives that receive a complete Some value unchanged. The reference marks fewer
// natives Some-aware than absence-aware (for example `represent` and
// `representation_match` unwrap a piped Some), so only the public Option-aware set
// and `err` qualify.
inline bool direct_native_handles_some(const std::string& name) {
  return public_handles_none(name) || name == "err";
}

// Recognize final-expression delegation without executing or autoloading
// the callee. A lexical binding shadows a flagged native registration.
// `consult_environment` says whether the callee may also be found through the
// closure environment (a bound native reference or a flagged bootstrap
// registration). The reference classifies a named or open function with its closure
// environment but an anonymous lambda from its body alone, so only the public
// Option-aware names count for a lambda classified for Some admission.
inline bool delegates_to_none_aware(const core_ir::Node* body, const EnvPtr& env,
                                    bool consult_environment = true) {
  while (body && body->kind == core_ir::Kind::Block && !body->items.empty())
    body = &body->items.back();
  if (body && body->kind == core_ir::Kind::ExprStmt) body = body->left.get();
  if (!body || body->kind != core_ir::Kind::Call) return false;
  // The reference lowers a one-argument `some(x)` to the Option constructor node, not
  // to a call, so it is never delegation to an Option-aware callee.
  if (body->name == "some" && body->items.size() == 1) return false;
  if (public_handles_none(body->name)) return true;
  if (!consult_environment) return false;
  auto binding = env->lookup(body->name);
  if (!binding) return registered_handles_none(body->name);
  return binding->kind == value::Kind::Closure &&
         registered_handles_none(binding->closure->native_name);
}

template <typename HeaderPredicate, typename ParamPredicate, typename ArmPredicate>
// Determine admission for the selected fixed stratum, without matching
// arguments, evaluating guards, or executing any of its clauses. The three
// predicates choose what counts as handling: headers, a lambda's parameter
// patterns, and case-arm patterns. checking_none selects native absence
// admission and lets anonymous lambdas consult their environment. Named
// and open definitions consult their environment for both none and some.
inline bool closure_handles_with(const value::Closure& closure, size_t arity,
                                 HeaderPredicate header_handles, ParamPredicate param_handles,
                                 ArmPredicate arm_handles, bool checking_none) {
  if (!closure.native_name.empty()) {
    if (auto host = host_bindings::lookup(closure.native_name); host && host->owns(arity))
      return checking_none ? host->handles_none : direct_native_handles_some(closure.native_name);
    for (const auto& overload : closure.additional_arities()) {
      if (overload->fixed_arity() == arity)
        return closure_handles_with(*overload, arity, header_handles, param_handles, arm_handles,
                                    checking_none);
    }
    return direct_native_handles_none(closure.native_name);
  }
  if (!closure.is_open && public_handles_none(closure.name)) return true;
  auto record_handles = [&](const value::Closure& record) {
    const bool consult_environment = checking_none || record.is_named_definition;
    if (record.header_pattern && header_handles(*record.header_pattern)) return true;
    if (!record.is_named_definition) {
      for (const auto& pat : record.params) {
        if (param_handles(pat)) return true;
      }
    }
    if (const auto arms = record.case_arms()) {
      for (const auto& arm : *arms) {
        if (record.is_open && arm.pattern.items.size() != arity) continue;
        if (arm_handles(arm.pattern) ||
            (record.is_open &&
             delegates_to_none_aware(arm.result.get(), record.captured_env, consult_environment)))
          return true;
      }
    }
    return delegates_to_none_aware(record.body.get(), record.captured_env, consult_environment);
  };
  const auto* selected =
      closure.is_named_definition && !closure.is_open ? fixed_stratum(closure, arity) : &closure;
  if (!selected) return false;
  if (record_handles(*selected)) return true;
  for (const auto& record : selected->additional_clauses()) {
    if (record_handles(*record)) return true;
  }
  return false;
}

// Absence admission for the selected fixed stratum (see closure_handles_with).
inline bool closure_handles_none(const value::Closure& closure, size_t arity) {
  return closure_handles_with(closure, arity, pattern_match::handles_option,
                              pattern_match::handles_none, pattern_match::handles_option, true);
}

// Some admission for the selected fixed stratum: an explicit Some pattern or
// delegation to an Option-aware callee, as the reference classifies it. A named or
// open function consults its closure environment for the callee; an anonymous lambda
// is classified from its body alone, so only the public Option-aware names count and
// a registered native such as `display` does not make a lambda Some-aware.
inline bool closure_handles_some(const value::Closure& closure, size_t arity) {
  if (!closure.native_name.empty() && closure.additional_arities().empty())
    return direct_native_handles_some(closure.native_name);
  return closure_handles_with(closure, arity, pattern_match::handles_some,
                              pattern_match::handles_some, pattern_match::handles_some, false);
}

// Names with a bounded native or Flow fallback in this evaluator. Do not
// treat catalogue membership as implementation or guess flags for other hosts.
inline bool has_native_call(const std::string& name) {
  static const std::unordered_set<std::string> names = {"lifecycle_scope",
                                                        "lifecycle_require",
                                                        "lifecycle_repeat",
                                                        "lifecycle_child",
                                                        "lifecycle_context",
                                                        "_pipe_run",
                                                        "_seq_reduce",
                                                        "_seq_type_error",
                                                        "_sum",
                                                        "append",
                                                        "apply_raw",
                                                        "argv",
                                                        "cell",
                                                        "cell_alive?",
                                                        "cell_error",
                                                        "cell_failed?",
                                                        "cell_get",
                                                        "cell_send",
                                                        "cell_state",
                                                        "cell_status",
                                                        "cell_stop",
                                                        "cell_with_state",
                                                        "collect",
                                                        "concat",
                                                        "contains",
                                                        "display",
                                                        "drop",
                                                        "each",
                                                        "empty_env",
                                                        "err",
                                                        "eval",
                                                        "evolve",
                                                        "exact",
                                                        "filter",
                                                        "float64",
                                                        "format",
                                                        "get",
                                                        "is_some?",
                                                        "json_decode",
                                                        "json_encode",
                                                        "keep_some",
                                                        "length",
                                                        "lines",
                                                        "map",
                                                        "map_count",
                                                        "map_get",
                                                        "map_has?",
                                                        "map_items",
                                                        "map_keys",
                                                        "map_new",
                                                        "map_put",
                                                        "map_remove",
                                                        "map_values",
                                                        "none",
                                                        "none?",
                                                        "nth",
                                                        "parse_int",
                                                        "print",
                                                        "process_alive?",
                                                        "process_error",
                                                        "process_failed?",
                                                        "rational",
                                                        "ref",
                                                        "ref_get",
                                                        "ref_is_set",
                                                        "ref_set",
                                                        "ref_update",
                                                        "represent",
                                                        "representation_match",
                                                        "restart_cell",
                                                        "run",
                                                        "scan",
                                                        "send",
                                                        "some",
                                                        "some?",
                                                        "spawn",
                                                        "take",
                                                        "trim",
                                                        "unwrap_or",
                                                        "upper",
                                                        "utf8_decode",
                                                        "utf8_encode"};
  return names.contains(name) || sheet::arity(name) != 0;
}

// Return the first absence argument, including its original context, when
// a resolved callable would short-circuit. Raw invocation does not use this.
inline std::optional<value::Value> propagated_none(const std::vector<value::Value>& args,
                                                   const value::Value* callee,
                                                   const std::string& native_name = "") {
  for (const auto& arg : args) {
    if (arg.kind != value::Kind::Outcome || !arg.outcome_is_none) continue;
    if (callee) {
      if (callee->kind == value::Kind::Closure &&
          !closure_handles_none(*callee->closure, args.size()))
        return arg;
    } else if (auto host = host_bindings::lookup(native_name); host && host->owns(args.size())) {
      if (!host->handles_none) return arg;
    } else if (has_native_call(native_name) && !direct_native_handles_none(native_name)) {
      return arg;
    }
    break;
  }
  return std::nullopt;
}

// Invoke a callable with evaluated arguments, bypassing ordinary absence admission.
inline std::optional<value::Value> invoke_raw(const value::Value& fn,
                                              const std::vector<value::Value>& args) {
  if (fn.kind != value::Kind::Closure) return std::nullopt;
  return invoke_closure(*fn.closure, args);
}

// Format a known fixed-arity miss without evaluating a callback or its arguments.
[[noreturn]] inline void fixed_arity_error(const std::string& name, size_t actual,
                                           std::vector<size_t> arities) {
  std::sort(arities.begin(), arities.end());
  arities.erase(std::unique(arities.begin(), arities.end()), arities.end());
  std::string available;
  for (const auto arity : arities) {
    if (!available.empty()) available += ", ";
    available += name + "/" + std::to_string(arity);
  }
  throw value::FlowError{"No matching function: " + name + "/" + std::to_string(actual) +
                         ". Available: " + available};
}

// Use the existing governed value renderer for callback pattern misses.
[[noreturn]] inline void sheet_callback_case_error(const value::Closure& closure,
                                                   const std::vector<value::Value>& args) {
  auto rendered = render::display(value::Value::make_list(args));
  if (!rendered) throw value::UnsupportedError{};
  const auto function = closure.name.empty() ? ""
                                             : "function " + closure.name + "/" +
                                                   std::to_string(args.size()) + " with ";
  throw value::FlowError{"No matching case for " + function + "arguments " + *rendered};
}

// Translate supported callback dispatch misses, then invoke the ordinary raw
// closure entry. Unsupported body evaluation remains distinct from a miss.
inline std::optional<value::Value> invoke_sheet_callback(const value::Value& fn,
                                                         const std::vector<value::Value>& args) {
  const auto& closure = *fn.closure;
  if (closure.native_name.empty()) {
    if (closure.is_open) {
      std::vector<size_t> arities;
      if (const auto arms = closure.case_arms()) {
        for (const auto& clause : *arms) arities.push_back(clause.pattern.items.size());
      }
      if (std::find(arities.begin(), arities.end(), args.size()) == arities.end())
        fixed_arity_error(closure.name, args.size(), std::move(arities));
    } else if (closure.is_named_definition) {
      if (!fixed_stratum(closure, args.size())) {
        std::vector<size_t> arities{closure.fixed_arity()};
        for (const auto& overload : closure.additional_arities())
          arities.push_back(overload->fixed_arity());
        fixed_arity_error(closure.name, args.size(), std::move(arities));
      }
    } else if (closure.params.size() != args.size()) {
      for (const auto& param : closure.params) {
        if (param.kind != pattern::Kind::Bind) sheet_callback_case_error(closure, args);
      }
      throw value::FlowError{"lambda expected " + std::to_string(closure.params.size()) +
                             " args, got " + std::to_string(args.size())};
    }
  }
  return invoke_closure(closure, args, true);
}

// Invoke the host stratum or one of the bounded ordinary user strata of a
// Sheet group. On an arity miss report the visible call name and all arities.
inline std::optional<value::Value> invoke_sheet_group(const std::string& call_name,
                                                      const value::Closure& group,
                                                      const std::vector<value::Value>& args) {
  const auto native_arity = sheet::arity(group.native_name);
  if (args.size() == native_arity)
    return sheet::dispatch(group.native_name, call_name, args, invoke_sheet_callback);
  std::vector<size_t> arities{native_arity};
  for (const auto& overload : group.additional_arities()) {
    if (overload->fixed_arity() == args.size()) {
      auto result = invoke_closure(*overload, args);
      if (!result) throw value::UnsupportedError{};
      return result;
    }
    arities.push_back(overload->fixed_arity());
  }
  fixed_arity_error(call_name, args.size(), std::move(arities));
}

// Resolve CPP-4 natives after ordinary call admission, preserving the lexical
// call name in arity diagnostics. A bound non-native shadows the fallback.
inline std::optional<value::Value> dispatch_sheet(const std::string& call_name,
                                                  const std::vector<value::Value>& args,
                                                  const value::Value* callee = nullptr) {
  if (!callee && sheet::arity(call_name) != 0)
    return sheet::dispatch(call_name, call_name, args, invoke_sheet_callback);
  if (callee && callee->kind == value::Kind::Closure &&
      sheet::arity(callee->closure->native_name) != 0)
    return invoke_sheet_group(call_name, *callee->closure, args);
  return std::nullopt;
}

// R27 E27-1: routes a named call to the Flow kernel (flow.hpp) when the
// call selects a Flow operation. Returns false to leave the call to ordinary
// closure/native dispatch.
inline bool dispatch_flow(const std::string& name, const std::vector<value::Value>& args,
                          value::Value& out, bool user_closure_bound = false) {
  const flow::Invoke invoke = [](const value::Value& fn, const std::vector<value::Value>& a) {
    if (auto absence = propagated_none(a, &fn)) return absence;
    return invoke_closure(*fn.closure, a);
  };
  return flow::dispatch(name, args, invoke, invoke_raw, out, user_closure_bound);
}

// Invoke the callback categories admitted by the reference validation and
// map2 primitives. Map and String calls use the same canonical Map lookup;
// closure calls retain the existing raw dispatch and error normalization.
inline std::optional<value::Value> invoke_prerequisite_callback(
    const value::Value& fn, const std::vector<value::Value>& args) {
  using value::Kind;
  if (fn.kind == Kind::Closure) return invoke_sheet_callback(fn, args);
  if (args.empty() || args.size() > 2) {
    const std::string category = fn.kind == Kind::Map ? "map callable" : "string projector";
    throw value::FlowError{category + " expected 1 or 2 args, got " + std::to_string(args.size())};
  }
  const auto& target = fn.kind == Kind::Map ? fn : args[0];
  const auto& key = fn.kind == Kind::Map ? args[0] : fn;
  if (target.kind != Kind::Map)
    throw value::FlowError{"string projector expected a map-like target as first argument"};
  auto encoding = equality::map_key_encoding_checked(key);
  if (!encoding) return std::nullopt;
  if (auto item = target.map->get(*encoding)) return *item;
  if (args.size() == 2) return args[1];
  return native_functions::missing_map_key(key);
}

// Validate both Lists before invoking any callback, then retain each raw
// result unchanged in index order. A callback failure stops the loop.
inline value::Value map2(const std::vector<value::Value>& args) {
  using value::Kind;
  if (!validation::is_callable(args[0])) throw value::FlowError{"map2 expected a function"};
  if (args[1].kind != Kind::List || args[2].kind != Kind::List)
    throw value::FlowError{"map2 expected two Lists"};
  const auto& left = *args[1].list_items;
  const auto& right = *args[2].list_items;
  if (left.size() != right.size())
    throw value::FlowError{"map2 expected equal lengths; received " + std::to_string(left.size()) +
                           " and " + std::to_string(right.size())};
  std::vector<value::Value> results;
  results.reserve(left.size());
  for (size_t index = 0; index < left.size(); ++index) {
    auto result = invoke_prerequisite_callback(args[0], {left[index], right[index]});
    if (!result) throw value::UnsupportedError{};
    results.push_back(std::move(*result));
  }
  return value::Value::make_list(std::move(results));
}

// R10 config_get_or and secret_get_or: one validated lookup. Only a missing
// key invokes `default` with no arguments, and a non-Outcome result is wrapped in
// some(...). A non-callable default raises the reference's raw-invoke error.
inline std::optional<value::Value> config_get_or(const std::vector<value::Value>& args) {
  using value::Kind;
  const bool protect = args.size() == 4;
  if (protect) native_functions::check_purpose(args[2], "secret_get");
  auto found = native_functions::config_lookup(
      args[0], args[1], protect ? "secret_get" : "config_get", protect ? &args[2] : nullptr);
  if (!found.outcome_is_none) return found;
  const auto& fallback = args.back();
  if (fallback.kind == Kind::Map || fallback.kind == Kind::String) throw value::UnsupportedError{};
  if (fallback.kind != Kind::Closure)
    throw value::FlowError{"pipeline stage expected a callable value, received " +
                           flow::runtime_type_name(fallback)};
  auto result = invoke_closure(*fallback.closure, {});
  if (!result) return std::nullopt;
  if (result->kind != Kind::Outcome) result = value::Value::make_outcome_some(std::move(*result));
  if (!protect || !result->outcome_value) return result;
  const auto& payload = *result->outcome_value;
  if (value::contains_protected(payload))
    throw value::FlowError{"secret_get_or default success cannot contain a protected value"};
  // Snapshot::Secret currently owns strings only. Never stringify other defaults.
  if (payload.kind != Kind::String) return std::nullopt;
  auto secret = args[0].config_provider->protect_string(payload.text, args[2].text);
  result->outcome_value =
      std::make_shared<value::Value>(value::Value::make_protected(std::move(secret)));
  return result;
}

// Validate the provider, prefix and optional secret purpose, then return an inert
// one-argument callable that captures them. No lookup happens at construction.
inline value::Value config_view(const std::vector<value::Value>& args) {
  const std::string operation = args.size() == 3 ? "secret_view" : "config_view";
  using value::Kind;
  if (args[0].kind != Kind::ConfigProvider)
    throw value::FlowError{operation + " expected a configuration provider, received " +
                           flow::runtime_type_name(args[0])};
  if (args[1].kind != Kind::String || args[1].text.find('\0') != std::string::npos)
    throw value::FlowError{operation + " expected a prefix string without NUL, received " +
                           flow::runtime_type_name(args[1])};
  auto captured = std::make_shared<Environment>();
  captured->define("provider", args[0]);
  captured->define("prefix", args[1]);
  if (args.size() == 3) {
    native_functions::check_purpose(args[2], operation);
    captured->define("purpose", args[2]);
  }
  auto closure = std::make_shared<value::Closure>();
  closure->native_name = "_config_view";
  closure->captured_env = std::move(captured);
  return value::Value::make_closure(std::move(closure));
}

// Invoke a view: validate the logical name, then look up prefix + name once.
inline value::Value invoke_config_view(const value::Closure& view,
                                       const std::vector<value::Value>& args) {
  if (args.size() != 1) throw value::UnsupportedError{};
  auto purpose = view.captured_env->lookup("purpose");
  const std::string operation = purpose ? "secret_view" : "config_view";
  const auto& name = args[0];
  if (!native_functions::valid_config_key(name))
    throw value::FlowError{operation +
                           " expected a non-empty logical name string without NUL, received " +
                           flow::runtime_type_name(name)};
  auto provider = view.captured_env->lookup("provider");
  auto prefix = view.captured_env->lookup("prefix");
  if (!provider || !prefix) throw value::UnsupportedError{};
  return native_functions::config_lookup(
      *provider, value::Value::make_string(prefix->text + name.text),
      purpose ? "secret_get" : "config_get", purpose ? &*purpose : nullptr);
}

// Natives that need evaluator machinery (callbacks or capturing callables),
// tried before the value-level natives. Callbacks may update Genia state or raise
// language errors. An unavailable operation returns nullopt.
inline std::optional<value::Value> call_native(const std::string& name,
                                               const std::vector<value::Value>& args) {
  if (name == "lifecycle_require" && args.size() == 1) return lifecycle::require_result(args[0]);
  if (name == "lifecycle_context" && args.size() == 2) return lifecycle::context(args[0], args[1]);
  const bool child = name == "lifecycle_child" && args.size() == 3;
  const bool repeat = name == "lifecycle_repeat" && args.size() == 3;
  if (repeat || child || (name == "lifecycle_scope" && args.size() == 2)) {
    auto invoke = [](const value::Value& fn, const std::vector<value::Value>& inputs) {
      return capture_callback([&] { return invoke_raw(fn, inputs); });
    };
    if (repeat) return lifecycle::repeat(args[0], args[1], args[2], invoke);
    return lifecycle::execute(args[child ? 1 : 0], args.back(), child ? &args.front() : nullptr,
                              invoke);
  }
  if (name == "refinement_match" && args.size() == 2) {
    using value::Kind;
    if (args[0].kind == Kind::Map || args[0].kind == Kind::String) return std::nullopt;
    if (args[0].kind != Kind::Closure)
      throw value::FlowError{"refinement_match expected predicate function, received " +
                             flow::runtime_type_name(args[0])};
    auto accepted = invoke_closure(*args[0].closure, {args[1]});
    if (!accepted) return std::nullopt;
    if (accepted->kind != Kind::Boolean)
      throw value::FlowError{"refinement_match predicate must return bool, received " +
                             flow::runtime_type_name(*accepted)};
    if (accepted->boolean) return value::Value::make_outcome_some(args[1]);
    return value::Value::make_outcome_none(value::Value::make_string("refinement-mismatch"));
  }
  if ((name == "secret_get_or" && args.size() == 4) ||
      (name == "config_get_or" && args.size() == 3))
    return config_get_or(args);
  if ((name == "secret_view" && args.size() == 3) || (name == "config_view" && args.size() == 2))
    return config_view(args);
  return native_functions::call(name, args);
}

// Calls a first-class native reference (for example `upper` passed to
// `map`) by name.
inline std::optional<value::Value> call_native_reference(const std::string& name,
                                                         const std::vector<value::Value>& args) {
  if (name == "map2" && args.size() == 3) return map2(args);
  if (name == "_validate_required" && args.size() == 2)
    return validation::required(args[0], args[1]);
  if (name == "_validate_record" && args.size() == 2)
    return validation::record(args[0], args[1], invoke_prerequisite_callback);
  if (name == "_validate_field" && args.size() == 4)
    return validation::field(args, invoke_prerequisite_callback);
  if (name == "_validate_each" && args.size() == 2)
    return validation::each(args[0], args[1], invoke_prerequisite_callback);
  if (name == "collect_validated" && args.size() == 1) return validation::collect(args[0]);
  value::Value flow_result;
  if (dispatch_flow(name, args, flow_result)) return flow_result;
  return call_native(name, args);
}

// A Genia closure bound to `name` wins over the Flow kernel's own names,
// except for `map`/`filter`/`take`/`drop`, whose Flow forms the reference
// host selects by the last argument being a Flow regardless of the binding
// (src/genia/callable.py `invoke_callable`).
inline bool flow_dispatch_applies(const std::string& name, bool bound_genia_closure) {
  return !bound_genia_closure || name == "map" || name == "filter" || name == "take" ||
         name == "drop";
}

// Mirrors `_render_pipeline_stage` for the stage shapes the Flow cases can
// reach: a bare name, or a call whose arguments are names, integer/string
// literals, or lambdas. Anything else is left unsupported.
inline std::string render_stage_text(const core_ir::Node& node) {
  switch (node.kind) {
    case core_ir::Kind::Var:
      return node.name;
    case core_ir::Kind::Literal:
      if (node.literal_kind == core_ir::LiteralKind::Integer) return node.integer_digits;
      if (node.literal_kind == core_ir::LiteralKind::String) {
        auto quoted = render::display(value::Value::make_string(node.string_value));
        if (quoted.has_value()) return *quoted;
      }
      throw value::UnsupportedError{};
    case core_ir::Kind::Lambda: {
      std::string params;
      for (const auto& param : node.params) {
        if (param.kind != pattern::Kind::Bind) throw value::UnsupportedError{};
        params += params.empty() ? param.name : ", " + param.name;
      }
      return "(" + params + ") -> ...";
    }
    case core_ir::Kind::Call: {
      std::string rendered = node.name + "(";
      for (size_t i = 0; i < node.items.size(); ++i) {
        rendered += (i == 0 ? "" : ", ") + render_stage_text(node.items[i]);
      }
      return rendered + ")";
    }
    default:
      throw value::UnsupportedError{};
  }
}

// Mirrors `_wrap_pipeline_stage_error`: a runtime error raised while a
// pipeline stage runs is re-raised with the stage number, mode, rendered
// stage and source span, unless it already carries a stage prefix.
inline value::FlowError wrap_pipeline_stage_error(const value::FlowError& error, size_t index,
                                                  const core_ir::Node& stage,
                                                  const value::Value& stage_input) {
  const std::string& message = error.message;
  if (message.rfind("pipeline stage ", 0) == 0 &&
      message.find(" failed in ") != std::string::npos) {
    return error;
  }
  const std::string stage_name =
      (stage.kind == core_ir::Kind::Var || stage.kind == core_ir::Kind::Call) ? stage.name : "";
  const bool input_is_flow = stage_input.kind == value::Kind::Flow;
  std::string mode = "Value mode";
  if (stage_name == "lines" || (stage_name == "collect" && input_is_flow)) {
    mode = "Explicit bridge mode";
  } else if (input_is_flow) {
    mode = "Flow mode";
  }
  // The span's file name is only known for command-source execution.
  if (runtime_io::g_source_name.empty() || stage.line <= 0) throw value::UnsupportedError{};
  std::string rendered = "pipeline stage " + std::to_string(index + 1) + " failed in " + mode +
                         " at " + render_stage_text(stage) + " [" + runtime_io::g_source_name +
                         ":" + std::to_string(stage.line) + "]";
  if (stage_input.kind == value::Kind::Outcome && !stage_input.outcome_is_none &&
      !stage_input.outcome_is_err) {
    // The reference host auto-unwraps a Some for ordinary stages and says so.
    rendered +=
        ": pipeline value was " + flow::runtime_type_name(stage_input) + " (auto-unwrapped)";
  } else {
    rendered += ": stage received " + flow::runtime_type_name(stage_input);
  }
  if (!message.empty()) rendered += "; " + message;
  return value::FlowError{rendered};
}

// Return a static operator spelling for type-error contexts, or an empty
// string when the operator has no supported arithmetic or comparison spelling.
inline const char* arithmetic_symbol(core_ir::Op op) {
  switch (op) {
    case core_ir::Op::Lt:
      return "<";
    case core_ir::Op::Le:
      return "<=";
    case core_ir::Op::Ge:
      return ">=";
    case core_ir::Op::Gt:
      return ">";
    case core_ir::Op::Plus:
      return "+";
    case core_ir::Op::Minus:
      return "-";
    case core_ir::Op::Star:
      return "*";
    case core_ir::Op::Slash:
      return "/";
    case core_ir::Op::Percent:
      return "%";
    default:
      return "";
  }
}

// Reference truthiness for the implemented runtime kinds. Decimal/Rational and
// GeniaMap/GeniaBytes are reference-host objects without __bool__/__len__, so
// zero Decimal, empty map and empty Bytes are true; Integer/Float64/list/string
// use value truth.
// This never renders, unwraps or evaluates a value and performs no IO.
inline bool reference_truthy(const value::Value& condition) {
  switch (condition.kind) {
    case value::Kind::Integer:
      return !condition.integer.is_zero();
    case value::Kind::Float64:
      return condition.float64 != 0.0;
    case value::Kind::Boolean:
      return condition.boolean;
    case value::Kind::String:
      return !condition.text.empty();
    case value::Kind::List:
      return !condition.list_items->empty();
    case value::Kind::Nil:
      return false;
    case value::Kind::Outcome:
      return !condition.outcome_is_none;
    default:
      return true;
  }
}

// Return the shared record of one fixed-arity stratum of a named group.
inline std::shared_ptr<const value::Closure> stratum_handle(
    const std::shared_ptr<value::Closure>& group, size_t arity) {
  if (group->fixed_arity() == arity) return group;
  std::lock_guard lock(group->group_mutex);
  for (const auto& overload : group->overloads) {
    if (overload->fixed_arity() == arity) return overload;
  }
  return nullptr;
}

// Apply the reference definition checks to a unit declaration the C++ unit
// serves natively, then record it as declared in the root. The reference adds
// a missing arity to a same-named user group; that group is left unchanged here,
// so a call needing the unit arity stays unsupported. A variadic declaration
// never conflicts with a fixed arity.
inline void declare_native(const cpp5_prelude::Declaration& declaration, const EnvPtr& root) {
  const std::string name(declaration.name);
  const std::string label = name + "/" + std::to_string(declaration.arity);
  const auto existing = root->lookup(name);
  if (existing && existing->kind != value::Kind::Closure)
    throw StatefulRuntimeError{"Cannot define function " + label +
                               ": name already bound to non-function value"};
  if (root->unit_declared(name, declaration.arity))
    throw StatefulRuntimeError{"Duplicate function definition: " + label};
  if (existing) {
    const auto& group = *existing->closure;
    if (group.is_open || !group.is_named_definition || group.name != name)
      throw value::UnsupportedError{};
    if (!declaration.variadic && fixed_stratum(group, declaration.arity))
      throw StatefulRuntimeError{"Duplicate function definition: " + label};
  }
  root->record_unit_declaration(name, declaration.arity, false, declaration.variadic,
                                existing ? existing->closure : nullptr);
}

// Load a unit in the root by walking every reference declaration in order.
// Sourced declarations run through the regular evaluator; the others get the
// reference conflict checks. Each declaration is recorded as it is made and the
// unit is marked loaded only at the end, so a failed load keeps the earlier
// declarations and a later trigger reloads from the first one, as in the
// reference. A name the unit already declared is bound in the reference, so
// resolving it while unbound here does not load again. The state lock covers
// the whole attempt. Unit installation admits only declarations and bound
// self-assignment, so loading cannot invoke user code or recursively autoload.
inline void autoload_prelude(const std::string& name, const EnvPtr& env, bool unbound = false) {
  const auto* unit = global_env::autoload_unit(name);
  if (!unit) return;
  const auto root = env->root_scope();
  auto state_lock = root->lock_state();
  if (root->prelude_loaded(unit->source)) return;
  if (unbound && root->unit_declared(name)) return;
  const auto program = parser::parse_program(unit->source);
  if (!program) throw value::UnsupportedError{};
  const auto ir = lowering::lower_program(*program);
  if (!ir) throw value::UnsupportedError{};
  auto next = ir->begin();
  // Evaluate statements up to and including the next function declaration.
  auto evaluate_through_declaration = [&]() -> const core_ir::Node* {
    for (; next != ir->end(); ++next) {
      const auto& stmt = *next;
      if (stmt.kind == core_ir::Kind::Assign && stmt.left &&
          stmt.left->kind == core_ir::Kind::Var && stmt.name == stmt.left->name &&
          root->lookup(stmt.name)) {
        // Math's `pi = pi` retains the existing value, including an earlier assignment.
        continue;
      }
      if (stmt.kind != core_ir::Kind::FuncDef) throw value::UnsupportedError{};
      const auto existing = root->lookup(stmt.name);
      if (existing && existing->kind != value::Kind::Closure)
        throw StatefulRuntimeError{"Cannot define function " + stmt.name + "/" +
                                   std::to_string(stmt.header_param_names.size()) +
                                   ": name already bound to non-function value"};
      if (existing && !existing->closure->is_open &&
          (!existing->closure->is_named_definition || existing->closure->name != stmt.name))
        throw value::UnsupportedError{};
      if (!eval_node(stmt, root)) throw value::UnsupportedError{};
      return &*next++;
    }
    return nullptr;
  };
  for (const auto& declaration : unit->declarations) {
    if (!declaration.sourced) {
      declare_native(declaration, root);
      continue;
    }
    const auto* stmt = evaluate_through_declaration();
    if (!stmt || stmt->name != declaration.name ||
        stmt->header_param_names.size() != declaration.arity)
      throw value::UnsupportedError{};
    const auto group = root->lookup(stmt->name);
    if (!group || group->kind != value::Kind::Closure) throw value::UnsupportedError{};
    root->record_unit_declaration(stmt->name, declaration.arity, true, false,
                                  stratum_handle(group->closure, declaration.arity));
  }
  if (evaluate_through_declaration()) throw value::UnsupportedError{};
  root->mark_prelude_loaded(unit->source);
}

// Search the lexical chain before trying the bounded runtime prelude. A named
// call with no compatible arity can retry after ordinary absence admission.
inline std::optional<value::Value> resolve_prelude_name(const std::string& name,
                                                        const EnvPtr& env) {
  if (auto existing = env->lookup(name)) return existing;
  if (!global_env::autoload_unit(name)) return std::nullopt;
  auto state_lock = env->lock_state();
  if (auto existing = env->lookup(name)) return existing;
  autoload_prelude(name, env, true);
  return env->lookup(name);
}

// Retry only a named ordinary group whose requested arity is absent in the
// reference. An omitted native arity cannot invoke the user's other arities.
// The bounded range/1 forwarding case still reaches the reference's retry
// for missing range/3 if subtracting one produces a number.
inline void retry_prelude_arity(const std::string& name, const EnvPtr& env,
                                const std::optional<value::Value>& callee,
                                const std::vector<value::Value>& args) {
  const auto arity = args.size();
  if (!callee || callee->kind != value::Kind::Closure || !callee->closure->is_named_definition ||
      callee->closure->is_open || fixed_stratum(*callee->closure, arity) ||
      !global_env::autoload_unit(name))
    return;
  const auto& group = *callee->closure;
  const auto root = env->root_scope();
  std::optional<value::Value> current;
  auto state_lock = root->lock_state();
  current = env->lookup(name);
  if (!current || current->kind != value::Kind::Closure || current->closure != callee->closure ||
      fixed_stratum(group, arity))
    return;
  if (root->native_arity_omitted(name, arity, callee->closure)) {
    // list.genia defines range(stop) = range(0, stop - 1, 1). A present
    // range/3 stays outside the omitted body's execution boundary here.
    if (name != "range" || arity != 1 ||
        !(equality::is_exact_family_kind(args[0].kind) || args[0].kind == value::Kind::Boolean) ||
        fixed_stratum(group, 3) || root->native_arity_omitted(name, 3, callee->closure))
      throw value::UnsupportedError{};
  }
  autoload_prelude(name, env);
}

// The reference declares `map_keys(m) = map(map_item_key, map_items(m))` and
// `map_values` likewise, so a call resolves `map` in the root, loading the
// List unit, after `map_items` checks the argument. The native projection
// answers only while that `map/2` is the unit's own declaration. A user
// function receives the reference call; any other binding is unsupported.
inline bool is_map_projection(const std::string& name, size_t arity) {
  return arity == 1 && (name == "map_keys" || name == "map_values");
}

// Evaluate a projection's reference body for one argument against root.
// Argument errors propagate before `map` is resolved, as in the reference.
inline std::optional<value::Value> call_map_projection(const std::string& name,
                                                       const std::vector<value::Value>& args,
                                                       const EnvPtr& root) {
  auto items = native_functions::call("map_items", args);
  if (!items) return std::nullopt;
  const std::vector projection_args{
      value::Value::make_native_ref(name == "map_keys" ? "map_item_key" : "map_item_value"),
      std::move(*items)};
  auto callee = resolve_prelude_name("map", root);
  retry_prelude_arity("map", root, callee, projection_args);
  callee = root->lookup("map");
  if (!callee || callee->kind != value::Kind::Closure || !callee->closure->native_name.empty())
    throw value::UnsupportedError{};
  const auto& group = *callee->closure;
  const auto stratum =
      group.is_named_definition && !group.is_open ? stratum_handle(callee->closure, 2) : nullptr;
  if (stratum && root->is_unit_stratum("map", 2, stratum))
    return native_functions::call(name, args);
  return invoke_closure(group, projection_args);
}

// Evaluates one supported node in env. Declaration validation precedes mutation;
// errors propagate to the engine and unsupported evaluation returns nullopt.
// The declaration above documents the IO and environment ownership contract.
inline std::optional<value::Value> eval_node(const core_ir::Node& node, const EnvPtr& env,
                                             bool named_tail) {
  switch (node.kind) {
    case core_ir::Kind::Literal:
      switch (node.literal_kind) {
        case core_ir::LiteralKind::Integer: {
          auto integer = bignum::Integer::from_unsigned_decimal(node.integer_digits);
          if (!integer.has_value()) {
            return std::nullopt;
          }
          return value::Value::make_integer(*integer);
        }
        case core_ir::LiteralKind::Decimal: {
          auto coefficient =
              bignum::Integer::from_unsigned_decimal(node.decimal_coefficient_digits);
          if (!coefficient.has_value()) {
            return std::nullopt;
          }
          return value::Value::make_decimal(*coefficient, node.decimal_exponent);
        }
        case core_ir::LiteralKind::String:
          return value::Value::make_string(node.string_value);
        case core_ir::LiteralKind::Bool:
          return value::Value::make_boolean(node.bool_value);
      }
      return std::nullopt;
    case core_ir::Kind::Unary: {
      auto operand = eval_node(*node.left, env);
      if (!operand) return std::nullopt;
      if (node.op == core_ir::Op::Bang) {
        // Propagate absence and restrict negation to known truthiness rules.
        using value::Kind;
        if (operand->kind == Kind::Outcome && operand->outcome_is_none) return operand;
        if (operand->kind != Kind::Boolean && operand->kind != Kind::Integer &&
            operand->kind != Kind::String && operand->kind != Kind::List &&
            operand->kind != Kind::Float64)
          return std::nullopt;
        return value::Value::make_boolean(!reference_truthy(*operand));
      }
      if (node.op != core_ir::Op::Minus) return std::nullopt;
      if (operand->kind == value::Kind::Protected) {
        auto context = value::Value::make_map(std::make_shared<value::OrderedMap>());
        native_functions::put_string_field(context, "source",
                                           value::Value::make_string("unary-minus"));
        native_functions::put_string_field(context, "received",
                                           value::Value::make_string("protected"));
        return value::Value::make_outcome_none(value::Value::make_string("type-error"), context);
      }
      if (operand->kind == value::Kind::Integer) {
        return value::Value::make_integer(operand->integer.negate());
      }
      if (operand->kind == value::Kind::Decimal) {
        return value::Value::make_decimal(operand->decimal_coefficient.negate(),
                                          operand->decimal_exponent);
      }
      if (operand->kind == value::Kind::Rational) {
        // Denominator is already positive and unaffected by negation;
        // only the sign-carrying numerator flips (R22 section 3).
        return value::Value::make_rational(operand->rational_numerator.negate(),
                                           operand->rational_denominator);
      }
      if (operand->kind == value::Kind::Float64) {
        return float64::negate(*operand);
      }
      return std::nullopt;
    }
    case core_ir::Kind::Var: {
      auto found = resolve_prelude_name(node.name, env);
      if (found.has_value()) {
        return found;
      }
      if (native_functions::is_first_class(node.name) || sheet::arity(node.name) != 0) {
        auto reference = value::Value::make_native_ref(node.name);
        if (is_map_projection(node.name, 1)) reference.closure->native_root = env->root_scope();
        return reference;
      }
      if (genia2026_known_globals::is_known(node.name)) {
        // A real genia-2026 global this slice has not implemented (e.g.
        // `collect`, `sheet`) -- genuinely bound in the real reference
        // host, so claiming it as "undefined" would be flatly wrong, not
        // merely unimplemented. See genia2026_known_globals.hpp's header
        // comment for why this list exists.
        return std::nullopt;
      }
      throw UndefinedNameError{node.name};
    }
    case core_ir::Kind::ExprStmt:
      return eval_node(*node.left, env, named_tail);
    case core_ir::Kind::Nil:
      // Portable lowering of the bare `nil` literal is the absence `none("nil")`.
      return value::Value::make_outcome_none(value::Value::make_string("nil"));
    case core_ir::Kind::Quote:
    case core_ir::Kind::QuasiQuote:
      if (!node.left) return std::nullopt;
      if (node.left->kind == core_ir::Kind::Var) {
        return value::Value::make_symbol(node.left->name);
      }
      if (node.left->kind == core_ir::Kind::Literal) return eval_node(*node.left, env);
      return std::nullopt;
    case core_ir::Kind::Assign: {
      auto assigned_value = eval_node(*node.left, env);
      if (!assigned_value.has_value()) {
        return std::nullopt;
      }
      env->assign(node.name, *assigned_value);
      return assigned_value;
    }
    case core_ir::Kind::List: {
      std::vector<value::Value> items;
      items.reserve(node.items.size());
      for (const auto& item_node : node.items) {
        if (item_node.kind == core_ir::Kind::Spread) {
          auto inner = eval_node(*item_node.left, env);
          if (!inner.has_value() || inner->kind != value::Kind::List) {
            return std::nullopt;
          }
          for (const auto& spread_item : *inner->list_items) {
            items.push_back(spread_item);
          }
          continue;
        }
        auto item_value = eval_node(item_node, env);
        if (!item_value.has_value()) {
          return std::nullopt;
        }
        items.push_back(std::move(*item_value));
      }
      return value::Value::make_list(std::move(items));
    }
    case core_ir::Kind::Block: {
      std::optional<value::Value> result;
      for (const auto& expression : node.items) {
        result = eval_node(expression, env, named_tail && &expression == &node.items.back());
        if (!result.has_value()) return std::nullopt;
      }
      return result;
    }
    case core_ir::Kind::Map: {
      auto new_map = std::make_shared<value::OrderedMap>();
      for (const auto& [key, value_node] : node.map_entries) {
        auto entry_value = eval_node(value_node, env);
        if (!entry_value.has_value()) {
          return std::nullopt;
        }
        auto key_value = value::Value::make_string(key);
        const std::string encoding = equality::map_key_encoding(key_value);
        new_map->put(encoding, key_value, *entry_value);
      }
      return value::Value::make_map(new_map);
    }
    case core_ir::Kind::Call: {
      std::vector<value::Value> args;
      args.reserve(node.items.size());
      for (const auto& arg_node : node.items) {
        auto arg_value = eval_node(arg_node, env);
        if (!arg_value.has_value()) {
          return std::nullopt;
        }
        args.push_back(std::move(*arg_value));
      }
      auto callee = node.left ? eval_node(*node.left, env) : resolve_prelude_name(node.name, env);
      if (node.left) {
        if (!callee || callee->kind != value::Kind::Closure) return std::nullopt;
        if (auto absence = propagated_none(args, &*callee)) return absence;
        return invoke_sheet_callback(*callee, args);
      }
      if (node.name == "some") {
        // The reference lowers a one-argument `some(x)` to the Option constructor, which
        // no binding can shadow. Any other argument count is an ordinary call, so a
        // user binding of `some` there is not evaluated by this host.
        if (args.size() == 1) return value::Value::make_outcome_some(args[0]);
        if (callee.has_value()) throw value::UnsupportedError{};
      }
      if (auto absence = propagated_none(args, callee ? &*callee : nullptr, node.name))
        return absence;
      retry_prelude_arity(node.name, env, callee, args);
      if (callee && callee->kind == value::Kind::Map && args.size() == 1 &&
          args[0].kind == value::Kind::String)
        return invoke_prerequisite_callback(*callee, args);
      // Lexical bindings take priority over name-specific native fast paths.
      if (callee && host_bindings::lookup(node.name)) {
        if (callee->kind != value::Kind::Closure) return std::nullopt;
        if (callee->closure->native_name != node.name)
          return invoke_closure(*callee->closure, args);
      }
      if (node.name == "apply_raw" && args.size() == 2) {
        // `apply_raw(proc, args)` invokes `proc` with `args` directly
        // (genia-2026's src/genia/builtins.py `apply_raw_fn`); it is
        // handled here, not in native_functions.hpp, because invoking a
        // Closure value needs `invoke_closure`, which is this file's
        // evaluator machinery, not an independent value-level
        // computation.
        if (args[0].kind != value::Kind::Closure || args[1].kind != value::Kind::List) {
          return std::nullopt;
        }
        return invoke_closure(*args[0].closure, *args[1].list_items);
      }
      if (node.name == "empty_env" && args.empty()) {
        return value::Value::make_opaque();
      }
      if (node.name == "eval" && args.size() == 2 && args[1].kind == value::Kind::Opaque &&
          !args[1].is_scope_handle() && equality::is_exact_family_kind(args[0].kind)) {
        return args[0];
      }
      if (node.name == "eval" && args.size() == 2 && args[1].kind == value::Kind::Opaque &&
          !args[1].is_scope_handle() && args[0].kind == value::Kind::Symbol) {
        // empty_env exposes reference-host globals. Until the
        // metacircular environment is implemented, report only truly
        // unbound identifiers through the existing undefined-name path.
        const auto& name = args[0].text;
        if (genia2026_known_globals::is_known(name) || native_functions::is_first_class(name)) {
          return std::nullopt;
        }
        throw UndefinedNameError{name};
      }
      if (node.name == "ref_update" && args.size() == 2 && args[0].kind == value::Kind::Ref &&
          args[1].kind == value::Kind::Closure) {
        std::optional<value::Value> replacement;
        auto result = args[0].ref->update([&](const value::Value& current) {
          replacement = invoke_closure(*args[1].closure, {current});
          return replacement.value_or(current);
        });
        if (!replacement.has_value()) return std::nullopt;
        return result;
      }
      if (node.name == "cell_send" && args.size() == 2 && args[0].kind == value::Kind::Cell &&
          args[1].kind == value::Kind::Closure) {
        auto target = args[0].cell;
        auto closure = args[1].closure;
        auto accept = [target, closure] {
          // Admission can fail at dispatch, even for a send staged while ready.
          const bool accepted = target->send(
              [closure](const value::Value& current) {
                return invoke_closure(*closure, {current});
              },
              true);
          if (!accepted) throw value::UnsupportedError{};
        };
        if (!value::stage_cell_send(accept)) accept();
        return value::Value::make_outcome_none(value::Value::make_string("nil"));
      }
      if (node.name == "spawn" && args.size() == 1 && args[0].kind == value::Kind::Closure) {
        auto closure = args[0].closure;
        return value::Value::make_process(
            value::Process::create([closure](const value::Value& message) {
              return invoke_closure(*closure, {message});
            }));
      }
      if (node.name == "send" && args.size() == 2 && args[0].kind == value::Kind::Process) {
        auto process = args[0].process;
        auto message = args[1];
        auto accept = [process, message] {
          if (!process->send(message)) {
            if (auto text = process->error())
              throw StatefulRuntimeError{"Process has failed: " + *text};
            throw value::UnsupportedError{};
          }
        };
        if (!value::stage_cell_send(accept)) accept();
        return value::Value::make_outcome_none(value::Value::make_string("nil"));
      }
      if (node.name == "representation_match" && args.size() == 2 &&
          args[0].kind == value::Kind::String && args[0].text == "secret") {
        throw StatefulRuntimeError{
            "representation_match cannot use reserved protected facet \"secret\""};
      }
      if (node.name == "represent" && args.size() == 2 && args[0].kind == value::Kind::String) {
        // genia-2026's real `represent(facet, value)` raises these two
        // programmer-misuse `TypeError`/`ValueError` diagnostics before
        // constructing anything (src/genia/builtins.py's `represent_fn`).
        if (args[0].text.empty()) {
          throw StatefulRuntimeError{"represent expected a non-empty facet string"};
        }
        if (args[0].text == "secret") {
          throw StatefulRuntimeError{"represent cannot use reserved protected facet \"secret\""};
        }
      }
      if (node.name == "json_decode" && args.size() == 1 && args[0].kind != value::Kind::String &&
          args[0].kind != value::Kind::Bytes) {
        // R26-2 contract, `error-json-decode-input-type.yaml`:
        // genia-2026's real `json_decode_fn` raises this exact
        // programmer-misuse `TypeError` (never a recoverable Outcome)
        // for a non-string/Bytes argument, naming the received value with the
        // reference `_runtime_type_name` (flow.hpp's `runtime_type_name`, the one
        // type-name function shared with the Flow and Seq diagnostics).
        throw StatefulRuntimeError{"json_decode expected string or bytes, received " +
                                   flow::runtime_type_name(args[0])};
      }
      if (auto result = dispatch_sheet(node.name, args, callee ? &*callee : nullptr)) return result;
      const bool bound_closure = callee.has_value() && callee->kind == value::Kind::Closure &&
                                 callee->closure->native_name.empty();
      value::Value flow_result;
      if (flow_dispatch_applies(node.name, bound_closure) &&
          dispatch_flow(node.name, args, flow_result, bound_closure)) {
        return flow_result;
      }
      if (callee.has_value() && callee->kind == value::Kind::Closure) {
        return invoke_closure(*callee->closure, args);
      }
      if (!callee && is_map_projection(node.name, args.size()))
        return call_map_projection(node.name, args, env->root_scope());
      return call_native(node.name, args);
    }
    case core_ir::Kind::Lambda: {
      if (!pattern_match::all_executable(node.params)) return std::nullopt;
      auto closure = std::make_shared<value::Closure>();
      closure->params = node.params;
      closure->body = node.left;
      closure->captured_env = env;
      return value::Value::make_closure(closure);
    }
    // Named ordinary groups retain header bindings and fixed-arity overloads.
    // Local explicit-open groups instead flatten arms and validate R20 keys.
    // Both retain captured environments; validation precedes group mutation.
    case core_ir::Kind::ClosedFuncDef:
      if (env->is_entry_scope() &&
          std::ranges::binary_search(cpp5_prelude::runtime_owned, std::string_view(node.name))) {
        throw StatefulRuntimeError{"Cannot declare immutable binding " + node.name +
                                   ": name is reserved by the runtime"};
      }
      return std::nullopt;
    case core_ir::Kind::ImmutableBind:
      // genia-cpp#50: Model B carriers are parsed and lowered only. This host
      // declares none of immutable_bindings, default_open_functions or
      // closed_functions, so it never executes them (and never as `=`).
      return std::nullopt;
    case core_ir::Kind::PatternFuncDef:
    case core_ir::Kind::OpenFuncDef:
    case core_ir::Kind::FuncDef: {
      std::optional<host_bindings::Binding> host;
      if (env->is_entry_scope()) {
        // These two native arities postdate the CI pin. Do not run user
        // replacements where revisions disagree. Other fixed arities agree.
        const size_t future = node.name == "datastore_capabilities" ? 1
                              : node.name == "datastore_peer"       ? 4
                                                                    : 0;
        if (future && (node.kind != core_ir::Kind::FuncDef || node.is_template ||
                       node.header_param_names.size() == future))
          return std::nullopt;
        host = host_bindings::lookup(node.name);
      }
      if (host && !node.is_template && node.kind != core_ir::Kind::FuncDef) return std::nullopt;
      if (node.is_template) {
        if (node.params.size() != 1 || !node.left || env->lookup(node.name) ||
            !node.annotations.empty())
          return std::nullopt;
        auto matcher = std::make_shared<value::Closure>();
        matcher->name = node.name;
        matcher->is_template = true;
        matcher->params = node.params;
        matcher->body = node.left;
        matcher->captured_env = env;
        auto result = value::Value::make_closure(matcher);
        env->define(node.name, result);
        return result;
      }
      const bool pattern_header = node.kind == core_ir::Kind::PatternFuncDef;
      if (pattern_header &&
          (node.header.kind != pattern::Kind::Tuple || node.guard ||
           (!node.header.items.empty() && node.header.items.back().kind == pattern::Kind::Rest) ||
           !pattern_match::handles_none(node.header) || !pattern_match::is_executable(node.header)))
        return std::nullopt;
      // Legacy varargs and prefix annotations lower portably but are not
      // executed by this bounded runtime.
      if (node.rest_param.has_value() || !node.annotations.empty()) return std::nullopt;
      if (!pattern_match::all_executable(node.params)) return std::nullopt;
      for (const auto& arm : node.case_patterns) {
        if (pattern_match::is_executable(arm, node.kind == core_ir::Kind::FuncDef)) continue;
        if (node.kind != core_ir::Kind::FuncDef || arm.kind != pattern::Kind::Named ||
            arm.items.size() != 1 || !pattern_match::is_executable(arm.items.front()))
          return std::nullopt;
      }
      auto closure = std::make_shared<value::Closure>();
      closure->name = node.name;
      closure->captured_env = env;
      closure->is_named_definition = true;
      closure->is_open = node.kind == core_ir::Kind::OpenFuncDef;
      closure->header_names = node.header_param_names;
      closure->docstring = node.docstring;
      if (pattern_header) {
        closure->header_pattern = node.header;
        closure->declaration_line = node.header.source_line;
      }
      if (node.is_case_body) {
        std::vector<value::CaseClause> arms;
        arms.reserve(node.case_patterns.size());
        for (size_t i = 0; i < node.case_patterns.size(); ++i) {
          value::CaseClause clause;
          clause.pattern = node.case_patterns[i];
          clause.guard = node.case_guards.empty() ? nullptr : node.case_guards[i];
          clause.result = std::make_shared<core_ir::Node>(node.case_results[i]);
          arms.push_back(std::move(clause));
        }
        closure->set_case_arms(std::move(arms));
      } else {
        closure->params = node.params;
        closure->body = node.left;
      }
      // Validate and publish together. Existing keeps a displaced runtime value
      // alive until after both locks release. No clause runs in this section.
      std::optional<value::Value> existing;
      auto state_lock = env->lock_state();
      existing = env->lookup(node.name);
      if (host) {
        // Assignment can replace even a plain host value with a group.
        // Its declaration rights depend on the owner of that other binding.
        if (existing && existing->kind == value::Kind::Closure &&
            (existing->closure->is_named_definition || existing->closure->native_name != node.name))
          return std::nullopt;
        if (!host->group())
          throw StatefulRuntimeError{"Cannot define function " + node.name + "/" +
                                     std::to_string(closure->fixed_arity()) +
                                     ": name already bound to non-function value"};
        // Most runtime calls dispatch directly until a declaration requires
        // a shared group. Do not restore a native displaced by assignment.
        if (!existing) {
          existing = value::Value::make_native_ref(node.name);
          env->define(node.name, *existing);
        }
        if (existing->kind != value::Kind::Closure) return std::nullopt;
      }
      std::unique_lock<std::recursive_mutex> group_lock;
      if (existing && existing->kind == value::Kind::Closure)
        group_lock = std::unique_lock(existing->closure->group_mutex);
      // A root declaration repeats one a unit made natively, as in the reference.
      if (env->is_entry_scope() && !closure->is_open &&
          (!existing ||
           (existing->kind == value::Kind::Closure && existing->closure->is_named_definition &&
            existing->closure->name == node.name)) &&
          env->unit_declared_natively(node.name, closure->fixed_arity()))
        throw StatefulRuntimeError{"Duplicate function definition: " + node.name + "/" +
                                   std::to_string(closure->fixed_arity())};
      if (existing && existing->kind == value::Kind::Closure &&
          host_bindings::lookup(existing->closure->native_name)) {
        // Keep shadowed clauses for duplicate detection. Extending a native
        // group through an alias is outside the supported declaration subset.
        if (!host) return std::nullopt;
        auto& group = *existing->closure;
        if (node.docstring && group.docstring && node.docstring != group.docstring)
          return std::nullopt;
        const auto arity = closure->fixed_arity();
        for (const auto& overload : group.overloads) {
          if (overload->fixed_arity() == arity)
            throw StatefulRuntimeError{"Duplicate function definition: " + node.name + "/" +
                                       std::to_string(arity)};
        }
        group.overloads.push_back(closure);
        if (node.docstring) group.docstring = node.docstring;
        return existing;
      }
      if (pattern_header && (existing ? existing->kind != value::Kind::Closure ||
                                            !existing->closure->is_named_definition ||
                                            existing->closure->name != node.name ||
                                            existing->closure->captured_env != env
                                      : genia2026_known_globals::is_known(node.name)))
        return std::nullopt;
      if (existing.has_value() && existing->kind == value::Kind::Closure &&
          existing->closure->is_open && !closure->is_open) {
        throw StatefulRuntimeError{
            "Cannot define function " + node.name + "/" +
            std::to_string(node.header_param_names.size()) +
            ": name is bound to an open function interface or linked view, which an ordinary "
            "definition cannot replace"};
      }
      if (closure->is_open) {
        std::vector<value::CaseClause> candidates;
        const bool extends_open = existing && existing->kind == value::Kind::Closure &&
                                  existing->closure->is_open &&
                                  existing->closure->name == node.name;
        if (extends_open) {
          if (const auto prior = existing->closure->case_arms()) candidates = *prior;
        }
        const auto supplied = closure->case_arms();
        const auto arms = supplied ? std::span<const value::CaseClause>(*supplied)
                                   : std::span<const value::CaseClause>{};
        for (const auto& clause : arms) {
          const auto key = dispatch_key::clause_key(clause.pattern, clause.guard);
          for (const auto& previous : candidates) {
            if (dispatch_key::clause_key(previous.pattern, previous.guard) == key) {
              const size_t arity =
                  clause.pattern.kind == pattern::Kind::Tuple ? clause.pattern.items.size() : 1;
              // The direct engine API may have no diagnostic filename. Do
              // not invent provenance there; adapter eval/CLI always supply it.
              if (runtime_io::g_source_name.empty()) throw value::UnsupportedError{};
              const std::string& source = runtime_io::g_source_name;
              throw StatefulRuntimeError{"open-function-duplicate-clause: " + node.name +
                                         " in unit 'base' has two clauses with an identical "
                                         "dispatch key shape=('fixed', " +
                                         std::to_string(arity) + ") (first at " + source + ":" +
                                         std::to_string(previous.pattern.source_line) +
                                         ", duplicate at " + source + ":" +
                                         std::to_string(clause.pattern.source_line) + ")"};
            }
          }
          candidates.push_back(clause);
        }
        if (extends_open) {
          existing->closure->set_case_arms(std::move(candidates));
          return existing;
        }
      } else if (existing.has_value() && existing->kind == value::Kind::Closure &&
                 existing->closure->is_named_definition && existing->closure->name == node.name) {
        auto& group = *existing->closure;
        if (group.docstring.has_value() && node.docstring.has_value() &&
            *group.docstring != *node.docstring) {
          throw StatefulRuntimeError{"Conflicting docstrings for function " + node.name +
                                     ": got '" + *node.docstring + "', expected '" +
                                     *group.docstring + "'"};
        }
        const size_t arity = closure->fixed_arity();
        auto* selected = fixed_stratum(group, arity);
        if (selected) {
          std::lock_guard record_lock(selected->group_mutex);
          if ((pattern_header || selected->header_pattern ||
               !selected->same_arity_clauses.empty()) &&
              group.captured_env != env)
            return std::nullopt;
          auto validate = [&](const value::Closure& previous) {
            if (!previous.header_pattern && !pattern_header) {
              throw StatefulRuntimeError{"Duplicate function definition: " + node.name + "/" +
                                         std::to_string(arity)};
            }
            check_pattern_duplicate(previous, *closure);
          };
          validate(*selected);
          for (const auto& previous : selected->same_arity_clauses) validate(*previous);
          selected->same_arity_clauses.push_back(closure);
        } else {
          group.overloads.push_back(closure);
        }
        if (node.docstring.has_value()) group.docstring = node.docstring;
        return existing;
      }
      auto closure_value = value::Value::make_closure(closure);
      // Bind before returning (not after): a recursive body looks up
      // its own name through `captured_env`, which is this same
      // environment object, so the binding must already be there by
      // the time any call actually runs (matching genia-2026's
      // `env.define_function` -- see src/genia/evaluator.py's IrFuncDef
      // handling).
      env->define(node.name, closure_value);
      return closure_value;
    }
    case core_ir::Kind::Pipeline: {
      auto stage_value = eval_node(*node.left, env);
      if (!stage_value.has_value()) {
        return std::nullopt;
      }
      size_t stage_index = 0;
      for (const auto& stage : node.items) {
        // Pipeline-wide absence and failure both skip every remaining stage.
        if (stage_value->kind == value::Kind::Outcome &&
            (stage_value->outcome_is_none || stage_value->outcome_is_err))
          return stage_value;
        std::optional<value::Value> next;
        try {
          next = eval_pipeline_stage(stage, *stage_value, env);
        } catch (...) {
          auto error = language_error(std::current_exception());
          auto wrapped = error.preserve_pipeline
                             ? error
                             : wrap_pipeline_stage_error(error, stage_index, stage, *stage_value);
          // Only lifecycle capture refuses the uncertain message. Ordinary CLI
          // and outer pipeline diagnostics keep their existing spelling.
          wrapped.uncertain_tail =
              error.uncertain_tail || (named_tail && stage_index + 1 == node.items.size());
          throw wrapped;
        }
        if (!next.has_value()) {
          return std::nullopt;
        }
        stage_value = next;
        ++stage_index;
      }
      return stage_value;
    }
    case core_ir::Kind::Spread:
      // Only ever produced inside a list literal, and handled directly
      // by the Kind::List case above -- unreachable as a standalone
      // node (this slice's parser never emits one outside a list).
      return std::nullopt;
    case core_ir::Kind::Binary: {
      auto lhs = eval_node(*node.left, env);
      if (!lhs.has_value()) {
        return std::nullopt;
      }
      if (node.op == core_ir::Op::Slash && node.named_access) {
        // genia-2026's `x.y` named-access sugar (evaluator.py's
        // `eval_binary` SLASH/named_access case): the right side is
        // never evaluated as a binding reference -- its raw `name` is
        // used as a direct (non-Option) Map key lookup. Module export
        // access has no equivalent in this slice (no module system).
        if (lhs->kind != value::Kind::Map || node.right->kind != core_ir::Kind::Var) {
          return std::nullopt;
        }
        auto key_value = value::Value::make_string(node.right->name);
        auto key_encoding = equality::map_key_encoding_checked(key_value);
        if (!key_encoding.has_value()) return std::nullopt;
        const value::Value* found = lhs->map->get(*key_encoding);
        if (found == nullptr) return std::nullopt;
        return *found;
      }
      const bool conjunction = node.op == core_ir::Op::And;
      if (conjunction && lhs->kind == value::Kind::Outcome && lhs->outcome_is_none) return lhs;
      auto rhs = eval_node(*node.right, env);
      if (!rhs.has_value()) {
        return std::nullopt;
      }
      if (conjunction) {
        // The reference evaluates both operands unless the left is absent.
        // Right absence propagates even with a false left operand.
        if (rhs->kind == value::Kind::Outcome && rhs->outcome_is_none) return rhs;
        return reference_truthy(*lhs) ? rhs : lhs;
      }
      if (node.op == core_ir::Op::EqEq) {
        return value::Value::make_boolean(equality::structural_equal(*lhs, *rhs));
      }
      if (node.op == core_ir::Op::NotEq) {
        // R18: equality is ONE relation (==, !=); != is exactly the
        // logical negation of == (verified directly against the
        // reference host, not guessed).
        return value::Value::make_boolean(!equality::structural_equal(*lhs, *rhs));
      }
      if (lhs->kind == value::Kind::Protected || rhs->kind == value::Kind::Protected) {
        if (!*arithmetic_symbol(node.op) || lhs->kind == value::Kind::Outcome ||
            rhs->kind == value::Kind::Outcome)
          return std::nullopt;
        auto context = value::Value::make_map(std::make_shared<value::OrderedMap>());
        native_functions::put_string_field(context, "source",
                                           value::Value::make_string(arithmetic_symbol(node.op)));
        native_functions::put_string_field(
            context, "left", value::Value::make_string(flow::runtime_type_name(*lhs)));
        native_functions::put_string_field(
            context, "right", value::Value::make_string(flow::runtime_type_name(*rhs)));
        return value::Value::make_outcome_none(value::Value::make_string("type-error"), context);
      }
      if (node.op == core_ir::Op::Plus && lhs->kind == value::Kind::String &&
          rhs->kind == value::Kind::String) {
        // genia-2026's `+` on two strings is concatenation (the same
        // Python `+` operator `eval_binary` falls through to below,
        // before any exact-family numeric gating applies).
        return value::Value::make_string(lhs->text + rhs->text);
      }
      if ((node.op == core_ir::Op::Lt || node.op == core_ir::Op::Le || node.op == core_ir::Op::Gt ||
           node.op == core_ir::Op::Ge) &&
          equality::is_numeric_kind(lhs->kind) && equality::is_numeric_kind(rhs->kind)) {
        const auto order = equality::numeric_compare(*lhs, *rhs);
        switch (node.op) {
          case core_ir::Op::Lt:
            return value::Value::make_boolean(order == equality::NumericOrder::Less);
          case core_ir::Op::Le:
            return value::Value::make_boolean(order == equality::NumericOrder::Less ||
                                              order == equality::NumericOrder::Equal);
          case core_ir::Op::Gt:
            return value::Value::make_boolean(order == equality::NumericOrder::Greater);
          case core_ir::Op::Ge:
            return value::Value::make_boolean(order == equality::NumericOrder::Greater ||
                                              order == equality::NumericOrder::Equal);
          default:
            break;
        }
      }
      if (lhs->kind == value::Kind::Float64 || rhs->kind == value::Kind::Float64) {
        // R22 section 9: Float64 arithmetic is a closed domain. Both
        // operands must already be Float64; exact-family mixing remains
        // rejected rather than entering the exact promotion lattice.
        const bool mixed =
            (lhs->kind == value::Kind::Float64 && equality::is_exact_family_kind(rhs->kind)) ||
            (rhs->kind == value::Kind::Float64 && equality::is_exact_family_kind(lhs->kind));
        if (mixed) {
          auto kind_name = [](value::Kind kind) -> std::string {
            if (kind == value::Kind::Integer) return "int";
            if (kind == value::Kind::Decimal) return "decimal";
            if (kind == value::Kind::Rational) return "rational";
            return "float";
          };
          auto context = std::make_shared<value::OrderedMap>();
          for (const auto& [key, mapped] : std::vector<std::pair<std::string, std::string>>{
                   {"source", arithmetic_symbol(node.op)},
                   {"left", kind_name(lhs->kind)},
                   {"right", kind_name(rhs->kind)}}) {
            auto key_value = value::Value::make_string(key);
            context->put(equality::map_key_encoding(key_value), key_value,
                         value::Value::make_string(mapped));
          }
          return value::Value::make_outcome_none(value::Value::make_string("type-error"),
                                                 value::Value::make_map(context));
        }
        return float64::arithmetic(node.op, *lhs, *rhs);
      }
      if (!equality::is_exact_family_kind(lhs->kind) ||
          !equality::is_exact_family_kind(rhs->kind)) {
        return std::nullopt;
      }
      // R22 section 6 promotion lattice (Integer < Decimal < Rational)
      // for `+`/`-`/`*` and (section 8) `%`; section 7's own table for
      // `/`. `both_integer` keeps the fast bignum-only path for the
      // overwhelmingly common case; `any_rational` routes to general
      // exact fraction algebra (reduced, collapsing to Integer at
      // denominator 1); otherwise exactly one operand is Decimal (the
      // other Integer or Decimal), which retains Decimal per section 6.
      const bool both_integer =
          lhs->kind == value::Kind::Integer && rhs->kind == value::Kind::Integer;
      const bool any_rational =
          lhs->kind == value::Kind::Rational || rhs->kind == value::Kind::Rational;
      switch (node.op) {
        case core_ir::Op::Plus:
          if (both_integer) {
            return value::Value::make_integer(lhs->integer.add(rhs->integer));
          }
          if (any_rational) {
            return arithmetic::rational_add(*lhs, *rhs);
          }
          return arithmetic::decimal_add_sub(*lhs, *rhs, /*subtract=*/false);
        case core_ir::Op::Minus:
          if (both_integer) {
            return value::Value::make_integer(lhs->integer.sub(rhs->integer));
          }
          if (any_rational) {
            return arithmetic::rational_sub(*lhs, *rhs);
          }
          return arithmetic::decimal_add_sub(*lhs, *rhs, /*subtract=*/true);
        case core_ir::Op::Star:
          if (both_integer) {
            return value::Value::make_integer(lhs->integer.mul(rhs->integer));
          }
          if (any_rational) {
            return arithmetic::rational_mul(*lhs, *rhs);
          }
          return arithmetic::decimal_mul(*lhs, *rhs);
        case core_ir::Op::Slash:
          // arithmetic::exact_divide implements R22 section 7's full
          // table (Integer-or-Rational for Integer/Integer, Decimal
          // when the quotient terminates in base 10, Rational
          // otherwise). Exact zero raises a normalized numeric diagnostic.
          return arithmetic::exact_divide(*lhs, *rhs);
        case core_ir::Op::Percent:
          return arithmetic::exact_floor_remainder(*lhs, *rhs);
        // R22 section 10.1: Integer/Decimal/Rational compare by
        // mathematical value for <, <=, >, >=, via the same
        // numerator/denominator cross-multiplication `==`/`!=` already
        // use (equality.hpp's `exact_family_compare`) -- never rounding
        // through a host binary float.
        case core_ir::Op::Lt:
          return value::Value::make_boolean(equality::exact_family_compare(*lhs, *rhs) < 0);
        case core_ir::Op::Le:
          return value::Value::make_boolean(equality::exact_family_compare(*lhs, *rhs) <= 0);
        case core_ir::Op::Gt:
          return value::Value::make_boolean(equality::exact_family_compare(*lhs, *rhs) > 0);
        case core_ir::Op::Ge:
          return value::Value::make_boolean(equality::exact_family_compare(*lhs, *rhs) >= 0);
        case core_ir::Op::EqEq:
        case core_ir::Op::NotEq:
        case core_ir::Op::And:
          break;                 // handled above
        case core_ir::Op::Bang:  // Unary only.
          return std::nullopt;
      }
      return std::nullopt;
    }
  }
  return std::nullopt;
}

// Invoke a closure with fully evaluated arguments. Try supported clauses in
// dispatch order and propagate runtime failures. Return nullopt for unsupported
// evaluation or unnormalized dispatch misses. At the Sheet boundary, use the
// reference diagnostics for known callback misses. The depth guard bounds calls.
inline std::optional<value::Value> invoke_closure(const value::Closure& closure,
                                                  const std::vector<value::Value>& args,
                                                  bool sheet_callback) {
  CallDepthGuard depth_guard;
  if (g_call_depth > kMaxCallDepth) {
    return std::nullopt;
  }
  if (!closure.native_name.empty()) {
    if (closure.native_name == "_config_view") return invoke_config_view(closure, args);
    if (sheet::arity(closure.native_name) != 0)
      return invoke_sheet_group(closure.native_name, closure, args);
    if (auto host = host_bindings::lookup(closure.native_name); host && host->group()) {
      if (host->owns(args.size())) return call_native_reference(closure.native_name, args);
      for (const auto& record : closure.additional_arities())
        if (record->fixed_arity() == args.size()) return invoke_closure(*record, args);
      return std::nullopt;
    }
    if (is_map_projection(closure.native_name, args.size())) {
      const auto root = closure.native_root.lock();
      if (!root) throw value::UnsupportedError{};
      return call_map_projection(closure.native_name, args, root);
    }
    return call_native_reference(closure.native_name, args);
  }
  if (closure.is_named_definition && !closure.is_open && closure.fixed_arity() != args.size()) {
    const auto* selected = fixed_stratum(closure, args.size());
    return selected ? invoke_closure(*selected, args, sheet_callback) : std::nullopt;
  }
  if (closure.header_pattern) {
    // Select from the fixed stratum in declaration order. An ordinary
    // identifier header matches every argument list of the selected arity.
    auto invoke_record = [&](const value::Closure& record,
                             const pattern_match::Bindings& bindings) {
      auto child = std::make_shared<Environment>(record.captured_env);
      for (const auto& [name, bound] : bindings) child->define(name, bound);
      return eval_callable_body(*record.body, child, true);
    };
    auto bindings = pattern_match::match(*closure.header_pattern, args);
    if (bindings) return invoke_record(closure, *bindings);
    for (const auto& record : closure.additional_clauses()) {
      if (!record->header_pattern) return invoke_closure(*record, args, sheet_callback);
      bindings = pattern_match::match(*record->header_pattern, args);
      if (bindings) return invoke_record(*record, *bindings);
    }
    auto rendered = render::display(value::Value::make_list(args));
    if (!rendered) return std::nullopt;
    throw StatefulRuntimeError{"No matching case for function " + closure.name + "/" +
                               std::to_string(args.size()) + " with arguments " + *rendered};
  }
  if (const auto arms = closure.case_arms(); arms && !arms->empty()) {
    for (const auto& clause : *arms) {
      std::optional<pattern_match::Bindings> bindings;
      if (clause.pattern.kind == pattern::Kind::Named) {
        if (args.size() != 1) return std::nullopt;
        auto matcher = closure.captured_env->lookup(clause.pattern.name);
        if (!matcher || matcher->kind != value::Kind::Closure || !matcher->closure->is_template)
          return std::nullopt;
        auto outcome = invoke_closure(*matcher->closure, args);
        if (!outcome || outcome->outcome_is_err) return outcome;
        if (outcome->outcome_is_none) continue;
        bindings = pattern_match::match_atom(clause.pattern.items.front(), *outcome->outcome_value);
      } else
        bindings = pattern_match::match(clause.pattern, args);
      if (!bindings.has_value()) {
        continue;
      }
      auto child = std::make_shared<Environment>(closure.captured_env);
      // Ordinary grouped bodies first bind their identifier header positionally.
      // Arm bindings then shadow those names. Explicit-open headers bind nothing.
      if (!closure.is_open) {
        for (size_t i = 0; i < closure.header_names.size(); ++i) {
          child->define(closure.header_names[i], args[i]);
        }
      }
      for (auto& binding : *bindings) {
        child->define(binding.first, binding.second);
      }
      if (clause.guard) {
        auto condition = eval_node(*clause.guard, child);
        if (!condition) return std::nullopt;
        if (!reference_truthy(*condition)) continue;
      }
      return eval_callable_body(*clause.result, child, true);
    }
    if (sheet_callback) sheet_callback_case_error(closure, args);
    return std::nullopt;
  }
  if (closure.params.size() != args.size()) {
    return std::nullopt;
  }
  auto child = std::make_shared<Environment>(closure.captured_env);
  for (size_t i = 0; i < closure.params.size(); ++i) {
    auto bindings = pattern_match::match_atom(closure.params[i], args[i]);
    if (!bindings.has_value()) {
      if (sheet_callback) sheet_callback_case_error(closure, args);
      return std::nullopt;
    }
    for (auto& binding : *bindings) {
      child->define(binding.first, binding.second);
    }
  }
  auto result = eval_callable_body(*closure.body, child, closure.is_named_definition);
  if (closure.is_template && result && result->kind != value::Kind::Outcome)
    throw value::FlowError{"named pattern " + closure.name + " returned non-Outcome value"};
  return result;
}

// True for a `some(...)` Outcome, the one Option value a pipeline stage may receive.
inline bool is_some_outcome(const value::Value& candidate) {
  return candidate.kind == value::Kind::Outcome && !candidate.outcome_is_none &&
         !candidate.outcome_is_err;
}

template <class Invoke>
// Invoke a resolved stage at most once, propagating callback errors. Unsupported
// lifts return nullopt. Ordinary stages unwrap one success layer and preserve
// its context on plain results. Outcome and Flow results pass through unchanged.
inline std::optional<value::Value> lift_stage(const value::Value& input,
                                              const value::Closure* closure,
                                              const std::string& name, size_t arity,
                                              Invoke invoke) {
  if (!is_some_outcome(input)) return invoke(input);
  if (closure ? (!closure->is_template && closure_handles_some(*closure, arity))
              : direct_native_handles_some(name))
    return invoke(input);
  if (closure) {
    const auto& body = closure->body;
    if (!closure->is_template &&
        (!body || (body->kind != core_ir::Kind::Binary && body->kind != core_ir::Kind::Var &&
                   !(body->kind == core_ir::Kind::Call &&
                     (body->name == "refinement_match" || body->name == "protected_match")))))
      return std::nullopt;
  } else if (name != "parse_int" && name != "upper" && name != "trim" &&
             name != "protected_match" && name != "refinement_match" &&
             !(name == "each" && input.outcome_value &&
               input.outcome_value->kind == value::Kind::List))
    return std::nullopt;
  if (!input.outcome_value) return std::nullopt;
  auto result = invoke(*input.outcome_value);
  if (!result || result->kind == value::Kind::Outcome || result->kind == value::Kind::Flow)
    return result;
  auto wrapped = value::Value::make_outcome_some(std::move(*result));
  wrapped.outcome_context = input.outcome_context;
  return wrapped;
}

// Evaluate explicit arguments before dispatch. Never reevaluate them during lifting.
inline std::optional<value::Value> eval_pipeline_stage(const core_ir::Node& stage,
                                                       const value::Value& stage_value,
                                                       const EnvPtr& env) {
  if (stage.kind == core_ir::Kind::Call) {
    std::vector<value::Value> args;
    args.reserve(stage.items.size() + 1);
    for (const auto& arg_node : stage.items) {
      auto arg_value = eval_node(arg_node, env);
      if (!arg_value.has_value()) {
        return std::nullopt;
      }
      args.push_back(std::move(*arg_value));
    }
    if (stage.name == "some") return std::nullopt;
    auto callee = resolve_prelude_name(stage.name, env);
    const auto* fn =
        callee && callee->kind == value::Kind::Closure ? callee->closure.get() : nullptr;
    const bool bound_closure = fn && fn->native_name.empty();
    return lift_stage(
        stage_value, bound_closure ? fn : nullptr,
        fn && !bound_closure ? fn->native_name : stage.name, args.size() + 1,
        [&](const value::Value& input) -> std::optional<value::Value> {
          args.push_back(input);
          if (auto absence = propagated_none(args, callee ? &*callee : nullptr, stage.name))
            return absence;
          retry_prelude_arity(stage.name, env, callee, args);
          if (auto result = dispatch_sheet(stage.name, args, callee ? &*callee : nullptr))
            return result;
          value::Value flow_result;
          if (flow_dispatch_applies(stage.name, bound_closure) &&
              dispatch_flow(stage.name, args, flow_result, bound_closure)) {
            return flow_result;
          }
          if (callee.has_value() && callee->kind == value::Kind::Closure) {
            return invoke_closure(*callee->closure, args);
          }
          if (!callee && is_map_projection(stage.name, args.size()))
            return call_map_projection(stage.name, args, env->root_scope());
          if (callee && host_bindings::lookup(stage.name)) return std::nullopt;
          return call_native(stage.name, args);
        });
  }
  auto callee = eval_node(stage, env);
  if (!callee.has_value() || callee->kind != value::Kind::Closure) {
    return std::nullopt;
  }
  auto* fn = callee->closure.get();
  return lift_stage(stage_value, fn->native_name.empty() ? fn : nullptr, fn->native_name, 1,
                    [&](const value::Value& input) -> std::optional<value::Value> {
                      const std::vector<value::Value> args{input};
                      if (auto absence = propagated_none(args, &*callee)) return absence;
                      if (stage.kind == core_ir::Kind::Var) {
                        retry_prelude_arity(stage.name, env, callee, args);
                        if (auto result = dispatch_sheet(stage.name, args, &*callee)) return result;
                      }
                      return invoke_closure(*callee->closure, args);
                    });
}

// Allocate a fresh environment and install native references. Allocation failures propagate.
inline EnvPtr new_session_environment() {
  auto env = std::make_shared<Environment>();
  env->define("print", value::Value::make_native_ref("print"));
  for (const auto& binding : sheet::bindings) {
    const std::string name(binding.first);
    env->define(name, value::Value::make_native_ref(name));
  }
  for (const std::string name :
       {"lifecycle_scope", "lifecycle_require", "lifecycle_repeat", "lifecycle_child",
        "lifecycle_context", "map2", "_validate_required", "_validate_record", "_validate_field",
        "_validate_each", "collect_validated"})
    env->define(name, value::Value::make_native_ref(name));
  env->define("stdin", value::Value::make_stdin_source());
  // The reference binds host `pi` before any prelude unit loads. Prelude
  // functions are not installed here: global_env::autoload_source loads
  // their bounded source units at the reference autoload time.
  env->define("pi", value::Value::make_float64(std::numbers::pi));
  return env;
}

// Execute lowered statements under the caller's worker boundary.
inline std::optional<value::Value> eval_statements(const std::vector<core_ir::Node>& program,
                                                   const EnvPtr& env) {
  if (program.empty()) return std::nullopt;
  std::optional<value::Value> result;
  for (const auto& node : program) {
    result = eval_node(node, env);
    if (!result.has_value()) {
      return std::nullopt;
    }
  }
  return result;
}

// Standalone evaluations check for worker refusal before returning.
// Command mode supplies a wider boundary that includes implicit main dispatch.
inline std::optional<value::Value> eval_in_environment(const std::vector<core_ir::Node>& program,
                                                       const EnvPtr& env) {
  if (value::WorkerRun::active()) return eval_statements(program, env);
  // Keep this evaluation isolated through the last staged dispatch.
  value::WorkerRun workers(worker_language_raise);
  std::optional<value::Value> result;
  try {
    result = eval_statements(program, env);
  } catch (...) {
    if (!workers.supported() && worker_language_raise(std::current_exception()))
      return std::nullopt;
    throw;
  }
  if (!workers.supported()) return std::nullopt;
  return result;
}

inline std::optional<value::Value> eval_program(const std::vector<core_ir::Node>& program) {
  return eval_in_environment(program, new_session_environment());
}

}  // namespace genia::evaluator
