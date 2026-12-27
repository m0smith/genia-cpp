// C++ R25 Cell realization: FIFO worker updates over a shared Ref, generation
// isolation on restart, and transaction-local staging of nested sends.
// These native helpers use bool/optional sentinels; the evaluator supplies the
// Genia-facing failure boundary. Thread/lock/registry choices are host-local.
#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "r25_quiescence.hpp"
#include "ref.hpp"
#include "worker_run.hpp"
#include "worker_storage.hpp"

namespace genia::value {

// Borrowed transaction buffer, valid only during the active worker callback.
inline thread_local std::vector<std::function<void()>>* g_cell_staged_sends = nullptr;
// Private evidence-fixture switch; ordinary evaluation leaves it disabled.
inline thread_local bool g_r25_fixture_enabled = false;

// Move an action into the active worker transaction, returning true if staged.
// With no transaction return false and leave execution to the caller. Allocation
// errors propagate; this helper does not invoke the action. Target lifetime
// follows the action captures held by the transaction buffer.
inline bool stage_cell_send(std::function<void()> action) {
  if (g_cell_staged_sends == nullptr) return false;
  g_cell_staged_sends->push_back(std::move(action));
  return true;
}

// Shared-identity asynchronous cell owning one worker and a shared backing Ref.
// Accepted updates run FIFO; absent/throwing replacements fail the current
// generation without overwriting its last committed state. Last release
// drains accepted work using independently owned worker storage.
class Cell : public std::enable_shared_from_this<Cell> {
 public:
  // Admission state, not native-thread liveness: stopped/failed workers still wait.
  enum class Status { Ready, Stopped, Failed };
  // Return replacement state, or nullopt for failure; exceptions also fail work.
  using Update = std::function<std::optional<Value>(const Value&)>;

  // Allocate an initialized Ref and start a cell owning that shared state.
  // Allocation/thread-start failures propagate; the caller owns the handle.
  static std::shared_ptr<Cell> create(Value initial) {
    return create_with_state(std::make_shared<Ref>(std::move(initial)));
  }

  // Start a cell sharing the supplied non-null Ref without copying its identity.
  // An unset Ref blocks state reads and the worker until set. Construction may throw.
  static std::shared_ptr<Cell> create_with_state(std::shared_ptr<Ref> state) {
    return WorkerStorage<Cell>::start(std::move(state));
  }

  // Enqueue one update in admission order, returning false if stopped or failed.
  // With raise_failure, a failed Cell raises its cached diagnostic under the admission lock.
  // True means accepted, not completed; the worker owns the moved callback.
  // Queue allocation failures propagate and there is no capacity/backpressure bound.
  bool send(Update update, bool raise_failure = false) {
    // Serialize this admission/state operation with worker commits and restart.
    std::lock_guard lock(mutex_);
    if (raise_failure && status_ == Status::Failed && error_)
      throw FlowError{"Cell has failed: " + *error_};
    if (status_ != Status::Ready) return false;
    queue_.push_back(Work{generation_, std::move(update)});
    ++accepted_;
    R25Quiescence::accept();
    condition_.notify_all();
    return true;
  }

  // A receiver of a staged send enters after committing_ is set, so its
  // publication check cannot finish before the replacement is installed.
  // Release the cell lock before reading a possibly unset shared Ref: a
  // sender or restart may need this lock before the Ref can be initialized.
  // Stopped cells remain readable. Failed cells return nullopt or raise their cached diagnostic
  // with raise_failure.
  std::optional<Value> get(bool raise_failure = false) const {
    {
      // Serialize only the publication and failure checks.
      auto lock = lock_published();
      if (status_ == Status::Failed) {
        if (raise_failure && error_) throw FlowError{"Cell has failed: " + *error_};
        return std::nullopt;
      }
    }
    return state_->get();
  }

  // Direct Ref reads through cell_with_state bypass the Cell commit barrier
  // and can race publication, as on the reference host.
  std::shared_ptr<Ref> backing_state() const { return state_; }
  // Snapshot synchronized admission state without waiting for pending updates.
  Status status() const {
    // Serialize this admission/state operation with worker commits and restart.
    auto lock = lock_published();
    return status_;
  }
  // Copy cached failure text; absent before failure or after restart.
  std::optional<std::string> error() const {
    // Serialize this admission/state operation with worker commits and restart.
    auto lock = lock_published();
    return error_;
  }

  // After any in-progress commit, stop admission but retain queued
  // work for execution. Failed/stopped calls are no-ops; this does not join the worker.
  void stop() {
    // Serialize this admission/state operation with worker commits and restart.
    auto lock = lock_published();
    if (status_ == Status::Ready) status_ = Status::Stopped;
    condition_.notify_all();
  }

  // Install replacement state and reopen admission on the same shared cell.
  // Discard queued old work and invalidate callbacks checked after restart; their
  // results cannot commit state or staged sends. An active Genia commit finishes
  // before the generation changes. Clear cached failure.
  // The owned worker is reused; this is not a general supervision/retry policy.
  std::shared_ptr<Cell> restart(Value new_state) {
    // Declare before the lock so releasing a final handle cannot join
    // another worker under the cell mutex.
    std::deque<Work> discarded;
    std::optional<Value> retired;
    Ref::Publication publication(*state_);
    // Serialize generation and state changes with publication.
    auto lock = lock_published();
    ++generation_;
    completed_ += queue_.size();
    R25Quiescence::complete(queue_.size());
    discarded.swap(queue_);
    retired = state_->replace_cell_state(std::move(new_state));
    status_ = Status::Ready;
    error_.reset();
    idle_.notify_all();
    condition_.notify_all();
    return shared_from_this();
  }

  // Wait without timeout for accepted work to be accounted for as completed or
  // discarded, including committed staged dispatch. Callbacks/actions may block
  // forever. Target work itself is joined by the shared causal evidence barrier.
  // C++ API: do not call from this entity's own callback or staged action; its
  // outstanding work cannot retire until that callback/action finishes, so the
  // wait cannot return. Genia staged actions are send-only.
  void await_idle() const {
    // Release the cell mutex while waiting; recheck counters on every wake.
    std::unique_lock lock(mutex_);
    idle_.wait(lock, [this] { return accepted_ == completed_; });
  }

  // Private evidence barrier shared with Process: includes all causal targets,
  // including entities created by callbacks. No unrelated future producer join.
  // C++ API: do not call from any entity's own callback or staged action; its
  // outstanding work cannot retire until that callback/action finishes, so the
  // shared wait cannot return. Genia staged actions are send-only.
  static void await_all_idle() { R25Quiescence::await_idle(); }

 private:
  friend struct CellQuiescenceProbe;
  friend struct WorkerStorage<Cell>;

  // Return with the mutex held so a new commit cannot start between the
  // predicate and the observation. Send admission must never wait here:
  // two dispatching cells can enqueue on each other or on themselves.
  std::unique_lock<std::mutex> lock_published() const {
    // Release the mutex while the worker dispatches outside the lock.
    std::unique_lock lock(mutex_);
    idle_.wait(lock, [this] { return !committing_; });
    return lock;
  }

  // Queue-owned update paired with its acceptance generation for stale rejection.
  struct Work {
    std::uint64_t generation;
    Update update;
    std::shared_ptr<WorkerRun::Ticket> ticket = WorkerRun::admit();
  };

  // WorkerStorage starts the thread after the backing Ref is installed.
  explicit Cell(std::shared_ptr<Ref> state) : state_(std::move(state)) {}

  // Consume FIFO work outside the cell lock, staging nested sends thread-locally.
  // Nullopt or callback exception fails only current-generation work, clears its
  // queue and preserves state; stale results are discarded even on failure.
  // Commit state under lock, dispatch outside it, then complete the accepted item.
  // Staged dispatch reports faults to the run. Callbacks are not cancelled.
  void run() {
    for (;;) {
      Work work{0, {}, nullptr};
      {
        // Release the cell mutex while waiting for work or termination.
        std::unique_lock lock(mutex_);
        condition_.wait(lock, [this] { return terminate_ || !queue_.empty(); });
        if (terminate_ && queue_.empty()) return;
        work = std::move(queue_.front());
        queue_.pop_front();
      }
      WorkerRun::Activation active(work.ticket);
      std::vector<std::function<void()>> staged;
      g_cell_staged_sends = &staged;
      std::optional<std::string> failure;
      std::optional<Value> replacement;
      try {
        replacement = work.update(state_->get());
        if (!replacement) WorkerRun::failed();
      } catch (...) {
        failure = WorkerRun::failed(std::current_exception());
        replacement.reset();
      }
      g_cell_staged_sends = nullptr;
      // A Genia update must not expose its replacement before a staged
      // send can refuse the run. Native-only updates retain their existing
      // commit point, as do updates with no staged actions.
      const bool defer_state = work.ticket && !staged.empty();
      bool commit_staged = false;
      // Retain displaced handles until the off-lock release section below.
      std::optional<Value> retired;
      std::optional<std::deque<Work>> discarded;
      // A deferred commit must exclude ref_update from before committing_
      // becomes visible through the final write or dispatch failure.
      std::optional<Ref::Publication> publication;
      if (replacement) publication.emplace(*state_);
      {
        // Atomically account for this generation and commit its state or failure.
        std::lock_guard lock(mutex_);
        if (work.generation != generation_) {
          ++completed_;
          R25Quiescence::complete();
        } else if (!replacement.has_value()) {
          status_ = Status::Failed;
          // Native-only queues have no language diagnostic classifier.
          error_ =
              work.ticket ? std::move(failure) : std::optional<std::string>("cell update failed");
          completed_ += 1 + queue_.size();
          R25Quiescence::complete(1 + queue_.size());
          discarded.emplace().swap(queue_);
        } else {
          committing_ = defer_state;
          if (!defer_state) retired = state_->replace_cell_state(std::move(*replacement));
          commit_staged = true;
        }
        idle_.notify_all();
      }
      if (!defer_state) publication.reset();
      if (commit_staged) {
        try {
          for (auto& action : staged) action();
        } catch (...) {
          WorkerRun::failed(std::current_exception(), WorkerRun::Phase::Dispatch);
          commit_staged = false;
        }
        // Retire the parent only after all committed child admissions finish.
        std::lock_guard lock(mutex_);
        if (defer_state && commit_staged && work.generation == generation_)
          retired = state_->replace_cell_state(std::move(*replacement));
        // Release readers on both publication and dispatch refusal.
        committing_ = false;
        ++completed_;
        R25Quiescence::complete();
        idle_.notify_all();
      }
      // Iteration locals release retired handles outside the locks. The
      // worker still owns storage if this releases its last public handle.
    }
  }

  std::shared_ptr<Ref> state_;
  mutable std::mutex mutex_;
  mutable std::condition_variable idle_;
  std::condition_variable condition_;
  std::deque<Work> queue_;
  Status status_ = Status::Ready;
  std::optional<std::string> error_;
  std::uint64_t generation_ = 0;
  std::size_t accepted_ = 0;
  std::size_t completed_ = 0;
  bool committing_ = false;
  bool terminate_ = false;
  std::thread worker_;
};

}  // namespace genia::value
