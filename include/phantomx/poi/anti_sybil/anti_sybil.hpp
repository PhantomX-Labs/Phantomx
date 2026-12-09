#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <memory>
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
  bool operator_proven = false; // operator key co-signed the identity commitment
  bool wallet_proven = false;   // wallet key co-signed and matches wallet_address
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

struct AntiSybilAuditEvent {
  std::uint64_t seq = 0;
  std::uint64_t ts = 0;
  std::string context;
  std::string node_key;
  std::string operator_key;
  std::string endpoint;
  std::uint32_t risk_score = 0;
  std::string signals;
  std::string decision;
  std::string prev_hash;
  std::string event_hash;
};

struct StakeVerificationRecord {
  std::string node_key;
  std::string owner;
  std::string asset = "PHX";
  std::uint64_t amount_atoms = 0;
  std::uint64_t locked_until = 0;
  std::uint64_t expires_at = 0;
  std::string tx_ref;
  bool finality_confirmed = false;
  bool withdrawn = false;
  bool slashed = false;
  std::string source; // attestation|rpc|chain
  std::uint64_t verified_at = 0;

  // Stake ownership binding (PHANTOMX-STAKE-BIND-v1). Required when
  // config.require_stake_ownership_binding is true.
  std::string stake_outpoint;           // txid:vout
  std::string script_pubkey_hex;
  std::string bind_node_pubkey;
  std::string bind_nonce_hex;
  std::uint64_t bind_issued_at = 0;
  std::uint64_t bind_expires_at = 0;
  std::string bind_signature_hex;
  std::string bind_stake_owner_pubkey_hex;
  bool bind_verified = false;
  std::string bind_revocation_reason;
  std::uint64_t bind_revoked_at = 0;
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
  std::uint64_t max_contribution_per_wallet = 50000;
  std::uint64_t contribution_window_seconds = 3600;
  std::uint64_t max_contribution_per_window = 5000;
  std::uint64_t max_payout_per_worker_epoch_atoms = 0;   // 0 = disabled
  std::uint64_t max_payout_per_operator_epoch_atoms = 0; // 0 = disabled
  std::uint64_t evidence_max_age_seconds = 3600;
  std::uint64_t identity_max_age_seconds = 86400 * 30;
  std::size_t max_audit_events = 200;
  std::size_t collusion_operator_cluster_max = 3;
  std::size_t collusion_endpoint_cluster_max = 5;
  std::size_t collusion_wallet_reuse_max = 1;
  bool enforce_endpoint_cap = true;
  bool enforce_operator_cap = true;
  bool enforce_wallet_cap = true;
  bool enforce_endpoint_window_cap = true;
  bool enforce_contribution_caps = true;
  bool enforce_contribution_window = true;
  bool enforce_collusion_signals = true;
  bool require_verified_identity_remote = false;
  bool require_full_signed_identity_remote = false;
  bool require_operator_wallet_proof = false;
  bool require_challenge_response = false;
  bool require_operator_policy = false;
  bool require_bond_or_stake = false;
  bool require_stake_ownership_binding = false;
  std::string stake_bind_chain_id;
  std::string stake_bind_network;
  std::string stake_verifier_mode = "none"; // none|attestation|rpc (rpc requires external integration)

  // External audit sink (fail-closed when required).
  bool audit_sink_enabled = false;
  bool require_audit_sink = false;
  std::string audit_sink_url;
  std::string audit_sink_ca_file;
  std::string audit_sink_cert_file;
  std::string audit_sink_key_file;
  std::string audit_spool_path;
  std::string audit_state_path;
  std::uint64_t audit_flush_interval_ms = 1000;
  std::uint64_t audit_max_retry_ms = 60000;
  std::size_t audit_spool_max_events = 100000;

  // Local append-only audit chain (required on VPS deployments). Every audit
  // event is fsynced to this file before a security-sensitive mutation is
  // acknowledged. The chain is verified at startup and fails closed on any
  // tampering, truncation, or divergence from the registry snapshot.
  bool local_audit_required = false;
  std::string local_audit_path;

  // Offline ASN database (local CSV, no network API). Default off. When
  // enabled, a missing/invalid file fails closed; unknown addresses are not
  // rejected on their own.
  bool asn_enabled = false;
  std::string asn_db_path;
  std::size_t max_nodes_per_asn = 0; // 0 = signal only, no cap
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

class ExternalAuditSink;

struct StakeBindVerificationResult {
  bool ok = false;
  std::string reason;
  std::string revocation_reason;
};

class AntiSybilRegistry {
 public:
  explicit AntiSybilRegistry(AntiSybilConfig cfg = {});
  ~AntiSybilRegistry();

  [[nodiscard]] Result<void> register_identity(const NodeIdentity& id, std::uint64_t now);
  [[nodiscard]] Result<void> register_identity_with_ownership(const NodeIdentity& id, const OwnershipProof& proof,
                                                              std::uint64_t now);
  [[nodiscard]] Result<void> record_ownership_proof(const std::array<std::uint8_t, 32>& node_pubkey,
                                                    const OwnershipProof& proof, std::uint64_t now);
  [[nodiscard]] bool has_operator_wallet_proof(const std::string& node_pubkey_hex) const;
  [[nodiscard]] Result<void> rotate_identity(const IdentityRotation& rotation, const NodeIdentity& new_identity, std::uint64_t now);
  [[nodiscard]] bool has_identity(const std::array<std::uint8_t, 32>& node_pubkey) const;
  [[nodiscard]] const RegistrationRecord* find(const std::array<std::uint8_t, 32>& node_pubkey) const;

  [[nodiscard]] AntiSybilAssessment assess(const NodeIdentity& id, std::uint64_t now) const;
  [[nodiscard]] Result<void> record_contribution(const std::array<std::uint8_t, 32>& node_pubkey, std::uint64_t units);

  // Lightweight enforcement for RPC/pool paths where full NodeIdentity
  // signatures are not available. Keys are stable string identifiers.
  [[nodiscard]] Result<void> register_simple(const SimpleParticipant& p, std::uint64_t now, bool remote = false);
  [[nodiscard]] AntiSybilAssessment assess_simple(const SimpleParticipant& p, std::uint64_t now) const;
  [[nodiscard]] Result<void> record_contribution_by_key(const std::string& node_key, std::uint64_t units, std::uint64_t now = 0);
  [[nodiscard]] Result<void> suspend_key(const std::string& node_key, const std::string& reason);
  [[nodiscard]] Result<void> unsuspend_key(const std::string& node_key);
  [[nodiscard]] Result<void> quarantine_key(const std::string& node_key, const std::string& reason);
  [[nodiscard]] Result<void> set_policy_state(const std::string& node_key, bool policy_ok, bool bond_or_stake_ok, const std::string& reason);
  [[nodiscard]] Result<void> set_stake_record(const StakeVerificationRecord& rec);
  [[nodiscard]] bool has_valid_stake(const std::string& node_key, std::uint64_t now, std::uint64_t min_amount_atoms = 0) const;
  [[nodiscard]] static StakeBindVerificationResult verify_stake_bind_proof(
      const StakeVerificationRecord& rec,
      std::string_view expected_chain_id,
      std::string_view expected_network,
      std::uint64_t now);
  [[nodiscard]] bool has_simple_key(const std::string& node_key) const;
  [[nodiscard]] bool has_full_identity(const std::string& node_pubkey_hex) const;
  [[nodiscard]] Result<void> record_audit(const AntiSybilAuditEvent& ev);
  [[nodiscard]] std::vector<AntiSybilAuditEvent> audit_events(std::size_t limit = 50) const;
  [[nodiscard]] std::size_t audit_size() const;
  [[nodiscard]] std::string snapshot_json() const;
  [[nodiscard]] Result<void> restore_json(const std::string& json);

  [[nodiscard]] Result<void> configure_external_audit_sink();
  void flush_external_audit_sink();
  [[nodiscard]] bool external_audit_sink_required() const noexcept { return cfg_.audit_sink_enabled && cfg_.require_audit_sink; }
  // Verifies the local audit chain (if any) and prepares it for appends.
  // Must be called after restore_json and before serving RPC.
  [[nodiscard]] Result<void> configure_local_audit();
  // Loads the optional offline ASN CSV (IPv4 ranges). No network access.
  [[nodiscard]] Result<void> load_asn_db();
  [[nodiscard]] std::uint32_t asn_for_ip(const std::string& ip) const;

  [[nodiscard]] std::size_t size() const noexcept { return records_.size() + simple_records_.size(); }
  [[nodiscard]] const AntiSybilConfig& config() const noexcept { return cfg_; }

  [[nodiscard]] static std::string endpoint_prefix(const std::string& endpoint);

 private:
  struct SimpleRecord {
    SimpleParticipant participant;
    std::uint64_t last_seen = 0;
    std::uint64_t contribution_units = 0;
    std::uint64_t contribution_window_start = 0;
    std::uint64_t contribution_in_window = 0;
    std::uint32_t endpoint_changes = 0;
    bool suspended = false;
    bool quarantined = false;
    bool policy_ok = true;
    bool bond_or_stake_ok = false;
    std::string status_reason;
  };

  static std::string pubkey_hex(const std::array<std::uint8_t, 32>& pk);

  AntiSybilConfig cfg_;
  std::unordered_map<std::string, RegistrationRecord> records_; // key = node pubkey hex
  std::unordered_map<std::string, SimpleRecord> simple_records_;
  std::unordered_map<std::string, StakeVerificationRecord> stake_records_; // key = node_key
  std::deque<AntiSybilAuditEvent> audit_;
  std::unique_ptr<ExternalAuditSink> external_audit_sink_;
  bool local_audit_configured_ = false;
  std::uint64_t local_audit_last_seq_ = 0;
  std::string local_audit_last_hash_;
  struct AsnRange {
    std::uint32_t start = 0;
    std::uint32_t end = 0;
    std::uint32_t asn = 0;
  };
  std::vector<AsnRange> asn_ranges_;
};

[[nodiscard]] bool evidence_fresh(std::uint64_t evidence_timestamp, std::uint64_t now, std::uint64_t max_age_seconds);
[[nodiscard]] std::vector<SuspicionSignal> detect_collusion_signals(const std::vector<NodeIdentity>& identities);
// Production admission guard (testnet/mainnet only): rejects loose anti-sybil
// policy and missing wallet-keystore passphrase. Regtest is exempt.
[[nodiscard]] Result<void> validate_production_anti_sybil_config(
    const AntiSybilConfig& cfg, bool production_network, bool wallet_passphrase_configured);

}  // namespace phantomx::poi
