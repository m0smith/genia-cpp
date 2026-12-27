// Native scheduling tests for private R25 causal accounting, not new semantics.
#include <barrier>
#include <chrono>
#include <future>
#include <iostream>
#include <source_location>
#include <stdexcept>

// Only the publishing thread arms this signal, immediately before its write.
static thread_local std::promise<void>* publication = nullptr;
#define GENIA_TEST_BEFORE_PUBLICATION() \
  if (publication) publication->set_value()
#include "../src/process.hpp"

using genia::value::Cell;
using genia::value::Process;
using genia::value::stage_cell_send;
using genia::value::Value;

namespace {
// Construct a small exact Integer for native state assertions.
Value number(unsigned n) { return Value::make_integer(genia::bignum::Integer::from_u64(n)); }
}  // namespace

// Read exactly the predicate used by await_idle while dispatch is causally paused.
// This avoids timing assertions about whether a separate waiter was scheduled.
namespace genia::value {
// Test-only inspection of the local and shared wait predicates.
struct CellQuiescenceProbe {
  // Inspect the exact shared barrier predicate, without scheduling a waiter.
  static bool globally_settled() {
    // Read the shared predicate under the same mutex as the barrier.
    std::lock_guard lock(R25Quiescence::mutex_);
    return R25Quiescence::pending_ == 0;
  }

  // Wait for destruction to request termination while its worker is gated.
  // The test retains the raw address only until it releases that worker.
  static void await_termination(Cell& cell) {
    std::unique_lock lock(cell.mutex_);
    cell.condition_.wait(lock, [&] { return cell.terminate_; });
  }

  // Read the Cell local wait predicate while its committed action is gated.
  static bool settled(const Cell& cell) {
    std::lock_guard lock(cell.mutex_);
    return cell.accepted_ == cell.completed_;
  }
};
}  // namespace genia::value

namespace genia::value {
// Observe precisely the local wait predicate while dispatch is held by a promise.
struct ProcessQuiescenceProbe {
  // Read the Process local predicate while its committed action is gated.
  static bool settled(const Process& process) {
    std::lock_guard lock(process.mutex_);
    return process.accepted_ == process.completed_;
  }
};
}  // namespace genia::value

namespace {
// Main-thread-only counters for this standalone native regression executable.
unsigned assertions = 0;
unsigned failures = 0;

// Nonfatal check: a paused-action failure must still release the worker gate.
void check(bool condition, std::source_location where = std::source_location::current()) {
  ++assertions;
  if (!condition) {
    ++failures;
    std::cerr << where.function_name() << ":" << where.line() << ": check failed\n";
  }
}

// Preserve the caller location for negative predicate assertions.
void check_false(bool condition, std::source_location where = std::source_location::current()) {
  check(!condition, where);
}

// Admission prerequisites fail before a worker can be waiting on a test gate.
void require(bool condition, std::source_location where = std::source_location::current()) {
  check(condition, where);
  if (!condition) throw std::runtime_error("test admission failed");
}
}  // namespace

// R25 Process stays outstanding through every committed action.
void paused_process_dispatch() {
  std::promise<void> entered, release;
  auto gate = release.get_future().share();
  auto target = Cell::create(number(0));
  auto process = Process::create([&](const Value&) {
    stage_cell_send([&] { target->send([](const Value&) { return number(1); }); });
    stage_cell_send([&, gate] {
      entered.set_value();
      gate.wait();
      target->send([](const Value&) { return number(2); });
    });
    return std::optional<Value>(number(0));
  });
  require(process->send(number(0)));
  entered.get_future().wait();
  check_false(genia::value::ProcessQuiescenceProbe::settled(*process));
  check_false(genia::value::CellQuiescenceProbe::globally_settled());
  release.set_value();
  Process::await_all_idle();
  check(target->get()->integer.to_decimal_string() == "2");
}

// R25 causal barrier follows alternating new Cell and Process targets.
void alternating_targets() {
  // Each callback admits the next target before retiring itself. Targets
  // may be created after the wait starts; a registry snapshot cannot suffice.
  std::vector<std::shared_ptr<Cell>> cells;
  std::vector<std::shared_ptr<Process>> processes;
  auto result = std::make_shared<genia::value::Ref>(number(0));
  std::function<void(unsigned)> launch;
  launch = [&](unsigned remaining) {
    if (remaining == 0) {
      result->set(number(42));
      return;
    }
    if (remaining % 2 == 0) {
      auto cell = Cell::create(number(0));
      cells.push_back(cell);
      cell->send([&, remaining](const Value&) {
        stage_cell_send([&, remaining] { launch(remaining - 1); });
        return number(1);
      });
    } else {
      auto process = Process::create([&, remaining](const Value&) {
        stage_cell_send([&, remaining] { launch(remaining - 1); });
        return std::optional<Value>(number(1));
      });
      processes.push_back(process);
      process->send(number(0));
    }
  };
  launch(12);
  Cell::await_all_idle();
  check(result->get().integer.to_decimal_string() == "42");
  check(cells.size() == 6);
  check(processes.size() == 6);
}

// R25 stale failed and stopped generations retire exactly their work.
void stale_restart_and_stop() {
  std::promise<void> entered, release;
  auto gate = release.get_future().share();
  auto target = Cell::create(number(10));
  auto parent = Cell::create(number(0));
  require(parent->send([&, gate](const Value&) -> std::optional<Value> {
    stage_cell_send([&] { target->send([](const Value&) { return number(999); }); });
    entered.set_value();
    gate.wait();
    throw std::runtime_error("private stale error");
  }));
  entered.get_future().wait();
  require(parent->send([](const Value&) { return number(999); }));
  parent->restart(number(20));
  require(parent->send([](const Value&) { return number(21); }));
  parent->stop();
  release.set_value();
  Cell::await_all_idle();
  check(parent->get()->integer.to_decimal_string() == "21");
  check(parent->status() == Cell::Status::Stopped);
  check_false(parent->error().has_value());
  check(target->get()->integer.to_decimal_string() == "10");
}

// R25 discarded Process transaction cannot admit descendants.
void process_failure_rollback() {
  std::promise<void> entered, release;
  auto gate = release.get_future().share();
  auto target = Cell::create(number(10));
  auto process = Process::create([&, gate](const Value&) -> std::optional<Value> {
    stage_cell_send([&] { target->send([](const Value&) { return number(999); }); });
    entered.set_value();
    gate.wait();
    throw std::runtime_error("private handler error");
  });
  require(process->send(number(0)));
  entered.get_future().wait();
  require(process->send(number(1)));
  release.set_value();
  Cell::await_all_idle();
  check(process->failed());
  check(process->error() == "process handler failed");
  check_false(process->send(number(2)));
  check(target->get()->integer.to_decimal_string() == "10");
}

// R25 committed self-send runs without holding the Cell lock.
void cell_self_send() {
  auto cell = Cell::create(number(0));
  require(cell->send([&](const Value&) {
    stage_cell_send([&] { cell->send([](const Value&) { return number(2); }); });
    return number(1);
  }));
  Cell::await_all_idle();
  check(cell->get()->integer.to_decimal_string() == "2");
}

// R25 paused committed action remains outstanding.
void paused_cell_dispatch() {
  std::promise<void> entered;
  std::promise<void> release;
  auto gate = release.get_future().share();
  auto target = Cell::create(number(10));
  auto parent = Cell::create(number(0));
  require(parent->send([&](const Value&) {
    genia::value::stage_cell_send([&, gate] {
      entered.set_value();
      gate.wait();
      target->send([](const Value&) { return std::optional<Value>(number(15)); });
    });
    return std::optional<Value>(number(1));
  }));
  entered.get_future().wait();
  check(parent->get()->integer.to_decimal_string() == "1");
  check(target->get()->integer.to_decimal_string() == "10");
  check_false(genia::value::CellQuiescenceProbe::settled(*parent));
  check_false(genia::value::CellQuiescenceProbe::globally_settled());
  release.set_value();
  Cell::await_all_idle();
  check(target->get()->integer.to_decimal_string() == "15");
}

// Last release must drain the queued update after the active worker resumes.
void destruction_retires_queue() {
  std::promise<void> entered, release;
  auto gate = release.get_future().share();
  auto cell = Cell::create(number(0));
  require(cell->send([&, gate](const Value&) {
    entered.set_value();
    gate.wait();
    return number(1);
  }));
  entered.get_future().wait();
  bool queued_ran = false;
  require(cell->send([&](const Value&) {
    queued_ran = true;
    return number(99);
  }));
  auto* address = cell.get();
  std::thread destroyer([owner = std::move(cell)]() mutable { owner.reset(); });
  genia::value::CellQuiescenceProbe::await_termination(*address);
  check_false(genia::value::CellQuiescenceProbe::globally_settled());
  release.set_value();
  destroyer.join();
  Cell::await_all_idle();
  check(queued_ran);
  check(genia::value::CellQuiescenceProbe::globally_settled());
}

// Hold a real ticketed dispatch open after the target accepted a send.
// The target announces its read before the main thread checks for early completion.
void staged_reader(bool fail) {
  using namespace std::chrono_literals;
  // Simulate a Genia run, classifying the injected dispatch exception as a raise.
  genia::value::WorkerRun run(
      [](std::exception_ptr) { return std::optional<std::string>("test failure"); });
  auto parent = Cell::create(number(0));
  auto child = Cell::create(number(100));
  std::promise<void> started, release;
  std::promise<Value> observed;
  auto result = observed.get_future();
  auto gate = release.get_future().share();
  require(parent->send([&](const Value&) {
    stage_cell_send([&] {
      child->send([&](const Value&) {
        started.set_value();
        auto seen = parent->get().value();
        observed.set_value(seen);
        return seen;
      });
    });
    stage_cell_send([&, gate] {
      gate.wait();
      if (fail) throw std::runtime_error("dispatch");
    });
    return number(5);
  }));
  started.get_future().wait();
  check(result.wait_for(25ms) == std::future_status::timeout);
  release.set_value();
  Cell::await_all_idle();
  check(result.get().integer.to_decimal_string() == (fail ? "0" : "5"));
  check(run.supported() == !fail);
}

// Stop and restart serialize with publication, including the generation change.
void staged_control(bool restart) {
  using namespace std::chrono_literals;
  // Use the deferred publication path used by Genia submissions.
  genia::value::WorkerRun run(
      [](std::exception_ptr) { return std::optional<std::string>("test failure"); });
  auto cell = Cell::create(number(0));
  std::promise<void> entered, release, started;
  auto gate = release.get_future().share();
  require(cell->send([&](const Value&) {
    stage_cell_send([&, gate] {
      entered.set_value();
      gate.wait();
    });
    return number(5);
  }));
  entered.get_future().wait();
  auto control = std::async(std::launch::async, [&] {
    started.set_value();
    if (restart)
      cell->restart(number(9));
    else
      cell->stop();
  });
  started.get_future().wait();
  check(control.wait_for(25ms) == std::future_status::timeout);
  release.set_value();
  control.get();
  cell->await_idle();
  check(cell->get()->integer.to_decimal_string() == (restart ? "9" : "5"));
  check(cell->status() == (restart ? Cell::Status::Ready : Cell::Status::Stopped));
  check(!cell->error());
}

// Both cells reach dispatch together and enqueue on each other without lock inversion.
void reciprocal_dispatch() {
  // Track both roots and all staged child admissions.
  genia::value::WorkerRun run(
      [](std::exception_ptr) { return std::optional<std::string>("test failure"); });
  auto a = Cell::create(number(0));
  auto b = Cell::create(number(0));
  std::barrier ready(2);
  for (auto parent : {a, b}) {
    auto target = parent == a ? b : a;
    require(parent->send([&, target](const Value&) {
      stage_cell_send([&, target] {
        ready.arrive_and_wait();
        target->send([](const Value&) { return number(8); });
      });
      return number(5);
    }));
  }
  Cell::await_all_idle();
  check(a->get()->integer.to_decimal_string() == "8");
  check(b->get()->integer.to_decimal_string() == "8");
}

// The last handle joins this child. Its worker must be able to inspect
// the retiring owner before returning, even during destruction. Borrow the
// parent only through inspect(): main owns it until await_all_idle returns.
// Callback destruction can follow idle accounting and must not join the
// parent worker from the child it is already joining.
Value joined_child(std::function<void()> inspect) {
  auto child = Cell::create(number(0));
  std::promise<void> entered;
  auto started = entered.get_future();
  require(child->send([address = child.get(), inspect, &entered](const Value&) {
    entered.set_value();
    genia::value::CellQuiescenceProbe::await_termination(*address);
    inspect();
    return number(1);
  }));
  started.wait();
  return Value::make_cell(std::move(child));
}

// Drop the sole child handle from a cell's state or its discarded queue.
void retire_cell(bool restart, bool queued) {
  auto parent = Cell::create(number(0));
  auto child = joined_child([parent = parent.get()] { parent->status(); });
  if (!queued) {
    parent->backing_state()->set(std::move(child));
    if (restart)
      parent->restart(number(2));
    else
      require(parent->send([](const Value&) { return number(2); }));
  } else {
    std::promise<void> release;
    auto gate = release.get_future().share();
    require(parent->send([gate](const Value&) -> std::optional<Value> {
      gate.wait();
      return std::nullopt;
    }));
    require(parent->send([item = std::move(child)](const Value&) { return item; }));
    if (restart) parent->restart(number(2));
    release.set_value();
  }
  Cell::await_all_idle();
  check((parent->status() == Cell::Status::Failed) == (queued && !restart));
}

// A failed process discards the only handle to a child that observes it.
void retire_process() {
  std::promise<void> release;
  auto gate = release.get_future().share();
  auto parent = Process::create([gate](const Value&) -> std::optional<Value> {
    gate.wait();
    return std::nullopt;
  });
  require(parent->send(number(0)));
  require(parent->send(joined_child([parent = parent.get()] { parent->alive(); })));
  release.set_value();
  Process::await_all_idle();
  check(parent->failed());
}

// Gate the worker until its only handle is in the active item, a discarded
// item, or a Ref cleared by the callback or by staged dispatch. Waiting for
// thread exit catches hangs even when causal accounting already reached zero.
void self_release(bool process, const std::string& mode) {
  using genia::value::Ref;
  auto owner = std::make_shared<Ref>();
  std::promise<void> release, exited;
  auto gate = release.get_future().share();
  auto done = exited.get_future();
  auto callback = [gate, owner, mode, &exited](const Value&) -> std::optional<Value> {
    gate.wait();
    exited.set_value_at_thread_exit();
    if (mode == "discard") return std::nullopt;
    if (mode == "ref") owner->set(number(7));
    if (mode == "dispatch") stage_cell_send([owner] { owner->set(number(7)); });
    return number(42);
  };
  if (process) {
    auto target = Process::create(callback);
    auto handle = Value::make_process(target);
    if (mode == "ref" || mode == "dispatch") owner->set(handle);
    require(target->send(mode == "active" ? handle : number(1)));
    if (mode == "discard") require(target->send(handle));
  } else {
    auto target = Cell::create(number(0));
    if (mode == "ref" || mode == "dispatch") owner->set(Value::make_cell(target));
    if (mode == "active")
      require(target->send([target, callback](const Value& v) { return callback(v); }));
    else
      require(target->send(callback));
    if (mode == "discard") require(target->send([target](const Value&) { return number(1); }));
  }
  release.set_value();
  done.get();
  check(genia::value::CellQuiescenceProbe::globally_settled());
  if (owner->is_set()) check(owner->get().integer.to_decimal_string() == "7");
}

// The replacement drops the last cell handle. Its worker reads the same ref
// only once destruction has started, forcing the join to overlap that read.
void retire_ref(bool update) {
  genia::value::Ref owner;
  auto cell = Cell::create(number(0));
  owner.set(Value::make_cell(cell));
  std::promise<void> started;
  bool observed = false;
  require(cell->send([&, weak = std::weak_ptr<Cell>(cell)](const Value&) {
    started.set_value();
    while (!weak.expired()) std::this_thread::yield();
    observed = owner.get().boolean;
    return number(1);
  }));
  started.get_future().wait();
  cell.reset();
  if (update)
    owner.update([](const Value&) { return Value::make_boolean(true); });
  else
    owner.set(Value::make_boolean(true));
  // The off-worker join synchronizes the callback's write.
  check(observed);
}

// Hold the backing ref in an updater until the other thread reaches the
// publication lock. Reading status must not wait for that same publication.
void publication_order(const std::string& mode) {
  genia::value::WorkerRun run(
      [](std::exception_ptr) { return std::optional<std::string>("test failure"); });
  auto cell = Cell::create(number(1));
  std::promise<void> ready, release, publishing;
  auto gate = release.get_future().share();
  std::thread control;
  if (mode == "restart-order") {
    control = std::thread([&] {
      publication = &publishing;
      ready.set_value();
      gate.wait();
      cell->restart(number(5));
    });
  } else {
    require(cell->send([&](const Value&) {
      publication = &publishing;
      ready.set_value();
      gate.wait();
      if (mode == "staged-order") stage_cell_send([] {});
      return number(5);
    }));
  }
  ready.get_future().wait();
  cell->backing_state()->update([&](const Value& current) {
    release.set_value();
    publishing.get_future().wait();
    check(cell->status() == Cell::Status::Ready);
    return current;
  });
  if (control.joinable()) control.join();
  cell->await_idle();
  check(cell->get()->integer.to_decimal_string() == "5");
}

// Exercise the adversarial schedules; CTest supplies the hang guard, not semantics.
int main(int argc, char** argv) {
  try {
    if (argc == 3) {
      self_release(std::string(argv[1]) == "process", argv[2]);
      return failures == 0 ? 0 : 1;
    }
    if (argc == 2) {
      const std::string mode = argv[1];
      if (mode.ends_with("-order")) {
        for (int i = 0; i < 10; ++i) publication_order(mode);
      } else if (mode == "ref-set" || mode == "ref-update") {
        for (int i = 0; i < 10; ++i) retire_ref(mode == "ref-update");
      } else if (mode == "process")
        retire_process();
      else
        retire_cell(mode.starts_with("restart"), mode.ends_with("queue"));
      return failures == 0 ? 0 : 1;
    }
    staged_reader(false);
    staged_reader(true);
    staged_control(false);
    staged_control(true);
    reciprocal_dispatch();
    paused_process_dispatch();
    alternating_targets();
    stale_restart_and_stop();
    process_failure_rollback();
    cell_self_send();
    paused_cell_dispatch();
    destruction_retires_queue();
  } catch (const std::exception& error) {
    std::cerr << error.what() << "\n";
    return 1;
  }
  std::cout << "12 quiescence schedules, " << assertions << " assertions, " << failures
            << " failures\n";
  return failures == 0 ? 0 : 1;
}
