// Entry declaration metadata for the public runtime bindings installed by
// genia-2026 make_global_env. Reserving an arity does not enable its operation.
#pragma once

#include <optional>
#include <string_view>
#include <unordered_map>

#include "sheet.hpp"

namespace genia::host_bindings {
// All installed groups have positive fixed arities. An empty signature denotes
// a plain value, including callable values that cannot accept new clauses.
struct Binding {
  size_t first = 0;
  size_t second = 0;
  bool handles_none = false;

  // Only groups admit ordinary function declarations.
  bool group() const { return first != 0; }

  // Host records precede every user clause at the same arity.
  bool owns(size_t arity) const { return arity != 0 && (arity == first || arity == second); }
};

// Look up installation metadata without autoloading a prelude or publishing
// a closure. An absent entry follows ordinary lexical declaration rules.
inline std::optional<Binding> lookup(std::string_view name) {
  if (const auto count = sheet::arity(name)) return Binding{count};
  static const std::unordered_map<std::string_view, Binding> bindings{
      {"Format", {}},
      {"accumulate", {2, 0, true}},
      {"alternatives", {2, 0, true}},
      {"apply_raw", {}},
      {"argv", {}},
      {"assert_eq", {2, 0, true}},
      {"assert_true", {1, 0, true}},
      {"car", {}},
      {"cdr", {}},
      {"chunk", {2}},
      {"collect_validated", {1}},
      {"config_args", {1}},
      {"config_get", {2}},
      {"config_get_or", {3}},
      {"config_provider", {1}},
      {"config_standard", {2, 3}},
      {"config_view", {2}},
      {"cons", {}},
      {"datastore_capabilities", {1}},
      {"datastore_peer", {4}},
      {"debug_repr", {}},
      {"declassify", {2}},
      {"default_field", {2, 0, true}},
      {"display", {}},
      {"doc", {}},
      {"e", {}},
      {"embed", {4}},
      {"entry_bytes", {}},
      {"entry_json", {}},
      {"entry_name", {}},
      {"exact", {1}},
      {"exact_shape", {1, 0, true}},
      {"exact_shape_match", {2, 0, true}},
      {"false", {}},
      {"float64", {1}},
      {"force", {}},
      {"format_tag", {}},
      {"format_template", {}},
      {"help", {}},
      {"http_operation", {6, 0, true}},
      {"index", {4}},
      {"input", {}},
      {"lifecycle_child", {3}},
      {"lifecycle_config", {1}},
      {"lifecycle_context", {2}},
      {"lifecycle_repeat", {3}},
      {"lifecycle_scope", {2}},
      {"log", {}},
      {"map2", {3}},
      {"meta", {}},
      {"model", {4}},
      {"nil", {}},
      {"none", {}},
      {"null?", {}},
      {"open_shape", {1, 0, true}},
      {"open_shape_match", {2, 0, true}},
      {"pair?", {}},
      {"pi", {}},
      {"print", {}},
      {"protected_match", {2, 0, true}},
      {"rational", {2}},
      {"recursive_template", {3, 0, true}},
      {"refinement", {1, 0, true}},
      {"refinement_match", {2, 0, true}},
      {"represent", {2, 0, true}},
      {"representation_match", {2, 0, true}},
      {"rerank", {4}},
      {"retrieve", {4}},
      {"secret_get", {3}},
      {"secret_get_or", {4}},
      {"secret_view", {3}},
      {"set_entry_bytes", {}},
      {"sleep", {}},
      {"stderr", {}},
      {"stdin", {}},
      {"stdin_keys", {}},
      {"stdout", {}},
      {"strip_representation", {2, 0, true}},
      {"template_description", {1, 0, true}},
      {"template_schema", {1, 0, true}},
      {"true", {}},
      {"update_entry_bytes", {}},
      {"utf8_decode", {}},
      {"utf8_encode", {}},
      {"zip_entries", {}},
  };
  auto it = bindings.find(name);
  if (it == bindings.end()) return std::nullopt;
  return it->second;
}
}  // namespace genia::host_bindings
