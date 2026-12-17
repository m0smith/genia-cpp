// Exercise host-only snapshot, identity and audit boundaries with synthetic values.
#include "../src/config_snapshot.hpp"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <vector>

/// Check first-match lookup, redaction, authority isolation and audit failures.
int main() {
  using namespace genia::config;
  Source original{{"key", "fixture"}, {"empty", ""}};
  Snapshot provider({original, {{"key", "shadow"}}});
  original["key"] = "changed";
  assert(provider.get("key") == "fixture");
  assert(provider.get("empty") == "");
  assert(!provider.get("missing"));
  auto secret = provider.secret("key", "connect").value();
  auto alias = secret;
  assert(alias == secret);
  assert(!(provider.secret("key", "connect").value() == secret));
  assert(secret.display() == "<protected>");
  std::vector<bool> events;
  auto record = [&](bool success) { events.push_back(success); };
  auto own = provider.authority({"connect"}, record);
  auto wrong = Snapshot({original}).authority({"connect"}, record);
  auto denied = provider.authority({"other"}, record);
  assert(!wrong.reveal(secret));
  assert(!denied.reveal(secret));
  assert(own.reveal(secret) == "fixture");
  assert((events == std::vector<bool>{false, false, true}));
  auto broken = provider.authority({"connect"}, [](bool) { throw 1; });
  assert(!broken.reveal(secret));
}
