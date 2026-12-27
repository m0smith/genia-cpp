// Check local Cell and Process failure handling and asynchronous send display.
// The private idle fixture synchronizes work; these tests perform no external I/O.
#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <vector>

#include "../src/cell.hpp"
#include "../src/engine.hpp"
#include "../src/process.hpp"
#include "../third_party/catch2/catch.hpp"

using genia::value::Cell;
using genia::value::Process;
using genia::value::Value;

namespace {
Value hardening_integer(std::uint64_t value) {
  return Value::make_integer(genia::bignum::Integer::from_u64(value));
}

// Holds a cell and reports when it is released, for the self-release test.
struct CellOwner {
  std::shared_ptr<Cell> cell;
  std::promise<void> released;
  // Drop the cell first, then report the release.
  ~CellOwner() {
    cell.reset();
    released.set_value();
  }
};
}  // namespace

namespace {
static const auto process_serializes_handlers = [] {
  std::atomic<int> in_flight{0};
  std::atomic<int> maximum{0};
  auto process = Process::create([&](const Value& message) {
    const int current = ++in_flight;
    maximum.store(std::max(maximum.load(), current));
    --in_flight;
    return std::optional<Value>(message);
  });
  for (std::uint64_t i = 0; i < 1000; ++i) REQUIRE(process->send(hardening_integer(i)));
  Process::await_all_idle();
  CHECK(maximum.load() == 1);
};
REGISTER_TEST_CASE(process_serializes_handlers,
                   "R25 Process never invokes one handler concurrently");

static const auto worker_destruction_joins = [] {
  for (std::uint64_t i = 0; i < 200; ++i) {
    auto cell = Cell::create(hardening_integer(i));
    REQUIRE(cell->send([](const Value& state) { return std::optional<Value>(state); }));
    cell->await_idle();
    auto process =
        Process::create([](const Value& message) { return std::optional<Value>(message); });
    REQUIRE(process->send(hardening_integer(i)));
    process->await_idle();
  }
};
REGISTER_TEST_CASE(worker_destruction_joins,
                   "R25 repeated Cell and Process create/destroy joins every worker");

static const auto idle_hook_requires_fixture = [] {
  CHECK_FALSE(genia::engine::try_run("_r25_await_idle()").has_value());
};
REGISTER_TEST_CASE(idle_hook_requires_fixture,
                   "R25 private idle hook is unavailable without its fixture");

static const auto failed_process_send_diagnostic = [] {
  auto result = genia::engine::try_run(
      "p = spawn((_) -> 1 / 0)\n"
      "send(p, 1)\n"
      "_r25_await_idle()\n"
      "send(p, 2)",
      true);
  REQUIRE(result.has_value());
  CHECK(result->stdout_text.empty());
  CHECK(result->stderr_text == "Error: Process has failed: exact division by zero\n");
  CHECK(result->exit_code == 1);
};
REGISTER_TEST_CASE(failed_process_send_diagnostic,
                   "R25 post-failure Process send is a normalized runtime error");

// Inject an empty language error at the native callback boundary. Both workers
// finish before the ticket closes, so their caches can be inspected directly.
static const auto empty_worker_message = [] {
  // Classify callbacks submitted to either entity during this run.
  genia::value::WorkerRun run(genia::evaluator::worker_language_raise);
  auto fail = [](const Value&) -> std::optional<Value> { throw genia::value::FlowError{""}; };
  auto cell = Cell::create(hardening_integer(0));
  auto process = Process::create(fail);
  REQUIRE(cell->send(fail));
  REQUIRE(process->send(hardening_integer(1)));
  Cell::await_all_idle();
  CHECK(cell->error() == "genia.eval.unclassified");
  CHECK(process->error() == "genia.eval.unclassified");
};
REGISTER_TEST_CASE(empty_worker_message, "R25 workers cache the code for an empty language error");

static const auto retired_callback_releases_cell = [] {
  // The callback owns the last reference to its cell, as a Genia lambda does
  // through a captured environment that binds the cell.
  std::promise<void> gate;
  auto opened = gate.get_future().share();
  auto owner = std::make_shared<CellOwner>();
  auto released = owner->released.get_future();
  owner->cell = Cell::create(hardening_integer(0));
  REQUIRE(owner->cell->send([owner, opened](const Value&) {
    opened.wait();
    return std::optional<Value>(hardening_integer(1));
  }));
  owner.reset();
  gate.set_value();
  CHECK(released.wait_for(std::chrono::seconds(10)) == std::future_status::ready);
};
REGISTER_TEST_CASE(
    retired_callback_releases_cell,
    "R25 Cell released by its own retired callback detaches instead of self-joining");

static const auto session_releases_cell_owner = [] {
  // Without a prelude closure keeping the session root alive, a pending
  // callback can own the last reference to the environment that binds its cell.
  for (int run = 0; run < 25; ++run) {
    for (const char* source : {"c = cell(0)\n[cell_send(c, (x) -> x + 1)]",
                               "f() = { c = cell(0); cell_send(c, (x) -> x + 1); 0 }\nf()"}) {
      auto result = genia::engine::try_run(source);
      REQUIRE(result.has_value());
      CHECK(result->exit_code == 0);
    }
  }
};
REGISTER_TEST_CASE(session_releases_cell_owner,
                   "R25 a Cell callback may release the session that binds its cell");

static const auto async_send_option = [] {
  auto cell_result = genia::engine::try_run("c = cell(0)\n[cell_send(c, (x) -> x + 1)]");
  REQUIRE(cell_result.has_value());
  CHECK(cell_result->stdout_text == "[none(\"nil\")]\n");

  auto process_result = genia::engine::try_run("p = spawn((x) -> x)\n[send(p, 1)]");
  REQUIRE(process_result.has_value());
  CHECK(process_result->stdout_text == "[none(\"nil\")]\n");
};
REGISTER_TEST_CASE(async_send_option, "R25 asynchronous sends return the contracted nil Option");

}  // namespace
