// Shared refusal state for one command or scripted REPL session.
#pragma once
#include <exception>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>

#include "runtime_io.hpp"

namespace genia::value {
// Each accepted item retains its sender's state through staged dispatch.
// Background work may outlive the submitting thread or its evaluation.
class WorkerRun {
 public:
  // Recognize language exceptions without converting unknown host faults.
  using Classifier = std::optional<std::string> (*)(std::exception_ptr);

  // Synchronize snapshots with publication before entity failure is visible.
  struct Ticket {
    Classifier language_raise_;
    const std::string source_name = runtime_io::g_source_name;
    std::mutex mutex_;
    std::string stdout_text;
    bool closed = false;
    std::stop_source cancellation_;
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
  ~WorkerRun() {
    current_ = previous_;
    // Even refused runs can leave an endless worker behind.
    std::lock_guard lock(state_->mutex_);
    state_->closed = true;
  }

  // Append one complete line in execution order, before any later ref handoff.
  // A late worker cannot append to a finished run or the next run on its thread.
  static void write_line(const std::string& text) {
    if (!current_) return;
    std::lock_guard lock(current_->mutex_);
    if (!current_->closed) current_->stdout_text += text + "\n";
  }

  // Close capture without waiting for workers. Unobserved background prints
  // racing this boundary may be omitted, never reordered after auto-display.
  std::string finish_output() {
    std::lock_guard lock(state_->mutex_);
    state_->closed = true;
    return std::move(state_->stdout_text);
  }

  // Nested evaluations participate in their existing root boundary.
  static bool active() { return current_ != nullptr; }

  // Capture the sending context, absent for native-only queues.
  static std::shared_ptr<Ticket> admit() { return current_; }

  // Install the sender's state for the callback and any nested sends.
  struct Activation {
    std::shared_ptr<Ticket> previous = current_;
    std::string previous_source;
    // Reuse the same state even when the target predates this run.
    explicit Activation(const std::shared_ptr<Ticket>& item) {
      if (item) {
        previous_source = item->source_name;
        runtime_io::g_source_name.swap(previous_source);
      }
      current_ = item;
    }
    // Release the worker's reference between messages.
    ~Activation() {
      if (current_) runtime_io::g_source_name.swap(previous_source);
      current_ = previous;
    }
  };

  // Only callback raises have a supported entity-local failure path.
  enum class Phase { Callback, Dispatch };

  // Publish dispatch refusal before retirement. Always classify exceptions
  // first so unknown faults reach the submitting thread unchanged. Return the
  // portable text only for a recognized callback raise.
  static std::optional<std::string> failed(std::exception_ptr error = nullptr,
                                           Phase phase = Phase::Callback) {
    auto run = current_;
    if (!run) return std::nullopt;
    try {
      if (error) {
        auto text = run->language_raise_(error);
        if (text && phase == Phase::Callback) return text;
      }
    } catch (...) {
      std::lock_guard lock(run->mutex_);
      if (!run->fault_) run->fault_ = std::current_exception();
    }
    // Notify outside the ticket lock, after storing any internal fault.
    run->cancellation_.request_stop();
    return std::nullopt;
  }

  // Native readers outside a run have no cancellation source.
  static std::stop_token wait_token() {
    return current_ ? current_->cancellation_.get_token() : std::stop_token{};
  }

  // A late unobserved refusal may race this snapshot. A caller that saw
  // failure necessarily checks after publication. Never wait for idle here:
  // a worker can block on an unset ref or send to itself indefinitely.
  bool supported() const {
    // Inspect both fields atomically with respect to worker publication.
    std::lock_guard lock(state_->mutex_);
    if (state_->fault_) std::rethrow_exception(state_->fault_);
    return !state_->cancellation_.stop_requested();
  }
};
}  // namespace genia::value
