// Keep R25 worker memory alive independently of public handle lifetime.
#pragma once

#include <memory>
#include <mutex>
#include <thread>
#include <utility>

#include "config_host.hpp"
#include "worker_run.hpp"

namespace genia::value {
template <class Entity>
// The worker owns storage, never a public handle. Only the public control
// block initializes the entity's enable_shared_from_this (Cell::restart).
struct WorkerStorage {
  Entity entity;

  template <class Initial>
  // Construct the entity completely before its thread can observe it.
  explicit WorkerStorage(Initial initial) : entity(std::move(initial)) {}

  template <class Initial>
  // Start one worker. Allocation or thread creation failures propagate.
  // A run can finish while a Genia callback is blocked. Its worker owns
  // storage until the accepted queue drains. Standalone native callers may
  // borrow callback state and retain the off-worker join guarantee.
  static std::shared_ptr<Entity> start(Initial initial) {
    auto storage = std::make_shared<WorkerStorage>(std::move(initial));
    auto* target = &storage->entity;
    auto fixture =
        config::host.inherit_on_worker_start ? std::optional(config::host) : std::nullopt;
    target->worker_ = std::thread([storage, fixture = std::move(fixture)]() mutable {
      if (fixture) config::host = std::move(*fixture);
      storage->entity.run();
    });
    return std::shared_ptr<Entity>(
        target, [storage, background = WorkerRun::active()](Entity* owner) mutable {
          {
            // Release the entity mutex before joining a finishing callback.
            std::lock_guard lock(owner->mutex_);
            owner->terminate_ = true;
          }
          owner->condition_.notify_all();
          if (background || owner->worker_.get_id() == std::this_thread::get_id())
            owner->worker_.detach();
          else
            owner->worker_.join();
          // Weak public handles must not prolong storage lifetime.
          storage.reset();
        });
  }
};
}  // namespace genia::value
