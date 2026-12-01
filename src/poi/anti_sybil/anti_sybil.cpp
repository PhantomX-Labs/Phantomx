#include "phantomx/poi/anti_sybil/anti_sybil.hpp"

#include <algorithm>
#include <ctime>
#include <sstream>
#include <unordered_set>

#include <jansson.h>

#include "phantomx/primitives/hash.hpp"

namespace phantomx::poi {
namespace {
std::string hex_key(const std::array<std::uint8_t, 32>& pk) {
  return to_hex(std::span<const std::uint8_t>(pk.data(), pk.size()));
}
}  // namespace

std::string AntiSybilRegistry::endpoint_prefix(const std::string& endpoint) {
  // Very simple prefix extraction for diversity signal only; NOT identity.
  // IPv4: first 3 octets, IPv6/host: first token up to ':' or '.' group.
  auto colon = endpoint.rfind(':');
  std::string host = colon == std::string::npos ? endpoint : endpoint.substr(0, colon);
  int dots = 0;
  for (std::size_t i = 0; i < host.size(); ++i) {
    if (host[i] == '.') {
      ++dots;
      if (dots == 3) return host.substr(0, i);
    }
  }
  return host;
}

std::string AntiSybilRegistry::pubkey_hex(const std::array<std::uint8_t, 32>& pk) { return hex_key(pk); }

Result<void> AntiSybilRegistry::register_identity(const NodeIdentity& id, std::uint64_t now) {
  if (!verify_identity(id)) return MakeError(ErrorCode::kInvalidArgument, "invalid identity signature");
  if (!identity_fresh(id, now, cfg_.identity_max_age_seconds)) return MakeError(ErrorCode::kInvalidArgument, "identity not fresh");
  const auto key = hex_key(id.node_pubkey);
  if (records_.find(key) != records_.end()) return MakeError(ErrorCode::kInvalidArgument, "duplicate identity");

  // operator diversity limit
  std::size_t op_count = 0;
  for (const auto& [_, r] : records_) {
    if (r.identity.operator_pubkey == id.operator_pubkey) ++op_count;
  }
  if (op_count >= cfg_.max_nodes_per_operator) return MakeError(ErrorCode::kInvalidArgument, "operator node cap exceeded");

  RegistrationRecord rec;
  rec.identity = id;
  rec.last_seen = now;
  records_[key] = std::move(rec);
  return Result<void>{};
}

Result<void> AntiSybilRegistry::rotate_identity(const IdentityRotation& rotation, const NodeIdentity& new_identity, std::uint64_t now) {
  if (!verify_rotation(rotation)) return MakeError(ErrorCode::kInvalidArgument, "invalid rotation signature");
  if (!verify_identity(new_identity)) return MakeError(ErrorCode::kInvalidArgument, "invalid new identity signature");
  if (new_identity.node_pubkey != rotation.new_node_pubkey) return MakeError(ErrorCode::kInvalidArgument, "new identity pubkey mismatch");
  if (!identity_fresh(new_identity, now, cfg_.identity_max_age_seconds)) return MakeError(ErrorCode::kInvalidArgument, "new identity not fresh");
  const auto old_key = hex_key(rotation.old_node_pubkey);
  auto it = records_.find(old_key);
  if (it == records_.end()) return MakeError(ErrorCode::kNotFound, "old identity not found");
  RegistrationRecord rec = it->second;
  rec.identity = new_identity;
  rec.last_seen = now;
  records_.erase(it);
  records_[hex_key(rotation.new_node_pubkey)] = std::move(rec);
  return Result<void>{};
}

bool AntiSybilRegistry::has_identity(const std::array<std::uint8_t, 32>& node_pubkey) const {
  return records_.find(hex_key(node_pubkey)) != records_.end();
}

const RegistrationRecord* AntiSybilRegistry::find(const std::array<std::uint8_t, 32>& node_pubkey) const {
  auto it = records_.find(hex_key(node_pubkey));
  if (it == records_.end()) return nullptr;
  return &it->second;
}

AntiSybilAssessment AntiSybilRegistry::assess(const NodeIdentity& id, std::uint64_t now) const {
  AntiSybilAssessment a;
  a.node_pubkey = id.node_pubkey;

  if (!verify_identity(id)) {
    a.signals.push_back({"invalid_signature", "identity signature invalid", 100});
  }
  if (!identity_fresh(id, now, cfg_.identity_max_age_seconds)) {
    a.signals.push_back({"stale_identity", "identity expired or too old", 70});
  }

  std::size_t same_operator = 0;
  std::size_t same_endpoint_prefix = 0;
  std::size_t same_wallet = 0;
  const auto prefix = endpoint_prefix(id.network_endpoint);
  for (const auto& [_, r] : records_) {
    if (r.identity.node_pubkey == id.node_pubkey) continue;
    if (r.identity.operator_pubkey == id.operator_pubkey) ++same_operator;
    if (!prefix.empty() && endpoint_prefix(r.identity.network_endpoint) == prefix) ++same_endpoint_prefix;
    if (!id.wallet_address.empty() && r.identity.wallet_address == id.wallet_address) ++same_wallet;
  }
  if (same_operator + 1 > cfg_.max_nodes_per_operator) {
    a.signals.push_back({"operator_cap", "too many nodes for operator", 80});
  }
  if (same_endpoint_prefix + 1 > cfg_.max_nodes_per_endpoint_prefix) {
    a.signals.push_back({"endpoint_diversity", "too many nodes from same endpoint prefix (signal only)", 40});
  }
  if (same_wallet > 0) {
    a.signals.push_back({"wallet_reuse", "wallet address reused across nodes (signal)", 35});
  }
  if (cfg_.enforce_collusion_signals) {
    if (same_operator + 1 > cfg_.collusion_operator_cluster_max) {
      a.signals.push_back({"collusion_operator_cluster", "operator cluster exceeds collusion threshold", 150});
    }
    if (!prefix.empty() && same_endpoint_prefix + 1 > cfg_.collusion_endpoint_cluster_max) {
      a.signals.push_back({"collusion_endpoint_cluster", "endpoint prefix cluster exceeds collusion threshold", 150});
    }
    if (!id.wallet_address.empty() && same_wallet > cfg_.collusion_wallet_reuse_max) {
      a.signals.push_back({"collusion_wallet_reuse", "wallet reuse exceeds collusion threshold", 150});
    }
  }

  const auto* rec = find(id.node_pubkey);
  if (rec != nullptr && rec->contribution_units > cfg_.max_contribution_per_node) {
    a.signals.push_back({"contribution_cap_node", "node contribution cap exceeded", 60});
  }

  std::uint64_t op_units = 0;
  for (const auto& [_, r] : records_) {
    if (r.identity.operator_pubkey == id.operator_pubkey) op_units += r.contribution_units;
  }
  if (op_units > cfg_.max_contribution_per_operator) {
    a.signals.push_back({"contribution_cap_operator", "operator contribution cap exceeded", 65});
  }

  std::uint32_t risk = 0;
  for (const auto& s : a.signals) risk = std::min<std::uint32_t>(100, risk + s.severity / 2);
  a.risk_score = risk;
  a.allow_contribution = risk < 70;
  return a;
}

Result<void> AntiSybilRegistry::record_contribution(const std::array<std::uint8_t, 32>& node_pubkey, std::uint64_t units) {
  auto it = records_.find(hex_key(node_pubkey));
  if (it == records_.end()) return MakeError(ErrorCode::kNotFound, "identity not found");
  it->second.contribution_units += units;
  return Result<void>{};
}

bool evidence_fresh(std::uint64_t evidence_timestamp, std::uint64_t now, std::uint64_t max_age_seconds) {
  if (evidence_timestamp > now) return false;
  return (now - evidence_timestamp) <= max_age_seconds;
}

std::vector<SuspicionSignal> detect_collusion_signals(const std::vector<NodeIdentity>& identities) {
  std::vector<SuspicionSignal> signals;
  std::unordered_map<std::string, std::size_t> op_counts;
  std::unordered_map<std::string, std::size_t> ep_counts;
  std::unordered_map<std::string, std::size_t> wallet_counts;
  for (const auto& id : identities) {
    op_counts[hex_key(id.operator_pubkey)]++;
    const auto prefix = AntiSybilRegistry::endpoint_prefix(id.network_endpoint);
    if (!prefix.empty()) ep_counts[prefix]++;
    if (!id.wallet_address.empty()) wallet_counts[id.wallet_address]++;
  }
  for (const auto& [k, v] : op_counts) {
    if (v > 3) signals.push_back({"collusion_operator_cluster", "multiple nodes share operator key: " + k.substr(0, 16), 60});
  }
  for (const auto& [k, v] : ep_counts) {
    if (v > 5) signals.push_back({"collusion_endpoint_cluster", "many nodes share endpoint prefix (signal only): " + k, 35});
  }
  for (const auto& [k, v] : wallet_counts) {
    if (v > 1) signals.push_back({"collusion_wallet_reuse", "wallet reused across nodes", 40});
  }
  return signals;
}

Result<void> AntiSybilRegistry::register_simple(const SimpleParticipant& p, std::uint64_t now, bool remote) {
  if (p.node_key.empty()) return MakeError(ErrorCode::kInvalidArgument, "node_key required");
  if (p.operator_key.empty()) return MakeError(ErrorCode::kInvalidArgument, "operator_key required");
  if (cfg_.require_verified_identity_remote && remote && !p.verified) {
    return MakeError(ErrorCode::kUnauthorized, "verified identity required for remote participant");
  }
  if (cfg_.require_full_signed_identity_remote && remote) {
    if (p.identity_pubkey_hex.empty() || records_.find(p.identity_pubkey_hex) == records_.end()) {
      return MakeError(ErrorCode::kUnauthorized, "full signed NodeIdentity required for remote participant");
    }
  }

  if (auto it = simple_records_.find(p.node_key); it != simple_records_.end()) {
    auto& rec = it->second;
    if (rec.suspended) return MakeError(ErrorCode::kForbidden, "participant suspended");
    if (rec.quarantined) return MakeError(ErrorCode::kForbidden, "participant quarantined");
    if (cfg_.require_operator_policy && !rec.policy_ok) return MakeError(ErrorCode::kForbidden, "operator policy not satisfied");
    if (cfg_.require_bond_or_stake && !rec.bond_or_stake_ok && !has_valid_stake(p.node_key, now, 0)) return MakeError(ErrorCode::kForbidden, "bond or stake required");

    if (cfg_.enforce_operator_cap) {
      std::size_t op_count = 0;
      for (const auto& [key, other] : simple_records_) {
        if (key != p.node_key && other.participant.operator_key == p.operator_key) ++op_count;
      }
      if (op_count >= cfg_.max_nodes_per_operator) {
        return MakeError(ErrorCode::kInvalidArgument, "operator node cap exceeded");
      }
    }
    if (cfg_.enforce_wallet_cap && !p.wallet_address.empty()) {
      std::size_t wallet_count = 0;
      for (const auto& [key, other] : simple_records_) {
        if (key != p.node_key && !other.participant.wallet_address.empty() &&
            other.participant.wallet_address == p.wallet_address) ++wallet_count;
      }
      if (wallet_count >= cfg_.max_nodes_per_wallet) {
        return MakeError(ErrorCode::kInvalidArgument, "wallet node cap exceeded");
      }
    }
    if (cfg_.enforce_endpoint_cap && !p.network_endpoint.empty()) {
      const auto prefix = endpoint_prefix(p.network_endpoint);
      std::size_t ep_count = 0;
      for (const auto& [key, other] : simple_records_) {
        if (key != p.node_key && !other.participant.network_endpoint.empty() &&
            endpoint_prefix(other.participant.network_endpoint) == prefix) ++ep_count;
      }
      if (ep_count >= cfg_.max_nodes_per_endpoint_prefix) {
        return MakeError(ErrorCode::kInvalidArgument, "endpoint prefix cap exceeded");
      }
    }

    const bool was_verified = rec.participant.verified;
    const std::string prev_pk = rec.participant.identity_pubkey_hex;
    const std::string prev_ep = rec.participant.network_endpoint;
    rec.participant = p;
    if (was_verified) rec.participant.verified = true;
    if (rec.participant.identity_pubkey_hex.empty()) rec.participant.identity_pubkey_hex = prev_pk;
    if (!prev_ep.empty() && !p.network_endpoint.empty() && endpoint_prefix(prev_ep) != endpoint_prefix(p.network_endpoint)) {
      rec.endpoint_changes++;
    }
    if (rec.endpoint_changes > cfg_.max_endpoint_changes_per_node) {
      return MakeError(ErrorCode::kForbidden, "endpoint churn limit exceeded");
    }
    rec.last_seen = now;
    return Result<void>{};
  }

  if (cfg_.enforce_operator_cap) {
    std::size_t op_count = 0;
    for (const auto& [_, r] : simple_records_) {
      if (r.participant.operator_key == p.operator_key) ++op_count;
    }
    if (op_count >= cfg_.max_nodes_per_operator) {
      return MakeError(ErrorCode::kInvalidArgument, "operator node cap exceeded");
    }
  }

  if (cfg_.enforce_endpoint_cap && !p.network_endpoint.empty()) {
    const auto prefix = endpoint_prefix(p.network_endpoint);
    std::size_t ep_count = 0;
    for (const auto& [_, r] : simple_records_) {
      if (!r.participant.network_endpoint.empty() && endpoint_prefix(r.participant.network_endpoint) == prefix) ++ep_count;
    }
    if (ep_count >= cfg_.max_nodes_per_endpoint_prefix) {
      return MakeError(ErrorCode::kInvalidArgument, "endpoint prefix cap exceeded");
    }
  }

  if (cfg_.enforce_wallet_cap && !p.wallet_address.empty()) {
    std::size_t wallet_count = 0;
    for (const auto& [_, r] : simple_records_) {
      if (!r.participant.wallet_address.empty() && r.participant.wallet_address == p.wallet_address) ++wallet_count;
    }
    if (wallet_count >= cfg_.max_nodes_per_wallet) {
      return MakeError(ErrorCode::kInvalidArgument, "wallet node cap exceeded");
    }
  }

  if (cfg_.enforce_endpoint_window_cap && !p.network_endpoint.empty() && cfg_.endpoint_window_seconds > 0) {
    const auto prefix = endpoint_prefix(p.network_endpoint);
    std::size_t recent = 0;
    for (const auto& [_, r] : simple_records_) {
      if (r.participant.network_endpoint.empty()) continue;
      if (endpoint_prefix(r.participant.network_endpoint) != prefix) continue;
      if (now >= r.participant.registered_at && (now - r.participant.registered_at) <= cfg_.endpoint_window_seconds) ++recent;
    }
    if (recent >= cfg_.max_registrations_per_endpoint_prefix_window) {
      return MakeError(ErrorCode::kForbidden, "endpoint registration window cap exceeded");
    }
  }

  SimpleRecord rec;
  rec.participant = p;
  rec.participant.registered_at = p.registered_at ? p.registered_at : now;
  rec.last_seen = now;
  simple_records_[p.node_key] = std::move(rec);
  return Result<void>{};
}

AntiSybilAssessment AntiSybilRegistry::assess_simple(const SimpleParticipant& p, std::uint64_t now) const {
  AntiSybilAssessment a;
  a.node_pubkey.fill(0);

  std::size_t same_operator = 0;
  std::size_t same_endpoint_prefix = 0;
  std::size_t same_wallet = 0;
  std::size_t recent_endpoint_regs = 0;
  const auto prefix = endpoint_prefix(p.network_endpoint);
  for (const auto& [k, r] : simple_records_) {
    if (k == p.node_key) continue;
    if (!p.operator_key.empty() && r.participant.operator_key == p.operator_key) ++same_operator;
    if (!prefix.empty() && !r.participant.network_endpoint.empty() && endpoint_prefix(r.participant.network_endpoint) == prefix) {
      ++same_endpoint_prefix;
      if (cfg_.endpoint_window_seconds > 0 && now >= r.participant.registered_at && (now - r.participant.registered_at) <= cfg_.endpoint_window_seconds) {
        ++recent_endpoint_regs;
      }
    }
    if (!p.wallet_address.empty() && !r.participant.wallet_address.empty() && r.participant.wallet_address == p.wallet_address) ++same_wallet;
  }
  if (cfg_.enforce_operator_cap && same_operator + 1 > cfg_.max_nodes_per_operator) {
    a.signals.push_back({"operator_cap", "too many nodes for operator", 80});
  }
  if (cfg_.enforce_endpoint_cap && !prefix.empty() && same_endpoint_prefix + 1 > cfg_.max_nodes_per_endpoint_prefix) {
    a.signals.push_back({"endpoint_diversity", "too many nodes from same endpoint prefix", 60});
  }
  if (cfg_.enforce_endpoint_window_cap && !prefix.empty() && recent_endpoint_regs + 1 > cfg_.max_registrations_per_endpoint_prefix_window) {
    a.signals.push_back({"endpoint_window_cap", "too many registrations from endpoint prefix in time window", 70});
  }
  if (cfg_.enforce_wallet_cap && !p.wallet_address.empty() && same_wallet + 1 > cfg_.max_nodes_per_wallet) {
    a.signals.push_back({"wallet_cap", "too many nodes for wallet address", 75});
  } else if (same_wallet > 0) {
    a.signals.push_back({"wallet_reuse", "wallet address reused across nodes (signal)", 35});
  }
  if (cfg_.enforce_collusion_signals) {
    if (!p.operator_key.empty() && same_operator + 1 > cfg_.collusion_operator_cluster_max) {
      a.signals.push_back({"collusion_operator_cluster", "operator cluster exceeds collusion threshold", 150});
    }
    if (!prefix.empty() && same_endpoint_prefix + 1 > cfg_.collusion_endpoint_cluster_max) {
      a.signals.push_back({"collusion_endpoint_cluster", "endpoint prefix cluster exceeds collusion threshold", 150});
    }
    if (!p.wallet_address.empty() && same_wallet > cfg_.collusion_wallet_reuse_max) {
      a.signals.push_back({"collusion_wallet_reuse", "wallet reuse exceeds collusion threshold", 150});
    }
  }
  if (cfg_.require_verified_identity_remote && !p.verified) {
    a.signals.push_back({"unverified_identity", "remote participant identity is not cryptographically verified", 70});
  }
  if (cfg_.require_full_signed_identity_remote) {
    const bool full_ok = !p.identity_pubkey_hex.empty() && (records_.find(p.identity_pubkey_hex) != records_.end());
    if (!full_ok) {
      a.signals.push_back({"full_identity_required", "full signed NodeIdentity registration required", 150});
    }
  }

  std::uint64_t op_units = 0;
  std::uint64_t wallet_units = 0;
  for (const auto& [_, r] : simple_records_) {
    if (!p.operator_key.empty() && r.participant.operator_key == p.operator_key) op_units += r.contribution_units;
    if (!p.wallet_address.empty() && r.participant.wallet_address == p.wallet_address) wallet_units += r.contribution_units;
  }
  auto it = simple_records_.find(p.node_key);
  if (it != simple_records_.end()) {
    const auto& r = it->second;
    if (r.suspended) a.signals.push_back({"suspended", "participant suspended: " + r.status_reason, 150});
    if (r.quarantined) a.signals.push_back({"quarantined", "participant quarantined: " + r.status_reason, 150});
    if (cfg_.require_operator_policy && !r.policy_ok) a.signals.push_back({"operator_policy", "operator policy not satisfied", 90});
    if (cfg_.require_bond_or_stake && !r.bond_or_stake_ok && !has_valid_stake(p.node_key, now, 0)) a.signals.push_back({"bond_or_stake", "bond or stake required", 150});
    if (cfg_.enforce_contribution_caps && r.contribution_units > cfg_.max_contribution_per_node) {
      a.signals.push_back({"contribution_cap_node", "node contribution cap exceeded", 60});
    }
    if (cfg_.enforce_contribution_caps && !p.wallet_address.empty() && wallet_units > cfg_.max_contribution_per_wallet) {
      a.signals.push_back({"contribution_cap_wallet", "wallet contribution cap exceeded", 65});
    }
    if (cfg_.enforce_contribution_window && r.contribution_in_window > cfg_.max_contribution_per_window) {
      a.signals.push_back({"contribution_window", "contribution window exceeded", 70});
    }
    if (r.endpoint_changes > cfg_.max_endpoint_changes_per_node) {
      a.signals.push_back({"endpoint_churn", "node changed endpoint prefix too many times", 70});
    }
  }
  if (cfg_.enforce_contribution_caps && op_units > cfg_.max_contribution_per_operator) {
    a.signals.push_back({"contribution_cap_operator", "operator contribution cap exceeded", 65});
  }

  std::uint32_t risk = 0;
  for (const auto& s : a.signals) risk = std::min<std::uint32_t>(100, risk + s.severity / 2);
  a.risk_score = risk;
  a.allow_contribution = risk < 70;
  return a;
}

Result<void> AntiSybilRegistry::record_contribution_by_key(const std::string& node_key, std::uint64_t units, std::uint64_t now) {
  auto it = simple_records_.find(node_key);
  if (it == simple_records_.end()) return MakeError(ErrorCode::kNotFound, "identity not found");
  auto& r = it->second;
  if (r.suspended) return MakeError(ErrorCode::kForbidden, "participant suspended");
  if (r.quarantined) return MakeError(ErrorCode::kForbidden, "participant quarantined");
  if (cfg_.require_operator_policy && !r.policy_ok) return MakeError(ErrorCode::kForbidden, "operator policy not satisfied");
  if (cfg_.require_bond_or_stake && !r.bond_or_stake_ok && !has_valid_stake(node_key, now, 0)) return MakeError(ErrorCode::kForbidden, "bond or stake required");

  if (cfg_.enforce_contribution_window && cfg_.contribution_window_seconds > 0) {
    if (now == 0) now = static_cast<std::uint64_t>(std::time(nullptr));
    if (r.contribution_window_start == 0 || now < r.contribution_window_start || (now - r.contribution_window_start) >= cfg_.contribution_window_seconds) {
      r.contribution_window_start = now;
      r.contribution_in_window = 0;
    }
    if (r.contribution_in_window + units > cfg_.max_contribution_per_window) {
      r.quarantined = true;
      r.status_reason = "contribution_window_exceeded";
      return MakeError(ErrorCode::kForbidden, "contribution window exceeded");
    }
    r.contribution_in_window += units;
  }

  r.contribution_units += units;
  if (cfg_.enforce_contribution_caps) {
    if (r.contribution_units > cfg_.max_contribution_per_node) {
      r.quarantined = true;
      r.status_reason = "contribution_cap_node";
      return MakeError(ErrorCode::kForbidden, "node contribution cap exceeded");
    }
    std::uint64_t op_units = 0;
    std::uint64_t wallet_units = 0;
    for (const auto& [_, o] : simple_records_) {
      if (o.participant.operator_key == r.participant.operator_key) op_units += o.contribution_units;
      if (!r.participant.wallet_address.empty() && o.participant.wallet_address == r.participant.wallet_address) wallet_units += o.contribution_units;
    }
    if (op_units > cfg_.max_contribution_per_operator) {
      r.quarantined = true; r.status_reason = "contribution_cap_operator";
      return MakeError(ErrorCode::kForbidden, "operator contribution cap exceeded");
    }
    if (!r.participant.wallet_address.empty() && wallet_units > cfg_.max_contribution_per_wallet) {
      r.quarantined = true; r.status_reason = "contribution_cap_wallet";
      return MakeError(ErrorCode::kForbidden, "wallet contribution cap exceeded");
    }
  }
  return Result<void>{};
}

Result<void> AntiSybilRegistry::suspend_key(const std::string& node_key, const std::string& reason) {
  auto it = simple_records_.find(node_key);
  if (it == simple_records_.end()) return MakeError(ErrorCode::kNotFound, "identity not found");
  it->second.suspended = true;
  it->second.status_reason = reason;
  return Result<void>{};
}

Result<void> AntiSybilRegistry::unsuspend_key(const std::string& node_key) {
  auto it = simple_records_.find(node_key);
  if (it == simple_records_.end()) return MakeError(ErrorCode::kNotFound, "identity not found");
  it->second.suspended = false;
  it->second.quarantined = false;
  it->second.status_reason.clear();
  return Result<void>{};
}

Result<void> AntiSybilRegistry::quarantine_key(const std::string& node_key, const std::string& reason) {
  auto it = simple_records_.find(node_key);
  if (it == simple_records_.end()) return MakeError(ErrorCode::kNotFound, "identity not found");
  it->second.quarantined = true;
  it->second.status_reason = reason;
  return Result<void>{};
}

Result<void> AntiSybilRegistry::set_policy_state(const std::string& node_key, bool policy_ok, bool bond_or_stake_ok, const std::string& reason) {
  auto it = simple_records_.find(node_key);
  if (it == simple_records_.end()) return MakeError(ErrorCode::kNotFound, "identity not found");
  it->second.policy_ok = policy_ok;
  it->second.bond_or_stake_ok = bond_or_stake_ok;
  it->second.status_reason = reason;
  return Result<void>{};
}

Result<void> AntiSybilRegistry::set_stake_record(const StakeVerificationRecord& rec) {
  if (rec.node_key.empty()) return MakeError(ErrorCode::kInvalidArgument, "node_key required");
  if (rec.amount_atoms == 0) return MakeError(ErrorCode::kInvalidArgument, "amount_atoms required");
  if (rec.source.empty()) return MakeError(ErrorCode::kInvalidArgument, "source required");
  if (rec.tx_ref.empty()) return MakeError(ErrorCode::kInvalidArgument, "tx_ref required for authoritative stake record");
  if (rec.asset.empty()) return MakeError(ErrorCode::kInvalidArgument, "asset required");
  if (rec.locked_until == 0) return MakeError(ErrorCode::kInvalidArgument, "locked_until required");
  if (rec.expires_at == 0) return MakeError(ErrorCode::kInvalidArgument, "expires_at required");
  // Prevent duplicate stake tx_ref reuse across different node keys.
  for (const auto& [k, existing] : stake_records_) {
    if (k != rec.node_key && !existing.tx_ref.empty() && existing.tx_ref == rec.tx_ref && !existing.withdrawn && !existing.slashed) {
      return MakeError(ErrorCode::kInvalidArgument, "stake tx_ref already used by another node");
    }
  }
  stake_records_[rec.node_key] = rec;
  auto it = simple_records_.find(rec.node_key);
  if (it != simple_records_.end()) {
    const auto now = rec.verified_at;
    const bool ok = has_valid_stake(rec.node_key, now ? now : rec.verified_at, 0);
    it->second.bond_or_stake_ok = ok;
    if (!ok && it->second.status_reason.empty()) it->second.status_reason = "stake_invalid";
  }
  return Result<void>{};
}

bool AntiSybilRegistry::has_valid_stake(const std::string& node_key, std::uint64_t now, std::uint64_t min_amount_atoms) const {
  auto it = stake_records_.find(node_key);
  if (it == stake_records_.end()) return false;
  const auto& r = it->second;
  if (r.withdrawn || r.slashed) return false;
  if (!r.finality_confirmed) return false;
  if (r.amount_atoms < min_amount_atoms) return false;
  if (r.expires_at != 0 && now > r.expires_at) return false;
  if (r.locked_until != 0 && now > r.locked_until) return false; // lock expired means no longer bonded
  // Admin/operator attestation is not authoritative stake proof.
  if (r.source == "attestation") return false;
  if (cfg_.stake_verifier_mode == "none" || cfg_.stake_verifier_mode == "attestation") return false;
  // Only accept records produced by the configured authoritative verifier mode.
  if (r.source != cfg_.stake_verifier_mode) return false;
  return true;
}

bool AntiSybilRegistry::has_simple_key(const std::string& node_key) const {
  return simple_records_.find(node_key) != simple_records_.end();
}

bool AntiSybilRegistry::has_full_identity(const std::string& node_pubkey_hex) const {
  return records_.find(node_pubkey_hex) != records_.end();
}

void AntiSybilRegistry::record_audit(const AntiSybilAuditEvent& ev) {
  AntiSybilAuditEvent e = ev;
  e.seq = audit_.empty() ? 1 : (audit_.back().seq + 1);
  e.prev_hash = audit_.empty() ? std::string(64, '0') : audit_.back().event_hash;
  const std::string material = std::to_string(e.seq) + "|" + std::to_string(e.ts) + "|" + e.context + "|" + e.node_key + "|" + e.operator_key + "|" + e.endpoint + "|" + std::to_string(e.risk_score) + "|" + e.signals + "|" + e.decision + "|" + e.prev_hash;
  const auto h = sha256d(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(material.data()), material.size()));
  e.event_hash = to_hex(std::span<const std::uint8_t>(h.data(), h.size()));
  audit_.push_back(std::move(e));
  while (audit_.size() > cfg_.max_audit_events) audit_.pop_front();
}

std::vector<AntiSybilAuditEvent> AntiSybilRegistry::audit_events(std::size_t limit) const {
  std::vector<AntiSybilAuditEvent> out;
  if (limit == 0) return out;
  const std::size_t n = std::min(limit, audit_.size());
  out.reserve(n);
  for (std::size_t i = audit_.size() - n; i < audit_.size(); ++i) out.push_back(audit_[i]);
  return out;
}

std::size_t AntiSybilRegistry::audit_size() const { return audit_.size(); }

std::string AntiSybilRegistry::snapshot_json() const {
  json_t* root = json_object();
  json_t* arr = json_array();
  for (const auto& [k, r] : simple_records_) {
    json_t* o = json_object();
    json_object_set_new(o, "node_key", json_string(k.c_str()));
    json_object_set_new(o, "operator_key", json_string(r.participant.operator_key.c_str()));
    json_object_set_new(o, "wallet_address", json_string(r.participant.wallet_address.c_str()));
    json_object_set_new(o, "network_endpoint", json_string(r.participant.network_endpoint.c_str()));
    json_object_set_new(o, "registered_at", json_integer(static_cast<json_int_t>(r.participant.registered_at)));
    json_object_set_new(o, "last_seen", json_integer(static_cast<json_int_t>(r.last_seen)));
    json_object_set_new(o, "contribution_units", json_integer(static_cast<json_int_t>(r.contribution_units)));
    json_object_set_new(o, "contribution_window_start", json_integer(static_cast<json_int_t>(r.contribution_window_start)));
    json_object_set_new(o, "contribution_in_window", json_integer(static_cast<json_int_t>(r.contribution_in_window)));
    json_object_set_new(o, "endpoint_changes", json_integer(static_cast<json_int_t>(r.endpoint_changes)));
    json_object_set_new(o, "suspended", r.suspended ? json_true() : json_false());
    json_object_set_new(o, "quarantined", r.quarantined ? json_true() : json_false());
    json_object_set_new(o, "policy_ok", r.policy_ok ? json_true() : json_false());
    json_object_set_new(o, "bond_or_stake_ok", r.bond_or_stake_ok ? json_true() : json_false());
    json_object_set_new(o, "status_reason", json_string(r.status_reason.c_str()));
    json_object_set_new(o, "verified", r.participant.verified ? json_true() : json_false());
    json_object_set_new(o, "identity_pubkey_hex", json_string(r.participant.identity_pubkey_hex.c_str()));
    json_array_append_new(arr, o);
  }
  json_t* full_records = json_array();
  for (const auto& [k, r] : records_) {
    json_t* o = json_object();
    const auto& id = r.identity;
    json_object_set_new(o, "node_pubkey", json_string(hex_key(id.node_pubkey).c_str()));
    json_object_set_new(o, "operator_pubkey", json_string(hex_key(id.operator_pubkey).c_str()));
    json_object_set_new(o, "wallet_address", json_string(id.wallet_address.c_str()));
    json_object_set_new(o, "network_endpoint", json_string(id.network_endpoint.c_str()));
    json_object_set_new(o, "registered_at", json_integer(static_cast<json_int_t>(id.registered_at)));
    json_object_set_new(o, "expires_at", json_integer(static_cast<json_int_t>(id.expires_at)));
    json_object_set_new(o, "version", json_integer(static_cast<json_int_t>(id.version)));
    json_object_set_new(o, "registration_nonce", json_string(hex_key(id.registration_nonce).c_str()));
    json_object_set_new(o, "signature", json_string(to_hex(std::span<const std::uint8_t>(id.signature.data(), id.signature.size())).c_str()));
    json_object_set_new(o, "last_seen", json_integer(static_cast<json_int_t>(r.last_seen)));
    json_object_set_new(o, "contribution_units", json_integer(static_cast<json_int_t>(r.contribution_units)));
    json_object_set_new(o, "suspended", r.suspended ? json_true() : json_false());
    json_array_append_new(full_records, o);
  }
  json_t* audit = json_array();
  for (const auto& e : audit_) {
    json_t* o = json_object();
    json_object_set_new(o, "seq", json_integer(static_cast<json_int_t>(e.seq)));
    json_object_set_new(o, "ts", json_integer(static_cast<json_int_t>(e.ts)));
    json_object_set_new(o, "context", json_string(e.context.c_str()));
    json_object_set_new(o, "node_key", json_string(e.node_key.c_str()));
    json_object_set_new(o, "operator_key", json_string(e.operator_key.c_str()));
    json_object_set_new(o, "endpoint", json_string(e.endpoint.c_str()));
    json_object_set_new(o, "risk_score", json_integer(static_cast<json_int_t>(e.risk_score)));
    json_object_set_new(o, "signals", json_string(e.signals.c_str()));
    json_object_set_new(o, "decision", json_string(e.decision.c_str()));
    json_object_set_new(o, "prev_hash", json_string(e.prev_hash.c_str()));
    json_object_set_new(o, "event_hash", json_string(e.event_hash.c_str()));
    json_array_append_new(audit, o);
  }
  json_t* stake = json_array();
  for (const auto& [k, r] : stake_records_) {
    json_t* o = json_object();
    json_object_set_new(o, "node_key", json_string(r.node_key.c_str()));
    json_object_set_new(o, "owner", json_string(r.owner.c_str()));
    json_object_set_new(o, "asset", json_string(r.asset.c_str()));
    json_object_set_new(o, "amount_atoms", json_integer(static_cast<json_int_t>(r.amount_atoms)));
    json_object_set_new(o, "locked_until", json_integer(static_cast<json_int_t>(r.locked_until)));
    json_object_set_new(o, "expires_at", json_integer(static_cast<json_int_t>(r.expires_at)));
    json_object_set_new(o, "tx_ref", json_string(r.tx_ref.c_str()));
    json_object_set_new(o, "finality_confirmed", r.finality_confirmed ? json_true() : json_false());
    json_object_set_new(o, "withdrawn", r.withdrawn ? json_true() : json_false());
    json_object_set_new(o, "slashed", r.slashed ? json_true() : json_false());
    json_object_set_new(o, "source", json_string(r.source.c_str()));
    json_object_set_new(o, "verified_at", json_integer(static_cast<json_int_t>(r.verified_at)));
    json_array_append_new(stake, o);
  }
  json_object_set_new(root, "version", json_integer(3));
  json_object_set_new(root, "simple_records", arr);
  json_object_set_new(root, "full_records", full_records);
  json_object_set_new(root, "audit", audit);
  json_object_set_new(root, "stake_records", stake);
  char* text = json_dumps(root, JSON_COMPACT);
  std::string out = text ? text : "{}";
  if (text) free(text);
  json_decref(root);
  return out;
}

Result<void> AntiSybilRegistry::restore_json(const std::string& json_text) {
  if (json_text.empty()) return Result<void>{};
  json_error_t err;
  json_t* root = json_loads(json_text.c_str(), 0, &err);
  if (!root || !json_is_object(root)) { if (root) json_decref(root); return MakeError(ErrorCode::kInvalidArgument, "invalid anti-sybil json"); }
  const auto original_simple = simple_records_;
  const auto original_full = records_;
  const auto original_stake = stake_records_;
  const auto original_audit = audit_;
  const auto rollback = [&]() {
    simple_records_ = original_simple;
    records_ = original_full;
    stake_records_ = original_stake;
    audit_ = original_audit;
  };
  json_t* arr = json_object_get(root, "simple_records");
  if (!json_is_array(arr)) { json_decref(root); return Result<void>{}; }
  std::unordered_map<std::string, SimpleRecord> restored;
  const size_t n = json_array_size(arr);
  for (size_t i = 0; i < n; ++i) {
    json_t* o = json_array_get(arr, i);
    if (!json_is_object(o)) continue;
    auto gs = [&](const char* k) -> std::string {
      json_t* v = json_object_get(o, k);
      return (v && json_is_string(v)) ? json_string_value(v) : "";
    };
    auto gi = [&](const char* k) -> std::uint64_t {
      json_t* v = json_object_get(o, k);
      return (v && json_is_integer(v)) ? static_cast<std::uint64_t>(json_integer_value(v)) : 0;
    };
    SimpleRecord r;
    r.participant.node_key = gs("node_key");
    r.participant.operator_key = gs("operator_key");
    r.participant.wallet_address = gs("wallet_address");
    r.participant.network_endpoint = gs("network_endpoint");
    r.participant.registered_at = gi("registered_at");
    r.last_seen = gi("last_seen");
    r.contribution_units = gi("contribution_units");
    r.contribution_window_start = gi("contribution_window_start");
    r.contribution_in_window = gi("contribution_in_window");
    r.endpoint_changes = static_cast<std::uint32_t>(gi("endpoint_changes"));
    json_t* sus = json_object_get(o, "suspended");
    r.suspended = sus && json_is_true(sus);
    json_t* quar = json_object_get(o, "quarantined");
    r.quarantined = quar && json_is_true(quar);
    json_t* pok = json_object_get(o, "policy_ok");
    r.policy_ok = !pok || json_is_true(pok);
    json_t* bok = json_object_get(o, "bond_or_stake_ok");
    r.bond_or_stake_ok = bok && json_is_true(bok);
    r.status_reason = gs("status_reason");
    json_t* ver = json_object_get(o, "verified");
    r.participant.verified = ver && json_is_true(ver);
    r.participant.identity_pubkey_hex = gs("identity_pubkey_hex");
    if (!r.participant.node_key.empty()) restored[r.participant.node_key] = std::move(r);
  }

  std::unordered_map<std::string, RegistrationRecord> restored_full;
  json_t* full_records = json_object_get(root, "full_records");
  if (json_is_array(full_records)) {
    const size_t fn = json_array_size(full_records);
    for (size_t i = 0; i < fn; ++i) {
      json_t* o = json_array_get(full_records, i);
      if (!json_is_object(o)) continue;
      auto gs = [&](const char* k) -> std::string {
        json_t* v = json_object_get(o, k);
        return (v && json_is_string(v)) ? json_string_value(v) : "";
      };
      auto gi = [&](const char* k) -> std::uint64_t {
        json_t* v = json_object_get(o, k);
        return (v && json_is_integer(v)) ? static_cast<std::uint64_t>(json_integer_value(v)) : 0;
      };
      std::vector<std::uint8_t> node_bytes;
      std::vector<std::uint8_t> op_bytes;
      std::vector<std::uint8_t> nonce_bytes;
      std::vector<std::uint8_t> signature_bytes;
      if (!from_hex(gs("node_pubkey"), node_bytes) || node_bytes.size() != 32 ||
          !from_hex(gs("operator_pubkey"), op_bytes) || op_bytes.size() != 32 ||
          !from_hex(gs("registration_nonce"), nonce_bytes) || nonce_bytes.size() != 32 ||
          !from_hex(gs("signature"), signature_bytes) || signature_bytes.size() != 64) {
        json_decref(root);
        return MakeError(ErrorCode::kInvalidArgument, "invalid full identity in anti-sybil snapshot");
      }
      NodeIdentity id;
      std::copy(node_bytes.begin(), node_bytes.end(), id.node_pubkey.begin());
      std::copy(op_bytes.begin(), op_bytes.end(), id.operator_pubkey.begin());
      std::copy(nonce_bytes.begin(), nonce_bytes.end(), id.registration_nonce.begin());
      std::copy(signature_bytes.begin(), signature_bytes.end(), id.signature.begin());
      id.wallet_address = gs("wallet_address");
      id.network_endpoint = gs("network_endpoint");
      id.registered_at = gi("registered_at");
      id.expires_at = gi("expires_at");
      id.version = gi("version");
      if (id.version == 0) id.version = 1;
      if (!verify_identity(id)) {
        json_decref(root);
        return MakeError(ErrorCode::kInvalidArgument, "invalid full identity signature in anti-sybil snapshot");
      }
      RegistrationRecord rr;
      rr.identity = id;
      rr.last_seen = gi("last_seen");
      rr.contribution_units = gi("contribution_units");
      json_t* sus = json_object_get(o, "suspended");
      rr.suspended = sus && json_is_true(sus);
      restored_full[gs("node_pubkey")] = std::move(rr);
    }
  }
  simple_records_.swap(restored);
  records_.swap(restored_full);

  audit_.clear();
  json_t* audit = json_object_get(root, "audit");
  if (json_is_array(audit)) {
    const size_t an = json_array_size(audit);
    for (size_t i = 0; i < an; ++i) {
      json_t* o = json_array_get(audit, i);
      if (!json_is_object(o)) continue;
      auto gs = [&](const char* k) -> std::string {
        json_t* v = json_object_get(o, k);
        return (v && json_is_string(v)) ? json_string_value(v) : "";
      };
      auto gi = [&](const char* k) -> std::uint64_t {
        json_t* v = json_object_get(o, k);
        return (v && json_is_integer(v)) ? static_cast<std::uint64_t>(json_integer_value(v)) : 0;
      };
      AntiSybilAuditEvent e;
      e.seq = gi("seq");
      e.ts = gi("ts");
      e.context = gs("context");
      e.node_key = gs("node_key");
      e.operator_key = gs("operator_key");
      e.endpoint = gs("endpoint");
      e.risk_score = static_cast<std::uint32_t>(gi("risk_score"));
      e.signals = gs("signals");
      e.decision = gs("decision");
      e.prev_hash = gs("prev_hash");
      e.event_hash = gs("event_hash");
      audit_.push_back(std::move(e));
    }
    while (audit_.size() > cfg_.max_audit_events) audit_.pop_front();
  }

  stake_records_.clear();
  json_t* stake = json_object_get(root, "stake_records");
  if (json_is_array(stake)) {
    const size_t sn = json_array_size(stake);
    for (size_t i = 0; i < sn; ++i) {
      json_t* o = json_array_get(stake, i);
      if (!json_is_object(o)) continue;
      auto gs = [&](const char* k) -> std::string { json_t* v=json_object_get(o,k); return (v&&json_is_string(v))?json_string_value(v):""; };
      auto gi = [&](const char* k) -> std::uint64_t { json_t* v=json_object_get(o,k); return (v&&json_is_integer(v))?static_cast<std::uint64_t>(json_integer_value(v)):0; };
      auto gb = [&](const char* k) -> bool { json_t* v=json_object_get(o,k); return v && json_is_true(v); };
      StakeVerificationRecord r;
      r.node_key = gs("node_key");
      r.owner = gs("owner");
      r.asset = gs("asset");
      r.amount_atoms = gi("amount_atoms");
      r.locked_until = gi("locked_until");
      r.expires_at = gi("expires_at");
      r.tx_ref = gs("tx_ref");
      r.finality_confirmed = gb("finality_confirmed");
      r.withdrawn = gb("withdrawn");
      r.slashed = gb("slashed");
      r.source = gs("source");
      r.verified_at = gi("verified_at");
      if (!r.node_key.empty()) stake_records_[r.node_key] = std::move(r);
    }
  }
  // Audit chain integrity verification: do not trust valid JSON alone.
  std::uint64_t expected_seq = 0;
  std::string expected_prev(64, '0');
  bool first = true;
  for (const auto& e : audit_) {
    if (e.seq == 0) { json_decref(root); rollback(); return MakeError(ErrorCode::kInvalidArgument, "audit snapshot seq invalid"); }
    if (!first && e.seq != expected_seq + 1) { json_decref(root); rollback(); return MakeError(ErrorCode::kInvalidArgument, "audit snapshot seq discontinuity"); }
    if (!first && !e.prev_hash.empty() && e.prev_hash != expected_prev) { json_decref(root); rollback(); return MakeError(ErrorCode::kInvalidArgument, "audit snapshot prev_hash mismatch"); }
    expected_seq = e.seq;
    first = false;
    if (!e.event_hash.empty()) {
      const std::string material = std::to_string(e.seq) + "|" + std::to_string(e.ts) + "|" + e.context + "|" + e.node_key + "|" + e.operator_key + "|" + e.endpoint + "|" + std::to_string(e.risk_score) + "|" + e.signals + "|" + e.decision + "|" + (e.prev_hash.empty() ? std::string(64, '0') : e.prev_hash);
      const auto h = sha256d(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(material.data()), material.size()));
      const std::string expect_hash = to_hex(std::span<const std::uint8_t>(h.data(), h.size()));
      if (e.event_hash != expect_hash) { json_decref(root); rollback(); return MakeError(ErrorCode::kInvalidArgument, "audit snapshot event_hash mismatch"); }
      expected_prev = e.event_hash;
    } else {
      expected_prev = std::string(64, '0');
    }
  }
  json_decref(root);
  return Result<void>{};
}

}  // namespace phantomx::poi
