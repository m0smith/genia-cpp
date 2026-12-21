// C++ R25 Ref realization: synchronized optional storage with blocking reads
// and serialized callback replacement. Native mutex/condition choices do not
// define Genia semantics; callers retain ownership for the duration of an operation.
#pragma once

#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <utility>

#include "flow.hpp"
#include "value.hpp"
#include "worker_run.hpp"

namespace genia::value {

// Shared through opaque Genia Ref values; copies of a handle retain entity identity.
// Stored Value copies preserve their own nested handle ownership, not deep snapshots.
// No timeout, fairness or same-Ref callback re-entry guarantee is provided.
class Ref {
 public:
  // Construct unset storage; get/update wait until a setter supplies a value.
  Ref() = default;
  // Construct set storage owning the initial Value, including nested handles.
  explicit Ref(Value initial) : value_(std::move(initial)) {}

  // Block until set or the current run refuses work. Cancellation interrupts
  // only that run's unset reads, leaving the shared Ref and other readers intact.
  // Copy/allocation exceptions propagate; this does not consume or unset storage.
  Value get() const {
    // Release the mutex during the unset wait; protect the subsequent value access.
    std::unique_lock lock(mutex_);
#ifdef GENIA_TEST_UNSET_READ
    // Only the standalone blocking test instruments this wait.
    if (!value_) GENIA_TEST_UNSET_READ();
#endif
    if (!condition_.wait(lock, WorkerRun::wait_token(), [this] { return value_.has_value(); }))
      throw UnsupportedError{};
    return *value_;
  }

  // Replace storage under lock, wake blocked readers/updaters, and return the
  // supplied Value copy. This also initializes an unset Ref; copy failures propagate.
  Value set(Value replacement) {
    Value result = replacement;
    // The returned old value is destroyed after publication unlocks.
    replace_cell_state(std::move(replacement));
    return result;
  }

  // Snapshot presence without waiting or observing the stored Value contents.
  bool is_set() const {
    // Read presence consistently with setter/update writes.
    std::lock_guard lock(mutex_);
    return value_.has_value();
  }

  // Wait until set, invoke updater once under the exclusive lock, then store and
  // return its replacement. Keep callbacks fast and do not re-enter this Ref:
  // the mutex is non-recursive. Callback exceptions propagate without replacement;
  // any external effects already performed by the callback are not rolled back.
  Value update(const std::function<Value(const Value&)>& updater) {
    // Release while awaiting initialization, then hold throughout updater and commit.
    std::unique_lock lock(mutex_);
    // Cell publications announced before taking their cell mutex must finish
    // before a callback can hold this lock and inspect one of those cells.
    // As in get(), refusal interrupts a blocked wait without changing the ref.
    if (!condition_.wait(lock, WorkerRun::wait_token(),
                         [this] { return value_.has_value() && publications_ == 0; }))
      throw UnsupportedError{};
    Value replacement = updater(*value_);
    // Copy before displacing storage. A failed copy leaves the old value intact.
    Value stored = replacement;
    auto retired = std::move(value_);
    value_ = std::move(stored);
    lock.unlock();
    condition_.notify_all();
    return replacement;
  }

 private:
  friend class Cell;

  // Admit cell writers before they lock their cell. Multiple cells can share
  // a ref. No mutex is held across staged dispatch and direct reads still race
  // publication. The owning cell keeps this ref alive throughout the reservation.
  struct Publication {
    Ref& ref;
    // An active updater finishes first, with the cell still free for inspection.
    explicit Publication(Ref& owner) : ref(owner) {
#ifdef GENIA_TEST_BEFORE_PUBLICATION
      GENIA_TEST_BEFORE_PUBLICATION();
#endif
      std::lock_guard lock(ref.mutex_);
      ++ref.publications_;
    }
    // Each reservation owns exactly one counter increment.
    Publication(const Publication&) = delete;
    // Release after dropping the cell lock, including stale and failed commits.
    ~Publication() {
      {
        std::lock_guard lock(ref.mutex_);
        --ref.publications_;
      }
      ref.condition_.notify_all();
    }
  };

  // Publish under the Ref lock but transfer the displaced value to the
  // caller. Its last handle may join a worker that needs either lock.
  std::optional<Value> replace_cell_state(Value replacement) {
    std::optional<Value> retired;
    {
      // Serialize with Ref updates as for set(), including initialization.
      std::lock_guard lock(mutex_);
      retired = std::move(value_);
      value_ = std::move(replacement);
    }
    condition_.notify_all();
    return retired;
  }

  size_t publications_ = 0;
  mutable std::mutex mutex_;
  mutable std::condition_variable_any condition_;
  std::optional<Value> value_;
};

}  // namespace genia::value
