// Immutable configuration snapshots own their values and mint opaque carriers.
// Only a matching host authority can reveal a payload after a successful audit.
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace genia::config {
using Source = std::map<std::string, std::string>;

/// Separate identity token. An audit record never retains the snapshot contents.
struct ProviderToken {};
/// The authority provider, attempted purpose and result are the only recorded fields.
struct AuditEvent {
  std::shared_ptr<const ProviderToken> provider;
  std::string purpose;
  bool success;
};

/// Host-owned literal configuration. Copies share identity and immutable contents.
class Snapshot {
  using Identity = std::shared_ptr<const ProviderToken>;
  Identity identity_ = std::make_shared<const ProviderToken>();
  std::shared_ptr<const Source> data_;

  /// Capture validated literal sources in precedence order without consulting the host.
  static std::shared_ptr<const Source> capture(const std::vector<Source>& sources) {
    Source values;
    for (const auto& source : sources) {
      for (const auto& entry : source) {
        validate(entry.first);
        values.insert(entry);
      }
    }
    return std::make_shared<const Source>(std::move(values));
  }

  /// Never include a key in diagnostics.
  static void validate(const std::string& key) {
    if (key.empty() || key.find('\0') != std::string::npos)
      throw std::invalid_argument("invalid configuration key");
  }

 public:
  /// Host capability bound to a provider identity and a set of allowed purposes.
  class Authority;
  /// Copies alias the same carrier. Separate acquisitions allocate fresh identities.
  class Secret {
    friend class Snapshot;
    friend class Authority;
    Identity provider_;
    std::string purpose_;
    std::shared_ptr<const std::string> payload_;

    /// Only the snapshot can mint a carrier with its own identity.
    Secret(Identity provider, std::string purpose, const std::string& value)
        : provider_(std::move(provider)),
          purpose_(std::move(purpose)),
          payload_(std::make_shared<const std::string>(value)) {}

   public:
    /// Compare carrier identities without reading payloads.
    bool operator==(const Secret& other) const { return payload_ == other.payload_; }
    /// Redact all credential metadata.
    std::string display() const { return "<protected>"; }
  };

  /// Host-only authority. Every attempted reveal audits before returning.
  class Authority {
    friend class Snapshot;
    Identity provider_;
    std::set<std::string> purposes_;
    std::function<void(const AuditEvent&)> audit_;

    /// Capture a validated recorder without invoking it.
    Authority(Identity provider, std::set<std::string> purposes,
              std::function<void(const AuditEvent&)> audit)
        : provider_(std::move(provider)),
          purposes_(std::move(purposes)),
          audit_(std::move(audit)) {}

   public:
    /// Transfer ownership into immutable evaluator storage without duplicating authority.
    Authority(Authority&&) noexcept = default;
    /// Auditing rights cannot be duplicated by copying an existing authority.
    Authority(const Authority&) = delete;
    /// Prevent replacing a capability's provider and recorder by copy assignment.
    Authority& operator=(const Authority&) = delete;

    /// Deny mismatched carriers and fail closed when recording throws.
    std::optional<std::string> reveal(const Secret& secret) const {
      if (!provider_ || !secret.payload_) return std::nullopt;
      const bool allowed = secret.provider_ == provider_ && purposes_.count(secret.purpose_);
      try {
        audit_(AuditEvent{provider_, secret.purpose_, allowed});
      } catch (...) {
        return std::nullopt;
      }
      if (!allowed) return std::nullopt;
      return *secret.payload_;
    }
  };

  /// Freeze all literal sources once. Invalid keys throw before publication.
  explicit Snapshot(const std::vector<Source>& sources) : data_(capture(sources)) {}

  /// Missing and present-but-empty remain distinct.
  std::optional<std::string> get(const std::string& key) const {
    validate(key);
    const auto it = data_->find(key);
    if (it == data_->end()) return std::nullopt;
    return it->second;
  }

  /// Mint a fresh string carrier for a validated fallback without another lookup.
  /// Retain this provider's identity and reject empty purposes before publication.
  Secret protect_string(const std::string& text, const std::string& purpose) const {
    if (purpose.empty()) throw std::invalid_argument("invalid purpose");
    return Secret(identity_, purpose, text);
  }

  /// Protect a present value under a nonempty purpose.
  std::optional<Secret> secret(const std::string& key, const std::string& purpose) const {
    if (purpose.empty()) throw std::invalid_argument("invalid purpose");
    auto value = get(key);
    if (!value) return std::nullopt;
    return protect_string(*value, purpose);
  }

  /// Issue a noncopyable host authority bound to this exact snapshot.
  Authority authority(std::set<std::string> purposes,
                      std::function<void(const AuditEvent&)> audit) const {
    if (!audit || purposes.empty() || purposes.count(""))
      throw std::invalid_argument("invalid authority");
    return Authority(identity_, std::move(purposes), std::move(audit));
  }
};
}  // namespace genia::config
