// R14 scope validation, callback sequencing, context and closed records.
#pragma once

#include <algorithm>
#include <initializer_list>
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

// Only the three intermediate phases permit context access.
enum class Lifetime { Created, Entering, Active, Exiting, Completed, Failed };

// The executor owns context for the full unwind. Handles hold weak references
// even when stored inside a peer context or a returned closure.
struct ScopeState {
  const std::thread::id owner = std::this_thread::get_id();
  const ScopeState* parent = nullptr;  // Borrowed for the synchronous child call.
  // The scope that was running on this thread when this one started (not
  // necessarily the parent). Walking it lists every scope still executing here.
  const ScopeState* enclosing = nullptr;
  Lifetime lifetime = Lifetime::Created;
  std::unordered_map<std::string, Value> context;
};

// Own one synchronous lifetime. Handles borrow the state weakly, so destruction
// during exceptional exit invalidates all aliases without retaining any context.
class Scope {
 public:
  // Create a fresh token that remains inactive until entry begins.
  explicit Scope(const ScopeState* parent = nullptr) : previous_(current_) {
    state_->parent = parent;
    state_->enclosing = previous_;
    current_ = state_.get();
  }
  // Restore the caller on both normal unwind and host refusal.
  ~Scope() { current_ = previous_; }
  // True while `state` is executing on this thread, as the innermost scope or any
  // scope enclosing it (genia-2026 #1466: a child may come from nested work).
  // A scope running on another thread, or one that has returned, is not found.
  static bool running(const ScopeState* state) {
    for (auto scope = current_; scope; scope = scope->enclosing)
      if (scope == state) return true;
    return false;
  }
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
  inline static thread_local const ScopeState* current_ = nullptr;
  const ScopeState* previous_;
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

// The two malformed peer returns carry distinct portable cause symbols.
enum class Outcome { Success, Error, NotOutcome, ContextNotMap };

// Inspect a peer return without modifying it. Report malformed values by cause.
inline Outcome classify(const Value& v) {
  if (v.kind != value::Kind::Outcome || v.outcome_is_none) return Outcome::NotOutcome;
  if (!v.outcome_is_err) return Outcome::Success;
  if (v.outcome_context && v.outcome_context->kind != value::Kind::Map)
    return Outcome::ContextNotMap;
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
// Match a closed record without interpreting or rendering arbitrary map keys.
inline bool has_fields(const Value& record, std::initializer_list<const char*> fields) {
  return record.kind == value::Kind::Map && record.map->items().size() == fields.size() &&
         std::all_of(fields.begin(), fields.end(), [&](const char* field) {
           return native_functions::descriptor_field(record, field);
         });
}

// Read a field after validating its presence. The returned reference borrows the record.
inline const Value& field(const Value& record, const char* name) {
  return *native_functions::descriptor_field(record, name);
}

// Recognize the closed primary failure record without inspecting its payload.
inline bool failure_shape(const Value& item) {
  return has_fields(item, {"peer", "phase", "reason", "context"});
}

// Recognize a recorded nested entry by shape, including user-constructed records.
inline bool nested_entry(const Value& item) {
  if (has_fields(item, {"index", "cause"})) return true;
  return (has_fields(item, {"scope", "primary_failure", "cleanup_failures"}) ||
          has_fields(item, {"index", "scope", "primary_failure", "cleanup_failures"})) &&
         failure_shape(field(item, "primary_failure")) &&
         field(item, "cleanup_failures").kind == value::Kind::List;
}

// Format only the first primary reason. Refuse unrenderable reasons and preserve
// an existing nested message when every recorded entry has the portable shape.
inline std::string nested_reason(const Value& failure) {
  auto text = render::display(field(failure, "reason"), true);
  if (!text) throw value::UnsupportedError{};
  if (text->empty()) return "lifecycle-nested-failure";
  const auto& context = field(failure, "context");
  if (context.kind == value::Kind::Map) {
    auto entries = native_functions::descriptor_field(context, "nested");
    if (entries && entries->kind == value::Kind::List && !entries->list_items->empty() &&
        std::all_of(entries->list_items->begin(), entries->list_items->end(), nested_entry))
      return *text;
  }
  return "lifecycle-nested-failure: " + *text;
}

// Unwrap one success layer per result without mutating inputs. Raise one error
// containing every nested failure and misplaced item, or a misuse error when
// there are invalid items alone. No callbacks or Flow pulls occur.
inline Value require_result(const Value& input) {
  using value::Kind;
  const bool many = input.kind == Kind::List;
  std::vector<Value> entries, values;
  std::optional<std::string> reason;
  const size_t count = many ? input.list_items->size() : 1;
  for (size_t i = 0; i < count; ++i) {
    const auto& item = many ? (*input.list_items)[i] : input;
    const bool result_shape = has_fields(item, {"status", "state", "scope", "phase", "peer",
                                                "result", "primary_failure", "cleanup_failures"});
    bool failed = false;
    if (result_shape && field(item, "status").kind == Kind::Symbol) {
      const auto& status = field(item, "status").text;
      const auto& result = field(item, "result");
      const auto& primary = field(item, "primary_failure");
      if (status == "ok" && classify(result) == Outcome::Success && primary.kind == Kind::Outcome &&
          primary.outcome_is_none) {
        values.push_back(*result.outcome_value);
        continue;
      }
      failed = status == "error" && failure_shape(primary) &&
               field(item, "cleanup_failures").kind == Kind::List;
    }
    auto entry = empty_context();
    if (many)
      put_string_field(entry, "index", Value::make_integer(bignum::Integer::from_u64(i + 1)));
    if (failed) {
      if (!reason) reason = nested_reason(field(item, "primary_failure"));
      for (auto name : {"scope", "primary_failure", "cleanup_failures"})
        put_string_field(entry, name, field(item, name));
    } else {
      put_string_field(entry, "cause", Value::make_symbol("not_result"));
    }
    entries.push_back(std::move(entry));
  }
  if (reason) {
    auto context = empty_context();
    put_string_field(context, "nested", Value::make_list(std::move(entries)));
    throw value::FlowError{*reason, true, false, std::move(context)};
  }
  if (!entries.empty())
    throw value::FlowError{"lifecycle_require expected a lifecycle result or a list of them"};
  return many ? Value::make_list(std::move(values)) : std::move(values.front());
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

// Borrow a live handle on its owner thread. Expiry and misuse are language errors.
inline std::shared_ptr<const ScopeState> require_live(const Value& handle,
                                                      const std::string& operation) {
  if (!handle.is_scope_handle())
    throw value::FlowError{operation + " expected a lifecycle scope handle, received " +
                           misuse_type(handle)};
  auto state = handle.scope.lock();
  if (state && state->owner != std::this_thread::get_id()) throw value::UnsupportedError{};
  if (!live(handle)) throw value::FlowError{"lifecycle-scope-expired"};
  return state;
}

// Look inward through borrowed ancestors. The owning executor outlives the lookup.
inline const Value* lookup(const ScopeState* state, const std::string& name) {
  for (; state; state = state->parent) {
    auto found = state->context.find(name);
    if (found != state->context.end()) return &found->second;
  }
  return nullptr;
}

// Check expiry before the key. A missing key is an ordinary absence.
inline Value context(const Value& handle, const Value& key) {
  auto state = require_live(handle, "lifecycle_context");
  if (key.kind != value::Kind::Symbol || key.text.empty())
    throw value::FlowError{"lifecycle_context expected a non-empty context name symbol, received " +
                           misuse_type(key)};
  auto found = lookup(state.get(), key.text);
  if (!found) return Value::make_outcome_none(Value::make_string("lifecycle-context-absent"));
  return Value::make_outcome_some(*found);
}

// Keep the validated callback values alive for this synchronous execution.
struct Peer {
  std::string name;
  Value enter;
  Value exit;
};

// Validate the entire list in source order. Only string keys participate in
// the descriptor shape check. Callability is tested at invocation time.
inline std::vector<Peer> validate(const Value& peers, const ScopeState* parent,
                                  bool repeated = false) {
  using native_functions::descriptor_field;
  using value::Kind;
  std::string operation = parent ? "lifecycle_child" : "lifecycle_scope";
  if (repeated) operation = "lifecycle_repeat";
  if (peers.kind != Kind::List)
    throw value::FlowError{operation + " expected a list of lifecycle definitions, received " +
                           misuse_type(peers)};
  std::vector<Peer> validated;
  std::unordered_set<std::string> seen;
  for (const auto& p : *peers.list_items) {
    if (p.kind != Kind::Map)
      throw value::FlowError{operation + " expected a lifecycle definition map, received " +
                             misuse_type(p)};
    auto name = descriptor_field(p, "name");
    auto enter = descriptor_field(p, "enter");
    auto exit = descriptor_field(p, "exit");
    size_t fields = 0;
    for (const auto& item : p.map->items())
      if (item.first.kind == Kind::String) ++fields;
    if (fields != 3 || !name || !enter || !exit)
      throw value::FlowError{operation +
                             " expected a lifecycle definition with exactly 'name', 'enter', and "
                             "'exit' fields"};
    if (name->kind != Kind::Symbol || name->text.empty())
      throw value::FlowError{operation + " expected a non-empty peer name symbol, received " +
                             misuse_type(*name)};
    bool duplicate = !seen.insert(name->text).second;
    if (duplicate || lookup(parent, name->text) ||
        (repeated && (name->text == "element" || name->text == "index"))) {
      if (name->text.find_first_of("'\\\n\r\t") != std::string::npos)
        throw value::UnsupportedError{};
      if (!duplicate)
        throw value::FlowError{
            operation + " peer name '" + name->text +
            "' shadows context already exposed by this scope or an ancestor scope"};
      throw value::FlowError{operation + " received duplicate peer name '" + name->text +
                             "' in one peer list"};
    }
    validated.push_back({name->text, *enter, *exit});
  }
  return validated;
}

template <class Invoke>
// Run validated peers through entry, work and unwind, returning the closed record.
// The caller owns the live scope throughout every callback. Language failures are
// recorded in the result, including malformed peer returns. Host refusals propagate.
inline Value run_scope(Scope& scope, ScopeKind kind, const std::vector<Peer>& definitions,
                       const Value& work, Invoke invoke) {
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
  // Invoke one callback, publishing successful entry or saving the work value.
  // Record language failures in call order and propagate host refusals.
  auto call = [&](Phase phase, const Peer* peer, const Value& fn, const std::vector<Value>& args) {
    auto captured = invoke(fn, args);
    std::optional<std::string> name;
    if (peer) name = peer->name;
    if (auto error = std::get_if<value::FlowError>(&captured)) {
      record({phase, name,
              Value::make_string(error->message.empty() ? "lifecycle-failure" : error->message),
              error->nested_context ? *error->nested_context : empty_context()});
      return;
    }
    auto v = std::get_if<Value>(&captured);
    if (!v) throw value::UnsupportedError{};
    if (!peer) {
      returned = std::move(*v);
      return;
    }
    auto outcome = classify(*v);
    switch (outcome) {
      case Outcome::NotOutcome:
      case Outcome::ContextNotMap: {
        auto context = empty_context();
        put_string_field(
            context, "cause",
            Value::make_symbol(outcome == Outcome::NotOutcome ? "not_outcome" : "context_not_map"));
        record({phase, name, Value::make_string("lifecycle-malformed-outcome"), context});
        return;
      }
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
  return result(kind, returned, primary, cleanup);
}

template <class Invoke>
// Run a root or child scope synchronously. Validation and parent misuse throw
// FlowError before any peer enters; parent state is borrowed only during the call.
inline Value execute(const Value& peers, const Value& work, const Value* parent_handle,
                     Invoke invoke) {
  auto parent = parent_handle ? require_live(*parent_handle, "lifecycle_child") : nullptr;
  if (parent && parent->lifetime != Lifetime::Active)
    throw value::FlowError{
        std::string("lifecycle_child requires an active parent scope, received lifetime '") +
        (parent->lifetime == Lifetime::Entering ? "entering'" : "exiting'")};
  // Any scope still executing on this thread may parent a child, so nested work
  // (an inner root scope, a sibling child, element work) can reach an outer handle.
  // A handle used from another thread is a host refusal: scope state is not shared.
  if (parent && !Scope::running(parent.get())) throw value::UnsupportedError{};
  const auto definitions = validate(peers, parent.get());
  Scope scope(parent.get());
  return run_scope(scope, parent ? ScopeKind::Child : ScopeKind::Root, definitions, work, invoke);
}

template <class Invoke>
// Run one parentless element scope per List item (eagerly) or per pulled Flow item
// (lazily, pulling exactly one upstream item each time). As in the reference host,
// peers are validated per element, after `element` and `index` are published and
// before any peer enters: an empty source never validates, and a Flow reports
// misuse on its first pull. A non-sequence source throws FlowError. Callbacks are
// retained by value until the last pull is released.
inline Value repeat(const Value& peers, const Value& source, const Value& work, Invoke invoke) {
  auto element = [peers, work, invoke, index = uint64_t{0}](const Value& item) mutable {
    Scope scope;
    scope.publish("element", item);
    scope.publish("index", Value::make_integer(bignum::Integer::from_u64(++index)));
    const auto definitions = validate(peers, nullptr, true);
    return run_scope(scope, ScopeKind::Element, definitions, work, invoke);
  };
  if (source.kind == value::Kind::List) {
    std::vector<Value> results;
    results.reserve(source.list_items->size());
    for (const auto& item : *source.list_items) results.push_back(element(item));
    return Value::make_list(std::move(results));
  }
  if (source.kind != value::Kind::Flow) flow::seq_compatible_error("lifecycle_repeat", source);
  return flow::make_flow([upstream = source.flow, element] {
    return flow::lazy([upstream, element]() -> flow::Pull {
      return [items = upstream->consume(), element = element]() mutable -> std::optional<Value> {
        auto item = items();
        if (!item) return std::nullopt;
        return element(*item);
      };
    });
  });
}
}  // namespace genia::lifecycle
