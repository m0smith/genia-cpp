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
  std::vector<AuditEvent> audit;
  auto record = [&](const AuditEvent& event) {
    events.push_back(event.success);
    audit.push_back(event);
  };
  auto own = provider.authority({"connect"}, record);
  auto wrong = Snapshot({original}).authority({"connect"}, record);
  auto denied = provider.authority({"other"}, record);
  assert(!wrong.reveal(secret));
  assert(!denied.reveal(secret));
  assert(own.reveal(secret) == "fixture");
  assert((events == std::vector<bool>{false, false, true}));
  auto broken = provider.authority({"connect"}, [](const AuditEvent&) { throw 1; });
  assert(!broken.reveal(secret));
  assert(audit[0].provider != audit[1].provider);
  assert(audit[1].provider == audit[2].provider);
  assert(audit[1].purpose == "connect");
  auto holder = std::make_shared<const Snapshot::Authority>(std::move(own));
  const Snapshot copy = provider;
  assert(holder->reveal(copy.secret("empty", "connect").value()) == "");
  assert(!broken.reveal(copy.secret("key", "other").value()));
  auto invalid = [](auto f) {
    try {
      f();
    } catch (const std::invalid_argument&) {
      return true;
    }
    return false;
  };
  assert(invalid([&] { provider.get(""); }));
  assert(invalid([&] { provider.get(std::string("a\0b", 3)); }));
  assert(invalid([&] { provider.secret("key", ""); }));
  assert(invalid([&] { provider.authority({}, record); }));
  assert(invalid([&] { provider.authority({""}, record); }));
  assert(invalid([&] { provider.authority({"connect"}, {}); }));
}
