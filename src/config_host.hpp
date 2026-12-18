#pragma once
#include "config_snapshot.hpp"

namespace genia::config {
/// Owned callbacks supply one snapshot per descriptor. Missing callbacks mean
/// unavailable, nullopt means file absent, and exceptions mean acquisition failure.
struct Host {
  std::function<Source()> environment;
  std::function<std::optional<std::string>(const std::string&)> dotenv;
};

/// Thread-local injection point. Tests restore the previous callbacks on exit.
inline thread_local Host host;
}  // namespace genia::config
