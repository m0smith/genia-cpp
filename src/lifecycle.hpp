// Internal R14 scope lifetimes and ordered result records. This layer executes
// no callbacks and does not register any language-visible operations.
#pragma once

#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "native_functions.hpp"

namespace genia::lifecycle {
using native_functions::put_string_field;
using value::Value;

// Only the three intermediate phases permit context access.
enum class Lifetime { Created, Entering, Active, Exiting, Completed, Failed };

// Own one synchronous lifetime. Handles borrow the state weakly, so destruction
// during exceptional exit invalidates all aliases without retaining any context.
class Scope {
 public:
  // Create a fresh token that remains inactive until entry begins.
  Scope() = default;
  // Each executing scope must be the sole owner of its token.
  Scope(const Scope&) = delete;
  // Reassignment would detach outstanding aliases from their owner.
  Scope& operator=(const Scope&) = delete;

  // Produce an opaque alias with no authority to extend the lifetime.
  Value handle() const {
    auto alias = Value::make_opaque();
    alias.lifetime = state_;
    return alias;
  }

  // Enforce the R14 state machine. Invalid transitions are internal faults.
  void transition(Lifetime next) {
    using enum Lifetime;
    switch (*state_) {
      case Created:
        if (next == Entering) return set(next);
        break;
      case Entering:
        if (next == Active || next == Exiting || next == Failed) return set(next);
        break;
      case Active:
        if (next == Exiting) return set(next);
        break;
      case Exiting:
        if (next == Completed || next == Failed) return set(next);
        break;
      case Completed:
      case Failed:
        break;
    }
    throw std::logic_error("invalid lifecycle transition");
  }

 private:
  // Publish a validated transition to all live aliases.
  void set(Lifetime next) { *state_ = next; }
  std::shared_ptr<Lifetime> state_ = std::make_shared<Lifetime>(Lifetime::Created);
};

// Reject unrelated values, expired aliases and both terminal states.
inline bool live(const Value& handle) {
  if (handle.kind != value::Kind::Opaque) return false;
  auto state = handle.lifetime.lock();
  return state && (*state == Lifetime::Entering || *state == Lifetime::Active ||
                   *state == Lifetime::Exiting);
}

// Malformed is a refusal at the host boundary pending the diagnostics contract.
enum class Outcome { Success, Error, Malformed };

// Classify only peer returns. Work results always remain ordinary data.
inline Outcome classify(const Value& v) {
  if (v.kind != value::Kind::Outcome || v.outcome_is_none) return Outcome::Malformed;
  if (!v.outcome_is_err) return Outcome::Success;
  if (v.outcome_context && v.outcome_context->kind != value::Kind::Map) return Outcome::Malformed;
  return Outcome::Error;
}

// Scope identity recorded independently of the lifetime state.
enum class ScopeKind { Root, Child, Element };
// Invocation responsible for a failure.
enum class Phase { Enter, Work, Exit };

// A normalized failure retains the application reason and validated map context.
struct Failure {
  Phase phase;
  std::optional<std::string> peer;
  Value reason;
  Value context;
};

// Allocate a fresh ordered map for each record or omitted context.
inline Value empty_context() { return Value::make_map(std::make_shared<value::OrderedMap>()); }

// Preserve absence for work failures and successful scopes.
inline Value peer(const Failure* f) {
  return f && f->peer ? Value::make_outcome_some(Value::make_symbol(*f->peer))
                      : Value::make_outcome_none(Value::make_string("lifecycle-no-peer"));
}

// Encode the callback phase as a portable symbol.
inline Value phase(Phase p) {
  return Value::make_symbol(p == Phase::Enter ? "enter" : p == Phase::Work ? "work" : "exit");
}

// Construct a closed failure map without rendering the reason or its context.
inline Value failure_value(const Failure& f) {
  auto map = empty_context();
  put_string_field(map, "peer", peer(&f));
  put_string_field(map, "phase", phase(f.phase));
  put_string_field(map, "reason", f.reason);
  put_string_field(map, "context", f.context);
  return map;
}

// Exits see the current primary owner, or successful work before promotion.
inline Value summary(const std::optional<Failure>& primary) {
  auto map = empty_context();
  put_string_field(map, "status", Value::make_symbol(primary ? "error" : "ok"));
  put_string_field(map, "phase", phase(primary ? primary->phase : Phase::Work));
  put_string_field(map, "peer", peer(primary ? &*primary : nullptr));
  return map;
}

// Preserve work data even when an exit failed. Cleanup is already in exit-call
// order and excludes any failure promoted to primary.
inline Value result(ScopeKind kind, const std::optional<Value>& work,
                    const std::optional<Failure>& primary, const std::vector<Failure>& cleanup) {
  auto map = empty_context();
  put_string_field(map, "status", Value::make_symbol(primary ? "error" : "ok"));
  put_string_field(map, "state", Value::make_symbol(primary ? "failed" : "completed"));
  put_string_field(map, "scope",
                   Value::make_symbol(kind == ScopeKind::Root    ? "root"
                                      : kind == ScopeKind::Child ? "child"
                                                                 : "element"));
  put_string_field(map, "phase", phase(primary ? primary->phase : Phase::Exit));
  put_string_field(map, "peer", peer(primary ? &*primary : nullptr));
  put_string_field(map, "result",
                   work ? Value::make_outcome_some(*work)
                        : Value::make_outcome_none(Value::make_string("lifecycle-no-result")));
  put_string_field(map, "primary_failure",
                   primary ? failure_value(*primary)
                           : Value::make_outcome_none(Value::make_string("lifecycle-no-failure")));
  std::vector<Value> failures;
  for (const auto& f : cleanup) failures.push_back(failure_value(f));
  put_string_field(map, "cleanup_failures", Value::make_list(std::move(failures)));
  return map;
}
}  // namespace genia::lifecycle
