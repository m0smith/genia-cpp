// Keep R25 worker memory alive independently of public handle lifetime.
#pragma once

#include <memory>
#include <mutex>
#include <thread>
#include <utility>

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
  // Dropping the last public handle requests termination even though the
  // worker retains storage until run() returns and retires its active item.
  static std::shared_ptr<Entity> start(Initial initial) {
    auto storage = std::make_shared<WorkerStorage>(std::move(initial));
    auto* target = &storage->entity;
    target->worker_ = std::thread([storage] { storage->entity.run(); });
    return std::shared_ptr<Entity>(target, [storage](Entity* owner) mutable {
      {
        // Release the entity mutex before joining a finishing callback.
        std::lock_guard lock(owner->mutex_);
        owner->terminate_ = true;
      }
      owner->condition_.notify_all();
      if (owner->worker_.get_id() == std::this_thread::get_id())
        owner->worker_.detach();
      else
        owner->worker_.join();
      // Weak public handles must not prolong storage lifetime.
      storage.reset();
    });
  }
};
}  // namespace genia::value
