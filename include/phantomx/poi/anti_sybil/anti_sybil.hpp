#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "phantomx/common/error.hpp"
#include "phantomx/poi/identity/identity.hpp"
#include "phantomx/poi/types.hpp"

namespace phantomx::poi {

struct RegistrationRecord {
  NodeIdentity identity;
  std::uint64_t last_seen = 0;
  std::uint64_t contribution_units = 0; // fixed-point/units as defined by policy
  bool suspended = false;
};

struct SuspicionSignal {
  std::string code;
  std::string detail;
  std::uint32_t severity = 0; // 0..100
};

struct AntiSybilAssessment {
  std::array<std::uint8_t, 32> node_pubkey{};
  std::uint32_t risk_score = 0; // 0..100
  std::vector<SuspicionSignal> signals;
  bool allow_contribution = true;
};

struct AntiSybilConfig {
  std::size_t max_nodes_per_operator = 5;
  std::size_t max_nodes_per_endpoint_prefix = 10;
  std::size_t max_nodes_per_wallet = 3;
  std::size_t max_registrations_per_endpoint_prefix_window = 10;
  std::uint64_t endpoint_window_seconds = 3600;
  std::uint32_t max_endpoint_changes_per_node = 5;
  std::uint64_t max_contribution_per_operator = 100000;
  std::uint64_t max_contribution_per_node = 25000;
  std::uint64_t evidence_max_age_seconds = 3600;
  std::uint64_t identity_max_age_seconds = 86400 * 30;
  bool enforce_endpoint_cap = true;
  bool enforce_operator_cap = true;
  bool enforce_wallet_cap = true;
  bool enforce_endpoint_window_cap = true;
  bool enforce_contribution_caps = true;
  bool require_verified_identity_remote = false;
};

struct SimpleParticipant {
  std::string node_key;      // hex or stable id
  std::string operator_key;  // owner/operator
  std::string wallet_address;
  std::string network_endpoint;
  std::uint64_t registered_at = 0;
  bool verified = false;           // cryptographic identity claim verified
  std::string identity_pubkey_hex; // verified identity pubkey when available
};

class AntiSybilRegistry {
 public:
  explicit AntiSybilRegistry(AntiSybilConfig cfg = {}) : cfg_(cfg) {}

  [[nodiscard]] Result<void> register_identity(const NodeIdentity& id, std::uint64_t now);
  [[nodiscard]] Result<void> rotate_identity(const IdentityRotation& rotation, const NodeIdentity& new_identity, std::uint64_t now);
  [[nodiscard]] bool has_identity(const std::array<std::uint8_t, 32>& node_pubkey) const;
  [[nodiscard]] const RegistrationRecord* find(const std::array<std::uint8_t, 32>& node_pubkey) const;

  [[nodiscard]] AntiSybilAssessment assess(const NodeIdentity& id, std::uint64_t now) const;
  [[nodiscard]] Result<void> record_contribution(const std::array<std::uint8_t, 32>& node_pubkey, std::uint64_t units);

  // Lightweight enforcement for RPC/pool paths where full NodeIdentity
  // signatures are not available. Keys are stable string identifiers.
  [[nodiscard]] Result<void> register_simple(const SimpleParticipant& p, std::uint64_t now, bool remote = false);
  [[nodiscard]] AntiSybilAssessment assess_simple(const SimpleParticipant& p, std::uint64_t now) const;
  [[nodiscard]] Result<void> record_contribution_by_key(const std::string& node_key, std::uint64_t units);
  [[nodiscard]] bool has_simple_key(const std::string& node_key) const;
  [[nodiscard]] std::string snapshot_json() const;
  [[nodiscard]] Result<void> restore_json(const std::string& json);

  [[nodiscard]] std::size_t size() const noexcept { return records_.size() + simple_records_.size(); }
  [[nodiscard]] const AntiSybilConfig& config() const noexcept { return cfg_; }

  [[nodiscard]] static std::string endpoint_prefix(const std::string& endpoint);

 private:
  struct SimpleRecord {
    SimpleParticipant participant;
    std::uint64_t last_seen = 0;
    std::uint64_t contribution_units = 0;
    std::uint32_t endpoint_changes = 0;
    bool suspended = false;
  };

  static std::string pubkey_hex(const std::array<std::uint8_t, 32>& pk);

  AntiSybilConfig cfg_;
  std::unordered_map<std::string, RegistrationRecord> records_; // key = node pubkey hex
  std::unordered_map<std::string, SimpleRecord> simple_records_;
};

[[nodiscard]] bool evidence_fresh(std::uint64_t evidence_timestamp, std::uint64_t now, std::uint64_t max_age_seconds);
[[nodiscard]] std::vector<SuspicionSignal> detect_collusion_signals(const std::vector<NodeIdentity>& identities);

}  // namespace phantomx::poi
