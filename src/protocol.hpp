// E16-1 host-adapter wire protocol: request/response envelope helpers.
//
// Implements only the wire-level shapes defined in genia-2026's
// docs/design/r16-multi-host-conformance-infrastructure-contract.md and
// tools/spec_runner/protocol.py. This header knows nothing about Genia
// language semantics; it is the transport boundary only (see
// docs/design/r24/native-primitive-inventory.md's "E16-1 adapter
// transport" row for why this is native/host-local, not portable Genia
// behavior).
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "../third_party/nlohmann_json/json.hpp"

namespace genia::protocol {

using json = nlohmann::json;

inline constexpr const char* kProtocolVersion = "1";

// The pinned genia-2026 contract revision this adapter was built against.
// Update deliberately (see README.md's "Pinned contract" table) as this
// repository advances -- never silently, matching the same discipline the
// Python bootstrap stub this replaces documented.
//
// Re-pinned for E24-2 (m0smith/genia-2026#956) to the revision after
// merging two evidence/tooling fixes that slice's own preparation found
// necessary: #964 (bootstrap-cases.json's "literals" category cited a
// case requiring out-of-scope pattern dispatch) and #966 (the generic
// external-host `cli`-category path never stripped trailing newlines,
// unlike the in-process Python-host path every spec/cli/*.yaml case's
// expected_stdout assumes). Re-pinned again for E24-3
// (m0smith/genia-2026#957) after merging #968/#969: three of the four
// pinned E24-3 bootstrap categories cited cases requiring E24-4/E24-7-
// scope pattern dispatch, recursion, or Decimal numbers, replaced with
// narrower cases proving the same already-approved R17/R18 behavior.
// Re-pinned again for E24-6 (m0smith/genia-2026#960) after merging
// #972 (the pinned open_functions_r20 bootstrap case required
// out-of-scope multi_file_eval, replaced with a single-file sibling
// case) and #974 (the roadmap's own guidance to declare
// open_functions `partial` was itself wrong -- `supported` is the
// correct declaration; see protocol.hpp's capability_overrides()).
//
// Re-pinned for R26-2 `bytes_utf8` (genia-2026 issue #1024,
// docs/design/r26-cpp-data-bridge-contract.md): this revision retires
// `bytes_json_zip` in favor of `bytes_utf8`/`json_strict`/`json_compat`
// in spec/manifest.json, and adds the sole `requires: [bytes_utf8]`
// shared case (spec/eval/r19-unicode-utf8-encode-decode-roundtrip.yaml)
// this adapter now passes. `json_strict`/`json_compat` remain
// unimplemented and `unsupported` -- this change is `bytes_utf8` only.
// Re-pinned again to the same E26-1..E26-3 gating's merge commit on
// genia-2026 `main` (PR #1027) -- the prior pin above was this PR's
// still-open branch head. R31 X Part B (genia-2026 #1347) pins the
// frozen shared Option propagation evidence on top of R30 closeout.
// CPP-7 pins the CPP-6 consumer merge, whose manifest includes the 40
// existing relational Sheet cases and their optional capability.
// C2 (genia-cpp #99) pins genia-2026 0be87d25 (2026-12-26), the first
// revision this host targets with the `lifecycle` capability and R14 cases.
inline constexpr const char* kContractRevision = "0be87d25e9df908ec8af3c2ddfcfd522e7735244";

// Every capability name genia-2026's spec/manifest.json currently defines
// (required_capabilities + optional_capabilities), pinned at the contract
// revision above. Capabilities default to "unsupported" unless
// capability_overrides() declares them supported or partial.
// This list must never be extended locally -- a name must come from
// genia-2026's spec/manifest.json, updated deliberately alongside a
// contract-revision bump.
inline const std::vector<std::string>& known_capabilities() {
  static const std::vector<std::string> kNames = {
      // required_capabilities
      "parser",
      "ast_lowering",
      "core_ir_eval",
      "cli_file_mode",
      "cli_command_mode",
      "prelude_autoload",
      "doc_help",
      "shared_spec_runner",
      // optional_capabilities
      "lifecycle",
      "datastore_core",
      "datastore_tabular",
      "cli_pipe_mode",
      "repl",
      "flow_phase_1",
      "http_server",
      "http_outbound_transport",
      "allowlisted_host_interop",
      "refs",
      "cell_primitives",
      "process_primitives",
      "bytes_utf8",
      "json_strict",
      "json_compat",
      "debugger_stdio",
      "shell_stage",
      "resource_io",
      "configuration_environment_snapshot",
      "configuration_dotenv_snapshot",
      "model_deterministic_fixture",
      "model_gemini_rest",
      "embedding_deterministic_fixture",
      "indexing_deterministic_fixture",
      "retrieval_deterministic_fixture",
      "reranking_deterministic_fixture",
      "open_functions",
      "multi_file_eval",
      "execution_process",
      // Model B (manifest at d005c89). Declared unsupported: genia-cpp#50
      // parses and lowers their syntax only; it executes none of them.
      "immutable_bindings",
      "default_open_functions",
      "closed_functions",
      "sheet_values",
      "sheet_relational",
      "diagnostics_json",
      "diagnostic_locations",
  };
  return kNames;
}

inline constexpr const char* kUnsupportedReason =
    "genia-cpp implements only the E24-2..E24-7 vertical "
    "slice (integer/Decimal literals, unary minus, string/boolean/list/map "
    "literals, bare-name references, assignment, `+ - * / == != % "
    "< <= > >=` binary expressions -- including the full R22 exact-family "
    "(Integer/Decimal/Rational) arithmetic/division/floor-remainder/"
    "ordering promotion rules, not just Integer -- lambdas, named-function "
    "definitions (ordinary and local case/pattern-dispatch bodies), local "
    "R20 open functions (single module only), pipelines, `err(...)` "
    "Outcomes, `rational(...)` construction, closed-domain Float64 "
    "arithmetic, the R22 exact-family/Float64 equality and ordering bridge, "
    "cross-kind numeric map-key identity, R23 numeric field-format specs and strict "
    "numeric JSON shared cases, the one "
    "deterministic undefined-name "
    "runtime error, the R27 first-wave Flow kernel (stdin/list `lines`, "
    "`evolve`, `map`/`filter`/`take`/`drop`/`scan`/`keep_some`/`each`/"
    "`collect`/`run`/`reduce`), `-p` pipe mode over piped stdin, calls to this slice's native "
    "map_*/utf8_encode/utf8_decode/err/sum/print/upper/trim/contains/parse_int "
    "functions, and `-c`/file-mode CLI); this request is outside that "
    "scope -- see https://github.com/m0smith/genia-cpp AGENTS.md";

// Per E24-2 (m0smith/genia-2026#956), E24-3 (m0smith/genia-2026#957), and
// E24-4 (m0smith/genia-2026#958): `parser`, `ast_lowering`,
// `cli_command_mode`, and `cli_file_mode` are declared `supported` (this
// slice's parser and lowering handle their entire grammar, and both CLI
// entry points are fully wired); `core_ir_eval` remains `partial` (E24-4
// added Outcome values, lambdas/closures, local case/pattern dispatch,
// pipelines, and one deterministic runtime-error diagnostic over this
// slice's minimal grammar, but Decimal/Rational/Float64, `some`/`none`,
// and general diagnostic normalization all remain unimplemented).
// E24-6 (m0smith/genia-2026#960) declares `open_functions` `supported`
// -- deliberately, not `partial`: `tools/spec_runner/capabilities.py`'s
// requires-gate only attempts a case whose `requires` list names
// `open_functions` when it is declared exactly `supported` (`partial`
// grants zero evidence credit; see `m0smith/genia-2026#973`/`#974`).
// This does not claim cross-module `extend`/`use`, the R20 diagnostic
// family (no-matching-case/duplicate-clause/varargs-ambiguity), or bare
// varargs patterns are implemented -- those remain genuinely
// `unsupported` per case (or are gated out entirely by every
// cross-module case's separate `multi_file_eval` requirement), exactly
// like `parser`/`ast_lowering` being `supported` has never meant every
// possible parse-category case passes. Every other capability remains
// `unsupported`. R26-2 (genia-2026 issue #1024) declares `bytes_utf8`
// `supported`: `utf8_decode` is implemented for well-formed UTF-8 input
// (native_functions.hpp), Bytes values render as `<bytes N>`
// (render.hpp), and the sole `requires: [bytes_utf8]` shared case,
// spec/eval/r19-unicode-utf8-encode-decode-roundtrip.yaml, passes.
// R26-1 scripted REPL now passes the three requires: [repl] CLI cases;
// `json_compat` is deliberately left absent (unsupported): no JSONL-compat
// behavior is implemented by this slice.
// R27 E27-1 (genia-2026 issue #1035) declares `flow_phase_1` `supported`
// -- deliberately, not `partial` (the requires-gate grants no credit for
// `partial`): every `requires: [flow_phase_1]` shared case passes (17
// first-wave cases at E27-1, 37 after the E27-5 hardening). That is the
// whole claim. It does not imply the
// rest of spec/flow/ (tee/merge/zip, rules/refine, Template and model Flow
// compositions, ...), pipe mode (`cli_pipe_mode`), Flow value display, or
// Unicode string handling; see docs/r27-e27-1-flow-phase-1.md.
// R27 E27-2 (genia-2026 issue #1038) declares `cli_pipe_mode` `supported`:
// every `requires: [cli_pipe_mode]` shared case passes (9 at E27-2, 16 after
// the E27-5 hardening; `-p <expr>` with piped stdin). Trailing script arguments, the
// collect_validated aggregate boundary (json_compat, Python-host-only) and the reference host's
// Option-receiver guidance stay unsupported; see docs/r27-e27-2-pipe-mode.md. This map is the
// single source of truth for both the `capabilities` response and this project's own honesty: a
// name absent here defaults to `unsupported`.
// R31 CPP-6 (genia-2026 issue #1330) declares `sheet_values` `supported`: all 46
// original cases pass through normal selection. R31 CPP-7 (genia-2026 #1346)
// also declares `sheet_relational` `supported` for 40 cases requiring both
// capabilities. See docs/r31-cpp7-relational-sheets.md.
// C2 (#99) declares lifecycle supported for all 30 non-CLI R14 cases.
// The repeated-record CLI proving case is deferred to C5.
inline const std::vector<std::pair<std::string, std::string>>& capability_overrides() {
  static const std::vector<std::pair<std::string, std::string>> kOverrides = {
      {"parser", "supported"},
      {"ast_lowering", "supported"},
      {"core_ir_eval", "partial"},
      {"cli_command_mode", "supported"},
      {"cli_file_mode", "supported"},
      {"prelude_autoload", "partial"},
      {"shared_spec_runner", "partial"},
      {"open_functions", "supported"},
      {"refs", "supported"},
      {"cell_primitives", "supported"},
      {"process_primitives", "supported"},
      {"bytes_utf8", "supported"},
      {"repl", "supported"},
      {"json_strict", "supported"},
      {"flow_phase_1", "supported"},
      {"cli_pipe_mode", "supported"},
      {"sheet_values", "supported"},
      {"sheet_relational", "supported"},
      {"lifecycle", "supported"},
      {"configuration_environment_snapshot", "supported"},
      {"configuration_dotenv_snapshot", "supported"},
  };
  return kOverrides;
}

// Builds the `capabilities` operation's `ok` response: every known
// capability declared per capability_overrides() (defaulting to
// `unsupported`), the operations this adapter actually attempts, and
// the pinned contract/protocol version.
inline json build_capabilities_response(const std::string& case_id) {
  json capabilities = json::object();
  for (const auto& name : known_capabilities()) {
    capabilities[name] = "unsupported";
  }
  for (const auto& [name, status] : capability_overrides()) {
    capabilities[name] = status;
  }
  json result = {
      {"capabilities", capabilities},
      {"operations", json::array({"parse", "lower", "eval", "cli"})},
      {"contract_revision", kContractRevision},
      {"protocol_version", kProtocolVersion},
  };
  return json{
      {"protocol_version", kProtocolVersion},
      {"case_id", case_id},
      {"operation", "capabilities"},
      {"status", "ok"},
      {"result", result},
      {"unsupported_reason", nullptr},
  };
}

// Builds the deterministic `unsupported` response every non-capabilities
// operation returns from this adapter.
inline json build_unsupported_response(const std::string& case_id, const std::string& operation) {
  return json{
      {"protocol_version", kProtocolVersion},
      {"case_id", case_id},
      {"operation", operation},
      {"status", "unsupported"},
      {"result", nullptr},
      {"unsupported_reason", kUnsupportedReason},
  };
}

// Serializes a response envelope as UTF-8 JSON plus a trailing newline,
// matching tools/spec_runner/protocol.py's encode_response exactly
// (sorted keys, one object, one trailing newline, nothing else on
// stdout).
inline std::string encode_response(const json& response) { return response.dump() + "\n"; }

}  // namespace genia::protocol
