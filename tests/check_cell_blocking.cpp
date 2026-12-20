// Run the shared-ref schedule in an isolated executable with a CTest timeout.
#include <atomic>
#include <future>
#include <iostream>

// Signal exactly when the reader enters an unset Ref wait, without polling.
static std::promise<void> waiting;
static std::atomic<bool> armed{false};

// Ignore control reads and any later reads by the cell worker.
static void signal_wait() {
  if (armed.exchange(false)) waiting.set_value();
}
#define GENIA_TEST_UNSET_READ() ::signal_wait()
#include "../src/engine.hpp"

namespace {
// Execute a submission in the same environment, retaining the original bindings.
auto evaluate(const genia::evaluator::EnvPtr& env, const std::string& source) {
  auto program = genia::parser::parse_program(source).value();
  auto ir = genia::lowering::lower_program(program).value();
  return genia::evaluator::eval_in_environment(ir, env).value();
}

// Replace the two scheduling delays with a reader barrier and sender retirement.
// Only the sender can finish before the main thread initializes the shared Ref.
bool shared_ref(bool reader) {
  using namespace genia;
  auto env = evaluator::new_session_environment();
  evaluate(env, "r = ref()\nb = cell_with_state(r)\na = cell(0)");
  if (reader) {
    armed = true;
    evaluate(env, "p = spawn((m) -> cell_get(b))\nsend(p, 1)");
    waiting.get_future().wait();
  }
  evaluate(env, "cell_send(a, (n) -> { cell_send(b, (m) -> m + 1)\n 5 })");
  env->lookup("a")->cell->await_idle();
  auto result = evaluate(env, "x = cell_get(a)\nref_set(r, 10)\nx");
  value::Cell::await_all_idle();
  return render::display(result) == "5" && render::display(evaluate(env, "cell_get(b)")) == "11";
}
}  // namespace

// Run the control first so a timeout identifies the blocking-reader case.
int main() {
  if (!shared_ref(false)) return 1;
  std::cout << "No-reader control passed" << std::endl;
  return shared_ref(true) ? 0 : 1;
}
