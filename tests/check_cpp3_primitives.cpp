// R31 CPP-3 runtime prerequisites (m0smith/genia-2026#1330).
//
// Every case in tests/cpp3_cases.json pairs a Genia source with the Python
// reference host's observable result (generated and re-verifiable with
// tests/tools/cpp3_cases.py), so each expectation is a reference observation
// rather than a local guess. A case marked `cpp: "unsupported"` records a
// source this host deliberately keeps answering `unsupported`.
//
// The executable prints one PASS/FAIL line per case, grouped by prerequisite,
// and returns nonzero when any case differs. It has no side effects beyond
// stdout/stderr and needs no Sheet binding.
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>

#include "../src/adapter.hpp"

#ifndef CPP3_CASES_PATH
#error "CPP3_CASES_PATH must name tests/cpp3_cases.json"
#endif

namespace {
using genia::protocol::json;

// Send one eval or lower request through the same boundary the shared runner uses.
json request(const std::string& operation, const std::string& source) {
  const json input = {{"source", source}, {"argv", nullptr}, {"stdin", nullptr}};
  const json envelope = {
      {"protocol_version", "1"}, {"case_id", "cpp3"}, {"operation", operation}, {"input", input}};
  return genia::adapter::handle_request(envelope.dump()).value_or(json::object());
}

// Read the reference-observation file; failure to open it is itself a failure.
json load_cases() {
  std::ifstream file{CPP3_CASES_PATH};
  if (!file) {
    std::cerr << "FAILED: cannot open " << CPP3_CASES_PATH << "\n";
    return json::array();
  }
  std::stringstream buffer;
  buffer << file.rdbuf();
  return json::parse(buffer.str());
}

// Compare one reference observation with this host's response.
bool check_case(const json& row) {
  const std::string id = row.at("id");
  const auto response = request("eval", row.at("source"));
  const std::string status = response.value("status", "missing");
  if (row.at("cpp") == "unsupported") {
    if (status == "unsupported") return true;
    std::cerr << "FAIL " << id << ": expected unsupported, got " << status;
    if (status == "ok") std::cerr << " " << response.at("result").dump();
    std::cerr << "\n";
    return false;
  }
  const json expected = {{"stdout", row.at("stdout")},
                         {"stderr", row.at("stderr")},
                         {"exit_code", row.at("exit_code")}};
  if (status == "ok" && response.at("result") == expected) return true;
  std::cerr << "FAIL " << id << ": expected " << expected.dump() << ", got " << status;
  if (status == "ok") std::cerr << " " << response.at("result").dump();
  std::cerr << "\n";
  return false;
}

// `some(...)` and `nil` evaluate, but their portable lowering (IrOptionSome and
// IrOptionNone) is not projected by this host, and the reference `Nil` parse shape is
// not either, so those operations must stay honest rather than emit a generic call.
// The reference `Call` parse shape for `some(1)` is the one projected syntax result.
bool check_syntax_boundaries() {
  bool ok = true;
  for (const char* source : {"some(1)", "nil", "[some(1), nil]"}) {
    const auto response = request("lower", source);
    if (response.value("status", "") != "unsupported") {
      std::cerr << "FAIL lowering-boundary " << source << ": got " << response.dump() << "\n";
      ok = false;
    }
  }
  const auto nil_parse = request("parse", "x = nil");
  if (nil_parse.value("status", "") != "unsupported") {
    std::cerr << "FAIL parse-boundary nil: got " << nil_parse.dump() << "\n";
    ok = false;
  }
  const auto some_parse = request("parse", "some(1)");
  const json call_shape = {{"ast", {{"kind", "Call"}}}, {"kind", "ok"}};
  if (some_parse.value("status", "") != "ok" || some_parse.at("result") != call_shape) {
    std::cerr << "FAIL parse-shape some(1): got " << some_parse.dump() << "\n";
    ok = false;
  }
  return ok;
}
}  // namespace

// Run every reference case and report group totals.
int main() {
  const json cases = load_cases();
  bool ok = !cases.empty();
  std::map<std::string, std::pair<int, int>> totals;  // group -> {passed, total}
  for (const auto& row : cases) {
    const bool passed = check_case(row);
    auto& total = totals[row.at("group")];
    total.first += passed ? 1 : 0;
    total.second += 1;
    ok &= passed;
  }
  ok &= check_syntax_boundaries();
  for (const auto& [group, total] : totals) {
    std::cout << group << ": " << total.first << "/" << total.second << " passed\n";
  }
  return ok ? 0 : 1;
}
