// E16-1 adapter setup for the standalone C3 configuration fixture.
#pragma once

#include "config_host.hpp"
#include "protocol.hpp"

namespace genia::adapter {

/// Setup failures carry a static diagnostic safe to print on adapter stderr.
struct SnapshotSetupError : std::runtime_error {
  using std::runtime_error::runtime_error;
};

/// Decode wire hex into owned bytes. Reject odd lengths and non-lowercase hex.
inline std::string snapshot_bytes(const std::string& hex) {
  constexpr std::string_view digits = "0123456789abcdef";
  if (hex.size() % 2 || hex.find_first_not_of(digits) != hex.npos)
    throw SnapshotSetupError("file_bytes requires even-length lowercase hex");
  std::string result;
  for (size_t i = 0; i < hex.size(); i += 2)
    result.push_back(static_cast<char>(digits.find(hex[i]) * 16 + digits.find(hex[i + 1])));
  return result;
}

/// Validate the entire borrowed seed before returning owned, hermetic callbacks.
/// SnapshotSetupError reports malformed fields without including supplied data.
inline config::Host snapshot_host(const protocol::json& seed) {
  if (!seed.is_object()) throw SnapshotSetupError("expected a seed object");
  config::Source environment;
  // A present nullopt entry represents an explicit read failure.
  std::map<std::string, std::optional<std::string>> files;
  auto insert_file = [&](const std::string& path, std::optional<std::string> contents) {
    if (!files.emplace(path, std::move(contents)).second)
      throw SnapshotSetupError("duplicate file path");
  };
  auto valid_name = [](const std::string& s) { return !s.empty() && s.find('\0') == s.npos; };
  for (const auto& [key, value] : seed.items()) {
    if (key == "environment_unavailable" || key == "dotenv_unavailable") {
      if (!value.is_boolean()) throw SnapshotSetupError("unavailable flags must be booleans");
    } else if (key == "read_fail") {
      if (!value.is_array()) throw SnapshotSetupError("read_fail requires a list");
      for (const auto& path : value) {
        if (!path.is_string() || !valid_name(path.get_ref<const std::string&>()))
          throw SnapshotSetupError("invalid read_fail path");
        insert_file(path.get_ref<const std::string&>(), std::nullopt);
      }
    } else if (key == "environment" || key == "files" || key == "file_bytes") {
      if (!value.is_object()) throw SnapshotSetupError("expected a string map");
      for (const auto& [name, item] : value.items()) {
        if (!valid_name(name) || !item.is_string()) throw SnapshotSetupError("invalid map entry");
        const auto& text = item.get_ref<const std::string&>();
        if (key == "environment")
          environment.emplace(name, text);
        else
          insert_file(name, key == "files" ? text : snapshot_bytes(text));
      }
    } else {
      throw SnapshotSetupError("unknown seed field");
    }
  }
  config::Host host;
  host.inherit_on_worker_start = true;
  if (seed.value("environment_unavailable", false)) {
    if (seed.contains("environment")) throw SnapshotSetupError("unavailable environment has data");
  } else {
    host.environment = [environment = std::move(environment)] { return environment; };
  }
  if (seed.value("dotenv_unavailable", false)) {
    if (seed.contains("files") || seed.contains("file_bytes") || seed.contains("read_fail"))
      throw SnapshotSetupError("unavailable dotenv has data");
  } else {
    host.dotenv = [files =
                       std::move(files)](const std::string& path) -> std::optional<std::string> {
      auto it = files.find(path);
      if (it == files.end()) return std::nullopt;
      if (!it->second) throw std::runtime_error("fixture read failure");
      return it->second;
    };
  }
  return host;
}

/// Own the displaced thread-local host until eval returns or unwinds.
class ScopedSnapshotHost {
  config::Host saved_;

 public:
  /// Install already validated callbacks without performing any reads.
  explicit ScopedSnapshotHost(config::Host host)
      : saved_(std::exchange(config::host, std::move(host))) {}
  /// Only the installing scope can restore the displaced callbacks.
  ScopedSnapshotHost(const ScopedSnapshotHost&) = delete;
  /// Assignment would discard the callbacks owned by an active scope.
  ScopedSnapshotHost& operator=(const ScopedSnapshotHost&) = delete;
  /// Restore both callbacks, including unavailable ones.
  ~ScopedSnapshotHost() { config::host = std::move(saved_); }
};
}  // namespace genia::adapter
