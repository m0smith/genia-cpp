// E24-2 adapter request handling, factored out of main() so it is unit
// testable without spawning a subprocess (the E16-1 transport itself --
// stdin/stdout framing -- is exercised separately via the real
// genia-2026 spec_runner --host integration, per
// docs/design/r24/native-primitive-inventory.md's transport row).
#pragma once

#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "../third_party/nlohmann_json/json.hpp"
#include "config_snapshot_fixture.hpp"
#include "engine.hpp"
#include "pipe_mode.hpp"
#include "protocol.hpp"

namespace genia::adapter {

using genia::protocol::json;

inline json build_ok_response(const std::string& case_id, const std::string& operation,
                              const json& result) {
  return json{
      {"protocol_version", genia::protocol::kProtocolVersion},
      {"case_id", case_id},
      {"operation", operation},
      {"status", "ok"},
      {"result", result},
      {"unsupported_reason", nullptr},
  };
}

// Handles `parse`: input {"source": "<string>"}.
inline std::optional<json> handle_parse(const std::string& case_id, const json& input) {
  if (!input.contains("source") || !input["source"].is_string()) {
    return std::nullopt;
  }
  auto result = engine::try_parse_result(input["source"].get<std::string>());
  if (!result.has_value()) {
    return std::nullopt;
  }
  return build_ok_response(case_id, "parse", *result);
}

// Handles `lower`: input {"source": "<string>"}.
inline std::optional<json> handle_lower(const std::string& case_id, const json& input) {
  if (!input.contains("source") || !input["source"].is_string()) {
    return std::nullopt;
  }
  auto ir = engine::try_lower(input["source"].get<std::string>());
  if (!ir.has_value()) {
    return std::nullopt;
  }
  return build_ok_response(case_id, "lower", json{{"ir", *ir}});
}

inline json run_result_to_json(const engine::RunResult& result) {
  return json{
      {"stdout", result.stdout_text},
      {"stderr", result.stderr_text},
      {"exit_code", result.exit_code},
  };
}

// Handles `eval`: input {"source": "<string>", "stdin": ..., "argv": ...}.
// `stdin` feeds `stdin |> lines` (R27 E27-1 Flow phase 1); `argv` is
// ignored: no pinned case exercises it. Eval runs as command-source
// execution, so pipeline-stage spans name the file `<command>`.
inline std::optional<json> handle_eval(const std::string& case_id, const json& input) {
  if (!input.contains("source") || !input["source"].is_string()) {
    return std::nullopt;
  }
  std::optional<ScopedSnapshotHost> snapshot;
  bool r25_fixture = false;
  if (input.contains("fixtures") && input["fixtures"].is_array()) {
    for (const auto& fixture : input["fixtures"]) {
      if (fixture == "config_snapshot") {
        if (input["fixtures"].size() != 1 || input.contains("modules") ||
            input.contains("datastore_seed"))
          throw SnapshotSetupError("fixture must be standalone");
        snapshot.emplace(snapshot_host(input.value("config_snapshot", json::object())));
      }
      if (fixture.is_string() && fixture.get<std::string>() == "r25_concurrency") {
        r25_fixture = true;
      }
    }
  }
  if (input.contains("config_snapshot") && !snapshot)
    throw SnapshotSetupError("seed requires the config_snapshot fixture");
  std::optional<std::string> stdin_text;
  if (input.contains("stdin") && input["stdin"].is_string()) {
    stdin_text = input["stdin"].get<std::string>();
  }
  auto result =
      engine::try_run(input["source"].get<std::string>(), r25_fixture, stdin_text, "<command>");
  if (!result.has_value()) {
    return std::nullopt;
  }
  return build_ok_response(case_id, "eval", run_result_to_json(*result));
}

// Reads a file's full contents, or std::nullopt if it cannot be opened.
// A missing/unreadable file is a genuine CLI-level failure in the real
// host (a normalized diagnostic + nonzero exit), which this slice does
// not implement (E24-5's diagnostic-normalization scope) -- so it must
// be unsupported here, never a fabricated error response.
inline std::optional<std::string> read_file_contents(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  if (!file.is_open()) {
    return std::nullopt;
  }
  std::ostringstream buffer;
  buffer << file.rdbuf();
  if (file.bad()) {
    return std::nullopt;
  }
  return buffer.str();
}

// Handles `cli`: input {"argv": [...], "stdin": ...}. Two shapes are
// implemented: `-p <expr>` pipe mode (R27 E27-2), `-c <source>` command mode, and bare
// `<file>` file mode (matching tools/spec_runner/host_executor.py's
// `_cli_argv`: file mode sends exactly `[file, *trailing_args]`, no
// flag). Source evaluation is followed by ordinary main/1 then main/0 selection;
// REPL and pipe mode bypass that convention. File trailing arguments and test
// mode remain outside the implemented boundary.
inline std::optional<json> handle_cli(const std::string& case_id, const json& input) {
  if (!input.contains("argv") || !input["argv"].is_array()) {
    return std::nullopt;
  }
  std::vector<std::string> argv;
  for (const auto& item : input["argv"]) {
    if (!item.is_string()) {
      return std::nullopt;
    }
    argv.push_back(item.get<std::string>());
  }
  if (argv.empty()) {
    if (!input.contains("stdin") || !input["stdin"].is_string()) return std::nullopt;
    auto result = engine::try_repl(input["stdin"].get<std::string>());
    if (!result.has_value()) return std::nullopt;
    return build_ok_response(case_id, "cli", run_result_to_json(*result));
  }
  if (argv[0] == "-p") {
    // R27 E27-2 pipe mode: exactly `-p <stage expression>` with piped stdin.
    // Trailing script arguments are not evidenced and stay unsupported.
    if (argv.size() != 2 || !input.contains("stdin") || !input["stdin"].is_string()) {
      return std::nullopt;
    }
    auto piped = pipe_mode::try_run_pipe(argv[1], input["stdin"].get<std::string>());
    if (!piped.has_value()) return std::nullopt;
    return build_ok_response(case_id, "cli", run_result_to_json(*piped));
  }
  std::optional<std::string> source;
  if (argv[0] == "-c") {
    if (argv.size() < 2) {
      return std::nullopt;
    }
    source = argv[1];
  } else if (argv.size() == 1 && !argv[0].empty() && argv[0][0] != '-') {
    source = read_file_contents(argv[0]);
  } else {
    return std::nullopt;
  }
  if (!source.has_value()) {
    return std::nullopt;
  }
  const bool command_mode = argv[0] == "-c";
  std::vector<std::string> program_args;
  if (command_mode) {
    const bool separator = argv.size() > 2 && argv[2] == "--";
    program_args.assign(argv.begin() + (separator ? 3 : 2), argv.end());
  }
  auto result = engine::try_run(*source, false, std::nullopt, command_mode ? "<command>" : argv[0],
                                nullptr, std::move(program_args), true);
  if (!result.has_value()) {
    return std::nullopt;
  }
  return build_ok_response(case_id, "cli", run_result_to_json(*result));
}

// Returns the response envelope for one request, or std::nullopt if the
// request cannot be classified (malformed JSON, not an object, or
// missing/mistyped case_id/operation) -- std::nullopt means: write
// nothing to stdout. This adapter never guesses a case_id/operation it
// was not given, and never self-reports protocol_error -- that
// classification is the runner's alone (R16 contract).
//
// For parse/lower/eval/cli specifically: std::nullopt from the
// operation handler above means "this case is outside what this slice
// implements" and is deliberately converted into a genuine
// `unsupported` protocol response here, never a crash or a guessed
// result.
inline std::optional<json> handle_request(const std::string& raw_stdin) {
  json request = json::parse(raw_stdin, /*cb=*/nullptr, /*allow_exceptions=*/false);
  if (request.is_discarded() || !request.is_object()) {
    return std::nullopt;
  }
  if (!request.contains("case_id") || !request["case_id"].is_string()) {
    return std::nullopt;
  }
  if (!request.contains("operation") || !request["operation"].is_string()) {
    return std::nullopt;
  }

  const std::string case_id = request["case_id"].get<std::string>();
  const std::string operation = request["operation"].get<std::string>();
  const json input = request.value("input", json::object());

  if (operation == "capabilities") {
    return genia::protocol::build_capabilities_response(case_id);
  }
  if (operation == "parse") {
    auto response = handle_parse(case_id, input);
    return response.has_value() ? response
                                : genia::protocol::build_unsupported_response(case_id, operation);
  }
  if (operation == "lower") {
    auto response = handle_lower(case_id, input);
    return response.has_value() ? response
                                : genia::protocol::build_unsupported_response(case_id, operation);
  }
  if (operation == "eval") {
    auto response = handle_eval(case_id, input);
    return response.has_value() ? response
                                : genia::protocol::build_unsupported_response(case_id, operation);
  }
  if (operation == "cli") {
    auto response = handle_cli(case_id, input);
    return response.has_value() ? response
                                : genia::protocol::build_unsupported_response(case_id, operation);
  }
  // Any operation this build predates: deterministically unsupported.
  return genia::protocol::build_unsupported_response(case_id, operation);
}

}  // namespace genia::adapter
