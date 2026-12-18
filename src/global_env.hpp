// Global environment contents for the E24-2..E24-4 vertical slice.
//
// `print` is bound (by evaluator.hpp's `eval_program`) to an opaque
// placeholder value: referencing it succeeds (so this one real global
// name resolves instead of raising an undefined-name error), but
// nothing in this slice can call it, render it, or otherwise observe
// more than "a value exists" -- verified directly against
// spec/cli/command_mode_basic.yaml's `print 123`, which genia-2026's
// own parser AST confirms lowers to two independent top-level
// statements (a bare `Var("print")` reference whose value is never
// used, followed by the literal `123`), never an actual call to
// `print`.
//
// Genia-source prelude functions are never native C++ reimplementations
// (docs/design/r24/native-primitive-inventory.md, "Explicitly NOT native").
// `src/cpp5_prelude.hpp` is generated from genia-2026's shared prelude
// declarations, with only `@doc`/`@category` metadata removed. It carries
// three bounded source units that load lazily, at the reference autoload
// time, the first time a registered trigger is not found lexically:
//   - math.genia, whole (including `pi = pi`, which rebinds the session's
//     initial host `pi` to itself and so keeps any earlier assignment);
//   - validation.genia, whole;
//   - list.genia, only the `first`, `reduce`, `map`, `map_acc` and `count`
//     declarations, triggered by every name the reference registers for
//     the list unit. The remaining list declarations stay with the
//     existing native functions or remain unsupported, but the loader still
//     walks them in reference order with the reference conflict checks and
//     records them as declared, so a failed load leaves the reference's
//     partial state.
// No prelude function is bound at session start, so ordinary assignment
// never reaches a prelude binding the reference has not yet loaded.
//
// `err(reason[, context])` is deliberately NOT sourced this way. Its
// real prelude definition is `err(..args) = _err(..args)` -- a trivial
// pass-through, exactly like E24-3's map_new/map_put precedent, except
// its wrapper needs a variadic (`..args`) rest parameter this slice does
// not otherwise implement (no pinned evidence needs general varargs
// functions). Per that same precedent, a trivial wrapper that adds no
// logic beyond argument pass-through may be implemented as a native C++
// callable directly (see native_functions.hpp's "err" case) rather than
// justifying a new grammar feature to parse it.
#pragma once

#include <algorithm>
#include <span>
#include <string_view>

#include "cpp5_prelude.hpp"

namespace genia::global_env {

// One loadable unit: its bounded source and every reference declaration in
// order, so the loader can check the declarations it does not source.
struct Unit {
  const char* source;
  std::span<const cpp5_prelude::Declaration> declarations;
};

// Find a unit by its sorted reference triggers. The tables contain only static
// views so a callback can still use them during process teardown.
inline const Unit* autoload_unit(std::string_view name) {
  static constexpr Unit math{cpp5_prelude::math_source, cpp5_prelude::math_declarations};
  static constexpr Unit validation{cpp5_prelude::validation_source,
                                   cpp5_prelude::validation_declarations};
  static constexpr Unit list{cpp5_prelude::list_source, cpp5_prelude::list_declarations};
  if (std::ranges::binary_search(cpp5_prelude::math_triggers, name)) return &math;
  if (std::ranges::binary_search(cpp5_prelude::validation_triggers, name)) return &validation;
  if (std::ranges::binary_search(cpp5_prelude::list_triggers, name)) return &list;
  return nullptr;
}

}  // namespace genia::global_env
