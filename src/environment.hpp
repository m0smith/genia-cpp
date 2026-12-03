// Lexical environments for the E24-4 vertical slice.
//
// E24-2/E24-3 used a single flat `std::unordered_map` for the whole
// program (no nested scopes were needed: no closures, no function
// calls introducing local bindings). E24-4 introduces lambdas and
// named-function calls, each of which evaluates its body in a fresh
// child scope (its call-time argument bindings) chained to the
// environment captured when the closure was created -- exactly
// genia-2026's own `Env(parent)` model (src/genia/environment.py).
#pragma once

#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "value.hpp"

namespace genia::evaluator {

// Own local bindings, retain the parent scope and record root prelude unit
// declarations and successful loads. Lookup borrows no storage and never
// evaluates source.
class Environment : public std::enable_shared_from_this<Environment> {
 public:
  explicit Environment(std::shared_ptr<Environment> parent = nullptr)
      : parent_(std::move(parent)) {}

  std::optional<value::Value> lookup(const std::string& name) const {
    auto it = bindings_.find(name);
    if (it != bindings_.end()) {
      return it->second;
    }
    if (parent_ != nullptr) {
      return parent_->lookup(name);
    }
    return std::nullopt;
  }

  // Entry programs run in the root environment; closures use child scopes.
  bool is_entry_scope() const { return parent_ == nullptr; }

  // Keep the root alive while prelude declarations capture it.
  std::shared_ptr<Environment> root_scope() {
    return parent_ ? parent_->root_scope() : shared_from_this();
  }

  // Track successful loads by source unit in the root scope.
  bool prelude_loaded(const std::string& source) const { return prelude_sources_.contains(source); }
  // Record a successful load; allocation errors propagate to the caller.
  void mark_prelude_loaded(const std::string& source) { prelude_sources_.insert(source); }

  // Record one unit declaration as it is made. A sourced declaration keeps a
  // weak handle to its installed stratum. A natively served declaration keeps
  // a weak handle to any existing user group left without that arity.
  // A variadic declaration is keyed by its fixed arity but does not occupy it.
  // Records survive a failed load, as the reference keeps earlier declarations.
  void record_unit_declaration(const std::string& name, std::size_t arity, bool sourced,
                               bool variadic,
                               const std::shared_ptr<const value::Closure>& stratum) {
    unit_declarations_[{name, arity}] = UnitDeclaration{sourced, variadic, stratum};
  }
  // Whether a unit has declared this name with any arity.
  bool unit_declared(const std::string& name) const {
    const auto it = unit_declarations_.lower_bound({name, 0});
    return it != unit_declarations_.end() && it->first.first == name;
  }
  // Whether a unit has declared this name and arity, sourced or not.
  bool unit_declared(const std::string& name, std::size_t arity) const {
    return unit_declarations_.contains({name, arity});
  }
  // Whether a unit declared this fixed arity without sourcing it.
  bool unit_declared_natively(const std::string& name, std::size_t arity) const {
    const auto it = unit_declarations_.find({name, arity});
    return it != unit_declarations_.end() && !it->second.sourced && !it->second.variadic;
  }
  // Whether this exact group lacks a fixed arity the unit declared natively.
  bool native_arity_omitted(const std::string& name, std::size_t arity,
                            const value::Closure& group) const {
    const auto it = unit_declarations_.find({name, arity});
    return it != unit_declarations_.end() && !it->second.sourced && !it->second.variadic &&
           it->second.stratum.lock().get() == &group;
  }
  // Whether stratum is still the one a unit installed for this name and arity.
  bool is_unit_stratum(const std::string& name, std::size_t arity,
                       const value::Closure* stratum) const {
    const auto it = unit_declarations_.find({name, arity});
    if (it == unit_declarations_.end() || !it->second.sourced) return false;
    const auto installed = it->second.stratum.lock();
    return installed && installed.get() == stratum;
  }

  void define(const std::string& name, value::Value v) { bindings_[name] = std::move(v); }

  // Update the nearest existing mutable binding. If the name is absent,
  // define it in this frame. Parent frames stay alive through the chain,
  // so closures already capturing a frame observe writes to it.
  void assign(const std::string& name, value::Value assigned) {
    for (auto* frame = this; frame != nullptr; frame = frame->parent_.get()) {
      auto existing = frame->bindings_.find(name);
      if (existing != frame->bindings_.end()) {
        existing->second = std::move(assigned);
        return;
      }
    }
    define(name, std::move(assigned));
  }

 private:
  std::shared_ptr<Environment> parent_;
  std::unordered_map<std::string, value::Value> bindings_;
  std::unordered_set<std::string> prelude_sources_;
  // One recorded unit declaration; the weak stratum handle never extends its lifetime.
  struct UnitDeclaration {
    bool sourced = false;
    bool variadic = false;
    std::weak_ptr<const value::Closure> stratum;
  };
  std::map<std::pair<std::string, std::size_t>, UnitDeclaration> unit_declarations_;
};

using EnvPtr = std::shared_ptr<Environment>;

}  // namespace genia::evaluator
