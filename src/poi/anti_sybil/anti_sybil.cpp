#include "phantomx/poi/anti_sybil/anti_sybil.hpp"
#include "phantomx/poi/anti_sybil/audit_sink.hpp"

#include <algorithm>
#include <cctype>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>
#include <unordered_set>

#include <jansson.h>

#include <fcntl.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <io.h>
#ifndef fsync
#define fsync _commit
#endif
#else
#include <unistd.h>
#endif

#include "phantomx/common/crypto.hpp"
#include "phantomx/primitives/hash.hpp"

namespace phantomx::poi {
namespace {
// Canonical material for the anti-sybil audit hash chain. The same formula is
// used when recording an event, verifying the registry snapshot, and
// verifying the local append-only audit file.
std::string audit_event_material(const AntiSybilAuditEvent& e) {
  return std::to_string(e.seq) + "|" + std::to_string(e.ts) + "|" + e.context + "|" +
         e.node_key + "|" + e.operator_key + "|" + e.endpoint + "|" +
         std::to_string(e.risk_score) + "|" + e.signals + "|" + e.decision + "|" +
         (e.prev_hash.empty() ? std::string(64, '0') : e.prev_hash);
}

std::string audit_event_hash(const AntiSybilAuditEvent& e) {
  const std::string material = audit_event_material(e);
  const auto h = sha256d(std::span<const std::uint8_t>(
      reinterpret_cast<const std::uint8_t*>(material.data()), material.size()));
  return to_hex(std::span<const std::uint8_t>(h.data(), h.size()));
}
std::string hex_key(const std::array<std::uint8_t, 32>& pk) {
  return to_hex(std::span<const std::uint8_t>(pk.data(), pk.size()));
}

std::uint64_t saturating_add(std::uint64_t current, std::uint64_t increment) {
  if (increment > std::numeric_limits<std::uint64_t>::max() - current) {
    return std::numeric_limits<std::uint64_t>::max();
  }
  return current + increment;
}

bool exceeds_cap(std::uint64_t current, std::uint64_t increment, std::uint64_t cap) {
  return current > cap || increment > cap - current;
}

std::string lower_ascii(std::string value) {
  std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
    return static_cast<char>(std::tolower(ch));
  });
  return value;
}

std::string trim_ascii(const std::string& value) {
  const auto first = value.find_first_not_of(" \t\r\n");
  if (first == std::string::npos) return {};
  const auto last = value.find_last_not_of(" \t\r\n");
  return value.substr(first, last - first + 1);
}

bool parse_ipv4_host(const std::string& host, std::array<std::uint8_t, 4>& out) {
  std::size_t start = 0;
  for (int part = 0; part < 4; ++part) {
    const auto dot = host.find('.', start);
    const bool last = part == 3;
    if (last != (dot == std::string::npos)) return false;
    const std::string piece = host.substr(start, dot == std::string::npos ? std::string::npos : dot - start);
    if (piece.empty() || piece.size() > 3) return false;
    int value = 0;
    for (const char ch : piece) {
      if (ch < '0' || ch > '9') return false;
      value = value * 10 + (ch - '0');
    }
    if (value > 255) return false;
    out[static_cast<std::size_t>(part)] = static_cast<std::uint8_t>(value);
    start = dot == std::string::npos ? host.size() : dot + 1;
  }
  return start == host.size();
}

bool parse_ipv6_host(const std::string& input, std::array<std::uint16_t, 8>& out) {
  std::string host = input;
  // Normalize an embedded IPv4 suffix (e.g. ::ffff:192.0.2.1) to two hextets.
  if (host.find('.') != std::string::npos) {
    const auto colon = host.rfind(':');
    if (colon == std::string::npos) return false;
    std::array<std::uint8_t, 4> v4{};
    if (!parse_ipv4_host(host.substr(colon + 1), v4)) return false;
    const auto high = (static_cast<std::uint16_t>(v4[0]) << 8) | v4[1];
    const auto low = (static_cast<std::uint16_t>(v4[2]) << 8) | v4[3];
    std::ostringstream hex_groups;
    hex_groups << std::hex << high << ':' << low;
    host = host.substr(0, colon + 1) + hex_groups.str();
  }
  const auto double_colon = host.find("::");
  if (double_colon != std::string::npos && host.find("::", double_colon + 2) != std::string::npos) return false;
  auto parse_groups = [](const std::string& text, std::vector<std::uint16_t>& groups) -> bool {
    if (text.empty()) return true;
    std::size_t start = 0;
    while (start <= text.size()) {
      const auto colon = text.find(':', start);
      const std::string piece = text.substr(start, colon == std::string::npos ? std::string::npos : colon - start);
      if (piece.empty() || piece.size() > 4) return false;
      std::uint32_t value = 0;
      for (const char ch : piece) {
        int digit = -1;
        if (ch >= '0' && ch <= '9') digit = ch - '0';
        else if (ch >= 'a' && ch <= 'f') digit = ch - 'a' + 10;
        else if (ch >= 'A' && ch <= 'F') digit = ch - 'A' + 10;
        if (digit < 0) return false;
        value = (value << 4) | static_cast<std::uint32_t>(digit);
      }
      if (value > 0xffffu) return false;
      groups.push_back(static_cast<std::uint16_t>(value));
      if (colon == std::string::npos) break;
      start = colon + 1;
    }
    return true;
  };

  std::vector<std::uint16_t> left;
  std::vector<std::uint16_t> right;
  if (double_colon == std::string::npos) {
    if (!parse_groups(host, left) || left.size() != 8) return false;
  } else {
    if (!parse_groups(host.substr(0, double_colon), left) ||
        !parse_groups(host.substr(double_colon + 2), right) ||
        left.size() + right.size() >= 8) return false;
    left.insert(left.end(), 8 - left.size() - right.size(), 0);
    left.insert(left.end(), right.begin(), right.end());
  }
  std::copy(left.begin(), left.end(), out.begin());
  return true;
}

std::string host_from_endpoint(const std::string& endpoint) {
  std::string value = trim_ascii(endpoint);
  const auto scheme = value.find("://");
  if (scheme != std::string::npos) value = value.substr(scheme + 3);
  const auto path = value.find_first_of("/?#");
  if (path != std::string::npos) value = value.substr(0, path);
  const auto at = value.rfind('@');
  if (at != std::string::npos) value = value.substr(at + 1);
  if (!value.empty() && value.front() == '[') {
    const auto close = value.find(']');
    return close == std::string::npos ? value.substr(1) : value.substr(1, close - 1);
  }
  const auto first_colon = value.find(':');
  const auto last_colon = value.rfind(':');
  if (first_colon == std::string::npos) return value;
  if (first_colon == last_colon) return value.substr(0, first_colon); // host:port
  // Multiple colons: either a bare IPv6 literal or an unbracketed IPv6:port.
  std::array<std::uint16_t, 8> groups{};
  if (parse_ipv6_host(value, groups)) return value;
  const auto port_colon = last_colon;
  if (port_colon != std::string::npos && port_colon + 1 < value.size()) {
    const std::string port = value.substr(port_colon + 1);
    const bool numeric_port = !port.empty() && std::all_of(port.begin(), port.end(), [](unsigned char ch) {
      return ch >= '0' && ch <= '9';
    });
    const std::string candidate = value.substr(0, port_colon);
    if (numeric_port && parse_ipv6_host(candidate, groups)) return candidate;
  }
  return value;
}
}  // namespace

namespace {
// Converts an IPv4 host string to a host-order integer. Returns 0 for
// non-IPv4/unknown hosts, which the ASN lookup treats as "unknown".
std::uint32_t ipv4_host_to_u32(const std::string& host) {
  std::array<std::uint8_t, 4> v4{};
  if (!parse_ipv4_host(lower_ascii(host), v4)) return 0;
  return (static_cast<std::uint32_t>(v4[0]) << 24) | (static_cast<std::uint32_t>(v4[1]) << 16) |
         (static_cast<std::uint32_t>(v4[2]) << 8) | static_cast<std::uint32_t>(v4[3]);
}
}  // namespace

std::string AntiSybilRegistry::endpoint_prefix(const std::string& endpoint) {
  // Endpoint/network prefix is a diversity signal only; it is NOT identity.
  // IPv4 is grouped by /24, IPv6 (including IPv4-mapped) by /64. Normalizing
  // the host avoids reporting different strings for the same address.
  std::string host = lower_ascii(host_from_endpoint(endpoint));
  while (!host.empty() && host.back() == '.') host.pop_back();
  if (host.empty()) return {};

  std::array<std::uint8_t, 4> v4{};
  if (parse_ipv4_host(host, v4)) {
    return std::to_string(v4[0]) + "." + std::to_string(v4[1]) + "." + std::to_string(v4[2]) + ".0/24";
  }

  std::array<std::uint16_t, 8> v6{};
  if (parse_ipv6_host(host, v6)) {
    if (v6[0] == 0 && v6[1] == 0 && v6[2] == 0 && v6[3] == 0 && v6[4] == 0 && v6[5] == 0xffff) {
      std::array<std::uint8_t, 4> mapped{{
          static_cast<std::uint8_t>(v6[6] >> 8), static_cast<std::uint8_t>(v6[6] & 0xff),
          static_cast<std::uint8_t>(v6[7] >> 8), static_cast<std::uint8_t>(v6[7] & 0xff)}};
      return std::to_string(mapped[0]) + "." + std::to_string(mapped[1]) + "." +
             std::to_string(mapped[2]) + ".0/24";
    }
    std::ostringstream prefix;
    for (std::size_t i = 0; i < 4; ++i) {
      if (i != 0) prefix << ':';
      prefix << std::hex << std::setw(4) << std::setfill('0') << v6[i];
    }
    prefix << "::/64";
    return prefix.str();
  }

  // Hostname or unrecognized endpoint: keep the old best-effort grouping.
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

Result<void> AntiSybilRegistry::load_asn_db() {
  asn_ranges_.clear();
  if (!cfg_.asn_enabled) return Result<void>{};
  if (cfg_.asn_db_path.empty()) {
    return MakeError(ErrorCode::kInvalidArgument,
                     "anti_sybil.asn_db_path is required when ASN is enabled");
  }
  std::ifstream in(cfg_.asn_db_path);
  if (!in) {
    return MakeError(ErrorCode::kInvalidArgument, "ASN database not found: " + cfg_.asn_db_path);
  }
  std::string line;
  std::size_t lineno = 0;
  while (std::getline(in, line)) {
    ++lineno;
    const auto trimmed = trim_ascii(line);
    if (trimmed.empty() || trimmed.front() == '#') continue;
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (start <= trimmed.size()) {
      const auto comma = trimmed.find(',', start);
      auto item = trimmed.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
      parts.push_back(trim_ascii(item));
      if (comma == std::string::npos) break;
      start = comma + 1;
    }
    if (parts.size() < 3) {
      return MakeError(ErrorCode::kInvalidArgument,
                       "ASN CSV line " + std::to_string(lineno) + " needs start_ip,end_ip,asn");
    }
    const std::uint32_t range_start = ipv4_host_to_u32(parts[0]);
    const std::uint32_t range_end = ipv4_host_to_u32(parts[1]);
    if (range_start == 0 || range_end == 0) {
      // Header row (e.g. start_ip,end_ip,asn) is allowed only as line 1.
      if (lineno == 1) continue;
      return MakeError(ErrorCode::kInvalidArgument,
                       "ASN CSV line " + std::to_string(lineno) + " has an invalid IPv4 address");
    }
    if (range_start > range_end) {
      return MakeError(ErrorCode::kInvalidArgument,
                       "ASN CSV line " + std::to_string(lineno) + " has start_ip > end_ip");
    }
    std::string asn_text = parts[2];
    if (asn_text.size() >= 2 && (asn_text[0] == 'A' || asn_text[0] == 'a') &&
        (asn_text[1] == 'S' || asn_text[1] == 's')) {
      asn_text = asn_text.substr(2);
    }
    std::uint32_t asn = 0;
    try {
      asn = static_cast<std::uint32_t>(std::stoul(asn_text));
    } catch (...) {
      return MakeError(ErrorCode::kInvalidArgument,
                       "ASN CSV line " + std::to_string(lineno) + " has an invalid ASN");
    }
    if (asn == 0) {
      return MakeError(ErrorCode::kInvalidArgument,
                       "ASN CSV line " + std::to_string(lineno) + " has ASN 0");
    }
    asn_ranges_.push_back(AsnRange{range_start, range_end, asn});
  }
  std::sort(asn_ranges_.begin(), asn_ranges_.end(),
            [](const AsnRange& a, const AsnRange& b) { return a.start < b.start; });
  for (std::size_t i = 1; i < asn_ranges_.size(); ++i) {
    if (asn_ranges_[i - 1].end >= asn_ranges_[i].start) {
      return MakeError(ErrorCode::kInvalidArgument, "ASN CSV contains overlapping ranges");
    }
  }
  return Result<void>{};
}

std::uint32_t AntiSybilRegistry::asn_for_ip(const std::string& ip) const {
  if (!cfg_.asn_enabled || asn_ranges_.empty()) return 0;
  const std::uint32_t value = ipv4_host_to_u32(host_from_endpoint(ip));
  if (value == 0) return 0;
  auto it = std::upper_bound(
      asn_ranges_.begin(), asn_ranges_.end(), value,
      [](std::uint32_t v, const AsnRange& r) { return v < r.start; });
  if (it == asn_ranges_.begin()) return 0;
  --it;
  return value <= it->end ? it->asn : 0;
}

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

Result<void> AntiSybilRegistry::register_identity_with_ownership(const NodeIdentity& id, const OwnershipProof& proof,
                                                                 std::uint64_t now) {
  if (!ownership_proof_binds_identity(proof, id)) {
    return MakeError(ErrorCode::kInvalidArgument, "ownership proof does not bind the identity commitment");
  }
  if (!ownership_proof_fresh(proof, now)) {
    return MakeError(ErrorCode::kInvalidArgument, "ownership proof is not fresh");
  }
  if (!verify_ownership_proof(proof)) {
    return MakeError(ErrorCode::kUnauthorized, "invalid operator or wallet ownership signature");
  }
  auto result = register_identity(id, now);
  if (!result.ok()) return result;
  auto it = records_.find(hex_key(id.node_pubkey));
  if (it == records_.end()) return MakeError(ErrorCode::kInternalError, "identity disappeared during registration");
  it->second.operator_proven = true;
  it->second.wallet_proven = true;
  return Result<void>{};
}

Result<void> AntiSybilRegistry::record_ownership_proof(const std::array<std::uint8_t, 32>& node_pubkey,
                                                       const OwnershipProof& proof, std::uint64_t now) {
  auto it = records_.find(hex_key(node_pubkey));
  if (it == records_.end()) return MakeError(ErrorCode::kNotFound, "identity not found");
  if (!ownership_proof_binds_identity(proof, it->second.identity)) {
    return MakeError(ErrorCode::kInvalidArgument, "ownership proof does not bind the identity commitment");
  }
  if (!ownership_proof_fresh(proof, now)) {
    return MakeError(ErrorCode::kInvalidArgument, "ownership proof is not fresh");
  }
  if (!verify_ownership_proof(proof)) {
    return MakeError(ErrorCode::kUnauthorized, "invalid operator or wallet ownership signature");
  }
  it->second.operator_proven = true;
  it->second.wallet_proven = true;
  return Result<void>{};
}

bool AntiSybilRegistry::has_operator_wallet_proof(const std::string& node_pubkey_hex) const {
  auto it = records_.find(lower_ascii(node_pubkey_hex));
  return it != records_.end() && it->second.operator_proven && it->second.wallet_proven;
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
  // The ownership proof is bound to the old identity commitment (node key,
  // operator key, wallet address, and nonce). A rotated identity must prove
  // ownership again before it is treated as operator/wallet-proven.
  rec.operator_proven = false;
  rec.wallet_proven = false;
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
    if (r.identity.operator_pubkey == id.operator_pubkey) op_units = saturating_add(op_units, r.contribution_units);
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
  if (units > std::numeric_limits<std::uint64_t>::max() - it->second.contribution_units) {
    return MakeError(ErrorCode::kInvalidArgument, "contribution units overflow");
  }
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

  // Offline ASN grouping (local CSV). Unknown ASN never rejects by itself.
  if (cfg_.asn_enabled && cfg_.max_nodes_per_asn > 0) {
    const auto asn = asn_for_ip(p.network_endpoint);
    if (asn != 0) {
      std::size_t asn_count = 0;
      for (const auto& [_, r] : simple_records_) {
        if (asn_for_ip(r.participant.network_endpoint) == asn) ++asn_count;
      }
      if (asn_count >= cfg_.max_nodes_per_asn) {
        return MakeError(ErrorCode::kForbidden, "ASN node cap exceeded");
      }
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
  std::size_t same_asn = 0;
  const auto prefix = endpoint_prefix(p.network_endpoint);
  const auto asn = asn_for_ip(p.network_endpoint);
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
    if (asn != 0 && asn_for_ip(r.participant.network_endpoint) == asn) ++same_asn;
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
  if (cfg_.asn_enabled && asn != 0) {
    if (cfg_.max_nodes_per_asn > 0 && same_asn + 1 > cfg_.max_nodes_per_asn) {
      a.signals.push_back({"asn_cap", "too many nodes from the same ASN", 70});
    } else if (same_asn > 0) {
      a.signals.push_back({"asn_cluster", "multiple nodes share an ASN (signal)", 25});
    }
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
    if (!p.operator_key.empty() && r.participant.operator_key == p.operator_key) op_units = saturating_add(op_units, r.contribution_units);
    if (!p.wallet_address.empty() && r.participant.wallet_address == p.wallet_address) wallet_units = saturating_add(wallet_units, r.contribution_units);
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

  std::uint64_t window_start = r.contribution_window_start;
  std::uint64_t window_units = r.contribution_in_window;
  if (cfg_.enforce_contribution_window && cfg_.contribution_window_seconds > 0) {
    if (now == 0) now = static_cast<std::uint64_t>(std::time(nullptr));
    if (window_start == 0 || now < window_start || (now - window_start) >= cfg_.contribution_window_seconds) {
      window_start = now;
      window_units = 0;
    }
    if (exceeds_cap(window_units, units, cfg_.max_contribution_per_window)) {
      r.quarantined = true;
      r.status_reason = "contribution_window_exceeded";
      return MakeError(ErrorCode::kForbidden, "contribution window exceeded");
    }
  }

  if (units > std::numeric_limits<std::uint64_t>::max() - r.contribution_units) {
    r.quarantined = true;
    r.status_reason = "contribution_units_overflow";
    return MakeError(ErrorCode::kForbidden, "contribution units overflow");
  }

  if (cfg_.enforce_contribution_caps) {
    if (exceeds_cap(r.contribution_units, units, cfg_.max_contribution_per_node)) {
      r.quarantined = true;
      r.status_reason = "contribution_cap_node";
      return MakeError(ErrorCode::kForbidden, "node contribution cap exceeded");
    }
    std::uint64_t op_units = 0;
    std::uint64_t wallet_units = 0;
    for (const auto& [_, o] : simple_records_) {
      if (o.participant.operator_key == r.participant.operator_key) op_units = saturating_add(op_units, o.contribution_units);
      if (!r.participant.wallet_address.empty() && o.participant.wallet_address == r.participant.wallet_address) wallet_units = saturating_add(wallet_units, o.contribution_units);
    }
    if (exceeds_cap(op_units, units, cfg_.max_contribution_per_operator)) {
      r.quarantined = true; r.status_reason = "contribution_cap_operator";
      return MakeError(ErrorCode::kForbidden, "operator contribution cap exceeded");
    }
    if (!r.participant.wallet_address.empty() && exceeds_cap(wallet_units, units, cfg_.max_contribution_per_wallet)) {
      r.quarantined = true; r.status_reason = "contribution_cap_wallet";
      return MakeError(ErrorCode::kForbidden, "wallet contribution cap exceeded");
    }
  }

  r.contribution_units += units;
  if (cfg_.enforce_contribution_window && cfg_.contribution_window_seconds > 0) {
    r.contribution_window_start = window_start;
    r.contribution_in_window = window_units + units;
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

StakeBindVerificationResult AntiSybilRegistry::verify_stake_bind_proof(
    const StakeVerificationRecord& rec,
    std::string_view expected_chain_id,
    std::string_view expected_network,
    std::uint64_t now) {
  StakeBindVerificationResult out;
  auto fail = [&](std::string reason, std::string rev = {}) {
    out.ok = false;
    out.reason = std::move(reason);
    out.revocation_reason = std::move(rev);
    return out;
  };

  if (rec.stake_outpoint.empty() || rec.script_pubkey_hex.empty() || rec.bind_node_pubkey.empty() ||
      rec.bind_nonce_hex.empty() || rec.bind_signature_hex.empty() || rec.bind_stake_owner_pubkey_hex.empty()) {
    return fail("missing_stake_bind_fields");
  }

  if (rec.bind_issued_at == 0 || rec.bind_expires_at == 0) return fail("missing_bind_timestamps");
  if (rec.bind_issued_at > now) return fail("stake_bind_issued_in_future");
  if (rec.bind_expires_at <= now) return fail("stake_bind_expired");
  if (rec.bind_expires_at < rec.bind_issued_at) return fail("stake_bind_invalid_expiry");
  if (rec.bind_expires_at - rec.bind_issued_at > 600) return fail("stake_bind_expiry_window_too_large");
  if (!rec.bind_revocation_reason.empty()) return fail("stake_bind_revoked", rec.bind_revocation_reason);

  const std::string node_key = lower_ascii(trim_ascii(rec.node_key));
  const std::string bind_node_pubkey = lower_ascii(trim_ascii(rec.bind_node_pubkey));
  if (node_key != bind_node_pubkey) return fail("stake_bind_node_key_mismatch");

  std::vector<std::uint8_t> nonce_bytes;
  if (!from_hex(rec.bind_nonce_hex, nonce_bytes) || nonce_bytes.size() != 32) return fail("invalid_bind_nonce");
  std::vector<std::uint8_t> owner_pub;
  if (!from_hex(rec.bind_stake_owner_pubkey_hex, owner_pub) || owner_pub.size() != 32) return fail("invalid_bind_owner_pubkey");
  std::vector<std::uint8_t> sig_bytes;
  if (!from_hex(rec.bind_signature_hex, sig_bytes) || sig_bytes.size() != 64) return fail("invalid_bind_signature");
  std::vector<std::uint8_t> script_bytes;
  if (!from_hex(rec.script_pubkey_hex, script_bytes)) return fail("invalid_script_pubkey_hex");

  // script_pubkey P2PK-Ed25519 v1: 01 20 <sha256(pubkey)>
  const auto pk_hash = sha256(std::span<const std::uint8_t>(owner_pub.data(), owner_pub.size()));
  std::vector<std::uint8_t> expected_script;
  expected_script.reserve(34);
  expected_script.push_back(0x01);
  expected_script.push_back(0x20);
  expected_script.insert(expected_script.end(), pk_hash.begin(), pk_hash.end());
  if (script_bytes != expected_script) return fail("owner_pubkey_does_not_control_script_pubkey");

  const std::string chain_id = trim_ascii(std::string(expected_chain_id));
  const std::string network = trim_ascii(std::string(expected_network));
  const std::string stake_outpoint = trim_ascii(rec.stake_outpoint);
  const std::string script_pubkey_hex = lower_ascii(trim_ascii(rec.script_pubkey_hex));
  const std::string node_pubkey = lower_ascii(trim_ascii(rec.bind_node_pubkey));
  const std::string nonce_hex = lower_ascii(trim_ascii(rec.bind_nonce_hex));

  std::string msg = "PHANTOMX-STAKE-BIND-v1\n";
  msg += chain_id; msg += "\n";
  msg += network; msg += "\n";
  msg += stake_outpoint; msg += "\n";
  msg += script_pubkey_hex; msg += "\n";
  msg += node_pubkey; msg += "\n";
  msg += nonce_hex; msg += "\n";
  msg += std::to_string(rec.bind_issued_at); msg += "\n";
  msg += std::to_string(rec.bind_expires_at);

  crypto::Signature sig{};
  std::copy(sig_bytes.begin(), sig_bytes.end(), sig.bytes.begin());
  crypto::PublicKey pk{};
  std::copy(owner_pub.begin(), owner_pub.end(), pk.bytes.begin());
  const bool ok = crypto::verify(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(msg.data()), msg.size()), sig, pk);
  if (!ok) return fail("invalid_stake_bind_signature");

  out.ok = true;
  out.reason = "ok";
  return out;
}

Result<void> AntiSybilRegistry::set_stake_record(const StakeVerificationRecord& rec) {
  if (rec.node_key.empty()) return MakeError(ErrorCode::kInvalidArgument, "node_key required");
  if (rec.amount_atoms == 0) return MakeError(ErrorCode::kInvalidArgument, "amount_atoms required");
  if (rec.source.empty()) return MakeError(ErrorCode::kInvalidArgument, "source required");
  if (rec.tx_ref.empty()) return MakeError(ErrorCode::kInvalidArgument, "tx_ref required for authoritative stake record");
  if (rec.asset.empty()) return MakeError(ErrorCode::kInvalidArgument, "asset required");
  if (rec.locked_until == 0) return MakeError(ErrorCode::kInvalidArgument, "locked_until required");
  if (rec.expires_at == 0) return MakeError(ErrorCode::kInvalidArgument, "expires_at required");
  StakeVerificationRecord stored = rec;
  if (cfg_.require_stake_ownership_binding) {
    const auto now = rec.verified_at ? rec.verified_at : static_cast<std::uint64_t>(std::time(nullptr));
    auto vr = verify_stake_bind_proof(stored, cfg_.stake_bind_chain_id, cfg_.stake_bind_network, now);
    if (!vr.ok) {
      return MakeError(ErrorCode::kInvalidArgument, "stake_bind_invalid: " + vr.reason);
    }
    stored.bind_verified = true;
    stored.bind_revocation_reason.clear();
    stored.bind_revoked_at = 0;
  } else if (!stored.bind_signature_hex.empty() || !stored.bind_nonce_hex.empty()) {
    // Opportunistic verification: record proof if present.
    const auto now = rec.verified_at ? rec.verified_at : static_cast<std::uint64_t>(std::time(nullptr));
    auto vr = verify_stake_bind_proof(stored, cfg_.stake_bind_chain_id, cfg_.stake_bind_network, now);
    stored.bind_verified = vr.ok;
    if (!vr.ok) stored.bind_revocation_reason = vr.reason;
  }
  // Prevent duplicate stake tx_ref reuse across different node keys.
  for (const auto& [k, existing] : stake_records_) {
    if (k != stored.node_key && !existing.tx_ref.empty() && existing.tx_ref == stored.tx_ref && !existing.withdrawn && !existing.slashed) {
      return MakeError(ErrorCode::kInvalidArgument, "stake tx_ref already used by another node");
    }
  }
  stake_records_[stored.node_key] = stored;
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
  if (cfg_.require_stake_ownership_binding) {
    if (!r.bind_verified) return false;
    if (!r.bind_revocation_reason.empty()) return false;
    if (r.bind_expires_at != 0 && now > r.bind_expires_at) return false;
    const auto vr = verify_stake_bind_proof(r, cfg_.stake_bind_chain_id, cfg_.stake_bind_network, now);
    if (!vr.ok) return false;
  }
  return true;
}

bool AntiSybilRegistry::has_simple_key(const std::string& node_key) const {
  return simple_records_.find(node_key) != simple_records_.end();
}

bool AntiSybilRegistry::has_full_identity(const std::string& node_pubkey_hex) const {
  return records_.find(node_pubkey_hex) != records_.end();
}

AntiSybilRegistry::AntiSybilRegistry(AntiSybilConfig cfg) : cfg_(std::move(cfg)) {}

AntiSybilRegistry::~AntiSybilRegistry() {
  if (external_audit_sink_) external_audit_sink_->stop();
}

Result<void> AntiSybilRegistry::configure_external_audit_sink() {
  if (!cfg_.audit_sink_enabled) return Result<void>{};
  ExternalAuditSinkConfig sc;
  sc.enabled = cfg_.audit_sink_enabled;
  sc.required = cfg_.require_audit_sink;
  sc.url = cfg_.audit_sink_url;
  sc.ca_file = cfg_.audit_sink_ca_file;
  sc.cert_file = cfg_.audit_sink_cert_file;
  sc.key_file = cfg_.audit_sink_key_file;
  sc.spool_path = cfg_.audit_spool_path;
  sc.state_path = cfg_.audit_state_path;
  sc.flush_interval_ms = cfg_.audit_flush_interval_ms;
  sc.max_retry_ms = cfg_.audit_max_retry_ms;
  sc.max_spool_events = cfg_.audit_spool_max_events;
  sc.source = "phantomxd-anti-sybil";
  external_audit_sink_ = std::make_unique<ExternalAuditSink>(std::move(sc));
  return external_audit_sink_->start();
}

void AntiSybilRegistry::flush_external_audit_sink() {
  if (external_audit_sink_) external_audit_sink_->flush();
}

Result<void> AntiSybilRegistry::configure_local_audit() {
  local_audit_configured_ = false;
  local_audit_last_seq_ = 0;
  local_audit_last_hash_.clear();
  if (!cfg_.local_audit_required) return Result<void>{};
  if (cfg_.local_audit_path.empty()) {
    return MakeError(ErrorCode::kInvalidArgument,
                     "anti_sybil.local_audit_path is required when local audit is enabled");
  }
  std::string content;
  {
    std::ifstream in(cfg_.local_audit_path, std::ios::binary);
    if (in.good()) {
      content.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }
  }
  if (!content.empty() && content.back() != '\n') {
    return MakeError(ErrorCode::kInvalidArgument,
                     "local anti-sybil audit chain has a truncated trailing record");
  }
  std::uint64_t expected_seq = 1;
  std::string expected_prev(64, '0');
  std::uint64_t last_seq = 0;
  std::string last_hash;
  std::istringstream lines(content);
  std::string line;
  while (std::getline(lines, line)) {
    if (line.empty()) continue;
    json_error_t je{};
    json_t* obj = json_loads(line.c_str(), 0, &je);
    if (obj == nullptr || !json_is_object(obj)) {
      if (obj) json_decref(obj);
      return MakeError(ErrorCode::kInvalidArgument,
                       "local anti-sybil audit chain contains an invalid record");
    }
    auto get_str = [obj](const char* k) -> std::string {
      const char* v = json_string_value(json_object_get(obj, k));
      return v != nullptr ? v : std::string{};
    };
    auto get_u64 = [obj](const char* k) -> std::uint64_t {
      json_t* v = json_object_get(obj, k);
      return json_is_integer(v) ? static_cast<std::uint64_t>(json_integer_value(v)) : 0;
    };
    AntiSybilAuditEvent e;
    e.seq = get_u64("seq");
    e.ts = get_u64("ts");
    e.context = get_str("context");
    e.node_key = get_str("node_key");
    e.operator_key = get_str("operator_key");
    e.endpoint = get_str("endpoint");
    e.risk_score = static_cast<std::uint32_t>(get_u64("risk_score"));
    e.signals = get_str("signals");
    e.decision = get_str("decision");
    e.prev_hash = get_str("prev_hash");
    e.event_hash = get_str("event_hash");
    json_decref(obj);
    if (e.seq != expected_seq || e.prev_hash != expected_prev || e.event_hash.empty() ||
        e.event_hash != audit_event_hash(e)) {
      return MakeError(ErrorCode::kInvalidArgument,
                       "local anti-sybil audit chain integrity check failed at seq " +
                           std::to_string(e.seq));
    }
    expected_seq = e.seq + 1;
    expected_prev = e.event_hash;
    last_seq = e.seq;
    last_hash = e.event_hash;
  }
  // The registry snapshot and the append-only file must agree on the head.
  if (!last_hash.empty()) {
    if (audit_.empty() || audit_.back().event_hash != last_hash) {
      return MakeError(ErrorCode::kInvalidArgument,
                       "local anti-sybil audit chain diverges from the registry snapshot");
    }
  }
  local_audit_last_seq_ = last_seq;
  local_audit_last_hash_ = last_hash;
  local_audit_configured_ = true;
  return Result<void>{};
}

Result<void> AntiSybilRegistry::record_audit(const AntiSybilAuditEvent& ev) {
  AntiSybilAuditEvent e = ev;
  e.seq = audit_.empty() ? 1 : (audit_.back().seq + 1);
  e.prev_hash = audit_.empty() ? std::string(64, '0') : audit_.back().event_hash;
  e.event_hash = audit_event_hash(e);

  if (external_audit_sink_ && cfg_.audit_sink_enabled) {
    auto enq = external_audit_sink_->enqueue(e);
    if (!enq.ok() && cfg_.require_audit_sink) {
      return enq;
    }
  }

  if (cfg_.local_audit_required) {
    if (!local_audit_configured_) {
      return MakeError(ErrorCode::kInvalidArgument,
                       "local anti-sybil audit chain is required but not configured");
    }
    if (local_audit_last_seq_ != 0 &&
        (e.seq != local_audit_last_seq_ + 1 || e.prev_hash != local_audit_last_hash_)) {
      return MakeError(ErrorCode::kInternalError,
                       "local anti-sybil audit chain diverged from registry");
    }
    json_t* obj = json_object();
    json_object_set_new(obj, "seq", json_integer(static_cast<json_int_t>(e.seq)));
    json_object_set_new(obj, "ts", json_integer(static_cast<json_int_t>(e.ts)));
    json_object_set_new(obj, "context", json_string(e.context.c_str()));
    json_object_set_new(obj, "node_key", json_string(e.node_key.c_str()));
    json_object_set_new(obj, "operator_key", json_string(e.operator_key.c_str()));
    json_object_set_new(obj, "endpoint", json_string(e.endpoint.c_str()));
    json_object_set_new(obj, "risk_score", json_integer(static_cast<json_int_t>(e.risk_score)));
    json_object_set_new(obj, "signals", json_string(e.signals.c_str()));
    json_object_set_new(obj, "decision", json_string(e.decision.c_str()));
    json_object_set_new(obj, "prev_hash", json_string(e.prev_hash.c_str()));
    json_object_set_new(obj, "event_hash", json_string(e.event_hash.c_str()));
    char* text = json_dumps(obj, JSON_COMPACT);
    json_decref(obj);
    if (text == nullptr) {
      return MakeError(ErrorCode::kInternalError, "failed to serialize local audit event");
    }
    std::string line(text);
    free(text);
    line.push_back('\n');
    const int fd = ::open(cfg_.local_audit_path.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0600);
    if (fd < 0) {
      return MakeError(ErrorCode::kInternalError,
                       "failed to open local anti-sybil audit chain: " + cfg_.local_audit_path);
    }
    std::size_t written = 0;
    bool write_ok = true;
    while (written < line.size()) {
#ifdef _WIN32
      const int n = ::_write(fd, line.data() + written, static_cast<unsigned int>(line.size() - written));
#else
      const ssize_t n = ::write(fd, line.data() + written, line.size() - written);
#endif
      if (n <= 0) { write_ok = false; break; }
      written += static_cast<std::size_t>(n);
    }
    if (write_ok && ::fsync(fd) != 0) write_ok = false;
#ifdef _WIN32
    ::_close(fd);
#else
    ::close(fd);
#endif
    if (!write_ok) {
      return MakeError(ErrorCode::kInternalError, "failed to append local anti-sybil audit chain");
    }
    local_audit_last_seq_ = e.seq;
    local_audit_last_hash_ = e.event_hash;
  }

  audit_.push_back(std::move(e));
  while (audit_.size() > cfg_.max_audit_events) audit_.pop_front();
  return Result<void>{};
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
    json_object_set_new(o, "operator_proven", r.operator_proven ? json_true() : json_false());
    json_object_set_new(o, "wallet_proven", r.wallet_proven ? json_true() : json_false());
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
    json_object_set_new(o, "stake_outpoint", json_string(r.stake_outpoint.c_str()));
    json_object_set_new(o, "script_pubkey_hex", json_string(r.script_pubkey_hex.c_str()));
    json_object_set_new(o, "bind_node_pubkey", json_string(r.bind_node_pubkey.c_str()));
    json_object_set_new(o, "bind_nonce_hex", json_string(r.bind_nonce_hex.c_str()));
    json_object_set_new(o, "bind_issued_at", json_integer(static_cast<json_int_t>(r.bind_issued_at)));
    json_object_set_new(o, "bind_expires_at", json_integer(static_cast<json_int_t>(r.bind_expires_at)));
    json_object_set_new(o, "bind_signature_hex", json_string(r.bind_signature_hex.c_str()));
    json_object_set_new(o, "bind_stake_owner_pubkey_hex", json_string(r.bind_stake_owner_pubkey_hex.c_str()));
    json_object_set_new(o, "bind_verified", r.bind_verified ? json_true() : json_false());
    json_object_set_new(o, "bind_revocation_reason", json_string(r.bind_revocation_reason.c_str()));
    json_object_set_new(o, "bind_revoked_at", json_integer(static_cast<json_int_t>(r.bind_revoked_at)));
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
      json_t* op_proven = json_object_get(o, "operator_proven");
      rr.operator_proven = op_proven && json_is_true(op_proven);
      json_t* w_proven = json_object_get(o, "wallet_proven");
      rr.wallet_proven = w_proven && json_is_true(w_proven);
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
      r.stake_outpoint = gs("stake_outpoint");
      r.script_pubkey_hex = gs("script_pubkey_hex");
      r.bind_node_pubkey = gs("bind_node_pubkey");
      r.bind_nonce_hex = gs("bind_nonce_hex");
      r.bind_issued_at = gi("bind_issued_at");
      r.bind_expires_at = gi("bind_expires_at");
      r.bind_signature_hex = gs("bind_signature_hex");
      r.bind_stake_owner_pubkey_hex = gs("bind_stake_owner_pubkey_hex");
      r.bind_verified = gb("bind_verified");
      r.bind_revocation_reason = gs("bind_revocation_reason");
      r.bind_revoked_at = gi("bind_revoked_at");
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

Result<void> validate_production_anti_sybil_config(
    const AntiSybilConfig& cfg, bool production_network, bool wallet_passphrase_configured) {
  if (!production_network) return Result<void>{};
  if (!cfg.require_verified_identity_remote || !cfg.require_full_signed_identity_remote) {
    return MakeError(ErrorCode::kConfigError,
                     "production requires anti_sybil.require_verified_identity_remote=true and "
                     "anti_sybil.require_full_signed_identity_remote=true");
  }
  if (!(cfg.enforce_operator_cap && cfg.enforce_endpoint_cap && cfg.enforce_wallet_cap &&
        cfg.enforce_endpoint_window_cap && cfg.enforce_contribution_caps &&
        cfg.enforce_contribution_window && cfg.enforce_collusion_signals)) {
    return MakeError(ErrorCode::kConfigError,
                     "production requires all anti-sybil cap/collusion enforcement flags enabled");
  }
  if (!wallet_passphrase_configured) {
    return MakeError(ErrorCode::kConfigError,
                     "production requires an encrypted wallet keystore passphrase "
                     "(PHANTOMX_WALLET_PASSPHRASE or PHANTOMX_WALLET_PASSPHRASE_FILE)");
  }
  if (cfg.audit_sink_enabled &&
      (cfg.audit_sink_url.empty() || cfg.audit_sink_ca_file.empty() ||
       cfg.audit_sink_cert_file.empty() || cfg.audit_sink_key_file.empty())) {
    return MakeError(ErrorCode::kConfigError,
                     "anti-sybil audit sink enabled on production requires url/ca/cert/key");
  }
  return Result<void>{};
}

}  // namespace phantomx::poi
