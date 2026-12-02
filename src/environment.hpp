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

#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "value.hpp"

namespace genia::evaluator {

// Own local bindings, retain the parent scope and record successful root
// prelude loads. Lookup borrows no storage and never evaluates source.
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
};

using EnvPtr = std::shared_ptr<Environment>;

}  // namespace genia::evaluator
