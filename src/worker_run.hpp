// Shared refusal state for one command or scripted REPL session.
#pragma once
#include <exception>
#include <memory>
#include <mutex>

namespace genia::value {
// Each accepted item retains its sender's state through staged dispatch.
// Background work may outlive the submitting thread or its evaluation.
class WorkerRun {
 public:
  // Recognize language exceptions without converting unknown host faults.
  using Classifier = bool (*)(std::exception_ptr);

  // Synchronize snapshots with publication before entity failure is visible.
  struct Ticket {
    Classifier language_raise_;
    std::mutex mutex_;
    bool refused_ = false;
    std::exception_ptr fault_;
    // Install the classifier before the first admission.
    explicit Ticket(Classifier classifier) : language_raise_(classifier) {}
  };

 private:
  inline static thread_local std::shared_ptr<Ticket> current_;
  std::shared_ptr<Ticket> previous_ = current_;
  std::shared_ptr<Ticket> state_;

 public:
  // Push an independent boundary even when another run is active.
  explicit WorkerRun(Classifier classifier) : state_(std::make_shared<Ticket>(classifier)) {
    current_ = state_;
  }
  // Restore the enclosing context without joining workers.
  ~WorkerRun() { current_ = previous_; }

  // Nested evaluations participate in their existing root boundary.
  static bool active() { return current_ != nullptr; }

  // Capture the sending context, absent for native-only queues.
  static std::shared_ptr<Ticket> admit() { return current_; }

  // Install the sender's state for the callback and any nested sends.
  struct Activation {
    std::shared_ptr<Ticket> previous = current_;
    // Reuse the same state even when the target predates this run.
    explicit Activation(const std::shared_ptr<Ticket>& item) { current_ = item; }
    // Release the worker's reference between messages.
    ~Activation() { current_ = previous; }
  };

  // Publish before entity failure becomes observable. Only recognized language
  // raises are local failures. Unknown faults travel back to the submitting thread.
  static void failed(std::exception_ptr error = nullptr) {
    auto run = current_;
    if (!run) return;
    try {
      if (error && run->language_raise_(error)) return;
    } catch (...) {
      std::lock_guard lock(run->mutex_);
      if (!run->fault_) run->fault_ = std::current_exception();
      return;
    }
    std::lock_guard lock(run->mutex_);
    run->refused_ = true;
  }

  // A late unobserved refusal may race this snapshot. A caller that saw
  // failure necessarily checks after publication. Never wait for idle here:
  // a worker can block on an unset ref or send to itself indefinitely.
  bool supported() const {
    // Inspect both fields atomically with respect to worker publication.
    std::lock_guard lock(state_->mutex_);
    if (state_->fault_) std::rethrow_exception(state_->fault_);
    return !state_->refused_;
  }
};
}  // namespace genia::value
