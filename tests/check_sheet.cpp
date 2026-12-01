// Run reference-observed Sheet programs through the normal adapter.
#include <fstream>
#include <iostream>
#include <string>

#include "../src/adapter.hpp"

namespace {
using genia::protocol::json;

// Compare an independent adapter evaluation with the recorded Python result.
bool check(const json& test) {
  const json input = {{"source", test.at("source")}, {"argv", nullptr}, {"stdin", nullptr}};
  const json request = {{"protocol_version", "1"},
                        {"case_id", test.at("id")},
                        {"operation", "eval"},
                        {"input", input}};
  const auto response = genia::adapter::handle_request(request.dump());
  if (response && response->value("status", "") == "ok" &&
      response->at("result") == test.at("result")) {
    std::cout << "PASS " << test.at("id") << '\n';
    return true;
  }
  std::cout << "FAIL " << test.at("id") << " expected " << test.at("result") << " received "
            << (response ? response->dump() : "no response") << '\n';
  return false;
}
}  // namespace

// Read the fixture, print individual results and fail on any difference.
int main() {
  std::ifstream file{CPP4_CASES_PATH};
  if (!file) return 1;
  const auto cases = json::parse(file);
  bool passed = !cases.empty();
  for (const auto& test : cases) passed &= check(test);
  return passed ? 0 : 1;
}
