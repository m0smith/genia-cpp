// R14 root scope validation, callback sequencing, context and closed records.
#pragma once

#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

#include "native_functions.hpp"

namespace genia::lifecycle {
using native_functions::put_string_field;
using value::Value;

// Runtime-public lifecycle groups reserve their first record at these arities.
// Knowing a signature does not enable the unimplemented operations.
inline size_t native_arity(const std::string& name) {
  if (name == "lifecycle_scope" || name == "lifecycle_context") return 2;
  if (name == "lifecycle_child" || name == "lifecycle_repeat") return 3;
  if (name == "lifecycle_config") return 1;
  return 0;
}

// Only the three intermediate phases permit context access.
enum class Lifetime { Created, Entering, Active, Exiting, Completed, Failed };

// The executor owns context for the full unwind. Handles hold weak references
// even when stored inside a peer context or a returned closure.
struct ScopeState {
  const std::thread::id owner = std::this_thread::get_id();
  Lifetime lifetime = Lifetime::Created;
  std::unordered_map<std::string, Value> context;
};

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
    alias.scope = state_;
    return alias;
  }

  // Publish only a successful enter payload. Keep it readable through every exit.
  void publish(const std::string& name, const Value& payload) {
    state_->context.emplace(name, payload);
  }

  // Enforce the R14 state machine. Invalid transitions are internal faults.
  void transition(Lifetime next) {
    using enum Lifetime;
    switch (state_->lifetime) {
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
  void set(Lifetime next) { state_->lifetime = next; }
  std::shared_ptr<ScopeState> state_ = std::make_shared<ScopeState>();
};

// Reject unrelated values, expired aliases and both terminal states.
inline bool live(const Value& handle) {
  if (handle.kind != value::Kind::Opaque) return false;
  auto state = handle.scope.lock();
  return state && state->owner == std::this_thread::get_id() &&
         (state->lifetime == Lifetime::Entering || state->lifetime == Lifetime::Active ||
          state->lifetime == Lifetime::Exiting);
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
// Peer validation uses Python class spellings. Refuse unknown spellings.
inline std::string misuse_type(const Value& v) {
  using value::Kind;
  switch (v.kind) {
    case Kind::Integer:
      return "int";
    case Kind::Boolean:
      return "bool";
    case Kind::String:
      return "str";
    case Kind::List:
      return "list";
    case Kind::Map:
      return "GeniaMap";
    case Kind::Symbol:
      return "GeniaSymbol";
    default:
      throw value::UnsupportedError{};
  }
}

// Check expiry before the key. A missing key is an ordinary absence.
inline Value context(const Value& handle, const Value& key) {
  if (!handle.is_scope_handle())
    throw value::FlowError{"lifecycle_context expected a lifecycle scope handle, received " +
                           misuse_type(handle)};
  auto state = handle.scope.lock();
  // The synchronous executor never shares mutable context with a worker.
  if (state && state->owner != std::this_thread::get_id()) throw value::UnsupportedError{};
  if (!live(handle)) throw value::FlowError{"lifecycle-scope-expired"};
  if (key.kind != value::Kind::Symbol || key.text.empty())
    throw value::FlowError{"lifecycle_context expected a non-empty context name symbol, received " +
                           misuse_type(key)};
  auto found = state->context.find(key.text);
  if (found == state->context.end())
    return Value::make_outcome_none(Value::make_string("lifecycle-context-absent"));
  return Value::make_outcome_some(found->second);
}

// Keep the validated callback values alive for this synchronous execution.
struct Peer {
  std::string name;
  Value enter;
  Value exit;
};

// Validate the entire list in source order. Only string keys participate in
// the descriptor shape check. Callability is tested at invocation time.
inline std::vector<Peer> validate(const Value& peers) {
  using native_functions::descriptor_field;
  using value::Kind;
  if (peers.kind != Kind::List)
    throw value::FlowError{"lifecycle_scope expected a list of lifecycle definitions, received " +
                           misuse_type(peers)};
  std::vector<Peer> validated;
  std::unordered_set<std::string> seen;
  for (const auto& p : *peers.list_items) {
    if (p.kind != Kind::Map)
      throw value::FlowError{"lifecycle_scope expected a lifecycle definition map, received " +
                             misuse_type(p)};
    auto name = descriptor_field(p, "name");
    auto enter = descriptor_field(p, "enter");
    auto exit = descriptor_field(p, "exit");
    size_t fields = 0;
    for (const auto& item : p.map->items())
      if (item.first.kind == Kind::String) ++fields;
    if (fields != 3 || !name || !enter || !exit)
      throw value::FlowError{
          "lifecycle_scope expected a lifecycle definition with exactly 'name', 'enter', and "
          "'exit' fields"};
    if (name->kind != Kind::Symbol || name->text.empty())
      throw value::FlowError{"lifecycle_scope expected a non-empty peer name symbol, received " +
                             misuse_type(*name)};
    if (!seen.insert(name->text).second) {
      if (name->text.find_first_of("'\\\n\r\t") != std::string::npos)
        throw value::UnsupportedError{};
      throw value::FlowError{"lifecycle_scope received duplicate peer name '" + name->text +
                             "' in one peer list"};
    }
    validated.push_back({name->text, *enter, *exit});
  }
  return validated;
}

template <class Invoke>
// Execute a root synchronously. The evaluator supplies raw invocation and
// capture. Host refusal escapes every enclosing scope without producing data.
inline Value root(const Value& peers, const Value& work, Invoke invoke) {
  const auto definitions = validate(peers);
  Scope scope;
  auto handle = scope.handle();
  std::optional<Value> returned;
  std::optional<Failure> primary;
  std::vector<Failure> cleanup;
  // Record the first failure and retain later failures in unwind order.
  auto record = [&](Failure failure) {
    if (primary)
      cleanup.push_back(std::move(failure));
    else
      primary = std::move(failure);
  };
  // Work values pass through verbatim. Only peer returns require classification.
  auto call = [&](Phase phase, const Peer* peer, const Value& fn, const std::vector<Value>& args) {
    auto captured = invoke(fn, args);
    std::optional<std::string> name;
    if (peer) name = peer->name;
    if (auto error = std::get_if<value::FlowError>(&captured)) {
      record({phase, name,
              Value::make_string(error->message.empty() ? "lifecycle-failure" : error->message),
              empty_context()});
      return;
    }
    auto v = std::get_if<Value>(&captured);
    if (!v) throw value::UnsupportedError{};
    if (!peer) {
      returned = std::move(*v);
      return;
    }
    switch (classify(*v)) {
      case Outcome::Malformed:
        throw value::UnsupportedError{};
      case Outcome::Success:
        if (phase == Phase::Enter) scope.publish(peer->name, *v->outcome_value);
        return;
      case Outcome::Error:
        record({phase, name, *v->outcome_reason,
                v->outcome_context ? *v->outcome_context : empty_context()});
        return;
    }
  };
  scope.transition(Lifetime::Entering);
  size_t entered = 0;
  for (const auto& p : definitions) {
    call(Phase::Enter, &p, p.enter, {handle});
    if (primary) break;
    ++entered;
  }
  if (!primary) {
    scope.transition(Lifetime::Active);
    call(Phase::Work, nullptr, work, {handle});
  }
  if (entered || !primary || primary->phase == Phase::Work) scope.transition(Lifetime::Exiting);
  while (entered) {
    const auto& p = definitions[--entered];
    call(Phase::Exit, &p, p.exit, {handle, summary(primary)});
  }
  scope.transition(primary ? Lifetime::Failed : Lifetime::Completed);
  return result(ScopeKind::Root, returned, primary, cleanup);
}
}  // namespace genia::lifecycle
