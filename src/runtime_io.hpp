// Per-thread input and source metadata. WorkerRun owns output shared by a run.
#pragma once

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace genia::runtime_io {

// Shared read position over stdin's lines. `GeniaStdinSource` in the
// reference host caches one iterator, so two `stdin |> lines` Flows share
// one position rather than each re-reading from the start.
struct StdinState {
  std::vector<std::string> lines;
  size_t position = 0;
};

// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
inline thread_local std::shared_ptr<StdinState> g_stdin;
// Script arguments visible to `argv()`. Unset (std::nullopt) outside modes whose
// argv shape is evidenced (pipe, command and argument-free file mode), where
// `argv()` stays unsupported.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
inline thread_local std::optional<std::vector<std::string>> g_argv;
// File name used in pipeline-stage error spans (`<command>` for command-source
// execution); empty when the reference host's file naming is not evidenced.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
inline thread_local std::string g_source_name;

// Splits `text` into stdin lines the way the reference host's text-mode
// iteration does for `\n`-terminated input: each line loses its trailing
// `\r`/`\n` characters and a final unterminated line still counts. Returns
// std::nullopt when `text` contains a carriage return: universal-newline
// translation of `\r` is not evidenced by any shared case, so it is left
// unsupported rather than guessed.
inline std::optional<std::shared_ptr<StdinState>> make_stdin(const std::string& text) {
  auto state = std::make_shared<StdinState>();
  if (text.find('\r') != std::string::npos) return std::nullopt;
  size_t start = 0;
  while (start < text.size()) {
    const size_t newline = text.find('\n', start);
    if (newline == std::string::npos) {
      state->lines.push_back(text.substr(start));
      break;
    }
    state->lines.push_back(text.substr(start, newline - start));
    start = newline + 1;
  }
  return state;
}

// Installs input and source metadata for one run and restores
// the previous ones afterwards (the evaluator may be entered re-entrantly by
// unit tests).
struct RunGuard {
  std::shared_ptr<StdinState> previous_stdin;
  std::string previous_source_name;
  std::optional<std::vector<std::string>> previous_argv;
  // Preserve input ownership and the source location for nested evaluations.
  // Move the caller-provided arguments into this thread until guard destruction.
  RunGuard(std::shared_ptr<StdinState> stdin_state, std::string source_name,
           std::optional<std::vector<std::string>> argv = std::nullopt)
      : previous_stdin(std::move(g_stdin)),
        previous_source_name(std::move(g_source_name)),
        previous_argv(std::move(g_argv)) {
    g_argv = std::move(argv);
    g_stdin = std::move(stdin_state);
    g_source_name = std::move(source_name);
  }
  // Restore the enclosing evaluation, including on exceptional exit.
  ~RunGuard() {
    g_stdin = std::move(previous_stdin);
    g_source_name = std::move(previous_source_name);
    g_argv = std::move(previous_argv);
  }
  // A single guard owns restoration of this evaluation context.
  RunGuard(const RunGuard&) = delete;
  RunGuard& operator=(const RunGuard&) = delete;
  // Guard lifetime must remain tied to the installing stack frame.
  RunGuard(RunGuard&&) = delete;
  RunGuard& operator=(RunGuard&&) = delete;
};

}  // namespace genia::runtime_io
