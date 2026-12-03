// CPP-5 environment tests exercise the evaluator and its real Cell worker.
#include <barrier>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>

#include "../src/evaluator.hpp"
#include "../src/lowering.hpp"
#include "../src/parser.hpp"

namespace {

using genia::evaluator::EnvPtr;
using genia::value::Cell;
using genia::value::Value;

// Workers can still resolve names while the adapter's main thread exits.
static_assert(std::is_trivially_destructible_v<decltype(genia::cpp5_prelude::math_triggers)>);
static_assert(std::is_trivially_destructible_v<decltype(genia::cpp5_prelude::validation_triggers)>);
static_assert(std::is_trivially_destructible_v<decltype(genia::cpp5_prelude::list_triggers)>);
static_assert(std::is_trivially_destructible_v<decltype(genia::cpp5_prelude::runtime_owned)>);

// Execute a fixture through the regular evaluator in the caller's session.
std::optional<Value> evaluate(const std::string& source, const EnvPtr& env) {
  const auto program = genia::parser::parse_program(source);
  if (!program) throw std::runtime_error("Fixture did not parse");
  const auto ir = genia::lowering::lower_program(*program);
  if (!ir) throw std::runtime_error("Fixture did not lower");
  return genia::evaluator::eval_in_environment(*ir, env);
}

// Require an exact rendered result without running a second evaluation.
void require_value(const std::optional<Value>& result, const std::string& expected) {
  if (!result || genia::render::display(*result) != expected)
    throw std::runtime_error("Expected " + expected);
}

// Check the failure's message and retain the original environment.
void require_error(const std::string& source, const EnvPtr& env, const std::string& message) {
  try {
    evaluate(source, env);
  } catch (const genia::evaluator::StatefulRuntimeError& error) {
    if (error.message == message) return;
    throw std::runtime_error(error.message);
  }
  throw std::runtime_error("Expected " + message);
}

// Start two List lookups together. Both must see the installed declarations.
void concurrent_load(const EnvPtr& env) {
  std::barrier start(2);
  auto cell = Cell::create(Value{});
  cell->send([&](const Value&) {
    start.arrive_and_wait();
    return evaluate("count([1, 2])", env);
  });
  start.arrive_and_wait();
  const auto result = evaluate("reduce((a, b) -> a + b, 0, [1, 2, 3])", env);
  cell->await_idle();
  require_value(result, "6");
  require_value(cell->get(), "2");
}

// Two sessions load independently, and an interrupted List load keeps its
// committed prefix while a genuine later trigger retries from the beginning.
void concurrent_recovery(const EnvPtr& env) {
  evaluate("append(a, b) = 0; 1", env);
  require_error("count([1])", env, "Duplicate function definition: append/2");
  std::barrier start(2);
  auto cell = Cell::create(Value{});
  cell->send([&](const Value&) {
    start.arrive_and_wait();
    require_error("count([1])", env, "Duplicate function definition: list/0");
    return evaluate("append(1, 2)", env);
  });
  start.arrive_and_wait();
  if (!env->unit_declared_natively("append", 0))
    throw std::runtime_error("Failed load lost its declared prefix");
  require_value(evaluate("append(1, 2)", env), "0");
  cell->await_idle();
  require_value(cell->get(), "0");
}

// The callback updates the captured root while the entry thread loads Math
// and extends an ordinary function group. An existing alias sees the extension.
void concurrent_assignment_and_extension(const EnvPtr& env) {
  evaluate("pi = 7; f(x) = x; alias = f; set_pi(v) = { pi = v; f(v) }", env);
  std::barrier start(2);
  auto cell = Cell::create(Value{});
  cell->send([&](const Value&) {
    start.arrive_and_wait();
    return evaluate("set_pi(8)", env);
  });
  start.arrive_and_wait();
  require_value(evaluate("inc(1)", env), "2");
  evaluate("f(x, y) = x + y", env);
  cell->await_idle();
  require_value(cell->get(), "8");
  require_value(env->lookup("pi"), "8");
  require_value(evaluate("alias(1, 2)", env), "3");
}

// Replacing the last Cell binding joins the worker. That worker must be able
// to read the replacement binding while the caller waits for it to finish.
void replace_cell_binding(const EnvPtr& env) {
  std::barrier start(2);
  auto cell = Cell::create(Value{});
  env->define("drop", Value::make_cell(cell));
  const std::weak_ptr<Cell> owner = cell;
  bool observed_replacement = false;
  cell->send([&](const Value& state) {
    start.arrive_and_wait();
    while (!owner.expired()) std::this_thread::yield();
    const auto replacement = env->lookup("drop");
    observed_replacement = replacement && replacement->kind == genia::value::Kind::Boolean;
    return std::optional<Value>(state);
  });
  cell.reset();
  start.arrive_and_wait();
  env->assign("drop", Value::make_boolean(true));
  if (!observed_replacement) throw std::runtime_error("Worker did not read the replacement");
}

}  // namespace

// Repeated fresh roots keep the tests independent of previous unit loads.
int main() {
  try {
    for (int attempt = 0; attempt < 64; ++attempt) {
      concurrent_load(genia::evaluator::new_session_environment());
      concurrent_recovery(genia::evaluator::new_session_environment());
      concurrent_assignment_and_extension(genia::evaluator::new_session_environment());
    }
    replace_cell_binding(genia::evaluator::new_session_environment());
  } catch (const genia::evaluator::StatefulRuntimeError& error) {
    std::cerr << error.message << '\n';
    return 1;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
