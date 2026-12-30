// Inject process environment and file snapshots at provider construction.
// Dotenv parsing returns owned values or rejects the entire source without
// exposing paths, contents or operating system diagnostics.
#pragma once
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <string_view>

#include "config_snapshot.hpp"

namespace genia::config {
/// Owned callbacks supply one snapshot per descriptor. Missing callbacks mean
/// unavailable, nullopt means file absent, and exceptions mean acquisition failure.
struct Host {
  std::function<Source()> environment;
  std::function<std::optional<std::string>(const std::string&)> dotenv;
  // Only request fixtures own callbacks that must follow evaluation onto workers.
  bool inherit_on_worker_start = false;
};

/// Copy process entries without retaining pointers into environ.
inline Source process_environment() {
  Source result;
  for (auto entry = environ; entry && *entry; ++entry) {
    std::string pair(*entry);
    auto split = pair.find('=');
    if (split != std::string::npos) result[pair.substr(0, split)] = pair.substr(split + 1);
  }
  return result;
}

/// Read one exact path in binary mode. Only ENOENT counts as absent.
/// Close on every exit and never propagate the path or OS diagnostic.
inline std::optional<std::string> read_dotenv(const std::string& path) {
  std::unique_ptr<FILE, decltype(&std::fclose)> file(std::fopen(path.c_str(), "rb"), std::fclose);
  if (!file) {
    if (errno == ENOENT) return std::nullopt;
    throw std::runtime_error("dotenv acquisition failed");
  }
  std::string bytes;
  char buffer[8192];
  while (auto n = std::fread(buffer, 1, sizeof buffer, file.get())) bytes.append(buffer, n);
  if (std::ferror(file.get())) throw std::runtime_error("dotenv acquisition failed");
  return bytes;
}

/// Thread-local injection point. Tests restore the previous callbacks on exit.
inline thread_local Host host{process_environment, read_dotenv};

inline constexpr std::string_view bom = "\xEF\xBB\xBF";

/// Consume only ASCII horizontal whitespace in a borrowed line.
inline void skip_space(std::string_view& line) {
  while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.remove_prefix(1);
}

/// Parse a single trimmed-left value, returning owned text or nullopt on bad
/// escapes, unclosed quotes, illegal bare characters or trailing junk.
inline std::optional<std::string> dotenv_value(std::string_view line) {
  if (!line.starts_with('"') && !line.starts_with('\'')) {
    auto comment = line.find('#');
    if (comment != line.npos && comment && line[comment - 1] != ' ' && line[comment - 1] != '\t')
      return {};
    line = line.substr(0, comment);
    if (line.find_first_of("'\"\\") != line.npos || line.find(bom) != line.npos) return {};
    return std::string(line.substr(0, line.find_last_not_of(" \t") + 1));
  }
  const char quote = line.front();
  std::string value;
  for (size_t i = 1; i < line.size(); ++i) {
    char c = line[i];
    if (c == quote) {
      line.remove_prefix(i + 1);
      skip_space(line);
      if (!line.empty() && !line.starts_with('#')) return {};
      return value;
    }
    if (quote == '"' && c == '\\') {
      if (++i == line.size()) return {};
      constexpr std::string_view codes = "\\\"nrt";
      auto pos = codes.find(line[i]);
      if (pos == codes.npos) return {};
      c = "\\\"\n\r\t"[pos];
    }
    value += c;
  }
  return {};
}

/// Parse validated UTF-8 without retaining input. Strip one initial BOM and
/// only CRs paired with LF. Discard the whole snapshot on any syntax error.
inline std::optional<Source> parse_dotenv(std::string_view text) {
  if (text.starts_with(bom)) text.remove_prefix(bom.size());
  Source result;
  constexpr std::string_view initial = "_abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
  while (!text.empty()) {
    auto end = text.find('\n');
    auto line = text.substr(0, end);
    if (end != text.npos && line.ends_with('\r')) line.remove_suffix(1);
    text.remove_prefix(end == text.npos ? text.size() : end + 1);
    if (line.find('\r') != line.npos) return {};
    skip_space(line);
    if (line.empty() || line.starts_with('#')) continue;
    if (initial.find(line.front()) == initial.npos) return {};
    size_t n = 1;
    while (n < line.size() &&
           (initial.find(line[n]) != initial.npos || (line[n] >= '0' && line[n] <= '9')))
      ++n;
    std::string key(line.substr(0, n));
    line.remove_prefix(n);
    skip_space(line);
    if (!line.starts_with('=') || result.contains(key)) return {};
    line.remove_prefix(1);
    skip_space(line);
    auto value = dotenv_value(line);
    if (!value) return {};
    result.emplace(std::move(key), std::move(*value));
  }
  return result;
}
}  // namespace genia::config
