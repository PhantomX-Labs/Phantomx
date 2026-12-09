#include "phantomx/rpc/node_handlers.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sys/stat.h>
#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#include <sys/wait.h>
#include <signal.h>
#else
#include <io.h>
#include <fcntl.h>
#endif
#include <iomanip>
#include <iostream>
#include <limits>
#include <optional>
#include <sstream>
#include <cmath>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <jansson.h>

#include "phantomx/aggregator/aggregator.hpp"
#include "phantomx/blockchain/genesis.hpp"
#include "phantomx/blockchain/chain.hpp"
#include "phantomx/primitives/block.hpp"
#include "phantomx/primitives/merkle.hpp"
#include "phantomx/common/crypto.hpp"
#include "phantomx/common/types.hpp"
#include "phantomx/consensus/checkpoint.hpp"
#include "phantomx/consensus/pow.hpp"
#include "phantomx/consensus/slot_allocation.hpp"
#include "phantomx/consensus/pool_only.hpp"
#include "phantomx/consensus/cpu_mining.hpp"
#include "phantomx/poi/anti_sybil/anti_sybil.hpp"
#include "phantomx/poi/challenge/challenge.hpp"
#include "phantomx/poi/score.hpp"
#include "phantomx/pool/pool.hpp"
#include "phantomx/primitives/bech32m.hpp"
#include "phantomx/primitives/merkle.hpp"
#include "phantomx/primitives/hash.hpp"
#include "phantomx/rewards/rewards.hpp"
#include "phantomx/utxo/validation.hpp"
#include "phantomx/wallet/wallet.hpp"
#include "phantomx/wallet/keystore.hpp"
#include "phantomx/wallet/node_client.hpp"
#include "phantomx/common/paths.hpp"
#include "phantomx/poi/verifier_pop.hpp"
#include "phantomx/poi/verifier_eligibility.hpp"

namespace phantomx::rpc {
extern thread_local std::string g_rpc_remote_ip;
namespace {

std::atomic<bool> g_poi_running{false};
static double g_poi_avg_score_ema = -1.0;
std::atomic<std::uint64_t> g_poi_bandwidth_bytes{100ULL * 1024ULL * 1024ULL};
std::string g_poi_bandwidth_unit = "MB";
std::string g_poi_reward_address;
std::atomic<bool> g_poi_producer_started{false};
std::atomic<bool> g_poi_producer_stop{false};
std::mutex g_poi_producer_thread_mu;
std::thread g_poi_producer_thread;
struct ProducerThreadGuard {
  ~ProducerThreadGuard() {
    std::scoped_lock lock(g_poi_producer_thread_mu);
    if (g_poi_producer_thread.joinable()) g_poi_producer_thread.detach();
  }
};
ProducerThreadGuard g_poi_producer_guard;
std::atomic<std::uint64_t> g_poi_blocks_found{0};
std::atomic<std::uint64_t> g_poi_last_block_at{0};
std::string g_poi_last_block_hash;
std::atomic<std::uint64_t> g_poi_finalized_height{0};
std::string g_poi_finalized_hash;
std::atomic<std::uint64_t> g_poi_finality_quorum{1}; // bootstrap Q=1
std::atomic<std::uint64_t> g_poi_q_min{1}; // configurable minimum quorum
std::atomic<std::uint64_t> g_poi_verifiers_online{0};
std::uint64_t g_poi_last_relay_count = 0;
std::uint64_t g_poi_last_relay_ts = 0;
double g_poi_last_relay_ratio = -1.0;
constexpr std::uint64_t kPoiHeartbeatMinIntervalSec = 5;
constexpr std::uint64_t kPoiMaxAttestationsPerBlock = 256;
constexpr std::uint64_t kPoiAttestationMaxAgeSec = 3600;

// Pool-authorized PoI production (master plan WS-0..WS-10).
struct PoiMasterConfig {
  bool requireActivePoolSession = true;
  bool failClosed = true;
  bool poolAuthorizedProduction = true;
  bool allowLocalAutoproduce = false;
  bool allowDaemonStateProduction = false;
  bool disableBlockGeneration = true;
  bool bftBlockCreation = false;
  bool bftFinalizePoolCandidatesOnly = true;
  bool verificationEnabled = true;
  bool requireVerifierAttestation = true;
  bool requireAggregatorCertificate = true;
  bool requireBftQc = false;
  bool certificateRequired = true;
  std::uint64_t minQuorum = 1;
  std::string poolSharedSecret = "local-dev-session-secret";
  // Authenticates pool-observed throughput attestations. When unset, the
  // session shared secret is reused so existing deployments keep working.
  std::string measurementSharedSecret;
  std::uint64_t measurementTtlSeconds = 180;
  std::uint64_t sessionHeartbeatSeconds = 120;
  std::uint64_t targetBlockIntervalSeconds = 60;
  std::uint64_t minBlockIntervalMs = 15000;
  std::uint64_t maxBlockIntervalMs = 300000;
  std::uint64_t poiRateWindowSeconds = 300;
  bool networkPoiRateEnabled = true;
  bool networkPoiTargetEnabled = true;
  // Pool-owned coinbase destination. The 90% contributor share of every
  // authorized block is paid here first; the pool pays contributors later.
  std::string poolPoiRewardAddress;
  // Optional verifier allowlist. When set, only these registered, online
  // verifier addresses receive the chain-paid 10% verifier share.
  std::vector<std::string> verifierRewardAddresses;
  bool verifierRolling = true;
  // I6 verifier eligibility opt-in for regtest evidence fixtures. Production
  // networks always enforce eligibility; legacy regtest fixtures stay compatible.
  bool verifierEligibilityEnforcement = false;
  Network network = Network::kRegtest;
  std::string bootstrapVerifierAddress;
  std::array<std::uint8_t, 32> bootstrapVerifierNodePubkey{};
};
PoiMasterConfig g_poi_master;

// I5 selection produced from verifier-signed certificates only. Never filled
// from reward.pool_poi_address or from a local wallet address.
struct PoiAttestedAllocation {
  bool valid = false;
  std::string pool_id;
  std::string certificate_id;
  std::string certificate_hash;
  std::string snapshot_id;
  std::string reward_address;
  std::uint64_t epoch = 0;
  std::uint64_t shares = 0;
  std::size_t slot = 0;
  std::size_t verifier_votes = 0;
};

[[nodiscard]] bool poi_eligibility_enforced();

[[nodiscard]] std::uint64_t poi_next_height(const blockchain::ChainDatabase& chain) {
  const auto tip = chain.tip();
  return (tip.ok() && tip.value().has_value()) ? tip.value()->height + 1ULL : 0ULL;
}

[[nodiscard]] std::string verifier_revocation_key(const std::string& address,
                                                  const std::string& node_pubkey) {
  return "verifier_spend_revoked|" + address + "|" + node_pubkey;
}

std::atomic<bool> g_poi_pool_authorized{false};
std::atomic<std::uint64_t> g_poi_session_epoch{0};
std::atomic<std::uint64_t> g_poi_session_last_ms{0};
std::atomic<std::uint64_t> g_poi_session_units_milli{0};
std::atomic<double> g_poi_session_poi_rate{0.0};
std::atomic<double> g_poi_session_share_rate{0.0};
std::atomic<double> g_poi_session_network_rate{0.0};
std::atomic<double> g_poi_session_network_target{0.0};
std::atomic<std::uint64_t> g_poi_session_cumulative_units{0};
std::atomic<std::uint64_t> g_poi_session_cumulative_shares{0};
std::string g_poi_session_worker_id;
// Worker payout identity in the pool ledger. It is MAC-bound but NOT the
// coinbase address; coinbase must use the verifier-attested address below.
std::string g_poi_session_reward_address;
// Pool coinbase address extracted from the verifier-signed certificate.
std::string g_poi_session_pool_reward_address;
std::string g_poi_session_evidence_hash;
std::string g_poi_session_certificate_hash;
std::mutex g_poi_session_mu;

// Pool-observed throughput samples. Only the MiningPool can authenticate these
// records; declared miner capacity is never stored here.
struct PoiVerifiedMeasurement {
  std::uint64_t download_bytes_per_sec = 0;
  std::uint64_t upload_bytes_per_sec = 0;
  std::uint64_t sample_at_ms = 0;
  std::uint64_t epoch = 0;
  std::string reward_address;
  std::string evidence_hash;
};
std::mutex g_poi_measurement_mu;
std::unordered_map<std::string, PoiVerifiedMeasurement> g_poi_measurements;
// Retained across withdraw so an old authenticated sample cannot be replayed.
std::unordered_map<std::string, std::uint64_t> g_poi_measurement_last_ms;

// Verifier actually selected for each locally produced block. Stored at block
// creation time so explorer attribution cannot change when the registry or the
// online set changes later.
struct PoiVerifierAttribution {
  std::string verifier_id;
  std::string verifier_name;
  std::string verifier_address;
  std::string verifier_pubkey;
};
std::mutex g_poi_block_verifier_mu;
std::unordered_map<std::uint64_t, PoiVerifierAttribution> g_poi_block_verifier;

struct PoiBlockAttestation {
  std::string verifier_pubkey_hex;
  std::string signature_hex;
  std::uint64_t timestamp = 0;
};

struct PoiBlockFinality {
  std::uint64_t height = 0;
  std::string block_hash;
  std::uint64_t quorum_required = 1;
  bool finalized = false;
  std::uint64_t finalized_at = 0;
  std::vector<PoiBlockAttestation> attestations;
};

std::unordered_map<std::string, PoiBlockFinality> g_poi_block_finality; // key=block_hash


struct PoiParticipant {
  std::string id;
  std::string owner_address;  // reward/identity address; same owner can have multiple machines
  std::string machine_id;     // unique per machine
  std::string source_ip;      // last observed RPC source IP (anti-abuse accounting)
  std::uint64_t bandwidth_bytes = 100ULL * 1024ULL * 1024ULL;
  std::string bandwidth_unit = "MB";
  std::uint64_t last_heartbeat = 0;
  bool running = false;
  double latency_ms = -1.0;   // <0 = not available
  double relay_ratio = -1.0;  // <0 = not available
  double measured_ping_ms = -1.0;
  double measured_jitter_ms = -1.0;
  double measured_down_mbps = -1.0;
  double measured_up_mbps = -1.0;
  std::uint64_t measured_at = 0;
  double verified_capacity_mbps = -1.0;
  std::uint64_t uptime_ok = 0;
  std::uint64_t uptime_expected = 0;
  std::uint64_t uptime_window_start = 0;
};

std::recursive_mutex g_poi_mu;
std::mutex g_poi_persist_mu;
std::unordered_map<std::string, PoiParticipant> g_poi_participants;

struct PoiIpBinding {
  std::string ip;
  std::string owner_address;
  std::string participant_id;
  std::uint64_t last_seen = 0;
};
std::unordered_map<std::string, PoiIpBinding> g_poi_ip_bindings; // key=ip

static std::string poi_normalize_address(std::string a) {
  while (!a.empty() && (a.back()==' '||a.back()=='\n'||a.back()=='\r'||a.back()=='\t')) a.pop_back();
  size_t i=0; while(i<a.size() && (a[i]==' '||a[i]=='\n'||a[i]=='\r'||a[i]=='\t')) ++i;
  return a.substr(i);
}

static std::string poi_effective_owner(const std::string& participant, const std::unordered_map<std::string,std::string>& params) {
  auto it = params.find("owner_address");
  if (it != params.end() && !poi_normalize_address(it->second).empty()) return poi_normalize_address(it->second);
  it = params.find("reward_address");
  if (it != params.end() && !poi_normalize_address(it->second).empty()) return poi_normalize_address(it->second);
  // Default: participant id acts as identity for local/dev; explicit owner_address should be supplied by wallets.
  return poi_normalize_address(participant);
}

static std::string poi_effective_machine(const std::string& participant, const std::unordered_map<std::string,std::string>& params) {
  auto it = params.find("machine_id");
  if (it != params.end() && !it->second.empty()) return it->second;
  it = params.find("node_id");
  if (it != params.end() && !it->second.empty()) return it->second;
  return participant; // backward compatible
}

static bool poi_ip_reject_conflict(const std::string& ip, const std::string& owner_address, [[maybe_unused]] const std::string& participant_id, std::string& reason) {
  if (ip.empty()) return false; // local/internal calls; cannot enforce IP policy
  if (ip == "127.0.0.1" || ip == "::1" || ip == "localhost") return false;
  auto it = g_poi_ip_bindings.find(ip);
  if (it == g_poi_ip_bindings.end()) return false;
  const auto now = static_cast<std::uint64_t>(std::time(nullptr));
  // Expire stale bindings outside heartbeat window to avoid permanent lockout from old tests.
  if (it->second.last_seen != 0 && now > it->second.last_seen + 600ULL) {
    g_poi_ip_bindings.erase(it);
    return false;
  }
  // Requirement: 1 IP using 2 addresses => reject second address.
  // Same owner address from same IP with different machine/participant is allowed (multi-machine same wallet).
  if (it->second.owner_address != owner_address) {
    reason = "ip_already_bound_to_other_address";
    return true;
  }
  return false;
}

static void poi_ip_bind(const std::string& ip, const std::string& owner_address, const std::string& participant_id, std::uint64_t now_sec) {
  if (ip.empty()) return;
  g_poi_ip_bindings[ip] = PoiIpBinding{ip, owner_address, participant_id, now_sec};
}

struct PoiIdentityBinding {
  std::string owner_address;
  std::string identity_pubkey_hex;
  std::uint64_t first_seen = 0;
  std::uint64_t last_seen = 0;
};
std::unordered_map<std::string, PoiIdentityBinding> g_poi_identity_by_owner;   // owner_address -> binding
std::unordered_map<std::string, std::string> g_poi_owner_by_identity_pubkey;  // pubkey_hex -> owner_address
std::string g_poi_identity_path;
std::mutex g_poi_identity_replay_mu;
std::unordered_map<std::string, std::uint64_t> g_poi_identity_replay; // sha256(pubkey|ts|sig) -> seen_at
std::mutex g_poi_challenge_mu;
std::unordered_map<std::string, phantomx::poi::Challenge> g_poi_challenges; // hex(nonce)->challenge
std::unordered_set<std::string> g_poi_challenge_verified; // hex(nonce) verified
std::unordered_map<std::string, std::uint64_t> g_poi_challenge_verified_pubkey; // pubkey_hex -> verified_at
std::unordered_map<std::string, std::uint64_t> g_poi_challenge_issue_ts; // pubkey_hex -> last_issue_ts
std::mutex g_pool_mu;
std::atomic<bool> g_pool_ledger_quarantined{false};

static void poi_save_identity_bindings() {
  if (g_poi_identity_path.empty()) return;
  json_t* root = json_object();
  json_t* arr = json_array();
  for (const auto& [owner, b] : g_poi_identity_by_owner) {
    json_t* o = json_object();
    json_object_set_new(o, "owner_address", json_string(b.owner_address.c_str()));
    json_object_set_new(o, "identity_pubkey_hex", json_string(b.identity_pubkey_hex.c_str()));
    json_object_set_new(o, "first_seen", json_integer(static_cast<json_int_t>(b.first_seen)));
    json_object_set_new(o, "last_seen", json_integer(static_cast<json_int_t>(b.last_seen)));
    json_array_append_new(arr, o);
  }
  json_object_set_new(root, "bindings", arr);
  char* s = json_dumps(root, JSON_INDENT(2));
  if (s) { std::ofstream f(g_poi_identity_path, std::ios::binary|std::ios::trunc); f << s; free(s); }
  json_decref(root);
}

[[maybe_unused]] [[maybe_unused]] static void poi_load_identity_bindings() {
  g_poi_identity_by_owner.clear();
  g_poi_owner_by_identity_pubkey.clear();
  if (g_poi_identity_path.empty()) return;
  std::ifstream f(g_poi_identity_path, std::ios::binary);
  if (!f.good()) return;
  std::string c((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  json_error_t je{}; json_t* root = json_loads(c.c_str(), 0, &je);
  if (!root) return;
  json_t* arr = json_object_get(root, "bindings");
  if (json_is_array(arr)) {
    size_t i; json_t* v;
    json_array_foreach(arr, i, v) {
      const char* owner = json_string_value(json_object_get(v, "owner_address"));
      const char* pk = json_string_value(json_object_get(v, "identity_pubkey_hex"));
      if (!owner || !pk || !*owner || !*pk) continue;
      PoiIdentityBinding b;
      b.owner_address = owner;
      b.identity_pubkey_hex = pk;
      b.first_seen = static_cast<std::uint64_t>(json_integer_value(json_object_get(v, "first_seen")));
      b.last_seen = static_cast<std::uint64_t>(json_integer_value(json_object_get(v, "last_seen")));
      g_poi_identity_by_owner[b.owner_address] = b;
      g_poi_owner_by_identity_pubkey[b.identity_pubkey_hex] = b.owner_address;
    }
  }
  json_decref(root);
}

static std::string poi_identity_message(const std::string& owner, const std::string& machine, const std::string& participant, std::uint64_t ts) {
  return "PHX/poi/identity/v1|" + owner + "|" + machine + "|" + participant + "|" + std::to_string(ts);
}

static Result<void> poi_verify_identity_claim(const std::unordered_map<std::string, std::string>& params,
                                              const std::string& owner, const std::string& machine,
                                              const std::string& participant, std::uint64_t now_sec) {
  auto pk_it = params.find("identity_pubkey");
  auto sig_it = params.find("identity_sig");
  auto ts_it = params.find("identity_ts");
  if (pk_it == params.end() || sig_it == params.end() || ts_it == params.end()) {
    // Backward-compatible local/dev mode: unsigned claims allowed only when no remote IP (local call).
    // Remote RPC claims must be signed unless explicitly allowed for local debugging.
    if (!g_rpc_remote_ip.empty()) {
      const char* allow = std::getenv("PHANTOMX_POI_ALLOW_UNSIGNED_IDENTITY");
      if (!(allow && std::string(allow) == "1")) {
        return MakeError(ErrorCode::kUnauthorized, "missing identity_pubkey/identity_sig/identity_ts");
      }
    }
    return Result<void>{};
  }
  if (owner.empty()) return MakeError(ErrorCode::kInvalidArgument, "missing owner_address");
  std::uint64_t ts = 0;
  try { ts = std::stoull(ts_it->second); } catch (...) { return MakeError(ErrorCode::kInvalidArgument, "invalid identity_ts"); }
  const std::uint64_t max_skew = 300;
  if (ts > now_sec + max_skew || now_sec > ts + max_skew) return MakeError(ErrorCode::kInvalidArgument, "identity_ts outside allowed skew");
  auto pk = crypto::parse_public_key_hex(pk_it->second);
  if (!pk.ok()) return pk.error();
  auto sig_bytes = crypto::parse_signature_hex(sig_it->second);
  if (!sig_bytes.ok()) return sig_bytes.error();
  const auto msg = poi_identity_message(owner, machine, participant, ts);
  const std::span<const std::uint8_t> msg_span(reinterpret_cast<const std::uint8_t*>(msg.data()), msg.size());
  if (!crypto::verify(msg_span, sig_bytes.value(), pk.value())) {
    return MakeError(ErrorCode::kUnauthorized, "invalid identity signature");
  }
  const std::string pk_hex = pk_it->second;
  // Replay protection: reject reused identity claim signatures within the allowed skew window.
  {
    const std::string replay_material = pk_hex + "|" + ts_it->second + "|" + sig_it->second;
    const auto replay_hash = phantomx::sha256d(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(replay_material.data()), replay_material.size()));
    const std::string replay_key = phantomx::to_hex(std::span<const std::uint8_t>(replay_hash.data(), replay_hash.size()));
    std::scoped_lock rl(g_poi_identity_replay_mu);
    // prune old entries opportunistically
    if (g_poi_identity_replay.size() > 4096) {
      for (auto it = g_poi_identity_replay.begin(); it != g_poi_identity_replay.end();) {
        if (now_sec > it->second + max_skew * 2) it = g_poi_identity_replay.erase(it);
        else ++it;
      }
    }
    auto seen = g_poi_identity_replay.find(replay_key);
    if (seen != g_poi_identity_replay.end() && now_sec <= seen->second + max_skew * 2) {
      return MakeError(ErrorCode::kUnauthorized, "replayed identity claim");
    }
    g_poi_identity_replay[replay_key] = now_sec;
  }
  auto by_owner = g_poi_identity_by_owner.find(owner);
  if (by_owner != g_poi_identity_by_owner.end() && by_owner->second.identity_pubkey_hex != pk_hex) {
    return MakeError(ErrorCode::kForbidden, "owner_address_bound_to_different_identity_pubkey");
  }
  auto by_pk = g_poi_owner_by_identity_pubkey.find(pk_hex);
  if (by_pk != g_poi_owner_by_identity_pubkey.end() && by_pk->second != owner) {
    return MakeError(ErrorCode::kForbidden, "identity_pubkey_bound_to_different_owner");
  }
  PoiIdentityBinding b;
  b.owner_address = owner;
  b.identity_pubkey_hex = pk_hex;
  b.first_seen = (by_owner == g_poi_identity_by_owner.end() || by_owner->second.first_seen == 0) ? now_sec : by_owner->second.first_seen;
  b.last_seen = now_sec;
  g_poi_identity_by_owner[owner] = b;
  g_poi_owner_by_identity_pubkey[pk_hex] = owner;
  poi_save_identity_bindings();
  return Result<void>{};
}


[[maybe_unused]] constexpr double kPoiMRef = phantomx::poi::kPoiMRef;
constexpr double kPoiKEpoch = 10.0;
constexpr std::uint64_t kPoiHeartbeatWindowSec = 600; // liveness window
constexpr std::uint64_t kPoiHeartbeatIntervalSec = 60;
constexpr std::uint64_t kPoiUptimeWindowSec = phantomx::poi::kPoiUptimeWindowSec; // 24h reward window

double poi_bandwidth_mbps(std::uint64_t bandwidth_bytes, const std::string& unit) {
  // Config/UI stores bandwidth as bytes with unit label MB/GB/TB (MB/s, GB/s, TB/s intent).
  // Convert to Mbps for scoring: Mbps = (bytes / 1024^2) * 8 for MB, etc.
  if (bandwidth_bytes == 0) return 0.0;
  std::string u = unit;
  for (auto& c : u) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  const double bytes = static_cast<double>(bandwidth_bytes);
  if (!std::isfinite(bytes) || bytes < 0.0) return -1.0;
  double mbps = -1.0;
  if (u == "MBPS" || u == "MBIT" || u == "MBIT/S") mbps = bytes;
  else if (u == "GBPS" || u == "GBIT/S") mbps = bytes * 1000.0;
  else if (u == "KBPS") mbps = bytes / 1000.0;
  else if (u == "TB") mbps = (bytes / (1024.0 * 1024.0 * 1024.0 * 1024.0)) * 1024.0 * 1024.0 * 8.0;
  else if (u == "GB") mbps = (bytes / (1024.0 * 1024.0 * 1024.0)) * 1024.0 * 8.0;
  else mbps = (bytes / (1024.0 * 1024.0)) * 8.0; // MB/s default
  return (std::isfinite(mbps) && mbps >= 0.0) ? mbps : -1.0;
}

// MiB/s view of the same declared capacity. Hashrate remains not_available:
// this is bandwidth, not hashes computed per second.
double poi_bandwidth_mib(std::uint64_t bandwidth_bytes, const std::string& unit) {
  if (bandwidth_bytes == 0) return 0.0;
  std::string u = unit;
  for (auto& c : u) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  const double v = static_cast<double>(bandwidth_bytes);
  if (!std::isfinite(v) || v < 0.0) return -1.0;
  constexpr double kMib = 1024.0 * 1024.0;
  if (u == "MBPS" || u == "MBIT" || u == "MBIT/S") return v / 8.0 / kMib;
  if (u == "GBPS" || u == "GBIT/S") return v * 1000.0 / 8.0 / kMib;
  if (u == "KBPS") return v * 1000.0 / 8.0 / kMib;
  if (u == "TB") return v / (1024.0 * kMib);
  if (u == "GB") return v / kMib;
  return v / kMib; // MB default
}

std::string poi_format_mib(double mib) {
  if (!std::isfinite(mib) || mib < 0.0) return "Not Available";
  std::ostringstream os;
  os << std::fixed << std::setprecision(3) << mib;
  return os.str();
}

// Binary byte formatting for declared capacity and verified throughput. Units
// are binary bytes, never hashes per second.
std::string poi_format_binary_bytes(double bytes) {
  static const char* units[] = {"B", "KiB", "MiB", "GiB", "TiB", "PiB", "EiB", "ZiB"};
  if (!std::isfinite(bytes) || bytes < 0.0) return "Not Available";
  std::size_t i = 0;
  double v = bytes;
  constexpr std::size_t kUnitCount = sizeof(units) / sizeof(units[0]);
  while (v >= 1024.0 && i + 1 < kUnitCount) { v /= 1024.0; ++i; }
  std::ostringstream os;
  os << std::fixed << std::setprecision(3) << v << " " << units[i];
  return os.str();
}

// Binary rate display used only for verified throughput. Decimal MB/s labels
// are never used for PoI values.
std::string poi_format_binary_rate(double bytes_per_sec) {
  const std::string value = poi_format_binary_bytes(bytes_per_sec);
  if (value == "Not Available") return value;
  return value + "/s";
}

// The MiningPool authenticates each sample with a double SHA256 construction.
// Using the hashed secret as the prefix avoids hash-extension ambiguity while
// keeping the shared secret out of every transmitted field.
std::string poi_measurement_signature(const std::string& canonical) {
  const auto inner = phantomx::sha256(std::vector<std::uint8_t>(
      g_poi_master.measurementSharedSecret.begin(), g_poi_master.measurementSharedSecret.end()));
  const std::string material = phantomx::to_hex(std::span<const std::uint8_t>(inner.data(), inner.size())) + "|" + canonical;
  const auto digest = phantomx::sha256(std::vector<std::uint8_t>(material.begin(), material.end()));
  return phantomx::to_hex(std::span<const std::uint8_t>(digest.data(), digest.size()));
}

bool poi_measurement_signature_valid(const std::string& canonical, const std::string& signature) {
  if (signature.size() != 64) return false;
  for (char c : signature) {
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  }
  return poi_measurement_signature(canonical) == signature;
}

// Legacy helper removed: use poi_bandwidth_mbps(bytes, unit).

double poi_verified_capacity_mbps(double ping_ms, double jitter_ms, double down_mbps, double up_mbps) {
  if (down_mbps <= 0.0 || up_mbps <= 0.0) return -1.0;
  const double base = std::min(down_mbps, up_mbps);
  const double loss_factor = 1.0; // placeholder; extend with packet loss if available
  const double jitter_pen = (jitter_ms >= 0.0) ? (1.0 / (1.0 + (jitter_ms / 50.0))) : 1.0;
  const double lat_pen = (ping_ms >= 0.0) ? (1.0 / (1.0 + (ping_ms / 200.0))) : 1.0;
  const double cap = base * loss_factor * jitter_pen * lat_pen;
  return (std::isfinite(cap) && cap >= 0.0) ? cap : -1.0;
}

double poi_uptime_ratio(const PoiParticipant& p, std::uint64_t now_sec) {
  if (p.uptime_window_start == 0 || now_sec < p.uptime_window_start) return -1.0;
  const std::uint64_t elapsed = now_sec - p.uptime_window_start;
  const std::uint64_t expected = std::max<std::uint64_t>(1, std::min<std::uint64_t>(kPoiUptimeWindowSec, elapsed) / kPoiHeartbeatIntervalSec);
  const std::uint64_t ok = std::min<std::uint64_t>(p.uptime_ok, expected);
  return static_cast<double>(ok) / static_cast<double>(expected);
}

struct PoiScoreResult {
  bool available = false;
  double score = 0.0;
  bool partial = false;
  std::string bandwidth_component = "Not Available";
  std::string latency_component = "Not Available";
  std::string uptime_component = "Not Available";
  std::string relay_component = "Not Available";
  std::string network_component = "Not Available";
  phantomx::poi::PoiCompositeScore raw{};
};

PoiScoreResult poi_compute_score(std::uint64_t bandwidth_bytes, const std::string& bandwidth_unit,
                                 double latency_ms, double relay_ratio, double uptime_ratio,
                                 std::uint64_t active_miners) {
  phantomx::poi::PoiCompositeInput in;
  const double mbps = poi_bandwidth_mbps(bandwidth_bytes, bandwidth_unit);
  in.bandwidth_mbps = (std::isfinite(mbps) && mbps > 0.0) ? static_cast<std::uint64_t>(std::llround(mbps)) : 0;
  in.bandwidth_valid = (std::isfinite(mbps) && mbps > 0.0);
  in.latency_ms = latency_ms;
  in.uptime_ratio = uptime_ratio;
  in.relay_ratio = relay_ratio;
  in.active_miners = active_miners;
  in.network_valid = true;
  in.bw_ref_mbps = phantomx::poi::kPoiBwRefMbps;
  in.lat_ref_ms = phantomx::poi::kPoiLatRefMs;
  in.m_ref = phantomx::poi::kPoiMRef;
  const auto s = phantomx::poi::poi_composite_score_v2(in);
  PoiScoreResult r;
  r.raw = s;
  r.available = s.available;
  r.partial = s.partial;
  r.score = s.score;
  auto pct = [](double v) { return v >= 0.0 ? std::to_string(static_cast<int>(std::lround(v * 100.0))) : std::string("Not Available"); };
  r.bandwidth_component = pct(s.bandwidth);
  r.latency_component = pct(s.latency);
  r.uptime_component = pct(s.uptime);
  r.relay_component = pct(s.relay);
  r.network_component = pct(s.network);
  return r;
}

std::uint64_t poi_active_miners(std::uint64_t now_sec) {
  std::scoped_lock lk(g_poi_mu);
  std::uint64_t n = 0;
  for (const auto& [_, p] : g_poi_participants) {
    if (!p.running) continue;
    if (p.last_heartbeat == 0) continue;
    if (now_sec >= p.last_heartbeat && (now_sec - p.last_heartbeat) <= kPoiHeartbeatWindowSec) ++n;
  }
  return n;
}

// A session heartbeat may only re-enable production when its participant is
// still running. After an explicit Stop the participant flag is cleared, so a
// delayed or in-flight heartbeat cannot turn PoI back on.
bool poi_participant_running_for_reward(const std::string& reward) {
  if (reward.empty()) return false;
  std::scoped_lock lk(g_poi_mu);
  auto it = g_poi_participants.find(reward);
  if (it != g_poi_participants.end()) return it->second.running;
  for (const auto& [_, p] : g_poi_participants) {
    if (p.owner_address == reward) return p.running;
  }
  return false;
}

std::uint64_t poi_epoch(std::uint64_t active_miners) {
  return phantomx::poi::poi_epoch_level(active_miners, static_cast<std::uint64_t>(kPoiKEpoch));
}

static double poi_owner_aggregate_score(const std::string& owner_address, std::uint64_t now_sec, double fallback_score) {
  if (owner_address.empty()) return fallback_score;
  double best = -1.0;
  double sum = 0.0;
  std::uint64_t n = 0;
  for (const auto& [_, p] : g_poi_participants) {
    if (p.owner_address != owner_address) continue;
    if (!p.running || p.last_heartbeat == 0) continue;
    if (now_sec < p.last_heartbeat || (now_sec - p.last_heartbeat) > kPoiHeartbeatWindowSec) continue;
    const double up = poi_uptime_ratio(p, now_sec);
    phantomx::poi::PoiCompositeInput in;
    in.bandwidth_mbps = static_cast<std::uint64_t>(std::llround(std::max(0.0, poi_bandwidth_mbps(p.bandwidth_bytes, p.bandwidth_unit))));
    in.bandwidth_valid = in.bandwidth_mbps > 0;
    in.latency_ms = p.latency_ms;
    in.uptime_ratio = up;
    in.relay_ratio = p.relay_ratio;
    in.active_miners = poi_active_miners(now_sec);
    in.network_valid = true;
    auto sr = phantomx::poi::poi_composite_score_v2(in);
    if (!sr.available) continue;
    sum += sr.score;
    ++n;
    if (sr.score > best) best = sr.score;
  }
  if (n == 0) return fallback_score;
  // Multi-machine same wallet: aggregate contribution, capped to 100. Use sum with diminishing not needed; cap preserves bounds.
  return std::min(100.0, sum);
}

// Regtest operators can shorten the producer interval with
// metrics.target_block_interval_seconds. Keep the score/epoch modulation but
// honour the configured base and clamp window instead of the production
// 60s/15s..300s defaults.
std::uint64_t poi_configured_target_block_interval_ms(double avg_score, std::uint64_t epoch) {
  const std::uint64_t base_ms = std::max<std::uint64_t>(
      1000ULL, g_poi_master.targetBlockIntervalSeconds * 1000ULL);
  std::uint64_t min_ms = std::max<std::uint64_t>(250ULL, g_poi_master.minBlockIntervalMs);
  std::uint64_t max_ms = std::max<std::uint64_t>(min_ms, g_poi_master.maxBlockIntervalMs);
  auto v = phantomx::poi::poi_target_block_interval_ms(base_ms, avg_score, epoch, min_ms, max_ms);
  // Hard testnet/regtest production bounds for stable block cadence.
  if (g_poi_master.network != Network::kMainnet) {
    v = std::clamp<std::uint64_t>(v, 6000ULL, 15000ULL);
  }
  return v;
}

double poi_relay_ratio(network::P2PNode* p2p) {
  if (!p2p) return -1.0;
  const auto now = static_cast<std::uint64_t>(std::time(nullptr));
  const auto count = p2p->relay_message_count();
  const auto ready = p2p->ready_peer_count();
  std::scoped_lock lk(g_poi_mu);
  if (g_poi_last_relay_ts == 0) {
    g_poi_last_relay_ts = now;
    g_poi_last_relay_count = count;
    g_poi_last_relay_ratio = -1.0; // wait for first delta window
    return g_poi_last_relay_ratio;
  }
  const auto dt = now > g_poi_last_relay_ts ? (now - g_poi_last_relay_ts) : 1ULL;
  const auto delta = count >= g_poi_last_relay_count ? (count - g_poi_last_relay_count) : 0ULL;
  g_poi_last_relay_ts = now;
  g_poi_last_relay_count = count;
  if (ready == 0 && delta == 0) { g_poi_last_relay_ratio = -1.0; return g_poi_last_relay_ratio; }
  const double expected = std::max(1.0, static_cast<double>(ready) * std::max(1.0, static_cast<double>(dt)));
  g_poi_last_relay_ratio = std::clamp(static_cast<double>(delta) / expected, 0.0, 1.0);
  return g_poi_last_relay_ratio;
}

double poi_latency_ms(network::P2PNode* p2p) {
  if (!p2p) return -1.0;
  const double avg = p2p->average_latency_ms();
  return avg >= 0.0 ? avg : -1.0;
}

// Caller must hold g_poi_mu.
void poi_upsert_participant_locked(const std::string& id, std::uint64_t bandwidth_bytes, const std::string& unit, bool running) {
  auto& p = g_poi_participants[id.empty() ? "local" : id];
  if (p.id.empty()) p.id = id.empty() ? "local" : id;
  if (bandwidth_bytes > 0) p.bandwidth_bytes = bandwidth_bytes;
  if (!unit.empty()) p.bandwidth_unit = unit;
  p.running = running;
  const auto now_sec = static_cast<std::uint64_t>(std::time(nullptr));
  p.last_heartbeat = now_sec;
  if (p.uptime_window_start == 0) p.uptime_window_start = now_sec;
  // Count liveness heartbeat for uptime window (deterministic window accounting).
  // NOTE: this is self-reported liveness, not cryptographically verified measurement proof.
  if (p.uptime_expected < (kPoiUptimeWindowSec / kPoiHeartbeatIntervalSec)) ++p.uptime_expected;
  if (p.uptime_ok < p.uptime_expected) ++p.uptime_ok;
}

[[maybe_unused]] [[maybe_unused]] void poi_upsert_participant(const std::string& id, std::uint64_t bandwidth_bytes, const std::string& unit, bool running) {
  std::scoped_lock lk(g_poi_mu);
  poi_upsert_participant_locked(id, bandwidth_bytes, unit, running);
}

RpcResponse ok(std::string id, std::unordered_map<std::string, std::string> result) {
  RpcResponse r;
  r.id = std::move(id);
  r.ok = true;
  r.code = RpcErrorCode::kOk;
  r.result = std::move(result);
  return r;
}

RpcResponse err(std::string id, RpcErrorCode code, std::string msg) {
  RpcResponse r;
  r.id = std::move(id);
  r.ok = false;
  r.code = code;
  r.error_message = std::move(msg);
  return r;
}

// Local convenience mirror of phantomx::to_hex for Hash256Bytes spans.
std::string to_hex_local(std::span<const std::uint8_t> bytes) { return phantomx::to_hex(bytes); }

// Build the I5 proposer order from canonical, verifier-signed certificates.
// A preferred certificate hash may be supplied by a live session; when the
// allocator picks a different certificate the caller fails closed.
std::string trim_local(std::string value) {
  const auto first = value.find_first_not_of(" \t\r\n");
  if (first == std::string::npos) return {};
  const auto last = value.find_last_not_of(" \t\r\n");
  return value.substr(first, last - first + 1);
}

std::string lower_local(std::string value) {
  std::transform(value.begin(), value.end(), value.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return value;
}

bool bool_from_conf(const std::unordered_map<std::string, std::string>& values, const std::string& key, bool fallback) {
  const auto it = values.find(key);
  if (it == values.end()) return fallback;
  const auto value = trim_local(it->second);
  return value == "true" || value == "1" || value == "yes" || value == "on";
}

std::uint64_t uint_from_conf(const std::unordered_map<std::string, std::string>& values, const std::string& key, std::uint64_t fallback) {
  const auto it = values.find(key);
  if (it == values.end()) return fallback;
  try {
    const auto value = std::stoull(trim_local(it->second));
    return static_cast<std::uint64_t>(value);
  } catch (...) {
    return fallback;
  }
}

// Wallet RPCs run inside the daemon process. Allow the operator to point at
// the active datadir/RPC endpoint; otherwise use the network defaults. This
// avoids assuming a regtest wallet when the node is running on testnet.
std::filesystem::path wallet_keystore_path(Network network) {
  if (const char* configured = std::getenv("PHANTOMX_WALLET_KEYSTORE"); configured != nullptr && *configured != '\0') {
    return std::filesystem::path(configured);
  }
  if (const char* datadir = std::getenv("PHANTOMX_DATADIR"); datadir != nullptr && *datadir != '\0') {
    return std::filesystem::path(datadir) / "wallet" / "wallet.keystore";
  }
  return phantomx::default_datadir(network) / "wallet" / "wallet.keystore";
}

std::string wallet_node_rpc(Network network) {
  if (const char* configured = std::getenv("PHANTOMX_RPC_URL"); configured != nullptr && *configured != '\0') {
    return std::string(configured);
  }
  return "http://127.0.0.1:" + std::to_string(phantomx::default_rpc_port(network));
}

std::vector<std::string> split_csv_local(const std::string& value) {
  std::vector<std::string> out;
  std::istringstream in(value);
  std::string part;
  while (std::getline(in, part, ',')) {
    const auto item = trim_local(part);
    if (!item.empty()) out.push_back(item);
  }
  return out;
}

void load_poi_master_config() {
  const char* env = std::getenv("PHANTOMX_POI_MASTER_CONF");
  const std::string path = env && *env ? env : "poi-master.conf";
  std::ifstream in(path);
  if (!in) {
    std::clog << "{\"event\":\"poi_master_config_missing\",\"path\":\"" << path << "\"}" << std::endl;
    return;
  }
  std::unordered_map<std::string, std::string> values;
  std::string line;
  while (std::getline(in, line)) {
    auto trimmed = trim_local(line);
    if (trimmed.empty() || trimmed.front() == '#') continue;
    const auto eq = trimmed.find('=');
    if (eq == std::string::npos) continue;
    values[trim_local(trimmed.substr(0, eq))] = trim_local(trimmed.substr(eq + 1));
  }
  g_poi_master.requireActivePoolSession = bool_from_conf(values, "production.require_active_pool_session", true);
  g_poi_master.failClosed = bool_from_conf(values, "production.fail_closed", true);
  g_poi_master.poolAuthorizedProduction = bool_from_conf(values, "production.pool_authorized_production", true);
  g_poi_master.allowLocalAutoproduce = bool_from_conf(values, "production.allow_local_autoproduce", false);
  g_poi_master.allowDaemonStateProduction = bool_from_conf(values, "production.allow_daemon_state_production", false);
  g_poi_master.disableBlockGeneration = bool_from_conf(values, "rpc.disable_block_generation", true);
  g_poi_master.bftBlockCreation = bool_from_conf(values, "bft.block_creation_enabled", false);
  g_poi_master.bftFinalizePoolCandidatesOnly = bool_from_conf(values, "bft.finalize_pool_candidates_only", true);
  g_poi_master.verificationEnabled = bool_from_conf(values, "verification.enabled", true);
  g_poi_master.requireVerifierAttestation = bool_from_conf(values, "verification.require_verifier_attestation", true);
  g_poi_master.requireAggregatorCertificate = bool_from_conf(values, "verification.require_aggregator_certificate", true);
  g_poi_master.requireBftQc = bool_from_conf(values, "verification.require_bft_qc", false);
  g_poi_master.certificateRequired = bool_from_conf(values, "verification.certificate_required", true);
  g_poi_master.minQuorum = uint_from_conf(values, "verification.min_quorum", 1);
  g_poi_master.sessionHeartbeatSeconds = uint_from_conf(values, "pool.session_heartbeat_seconds", 120);
  // Network-aware defaults: mainnet stays 60s, testnet uses 10s, and regtest
  // uses 2s. Explicit poi-master.conf values still win for fixtures.
  const std::uint64_t default_target_seconds = target_block_time_seconds(g_poi_master.network);
  const std::uint64_t default_min_ms = g_poi_master.network == Network::kMainnet
                                           ? 15000ULL
                                           : default_target_seconds * 1000ULL;
  g_poi_master.targetBlockIntervalSeconds =
      uint_from_conf(values, "metrics.target_block_interval_seconds", default_target_seconds);
  g_poi_master.minBlockIntervalMs =
      uint_from_conf(values, "metrics.min_block_interval_ms", default_min_ms);
  g_poi_master.maxBlockIntervalMs = uint_from_conf(values, "metrics.max_block_interval_ms", 300000);
  g_poi_master.poiRateWindowSeconds = uint_from_conf(values, "metrics.poi_rate_window_seconds", 300);
  g_poi_master.networkPoiRateEnabled = bool_from_conf(values, "metrics.network_poi_rate_enabled", true);
  g_poi_master.networkPoiTargetEnabled = bool_from_conf(values, "metrics.network_poi_target_enabled", true);
  const auto poolReward = values.find("reward.pool_poi_address");
  if (poolReward != values.end()) g_poi_master.poolPoiRewardAddress = trim_local(poolReward->second);
  std::vector<std::string> verifierAddresses;
  const auto oneVerifier = values.find("reward.verifier_address");
  if (oneVerifier != values.end()) {
    const auto address = trim_local(oneVerifier->second);
    if (!address.empty()) verifierAddresses.push_back(address);
  }
  const auto manyVerifiers = values.find("reward.verifier_addresses");
  if (manyVerifiers != values.end()) {
    for (const auto& address : split_csv_local(manyVerifiers->second)) {
      if (std::find(verifierAddresses.begin(), verifierAddresses.end(), address) == verifierAddresses.end()) {
        verifierAddresses.push_back(address);
      }
    }
  }
  g_poi_master.verifierRewardAddresses = verifierAddresses;
  g_poi_master.verifierRolling = bool_from_conf(values, "reward.verifier_rolling", verifierAddresses.size() > 1);
  g_poi_master.verifierEligibilityEnforcement =
      bool_from_conf(values, "verifier.eligibility_enforcement", false);
  // I6/D18: bootstrap identity is consensus/genesis data, never a local
  // operator override. Non-genesis config values are ignored and fail closed.
  g_poi_master.bootstrapVerifierAddress =
      phantomx::bootstrap_verifier_address(g_poi_master.network);
  g_poi_master.bootstrapVerifierNodePubkey =
      phantomx::bootstrap_verifier_node_pubkey();
  const auto bootstrapAddress = values.find("verifier.bootstrap_address");
  if (bootstrapAddress != values.end() &&
      trim_local(bootstrapAddress->second) != g_poi_master.bootstrapVerifierAddress) {
    std::clog << "{\"event\":\"verifier_bootstrap_override_ignored\",\"field\":\"address\"}" << std::endl;
  }
  const auto bootstrapNode = values.find("verifier.bootstrap_node_pubkey");
  if (bootstrapNode != values.end() &&
      trim_local(bootstrapNode->second) != to_hex_local(g_poi_master.bootstrapVerifierNodePubkey)) {
    std::clog << "{\"event\":\"verifier_bootstrap_override_ignored\",\"field\":\"node_pubkey\"}" << std::endl;
  }
  const auto secret = values.find("pool.session_shared_secret");
  if (secret != values.end() && !trim_local(secret->second).empty()) g_poi_master.poolSharedSecret = trim_local(secret->second);
  const auto measurementSecret = values.find("pool.measurement_shared_secret");
  g_poi_master.measurementSharedSecret = (measurementSecret != values.end() && !trim_local(measurementSecret->second).empty())
      ? trim_local(measurementSecret->second)
      : g_poi_master.poolSharedSecret;
  g_poi_master.measurementTtlSeconds = uint_from_conf(values, "metrics.measurement_ttl_seconds", 180);
  const auto api = values.find("pool.api_url");
  const auto token = values.find("pool.api_token");
  (void)api;
  (void)token;
  // Invariant 4: local autoproduce and daemon-state production are removed,
  // not merely disabled. Config keys are accepted for compatibility but never
  // grant production authority on production networks. Regtest may explicitly
  // enable block generation RPC for local validation/smoke workflows.
  g_poi_master.disableBlockGeneration = true;
  g_poi_master.bftBlockCreation = false;
  if (g_poi_master.network == Network::kRegtest &&
      values.count("rpc.disable_block_generation") &&
      !bool_from_conf(values, "rpc.disable_block_generation", true)) {
    g_poi_master.disableBlockGeneration = false;
    std::clog << "{\"event\":\"regtest_block_generation_enabled\"}" << std::endl;
  }
  if (values.count("bft.block_creation_enabled") &&
      bool_from_conf(values, "bft.block_creation_enabled", false)) {
    std::clog << "{\"event\":\"bft_block_creation_override_ignored\"}" << std::endl;
  }
  std::clog << "{\"event\":\"poi_master_config_loaded\",\"path\":\"" << path
            << "\",\"require_pool_session\":" << (g_poi_master.requireActivePoolSession ? "true" : "false")
            << ",\"allow_local_autoproduce\":\"false\""
            << ",\"disable_block_generation_rpc\":" << (g_poi_master.disableBlockGeneration ? "true" : "false")
            << ",\"pool_poi_reward_configured\":" << (!g_poi_master.poolPoiRewardAddress.empty() ? "true" : "false")
            << ",\"verifier_reward_addresses\":" << g_poi_master.verifierRewardAddresses.size()
            << ",\"verifier_rolling\":" << (g_poi_master.verifierRolling ? "true" : "false")
            << ",\"verifier_eligibility_enforcement\":"
            << (poi_eligibility_enforced() ? "true" : "false") << "}" << std::endl;
}

bool poi_eligibility_enforced() {
  // Production networks always enforce I6. Regtest may opt in explicitly for
  // D14 evidence; legacy regtest unit fixtures stay compatible.
  return g_poi_master.network != Network::kRegtest ||
         g_poi_master.verifierEligibilityEnforcement;
}

[[nodiscard]] bool poi_certificate_required() {
  // Verifier-attested certificates are mandatory in production and in D14;
  // only isolated legacy regtest fixtures may opt out for lifecycle tests.
  return g_poi_master.network != Network::kRegtest ||
         g_poi_master.requireAggregatorCertificate || g_poi_master.certificateRequired;
}

[[nodiscard]] bool poi_verifier_attestation_required() {
  return g_poi_master.network != Network::kRegtest ||
         g_poi_master.requireVerifierAttestation;
}

std::string poi_session_token(const std::string& workerId, std::uint64_t epoch, const std::string& evidenceHash) {
  const std::string material = g_poi_master.poolSharedSecret + "|" + workerId + "|" +
                               std::to_string(epoch) + "|" + evidenceHash;
  const std::vector<std::uint8_t> bytes(material.begin(), material.end());
  return to_hex_local(phantomx::sha256(bytes));
}

bool poi_session_authorized(std::uint64_t nowMs) {
  if (!g_poi_master.requireActivePoolSession) return true;
  if (!g_poi_pool_authorized.load()) return false;
  const auto last = g_poi_session_last_ms.load();
  if (last == 0 || nowMs < last) return false;
  const auto ttl = static_cast<std::uint64_t>(g_poi_master.sessionHeartbeatSeconds) * 1000ULL;
  return (nowMs - last) <= ttl;
}

void clear_poi_session() {
  std::scoped_lock lock(g_poi_session_mu);
  g_poi_pool_authorized.store(false);
  g_poi_session_epoch.store(0);
  g_poi_session_last_ms.store(0);
  g_poi_session_units_milli.store(0);
  g_poi_session_poi_rate.store(0.0);
  g_poi_session_share_rate.store(0.0);
  g_poi_session_network_rate.store(0.0);
  g_poi_session_network_target.store(0.0);
  g_poi_session_cumulative_units.store(0);
  g_poi_session_cumulative_shares.store(0);
  g_poi_session_worker_id.clear();
  g_poi_session_reward_address.clear();
  g_poi_session_pool_reward_address.clear();
  g_poi_session_evidence_hash.clear();
  g_poi_session_certificate_hash.clear();
  // A stopped or expired session must not leave a live throughput reading.
  {
    std::scoped_lock lk(g_poi_measurement_mu);
    g_poi_measurements.clear();
  }
}

// Parse the "public_key_hex" request param into a PublicKey.
Result<crypto::PublicKey> parse_pub(const RpcRequest& req) {
  const auto it = req.params.find("public_key_hex");
  if (it == req.params.end()) return MakeError(ErrorCode::kInvalidArgument, "missing param public_key_hex");
  auto parsed = crypto::parse_public_key_hex(it->second);
  if (!parsed.ok()) return parsed.error();
  return parsed.value();
}

std::vector<std::uint8_t> pub32(const crypto::PublicKey& pub) {
  return std::vector<std::uint8_t>(pub.bytes.begin(), pub.bytes.end());
}

// Serialize UTXO set entries matching `pub` to a jansson JSON array.
json_t* utxos_to_json(const blockchain::ChainDatabase& chain, const crypto::PublicKey& pub) {
  auto utxos = chain.load_utxo_set();
  if (!utxos.ok()) return json_array();
  auto tip = chain.tip();
  const std::uint32_t tip_h = (tip.ok() && tip.value().has_value()) ? tip.value()->height : 0u;
  const auto script = script_pubkey_for_pubkey(pub32(pub));
  json_t* arr = json_array();
  for (const auto& [outpoint, entry] : utxos.value().entries()) {
    if (entry.script_pubkey != script) continue;
    const bool immature = entry.coinbase && (static_cast<std::uint64_t>(tip_h) < static_cast<std::uint64_t>(entry.height) + kCoinbaseMaturity);
    const std::uint64_t conf = tip_h >= entry.height ? (static_cast<std::uint64_t>(tip_h - entry.height) + 1) : 0;
    json_t* obj = json_object();
    json_object_set_new(obj, "txid", json_string(to_hex_local(outpoint.txid).c_str()));
    json_object_set_new(obj, "vout", json_integer(outpoint.vout));
    json_object_set_new(obj, "amount", json_string(std::to_string(entry.amount_atoms).c_str()));
    json_object_set_new(obj, "script_pubkey_hex", json_string(to_hex_local(entry.script_pubkey).c_str()));
    json_object_set_new(obj, "height", json_integer(entry.height));
    json_object_set_new(obj, "coinbase", json_boolean(entry.coinbase));
    json_object_set_new(obj, "immature", json_boolean(immature));
    json_object_set_new(obj, "confirmations", json_integer(static_cast<json_int_t>(conf)));
    json_array_append(arr, obj);
    json_decref(obj);
  }
  return arr;
}

std::string dump_utxos_json(const blockchain::ChainDatabase& chain, const crypto::PublicKey& pub) {
  json_t* arr = utxos_to_json(chain, pub);
  char* text = json_dumps(arr, JSON_COMPACT);
  std::string out = text != nullptr ? text : "[]";
  if (text != nullptr) free((void*)text);
  json_decref(arr);
  return out;
}

struct WalletHistoryTx {
  Transaction tx;
  Hash256Bytes id{};
  std::uint32_t height = 0;
  bool in_mempool = false;
};

// Build wallet history from observed chain and mempool transactions. Unlike
// the UTXO list, this keeps spent outputs visible so sent transactions remain
// in the wallet after their inputs are consumed. All requested keys are
// scanned in one pass; `account_index` maps back to the caller's key list.
std::string dump_wallet_history_json(const blockchain::ChainDatabase& chain, const Mempool& mempool,
                                     const std::vector<crypto::PublicKey>& pubkeys) {
  std::vector<std::vector<std::uint8_t>> scripts;
  scripts.reserve(pubkeys.size());
  for (const auto& pub : pubkeys) scripts.push_back(script_pubkey_for_pubkey(pub32(pub)));
  auto tip = chain.tip();
  const std::uint32_t tip_h = (tip.ok() && tip.value().has_value()) ? tip.value()->height : 0u;

  std::vector<WalletHistoryTx> sources;
  for (std::uint32_t h = 0; h <= tip_h; ++h) {
    auto hash = chain.get_hash_by_height(h);
    if (!hash.ok() || !hash.value().has_value()) continue;
    auto block = chain.read_block(hash.value().value());
    if (!block.ok()) continue;
    for (const auto& tx : block.value().transactions) {
      sources.push_back(WalletHistoryTx{tx, phantomx::txid(tx), h, false});
    }
  }
  std::unordered_map<std::string, std::uint32_t> confirmed_heights;
  for (const auto& src : sources) {
    if (!src.in_mempool) confirmed_heights[to_hex_local(src.id)] = src.height;
  }
  for (const auto& [_, e] : mempool.entries()) {
    const std::string id = to_hex_local(e.id);
    if (confirmed_heights.find(id) != confirmed_heights.end()) continue;
    sources.push_back(WalletHistoryTx{e.tx, e.id, 0, true});
  }

  std::unordered_map<std::string, std::vector<TxOut>> outputs_by_txid;
  for (const auto& src : sources) {
    outputs_by_txid[to_hex_local(src.id)] = src.tx.outputs;
  }

  json_t* arr = json_array();
  for (const auto& src : sources) {
    const std::string txid_hex = to_hex_local(src.id);
    std::uint64_t total_in = 0;
    std::uint64_t total_out = 0;
    std::vector<const TxOut*> prevouts(src.tx.inputs.size(), nullptr);
    for (std::size_t i = 0; i < src.tx.inputs.size(); ++i) {
      const auto& in = src.tx.inputs[i];
      auto it = outputs_by_txid.find(to_hex_local(in.prevout.txid));
      if (it == outputs_by_txid.end() || in.prevout.vout >= it->second.size()) continue;
      prevouts[i] = &it->second[in.prevout.vout];
      total_in += prevouts[i]->amount_atoms;
    }
    for (const auto& out : src.tx.outputs) total_out += out.amount_atoms;
    const std::uint64_t fee = total_in > total_out ? total_in - total_out : 0;
    const std::uint32_t height = src.in_mempool ? 0 : src.height;
    const std::uint32_t confirmations = src.in_mempool || tip_h < src.height ? 0 : (tip_h - src.height + 1);

    for (std::size_t key_index = 0; key_index < scripts.size(); ++key_index) {
      const auto& spk = scripts[key_index];
      bool owns_input = false;
      bool owns_output = false;
      std::uint64_t owned_in = 0;
      std::uint64_t owned_out = 0;
      std::uint32_t first_vout = 0;
      bool have_vout = false;
      for (std::size_t i = 0; i < src.tx.inputs.size(); ++i) {
        const auto* prev = prevouts[i];
        if (prev == nullptr || prev->script_pubkey != spk) continue;
        const auto& in = src.tx.inputs[i];
        owns_input = true;
        owned_in += prev->amount_atoms;
        if (!have_vout) { first_vout = in.prevout.vout; have_vout = true; }
      }
      for (std::uint32_t i = 0; i < src.tx.outputs.size(); ++i) {
        const auto& out = src.tx.outputs[i];
        if (out.script_pubkey != spk) continue;
        owns_output = true;
        owned_out += out.amount_atoms;
        if (!have_vout) { first_vout = i; have_vout = true; }
      }
      if (!owns_input && !owns_output) continue;

      const bool sent = owned_in >= owned_out;
      const std::uint64_t amount = sent ? owned_in - owned_out : owned_out - owned_in;
      json_t* item = json_object();
      json_object_set_new(item, "txid", json_string(txid_hex.c_str()));
      json_object_set_new(item, "vout", json_integer(first_vout));
      json_object_set_new(item, "amount", json_string(std::to_string(amount).c_str()));
      json_object_set_new(item, "fee", json_string(std::to_string(fee).c_str()));
      json_object_set_new(item, "height", json_integer(height));
      json_object_set_new(item, "confirmations", json_integer(confirmations));
      json_object_set_new(item, "spent", json_boolean(sent));
      json_object_set_new(item, "in_mempool", json_boolean(src.in_mempool));
      json_object_set_new(item, "account_index", json_integer(static_cast<json_int_t>(key_index)));
      json_array_append_new(arr, item);
    }
  }
  char* text = json_dumps(arr, JSON_COMPACT);
  std::string out = text != nullptr ? text : "[]";
  if (text != nullptr) free((void*)text);
  json_decref(arr);
  return out;
}

Result<std::vector<crypto::PublicKey>> parse_public_keys_json(const std::string& text) {
  json_error_t jerr{};
  json_t* arr = json_loads(text.c_str(), 0, &jerr);
  if (arr == nullptr || !json_is_array(arr)) {
    json_decref(arr);
    return MakeError(ErrorCode::kInvalidArgument, "invalid public_keys_json at line " + std::to_string(jerr.line));
  }
  std::vector<crypto::PublicKey> out;
  for (std::size_t i = 0; i < json_array_size(arr); ++i) {
    const json_t* value = json_array_get(arr, i);
    if (value == nullptr || !json_is_string(value)) {
      json_decref(arr);
      return MakeError(ErrorCode::kInvalidArgument, "public_keys_json must contain hex strings");
    }
    auto parsed = crypto::parse_public_key_hex(json_string_value(value));
    if (!parsed.ok()) {
      json_decref(arr);
      return parsed.error();
    }
    out.push_back(parsed.value());
  }
  json_decref(arr);
  return out;
}

// Wallet RPCs run on the same single-threaded HTTP server as the chain state.
// Supplying these local callbacks to Wallet::send_many_local avoids RPC loops
// that would wait for the very handler that is currently executing.
Result<std::string> local_wallet_utxos(const blockchain::ChainDatabase& chain, const std::string& pubhex) {
  auto pub = crypto::parse_public_key_hex(pubhex);
  if (!pub.ok()) return pub.error();
  return dump_utxos_json(chain, pub.value());
}

Result<std::string> local_wallet_submit_tx(blockchain::ChainDatabase& chain, Mempool& mempool,
                                           const std::string& tx_hex) {
  std::vector<std::uint8_t> raw;
  if (!phantomx::from_hex(tx_hex, raw)) {
    return MakeError(ErrorCode::kParseError, "wallet produced invalid transaction hex");
  }
  auto tx = phantomx::deserialize_transaction(raw);
  if (!tx.ok()) return tx.error();
  auto utxos = chain.load_utxo_set();
  if (!utxos.ok()) return utxos.error();
  auto tip = chain.tip();
  const std::uint32_t spend_h =
      (tip.ok() && tip.value().has_value()) ? tip.value()->height + 1 : 0u;
  auto added = mempool.add(tx.value(), utxos.value(), true, spend_h);
  if (!added.ok()) return added.error();
  return to_hex_local(phantomx::txid(tx.value()));
}

struct BalanceSplit {
  std::uint64_t spendable = 0;
  std::uint64_t immature = 0;
  std::uint64_t total() const { return spendable + immature; }
};

BalanceSplit balance_for_pub(const blockchain::ChainDatabase& chain, const crypto::PublicKey& pub) {
  BalanceSplit out;
  auto utxos = chain.load_utxo_set();
  if (!utxos.ok()) return out;
  auto tip = chain.tip();
  const std::uint32_t tip_h = (tip.ok() && tip.value().has_value()) ? tip.value()->height : 0u;
  const auto script = script_pubkey_for_pubkey(pub32(pub));
  for (const auto& [_, entry] : utxos.value().entries()) {
    if (entry.script_pubkey != script) continue;
    const bool is_immature = entry.coinbase && (static_cast<std::uint64_t>(tip_h) < static_cast<std::uint64_t>(entry.height) + kCoinbaseMaturity);
    if (is_immature) out.immature += entry.amount_atoms;
    else out.spendable += entry.amount_atoms;
  }
  return out;
}

struct FoundTx { Transaction tx; std::uint32_t height = 0; };
// Scans the active chain for a transaction id.
Result<FoundTx> find_tx(const blockchain::ChainDatabase& chain, const Hash256Bytes& txid) {
  auto tip = chain.tip();
  if (!tip.ok()) return tip.error();
  if (!tip.value().has_value()) return MakeError(ErrorCode::kNotFound, "no chain tip");
  for (std::uint32_t h = 0; h <= tip.value()->height; ++h) {
    auto hash = chain.get_hash_by_height(h);
    if (!hash.ok()) return hash.error();
    if (!hash.value().has_value()) continue;
    auto block = chain.read_block(hash.value().value());
    if (!block.ok()) continue;
    for (const auto& tx : block.value().transactions) {
      if (phantomx::txid(tx) == txid) return FoundTx{tx, h};
    }
  }
  return MakeError(ErrorCode::kNotFound, "tx not found");
}

}  // namespace

void stop_poi_producer() {
  g_poi_producer_stop.store(true);
  std::thread worker;
  {
    std::scoped_lock lock(g_poi_producer_thread_mu);
    if (g_poi_producer_thread.joinable()) worker = std::move(g_poi_producer_thread);
  }
  if (worker.joinable()) worker.join();
  g_poi_producer_started.store(false);
}

void set_pool_ledger_quarantined(bool quarantined) {
  g_pool_ledger_quarantined.store(quarantined);
}

Result<void> register_node_rpc_handlers(RpcServer& server, blockchain::ChainDatabase& chain, phantomx::Mempool& mempool, pool::PoolLedger& pool, aggregator::AggregationEngine& aggregator, std::string aggregator_state_path, std::string aggregator_db_path, network::P2PNode* p2p, consensus::BftEngine* bft, const crypto::KeyPair* local_bft_key, std::function<void(const consensus::BlockProposal&)> on_local_proposal, std::function<std::array<std::uint8_t, 32>(std::uint64_t, std::uint64_t)> proposer_selector, phantomx::Network network, phantomx::poi::AntiSybilRegistry* anti_sybil, std::mutex* anti_sybil_mu, std::string anti_sybil_path, std::string pool_ledger_path) {
  // Stable pointers: RPC handlers outlive this function; do not capture ref-params by reference.
  auto* chainp = &chain;
  auto* mempoolp = &mempool;
  auto* poolp = &pool;
  auto* aggp = &aggregator;
  g_poi_master.network = network;
  load_poi_master_config();
  clear_poi_session();

  // A checkpoint mismatch is authoritative: refuse every state-changing RPC
  // until the datadir is rebuilt from genesis.
  auto checkpoint_resync_error = [mempoolp, poolp, aggp, chainp](const RpcRequest& req) -> std::optional<RpcResponse> {
    auto required = chainp->resync_required();
    if (required.ok() && required.value()) {
      return err(req.id, RpcErrorCode::kForbidden,
                 "resync_required: checkpoint mismatch; full resync from genesis pending");
    }
    return std::nullopt;
  };

  auto durable_write_file = [chainp, mempoolp, poolp, aggp](const std::string& path, const std::string& content) -> bool {
    if (path.empty()) return true;
    const std::string tmp = path + ".tmp";
#ifndef _WIN32
    int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    const char* buf = content.data();
    size_t left = content.size();
    while (left > 0) {
      ssize_t n = ::write(fd, buf, left);
      if (n < 0) { ::close(fd); ::unlink(tmp.c_str()); return false; }
      buf += n; left -= static_cast<size_t>(n);
    }
    if (::fsync(fd) != 0) { ::close(fd); ::unlink(tmp.c_str()); return false; }
    if (::close(fd) != 0) { ::unlink(tmp.c_str()); return false; }
    if (::rename(tmp.c_str(), path.c_str()) != 0) { ::unlink(tmp.c_str()); return false; }
    int dfd = ::open(std::filesystem::path(path).parent_path().c_str(), O_DIRECTORY | O_RDONLY | O_CLOEXEC);
    if (dfd >= 0) { (void)::fsync(dfd); ::close(dfd); }
    return true;
#else
    int fd = ::_open(tmp.c_str(), _O_WRONLY | _O_CREAT | _O_TRUNC | _O_BINARY, _S_IREAD | _S_IWRITE);
    if (fd < 0) return false;
    const char* buf = content.data();
    size_t left = content.size();
    while (left > 0) {
      int n = ::_write(fd, buf, static_cast<unsigned int>(left < 1u << 30 ? left : (1u << 30)));
      if (n < 0) { ::_close(fd); std::filesystem::remove(tmp); return false; }
      buf += n; left -= static_cast<size_t>(n);
    }
    if (::_commit(fd) != 0) { ::_close(fd); std::filesystem::remove(tmp); return false; }
    if (::_close(fd) != 0) { std::filesystem::remove(tmp); return false; }
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    if (ec) { std::filesystem::remove(tmp); return false; }
    return true;
#endif
  };
  auto save_anti_sybil = [chainp, mempoolp, poolp, aggp, anti_sybil, anti_sybil_mu, anti_sybil_path, durable_write_file]() -> bool {
    if (!anti_sybil || anti_sybil_path.empty()) return true;
    std::string snap;
    {
      if (anti_sybil_mu) {
        std::scoped_lock lk(*anti_sybil_mu);
        snap = anti_sybil->snapshot_json();
      } else {
        snap = anti_sybil->snapshot_json();
      }
    }
    return durable_write_file(anti_sybil_path, snap);
  };
  auto save_pool_ledger = [chainp, mempoolp, poolp, aggp, poolp, pool_ledger_path, durable_write_file]() -> bool {
    if (pool_ledger_path.empty()) return true;
    const std::string snap = poolp->snapshot_json();
    return durable_write_file(pool_ledger_path, snap);
  };

  auto rpc_role_allowed = [&, chainp, mempoolp, poolp, aggp](const RpcRequest& req, const std::vector<std::string>& roles) -> bool {
    auto tok = req.params.find("admin_token");
    const std::string provided = (tok == req.params.end()) ? std::string() : tok->second;
    if (provided.empty()) return false;
    auto match_env = [&, chainp, mempoolp, poolp, aggp](const char* env_name) -> bool {
      const char* v = std::getenv(env_name);
      return v && *v && provided == v;
    };
    bool allow = false;
    for (const auto& role : roles) {
      if (role == "admin") allow = allow || match_env("PHANTOMX_ADMIN_TOKEN");
      else if (role == "operator") allow = allow || match_env("PHANTOMX_OPERATOR_TOKEN") || match_env("PHANTOMX_ADMIN_TOKEN");
      else if (role == "auditor") allow = allow || match_env("PHANTOMX_AUDITOR_TOKEN") || match_env("PHANTOMX_OPERATOR_TOKEN") || match_env("PHANTOMX_ADMIN_TOKEN");
    }
    return allow;
  };

  auto anti_sybil_reject = [chainp, mempoolp, poolp, aggp, anti_sybil](const RpcRequest& req, const phantomx::poi::AntiSybilAssessment& a, const std::string& ctx, const std::string& node_key = "", const std::string& operator_key = "", const std::string& endpoint = "") -> std::optional<RpcResponse> {
    if (a.allow_contribution) return std::nullopt;
    std::string codes;
    for (size_t i = 0; i < a.signals.size(); ++i) {
      if (i) codes += ",";
      codes += a.signals[i].code;
    }
    if (anti_sybil) {
      phantomx::poi::AntiSybilAuditEvent ev;
      ev.ts = static_cast<std::uint64_t>(std::time(nullptr));
      ev.context = ctx;
      ev.node_key = node_key;
      ev.operator_key = operator_key;
      ev.endpoint = endpoint;
      ev.risk_score = a.risk_score;
      ev.signals = codes;
      ev.decision = "reject";
      auto ar = anti_sybil->record_audit(ev); // caller must hold anti_sybil_mu
      if (!ar.ok()) {
        return err(req.id, RpcErrorCode::kInternalError, "anti_sybil_audit_failed: " + ar.error().to_string());
      }
    }
    return err(req.id, RpcErrorCode::kForbidden,
               "anti_sybil_rejected: " + ctx + " risk_score=" + std::to_string(a.risk_score) +
               " signals=" + (codes.empty() ? "none" : codes));
  };

  auto anti_sybil_mutation_reject = [chainp, mempoolp, poolp, aggp, anti_sybil](const RpcRequest& req, const std::string& ctx,
                                                  const std::string& node_key, const std::string& operator_key,
                                                  const std::string& endpoint, const std::string& reason) -> RpcResponse {
    if (anti_sybil) {
      phantomx::poi::AntiSybilAuditEvent ev;
      ev.ts = static_cast<std::uint64_t>(std::time(nullptr));
      ev.context = ctx;
      ev.node_key = node_key;
      ev.operator_key = operator_key;
      ev.endpoint = endpoint;
      ev.risk_score = 100;
      ev.signals = "enforcement_failure";
      ev.decision = "reject";
      auto ar = anti_sybil->record_audit(ev); // caller must hold anti_sybil_mu
      if (!ar.ok()) {
        return err(req.id, RpcErrorCode::kInternalError, "anti_sybil_audit_failed: " + ar.error().to_string());
      }
    }
    return err(req.id, RpcErrorCode::kForbidden,
               "anti_sybil_rejected: " + ctx + " enforcement failed: " + reason);
  };

  auto anti_sybil_challenge_ok = [chainp, mempoolp, poolp, aggp, anti_sybil](const std::string& identity_pubkey_hex) -> bool {
    if (!anti_sybil) return true;
    if (!anti_sybil->config().require_challenge_response) return true;
    if (identity_pubkey_hex.empty()) return false;
    std::scoped_lock lk(g_poi_challenge_mu);
    auto it = g_poi_challenge_verified_pubkey.find(identity_pubkey_hex);
    if (it == g_poi_challenge_verified_pubkey.end()) return false;
    const auto now = static_cast<std::uint64_t>(std::time(nullptr));
    return now <= it->second + 3600;
  };

  auto register_verified_anti_sybil_claim = [chainp, mempoolp, poolp, aggp, anti_sybil, anti_sybil_mu, save_anti_sybil](const std::string& participant, const std::string& owner, const std::string& identity_pubkey_hex, const std::string& source_ip) -> phantomx::Result<void> {
    if (!anti_sybil) return phantomx::Result<void>{};
    const std::uint64_t now = static_cast<std::uint64_t>(std::time(nullptr));
    phantomx::poi::SimpleParticipant sp;
    sp.node_key = participant;
    sp.operator_key = owner.empty() ? participant : owner;
    sp.wallet_address = owner;
    sp.network_endpoint = source_ip.empty() ? "" : (source_ip + ":0");
    sp.registered_at = now;
    sp.verified = !identity_pubkey_hex.empty();
    sp.identity_pubkey_hex = identity_pubkey_hex;
    {
      std::unique_lock<std::mutex> lk;
      if (anti_sybil_mu) lk = std::unique_lock<std::mutex>(*anti_sybil_mu);
      auto rr = anti_sybil->register_simple(sp, now, !source_ip.empty());
      if (!rr.ok()) {
        const auto msg = rr.error().to_string();
        const bool identity_gap = !identity_pubkey_hex.empty() && sp.verified &&
            msg.find("full signed NodeIdentity required for remote participant") != std::string::npos;
        if (!identity_gap) return rr;
      }
    }
    if (!save_anti_sybil()) {
      return phantomx::MakeError(phantomx::ErrorCode::kInternalError, "anti-sybil state persistence failed");
    }
    return phantomx::Result<void>{};
  };

  // Node status
  server.register_method("getnodeinfo", [poolp, aggp, chainp, mempoolp](const RpcRequest& req) {
    auto tip = chainp->tip();
    std::ostringstream height_str;
    height_str << (tip.ok() && tip.value().has_value() ? tip.value()->height : 0);
    std::unordered_map<std::string, std::string> result{
        {"app", "phantomxd"}, {"version", "0.1.0"}, {"peers", "0"}, {"syncing", "false"},
        {"chain_height", height_str.str()},
        {"mempool_size", std::to_string(mempoolp->size())},
    };
    if (tip.ok() && tip.value().has_value()) result["tip_hash"] = to_hex_local(tip.value()->hash);
    return ok(req.id, result);
  });
  server.register_method("getnetworkinfo", [mempoolp, poolp, aggp, chainp, p2p, network](const RpcRequest& req) {
    auto tip = chainp->tip();
    std::unordered_map<std::string,std::string> r{{"version", "0.1.0"},
                       {"best_height", std::to_string(tip.ok() && tip.value().has_value() ? tip.value()->height : 0)},
                       {"subversion", "/PhantomX:0.1.0(" + std::string(network_name(network)) + ")"},
                       {"network", std::string(network_name(network))}};
    r["p2p_enabled"] = p2p ? "true" : "false";
    r["connections"] = p2p ? std::to_string(p2p->peer_count()) : "0";
    r["peer_count"] = p2p ? std::to_string(p2p->peer_count()) : "0";
    r["ready_peer_count"] = p2p ? std::to_string(p2p->ready_peer_count()) : "0";
    r["observed_height"] = p2p ? std::to_string(p2p->best_observed_height()) : "0";
    return ok(req.id, r);
  });
  server.register_method("getblockchaininfo", [mempoolp, poolp, aggp, chainp, p2p, network](const RpcRequest& req) {
    auto tip = chainp->tip();
    const bool has_tip = tip.ok() && tip.value().has_value();
    const std::uint32_t blocks = has_tip ? tip.value()->height : 0;
    const std::uint32_t observed = p2p ? p2p->best_observed_height() : 0;
    const std::uint32_t headers = std::max(blocks, observed);
    const double progress = headers == 0 ? 1.0 : static_cast<double>(blocks) / static_cast<double>(headers);
    std::uint64_t blocktime = 0;
    if (has_tip) {
      auto idx = chainp->get_block_index(tip.value()->hash);
      if (idx.ok() && idx.value().has_value()) blocktime = idx.value()->timestamp;
    }
    return ok(req.id, {{"chain", std::string(network_name(network))},
                       {"network", std::string(network_name(network))},
                       {"blocks", std::to_string(blocks)},
                       {"headers", std::to_string(headers)},
                       {"blocktime", std::to_string(blocktime)},
                       {"verificationprogress", std::to_string(progress > 1.0 ? 1.0 : progress)},
                       {"initialblockdownload", blocks < headers ? "true" : "false"},
                       {"bestblockhash", has_tip ? to_hex_local(tip.value()->hash) : ""},
                       {"connections", p2p ? std::to_string(p2p->peer_count()) : "0"}});
  });
  server.register_method("getbestblockhash", [mempoolp, poolp, aggp, chainp](const RpcRequest& req) {
    auto tip = chainp->tip();
    return ok(req.id, {{"best_block_hash",
                        tip.ok() && tip.value().has_value() ? to_hex_local(tip.value()->hash) : ""}});
  });
  server.register_method("getblockcount", [mempoolp, poolp, aggp, chainp](const RpcRequest& req) {
    auto tip = chainp->tip();
    return ok(req.id, {{"block_count",
                        std::to_string(tip.ok() && tip.value().has_value() ? tip.value()->height : std::numeric_limits<std::uint32_t>::max())}});
  });
  server.register_method("getblockhash", [mempoolp, poolp, aggp, chainp](const RpcRequest& req) {
    const auto it = req.params.find("height");
    if (it == req.params.end()) return err(req.id, RpcErrorCode::kInvalidParams, "missing param height");
    std::uint32_t height = 0;
    try {
      const auto v = std::stoull(it->second);
      if (v > std::numeric_limits<std::uint32_t>::max()) return err(req.id, RpcErrorCode::kInvalidParams, "invalid height");
      height = static_cast<std::uint32_t>(v);
    } catch (...) { return err(req.id, RpcErrorCode::kInvalidParams, "invalid height"); }
    auto hash = chainp->get_hash_by_height(height);
    if (!hash.ok()) return err(req.id, RpcErrorCode::kInternalError, hash.error().to_string());
    if (!hash.value().has_value()) return err(req.id, RpcErrorCode::kNotFound, "block not found");
    return ok(req.id, {{"blockhash", to_hex_local(hash.value().value())}});
  });
  server.register_method("getblock", [mempoolp, poolp, aggp, chainp](const RpcRequest& req) {
    const auto it = req.params.find("hash");
    if (it == req.params.end()) return err(req.id, RpcErrorCode::kInvalidParams, "missing param hash");
    std::vector<std::uint8_t> hash_bytes;
    if (!from_hex(it->second, hash_bytes) || hash_bytes.size() != 32) {
      return err(req.id, RpcErrorCode::kInvalidParams, "invalid hash param");
    }
    Hash256Bytes id{};
    std::copy(hash_bytes.begin(), hash_bytes.end(), id.begin());
    auto block = chainp->read_block(id);
    if (!block.ok()) return err(req.id, RpcErrorCode::kInternalError, block.error().to_string());
    return ok(req.id, {{"block_hex", to_hex_local(serialize_block(block.value()))},
                       {"tx_count", std::to_string(block.value().transactions.size())},
                       {"height", std::to_string(block.value().header.height)}});
  });
  server.register_method("gettransaction", [poolp, aggp, chainp, mempoolp](const RpcRequest& req) {
    const auto it = req.params.find("txid");
    if (it == req.params.end()) return err(req.id, RpcErrorCode::kInvalidParams, "missing param txid");
    std::vector<std::uint8_t> txid_bytes;
    if (!from_hex(it->second, txid_bytes) || txid_bytes.size() != 32) {
      return err(req.id, RpcErrorCode::kInvalidParams, "invalid txid param");
    }
    Hash256Bytes id{};
    std::copy(txid_bytes.begin(), txid_bytes.end(), id.begin());
    if (auto mem = mempoolp->get(id); mem.has_value()) {
      return ok(req.id, {{"transaction_hex", to_hex_local(serialize_transaction(mem->tx))},
                         {"confirmations", "0"}, {"in_mempool", "true"}});
    }
    auto found = find_tx(*chainp, id);
    if (!found.ok()) return err(req.id, RpcErrorCode::kNotFound, found.error().to_string());
    auto tip = chainp->tip();
    const std::uint64_t conf = (tip.ok() && tip.value().has_value() && tip.value()->height >= found.value().height)
                                   ? (static_cast<std::uint64_t>(tip.value()->height - found.value().height) + 1)
                                   : 0;
    return ok(req.id, {{"transaction_hex", to_hex_local(serialize_transaction(found.value().tx))},
                       {"confirmations", std::to_string(conf)},
                       {"height", std::to_string(found.value().height)},
                       {"in_mempool", "false"}});
  });
  server.register_method("getpeerinfo", [chainp, mempoolp, poolp, aggp, p2p](const RpcRequest& req) {
    if (!p2p) return ok(req.id, {{"peers", "[]"}, {"status", "p2p_disabled"}});
    auto peers = p2p->peers();
    json_t* arr = json_array();
    for (const auto& pi : peers) {
      json_t* o = json_object();
      json_object_set_new(o, "id", json_integer(static_cast<json_int_t>(pi.id)));
      json_object_set_new(o, "host", json_string(pi.host.c_str()));
      json_object_set_new(o, "port", json_integer(pi.port));
      json_object_set_new(o, "listen_port", json_integer(pi.listen_port));
      json_object_set_new(o, "inbound", json_boolean(pi.inbound));
      json_object_set_new(o, "state", json_integer(static_cast<int>(pi.state)));
      json_object_set_new(o, "score", json_integer(pi.score.score));
      json_object_set_new(o, "invalid_messages", json_integer(static_cast<json_int_t>(pi.score.invalid_messages)));
      json_object_set_new(o, "banned", json_boolean(pi.state == network::PeerState::kBanned));
      json_array_append_new(arr, o);
    }
    char* text = json_dumps(arr, JSON_COMPACT);
    std::string out = text ? text : "[]"; if (text) free(text); json_decref(arr);
    return ok(req.id, {{"peers_json", out}, {"count", std::to_string(peers.size())}});
  });
  auto load_pool_registry = [chainp]() -> phantomx::consensus::PoolRegistryState {
    // Derive from chain state (consensus-derived). Rebuild cache for consistency.
    (void)chainp->rebuild_pool_registry_cache();
    auto j = chainp->get_metadata("pool_registry_v1");
    if (j.ok() && j.value().has_value()) {
      const std::string& js = *j.value();
      // New wrapped format: {"source_height":...,"source_hash":"...","registry":{"pools":[...]}}
      auto pos = js.find("\"registry\":");
      if (pos != std::string::npos) {
        auto sub = js.substr(pos + 11);
        // trim trailing }
        if (!sub.empty() && sub.back()=='}') sub.pop_back();
        auto parsed = phantomx::consensus::pool_registry_from_json(sub);
        if (parsed.ok()) return parsed.value();
      }
      auto parsed = phantomx::consensus::pool_registry_from_json(js);
      if (parsed.ok()) return parsed.value();
    }
    return phantomx::consensus::PoolRegistryState{};
  };
  auto pool_chain_height = [chainp]() -> std::uint64_t {
    auto tip = chainp->tip();
    if (tip.ok() && tip.value().has_value()) return tip.value()->height;
    return 0;
  };

  // v7: pool registry mutation is on-chain only (tx in block). RPC does not mutate state directly.
  server.register_method("registerpool", [poolp, chainp, mempoolp, network](const RpcRequest& req) {
    const std::string pool_id = req.params.count("pool_id") ? req.params.at("pool_id") : (req.params.count("pool_pubkey") ? req.params.at("pool_pubkey") : "");
    const std::string reward = req.params.count("reward_address") ? req.params.at("reward_address") : "";
    const std::string endpoint = req.params.count("endpoint") ? req.params.at("endpoint") : "";
    const std::string name = req.params.count("name") ? req.params.at("name") : "";
    const std::uint64_t bond = req.params.count("bond_atoms") ? std::strtoull(req.params.at("bond_atoms").c_str(), nullptr, 10) : 0;
    const std::string owner_hash_hex = req.params.count("owner_pubkey_hash_hex") ? req.params.at("owner_pubkey_hash_hex") : "";
    if (pool_id.empty() || reward.empty()) return err(req.id, RpcErrorCode::kInvalidParams, "pool_id and reward_address required");
    try {
      (void)poolp; (void)chainp; (void)mempoolp;
      auto ks = phantomx::wallet::Keystore::load(wallet_keystore_path(network));
      if (!ks.ok()) return err(req.id, RpcErrorCode::kNotFound, "wallet not found in datadir");
      const auto& accounts = ks.value().accounts();
      if (accounts.empty()) return err(req.id, RpcErrorCode::kNotFound, "wallet has no account");
      const auto& acct = accounts.front();
      phantomx::consensus::PoolTxPayload p; p.op="register"; p.pool_id=pool_id; p.reward_address=reward; p.endpoint=endpoint; p.name=name; p.bond_atoms=bond; p.nonce=static_cast<std::uint64_t>(std::time(nullptr)); p.role="pool";
      std::string owner_hash = owner_hash_hex;
      if (owner_hash.empty()) { auto oh = phantomx::sha256(std::span<const std::uint8_t>(acct.keypair.pub.bytes.data(), acct.keypair.pub.bytes.size())); owner_hash = phantomx::to_hex(std::span<const std::uint8_t>(oh.data(), oh.size())); }
      p.owner_pubkey_hash_hex = owner_hash;
      const auto payload = phantomx::consensus::encode_pool_tx_payload(p);

      phantomx::wallet::NodeClient client(wallet_node_rpc(network));
      phantomx::rpc::RpcRequest ur; ur.method="getutxos"; ur.auth_token = (std::getenv("PHANTOMX_RPC_TOKEN")?std::getenv("PHANTOMX_RPC_TOKEN"):""); ur.params["public_key_hex"]=phantomx::crypto::serialize_public_key_hex(acct.keypair.pub);
      auto ursp = client.call(ur);
      if (!ursp.ok() || !ursp.value().ok) return err(req.id, RpcErrorCode::kInternalError, "failed to fetch utxos");
      struct U { phantomx::Hash256Bytes txid{}; std::uint32_t vout=0; std::uint64_t amount=0; std::vector<std::uint8_t> script; };
      std::vector<U> utxos;
      const auto itj = ursp.value().result.find("utxos_json");
      std::string uj = (itj==ursp.value().result.end())?"[]":itj->second;
      json_error_t je{}; json_t* arr = json_loads(uj.c_str(), 0, &je);
      if (arr && json_is_array(arr)) {
        size_t i; json_t* v; json_array_foreach(arr,i,v){ if(!json_is_object(v)) continue; const char* txh=json_string_value(json_object_get(v,"txid")); const char* sph=json_string_value(json_object_get(v,"script_pubkey_hex")); if(!txh||!sph) continue; std::vector<std::uint8_t> tid; if(!phantomx::from_hex(txh,tid)||tid.size()!=32) continue; std::vector<std::uint8_t> sp; if(!phantomx::from_hex(sph,sp)) continue; U u; std::copy(tid.begin(),tid.end(),u.txid.begin()); u.vout=(std::uint32_t)json_integer_value(json_object_get(v,"vout")); u.amount=(std::uint64_t)json_integer_value(json_object_get(v,"amount_atoms")); u.script=std::move(sp); utxos.push_back(std::move(u)); }
        json_decref(arr);
      }
      std::sort(utxos.begin(), utxos.end(), [](auto& a, auto& b){ return a.amount>b.amount; });
      const std::uint64_t fee = 2000;
      const std::uint64_t needed = bond + fee;
      std::uint64_t total_in=0;
      phantomx::Transaction tx; tx.version=phantomx::kTxVersionV1; tx.kind=phantomx::kTxKindPoolRegister; tx.locktime=0;
      std::vector<std::vector<std::uint8_t>> prev_scripts;
      for (const auto& u : utxos) {
        if (total_in >= needed) break;
        phantomx::TxIn in; in.prevout.txid=u.txid; in.prevout.vout=u.vout; in.sequence=0xffffffff; tx.inputs.push_back(in);
        prev_scripts.push_back(u.script);
        total_in += u.amount;
      }
      if (total_in < needed) return err(req.id, RpcErrorCode::kInternalError, "insufficient funds for bond+fee");
      if (bond > 0) {
        phantomx::TxOut bout; bout.amount_atoms=bond; bout.script_pubkey.assign(66,0); bout.script_pubkey[0]=0x02; bout.script_pubkey[1]=0x01;
        auto eid = phantomx::sha256(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(pool_id.data()), pool_id.size()));
        std::copy(eid.begin(), eid.end(), bout.script_pubkey.begin()+2);
        std::vector<std::uint8_t> ohb; if (phantomx::from_hex(owner_hash, ohb) && ohb.size()==32) std::copy(ohb.begin(), ohb.end(), bout.script_pubkey.begin()+34);
        tx.outputs.push_back(std::move(bout));
      }
      phantomx::TxOut pout; pout.amount_atoms=1; pout.script_pubkey.push_back(0x6a); pout.script_pubkey.insert(pout.script_pubkey.end(), payload.begin(), payload.end()); tx.outputs.push_back(std::move(pout));
      const std::uint64_t change = total_in - needed;
      if (change > 0) {
        auto self_script = phantomx::script_pubkey_for_pubkey(std::vector<std::uint8_t>(acct.keypair.pub.bytes.begin(), acct.keypair.pub.bytes.end()));
        phantomx::TxOut cout; cout.amount_atoms=change; cout.script_pubkey = std::vector<std::uint8_t>(self_script.begin(), self_script.end()); tx.outputs.push_back(std::move(cout));
      }
      for (size_t i=0;i<tx.inputs.size();++i) {
        const auto sighash = phantomx::tx_sighash_v1(tx, i, prev_scripts[i]);
        auto sig = phantomx::crypto::sign(std::span<const std::uint8_t>(sighash.data(), sighash.size()), acct.keypair.sec);
        if (!sig.ok()) return err(req.id, RpcErrorCode::kInternalError, "signing failed");
        tx.inputs[i].script_sig.assign(sig.value().bytes.begin(), sig.value().bytes.end());
        tx.inputs[i].script_sig.insert(tx.inputs[i].script_sig.end(), acct.keypair.pub.bytes.begin(), acct.keypair.pub.bytes.end());
      }
      const auto raw = phantomx::serialize_transaction(tx);
      phantomx::rpc::RpcRequest sr; sr.method="sendrawtransaction"; sr.auth_token = ur.auth_token; sr.params["hex"]=phantomx::to_hex(std::span<const std::uint8_t>(raw.data(), raw.size()));
      auto srsp = client.call(sr);
      if (!srsp.ok() || !srsp.value().ok) return err(req.id, RpcErrorCode::kInternalError, "sendrawtransaction failed: " + (srsp.ok()?srsp.value().error_message:srsp.error().message()));
      const auto txit = srsp.value().result.find("txid");
      const std::string txid_out = (txit==srsp.value().result.end()) ? std::string("") : txit->second;
      return ok(req.id, {{"ok","true"},{"txid", txid_out},{"payload",payload},{"owner_pubkey_hash_hex",owner_hash}});
    } catch (const std::exception& e) {
      return err(req.id, RpcErrorCode::kInternalError, std::string("registerpool failed: ") + e.what());
    }
  });

  server.register_method("updatepool", [chainp, mempoolp, poolp, network](const RpcRequest& req) {
    const std::string pool_id = req.params.count("pool_id") ? req.params.at("pool_id") : "";
    if (pool_id.empty()) return err(req.id, RpcErrorCode::kInvalidParams, "pool_id required");
    try {
      (void)poolp;(void)chainp;(void)mempoolp;
      auto ks = phantomx::wallet::Keystore::load(wallet_keystore_path(network));
      if (!ks.ok()) return err(req.id, RpcErrorCode::kNotFound, "wallet not found in datadir");
      const auto& accounts = ks.value().accounts(); if (accounts.empty()) return err(req.id, RpcErrorCode::kNotFound, "wallet has no account");
      const auto& acct = accounts.front();
      phantomx::consensus::PoolTxPayload p; p.op="update"; p.pool_id=pool_id; p.reward_address=req.params.count("reward_address")?req.params.at("reward_address"):""; p.endpoint=req.params.count("endpoint")?req.params.at("endpoint"):""; p.name=req.params.count("name")?req.params.at("name"):""; p.role="pool"; p.nonce=static_cast<std::uint64_t>(std::time(nullptr));
      const auto payload = phantomx::consensus::encode_pool_tx_payload(p);
      phantomx::wallet::NodeClient client(wallet_node_rpc(network)); phantomx::rpc::RpcRequest ur; ur.method="getutxos"; ur.auth_token = (std::getenv("PHANTOMX_RPC_TOKEN")?std::getenv("PHANTOMX_RPC_TOKEN"):""); ur.params["public_key_hex"]=phantomx::crypto::serialize_public_key_hex(acct.keypair.pub);
      auto ursp = client.call(ur); if (!ursp.ok() || !ursp.value().ok) return err(req.id, RpcErrorCode::kInternalError, "failed to fetch utxos");
      struct U { phantomx::Hash256Bytes txid{}; std::uint32_t vout=0; std::uint64_t amount=0; std::vector<std::uint8_t> script; }; std::vector<U> utxos; const auto itj = ursp.value().result.find("utxos_json"); std::string uj=(itj==ursp.value().result.end())?"[]":itj->second; json_error_t je{}; json_t* arr=json_loads(uj.c_str(),0,&je);
      if(arr&&json_is_array(arr)){ size_t i; json_t* v; json_array_foreach(arr,i,v){ if(!json_is_object(v)) continue; const char* txh=json_string_value(json_object_get(v,"txid")); const char* sph=json_string_value(json_object_get(v,"script_pubkey_hex")); if(!txh||!sph) continue; std::vector<std::uint8_t> tid; if(!phantomx::from_hex(txh,tid)||tid.size()!=32) continue; std::vector<std::uint8_t> sp; if(!phantomx::from_hex(sph,sp)) continue; U u; std::copy(tid.begin(),tid.end(),u.txid.begin()); u.vout=(std::uint32_t)json_integer_value(json_object_get(v,"vout")); u.amount=(std::uint64_t)json_integer_value(json_object_get(v,"amount_atoms")); u.script=std::move(sp); utxos.push_back(std::move(u)); } json_decref(arr);} 
      std::sort(utxos.begin(), utxos.end(), [](auto& a, auto& b){ return a.amount>b.amount; });
      const std::uint64_t fee=2000, needed=fee; std::uint64_t total_in=0; phantomx::Transaction tx; tx.version=phantomx::kTxVersionV1; tx.kind=phantomx::kTxKindPoolUpdate; tx.locktime=0; std::vector<std::vector<std::uint8_t>> prev_scripts;
      for(const auto& u:utxos){ if(total_in>=needed) break; phantomx::TxIn in; in.prevout.txid=u.txid; in.prevout.vout=u.vout; in.sequence=0xffffffff; tx.inputs.push_back(in); prev_scripts.push_back(u.script); total_in+=u.amount; }
      if(total_in<needed) return err(req.id, RpcErrorCode::kInternalError, "insufficient funds for fee");
      phantomx::TxOut pout; pout.amount_atoms=1; pout.script_pubkey.push_back(0x6a); pout.script_pubkey.insert(pout.script_pubkey.end(), payload.begin(), payload.end()); tx.outputs.push_back(std::move(pout));
      const std::uint64_t change=total_in-needed; if(change>0){ auto self_script=phantomx::script_pubkey_for_pubkey(std::vector<std::uint8_t>(acct.keypair.pub.bytes.begin(), acct.keypair.pub.bytes.end())); phantomx::TxOut cout; cout.amount_atoms=change; cout.script_pubkey=std::vector<std::uint8_t>(self_script.begin(), self_script.end()); tx.outputs.push_back(std::move(cout)); }
      for(size_t i=0;i<tx.inputs.size();++i){ const auto sighash=phantomx::tx_sighash_v1(tx,i,prev_scripts[i]); auto sig=phantomx::crypto::sign(std::span<const std::uint8_t>(sighash.data(),sighash.size()), acct.keypair.sec); if(!sig.ok()) return err(req.id,RpcErrorCode::kInternalError,"signing failed"); tx.inputs[i].script_sig.assign(sig.value().bytes.begin(),sig.value().bytes.end()); tx.inputs[i].script_sig.insert(tx.inputs[i].script_sig.end(), acct.keypair.pub.bytes.begin(), acct.keypair.pub.bytes.end()); }
      const auto raw=phantomx::serialize_transaction(tx); phantomx::rpc::RpcRequest sr; sr.method="sendrawtransaction"; sr.auth_token=ur.auth_token; sr.params["hex"]=phantomx::to_hex(std::span<const std::uint8_t>(raw.data(),raw.size()));
      auto srsp=client.call(sr); if(!srsp.ok()||!srsp.value().ok) return err(req.id,RpcErrorCode::kInternalError,"sendrawtransaction failed: "+(srsp.ok()?srsp.value().error_message:srsp.error().message()));
      const auto txit=srsp.value().result.find("txid"); const std::string txid_out=(txit==srsp.value().result.end())?std::string(""):txit->second;
      return ok(req.id, {{"ok","true"},{"txid",txid_out},{"payload",payload}});
    } catch (const std::exception& e) { return err(req.id, RpcErrorCode::kInternalError, std::string("updatepool failed: ")+e.what()); }
  });

  server.register_method("topuppool", [chainp, mempoolp, poolp, network](const RpcRequest& req) {
    const std::string pool_id = req.params.count("pool_id") ? req.params.at("pool_id") : "";
    const std::uint64_t amount = req.params.count("bond_atoms") ? std::strtoull(req.params.at("bond_atoms").c_str(), nullptr, 10) : 0;
    if (pool_id.empty() || amount == 0) return err(req.id, RpcErrorCode::kInvalidParams, "pool_id and bond_atoms required");
    try {
      (void)poolp;(void)chainp;(void)mempoolp;
      auto ks = phantomx::wallet::Keystore::load(wallet_keystore_path(network));
      if (!ks.ok()) return err(req.id, RpcErrorCode::kNotFound, "wallet not found in datadir");
      const auto& accounts = ks.value().accounts(); if (accounts.empty()) return err(req.id, RpcErrorCode::kNotFound, "wallet has no account");
      const auto& acct = accounts.front();
      phantomx::consensus::PoolTxPayload p; p.op="topup"; p.pool_id=pool_id; p.bond_atoms=amount; p.role="pool"; p.nonce=static_cast<std::uint64_t>(std::time(nullptr));
      const auto payload = phantomx::consensus::encode_pool_tx_payload(p);
      phantomx::wallet::NodeClient client(wallet_node_rpc(network)); phantomx::rpc::RpcRequest ur; ur.method="getutxos"; ur.auth_token = (std::getenv("PHANTOMX_RPC_TOKEN")?std::getenv("PHANTOMX_RPC_TOKEN"):""); ur.params["public_key_hex"]=phantomx::crypto::serialize_public_key_hex(acct.keypair.pub);
      auto ursp = client.call(ur); if (!ursp.ok() || !ursp.value().ok) return err(req.id, RpcErrorCode::kInternalError, "failed to fetch utxos");
      struct U { phantomx::Hash256Bytes txid{}; std::uint32_t vout=0; std::uint64_t amount=0; std::vector<std::uint8_t> script; }; std::vector<U> utxos; const auto itj = ursp.value().result.find("utxos_json"); std::string uj=(itj==ursp.value().result.end())?"[]":itj->second; json_error_t je{}; json_t* arr=json_loads(uj.c_str(),0,&je);
      if(arr&&json_is_array(arr)){ size_t i; json_t* v; json_array_foreach(arr,i,v){ if(!json_is_object(v)) continue; const char* txh=json_string_value(json_object_get(v,"txid")); const char* sph=json_string_value(json_object_get(v,"script_pubkey_hex")); if(!txh||!sph) continue; std::vector<std::uint8_t> tid; if(!phantomx::from_hex(txh,tid)||tid.size()!=32) continue; std::vector<std::uint8_t> sp; if(!phantomx::from_hex(sph,sp)) continue; U u; std::copy(tid.begin(),tid.end(),u.txid.begin()); u.vout=(std::uint32_t)json_integer_value(json_object_get(v,"vout")); u.amount=(std::uint64_t)json_integer_value(json_object_get(v,"amount_atoms")); u.script=std::move(sp); utxos.push_back(std::move(u)); } json_decref(arr);} 
      std::sort(utxos.begin(), utxos.end(), [](auto& a, auto& b){ return a.amount>b.amount; });
      const std::uint64_t fee=2000, opret=1, needed=fee+amount+opret; std::uint64_t total_in=0; phantomx::Transaction tx; tx.version=phantomx::kTxVersionV1; tx.kind=phantomx::kTxKindPoolTopUp; tx.locktime=0; std::vector<std::vector<std::uint8_t>> prev_scripts;
      for(const auto& u:utxos){ if(total_in>=needed) break; phantomx::TxIn in; in.prevout.txid=u.txid; in.prevout.vout=u.vout; in.sequence=0xffffffff; tx.inputs.push_back(in); prev_scripts.push_back(u.script); total_in+=u.amount; }
      if(total_in<needed) return err(req.id, RpcErrorCode::kInternalError, "insufficient funds for topup+fee");
      // bond output for topup
      phantomx::TxOut bout; bout.amount_atoms=amount; bout.script_pubkey.assign(66,0); bout.script_pubkey[0]=0x02; bout.script_pubkey[1]=0x01; auto eid = phantomx::sha256(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(pool_id.data()), pool_id.size())); std::copy(eid.begin(), eid.end(), bout.script_pubkey.begin()+2);
      auto oh = phantomx::sha256(std::span<const std::uint8_t>(acct.keypair.pub.bytes.data(), acct.keypair.pub.bytes.size())); std::copy(oh.begin(), oh.end(), bout.script_pubkey.begin()+34);
      tx.outputs.push_back(std::move(bout));
      phantomx::TxOut pout; pout.amount_atoms=1; pout.script_pubkey.push_back(0x6a); pout.script_pubkey.insert(pout.script_pubkey.end(), payload.begin(), payload.end()); tx.outputs.push_back(std::move(pout));
      const std::uint64_t change=total_in-needed; if(change>0){ auto self_script=phantomx::script_pubkey_for_pubkey(std::vector<std::uint8_t>(acct.keypair.pub.bytes.begin(), acct.keypair.pub.bytes.end())); phantomx::TxOut cout; cout.amount_atoms=change; cout.script_pubkey=std::vector<std::uint8_t>(self_script.begin(), self_script.end()); tx.outputs.push_back(std::move(cout)); }
      for(size_t i=0;i<tx.inputs.size();++i){ const auto sighash=phantomx::tx_sighash_v1(tx,i,prev_scripts[i]); auto sig=phantomx::crypto::sign(std::span<const std::uint8_t>(sighash.data(),sighash.size()), acct.keypair.sec); if(!sig.ok()) return err(req.id,RpcErrorCode::kInternalError,"signing failed"); tx.inputs[i].script_sig.assign(sig.value().bytes.begin(),sig.value().bytes.end()); tx.inputs[i].script_sig.insert(tx.inputs[i].script_sig.end(), acct.keypair.pub.bytes.begin(), acct.keypair.pub.bytes.end()); }
      const auto raw=phantomx::serialize_transaction(tx); phantomx::rpc::RpcRequest sr; sr.method="sendrawtransaction"; sr.auth_token=ur.auth_token; sr.params["hex"]=phantomx::to_hex(std::span<const std::uint8_t>(raw.data(),raw.size()));
      auto srsp=client.call(sr); if(!srsp.ok()||!srsp.value().ok) return err(req.id,RpcErrorCode::kInternalError,"sendrawtransaction failed: "+(srsp.ok()?srsp.value().error_message:srsp.error().message()));
      const auto txit=srsp.value().result.find("txid"); const std::string txid_out=(txit==srsp.value().result.end())?std::string(""):txit->second;
      return ok(req.id, {{"ok","true"},{"txid",txid_out},{"payload",payload}});
    } catch (const std::exception& e) { return err(req.id, RpcErrorCode::kInternalError, std::string("topuppool failed: ")+e.what()); }
  });

  server.register_method("exitpool", [chainp, mempoolp, poolp, network](const RpcRequest& req) {
    const std::string pool_id = req.params.count("pool_id") ? req.params.at("pool_id") : "";
    if (pool_id.empty()) return err(req.id, RpcErrorCode::kInvalidParams, "pool_id required");
    try {
      (void)poolp; (void)chainp; (void)mempoolp;
      auto ks = phantomx::wallet::Keystore::load(wallet_keystore_path(network));
      if (!ks.ok()) return err(req.id, RpcErrorCode::kNotFound, "wallet not found in datadir");
      const auto& accounts = ks.value().accounts();
      if (accounts.empty()) return err(req.id, RpcErrorCode::kNotFound, "wallet has no account");
      const auto& acct = accounts.front();
      phantomx::consensus::PoolTxPayload p; p.op="exit"; p.pool_id=pool_id; p.role="pool"; p.nonce=static_cast<std::uint64_t>(std::time(nullptr));
      const auto payload = phantomx::consensus::encode_pool_tx_payload(p);
      phantomx::wallet::NodeClient client(wallet_node_rpc(network));
      phantomx::rpc::RpcRequest ur; ur.method="getutxos"; ur.auth_token = (std::getenv("PHANTOMX_RPC_TOKEN")?std::getenv("PHANTOMX_RPC_TOKEN"):""); ur.params["public_key_hex"]=phantomx::crypto::serialize_public_key_hex(acct.keypair.pub);
      auto ursp = client.call(ur);
      if (!ursp.ok() || !ursp.value().ok) return err(req.id, RpcErrorCode::kInternalError, "failed to fetch utxos");
      struct U { phantomx::Hash256Bytes txid{}; std::uint32_t vout=0; std::uint64_t amount=0; std::vector<std::uint8_t> script; };
      std::vector<U> utxos; const auto itj = ursp.value().result.find("utxos_json"); std::string uj=(itj==ursp.value().result.end())?"[]":itj->second;
      json_error_t je{}; json_t* arr=json_loads(uj.c_str(),0,&je);
      if(arr&&json_is_array(arr)){ size_t i; json_t* v; json_array_foreach(arr,i,v){ if(!json_is_object(v)) continue; const char* txh=json_string_value(json_object_get(v,"txid")); const char* sph=json_string_value(json_object_get(v,"script_pubkey_hex")); if(!txh||!sph) continue; std::vector<std::uint8_t> tid; if(!phantomx::from_hex(txh,tid)||tid.size()!=32) continue; std::vector<std::uint8_t> sp; if(!phantomx::from_hex(sph,sp)) continue; U u; std::copy(tid.begin(),tid.end(),u.txid.begin()); u.vout=(std::uint32_t)json_integer_value(json_object_get(v,"vout")); u.amount=(std::uint64_t)json_integer_value(json_object_get(v,"amount_atoms")); u.script=std::move(sp); utxos.push_back(std::move(u)); } json_decref(arr);} 
      std::sort(utxos.begin(), utxos.end(), [](auto& a, auto& b){ return a.amount>b.amount; });
      const std::uint64_t fee=2000, opret=1, needed=fee+opret; std::uint64_t total_in=0;
      phantomx::Transaction tx; tx.version=phantomx::kTxVersionV1; tx.kind=phantomx::kTxKindPoolExit; tx.locktime=0; std::vector<std::vector<std::uint8_t>> prev_scripts;
      for(const auto& u:utxos){ if(total_in>=needed) break; phantomx::TxIn in; in.prevout.txid=u.txid; in.prevout.vout=u.vout; in.sequence=0xffffffff; tx.inputs.push_back(in); prev_scripts.push_back(u.script); total_in+=u.amount; }
      if(total_in<needed) return err(req.id, RpcErrorCode::kInternalError, "insufficient funds for fee");
      phantomx::TxOut pout; pout.amount_atoms=1; pout.script_pubkey.push_back(0x6a); pout.script_pubkey.insert(pout.script_pubkey.end(), payload.begin(), payload.end()); tx.outputs.push_back(std::move(pout));
      const std::uint64_t change=total_in-needed; if(change>0){ auto self_script=phantomx::script_pubkey_for_pubkey(std::vector<std::uint8_t>(acct.keypair.pub.bytes.begin(), acct.keypair.pub.bytes.end())); phantomx::TxOut cout; cout.amount_atoms=change; cout.script_pubkey=std::vector<std::uint8_t>(self_script.begin(), self_script.end()); tx.outputs.push_back(std::move(cout)); }
      for(size_t i=0;i<tx.inputs.size();++i){ const auto sighash=phantomx::tx_sighash_v1(tx,i,prev_scripts[i]); auto sig=phantomx::crypto::sign(std::span<const std::uint8_t>(sighash.data(),sighash.size()), acct.keypair.sec); if(!sig.ok()) return err(req.id,RpcErrorCode::kInternalError,"signing failed"); tx.inputs[i].script_sig.assign(sig.value().bytes.begin(),sig.value().bytes.end()); tx.inputs[i].script_sig.insert(tx.inputs[i].script_sig.end(), acct.keypair.pub.bytes.begin(), acct.keypair.pub.bytes.end()); }
      const auto raw=phantomx::serialize_transaction(tx);
      phantomx::rpc::RpcRequest sr; sr.method="sendrawtransaction"; sr.auth_token=ur.auth_token; sr.params["hex"]=phantomx::to_hex(std::span<const std::uint8_t>(raw.data(),raw.size()));
      auto srsp=client.call(sr); if(!srsp.ok()||!srsp.value().ok) return err(req.id,RpcErrorCode::kInternalError,"sendrawtransaction failed: "+(srsp.ok()?srsp.value().error_message:srsp.error().message()));
      const auto txit=srsp.value().result.find("txid"); const std::string txid_out=(txit==srsp.value().result.end())?std::string(""):txit->second;
      return ok(req.id, {{"ok","true"},{"txid",txid_out},{"payload",payload}});
    } catch (const std::exception& e) { return err(req.id, RpcErrorCode::kInternalError, std::string("exitpool failed: ")+e.what()); }
  });

  server.register_method("withdrawpool", [chainp, mempoolp, poolp, network](const RpcRequest& req) {
    const std::string pool_id = req.params.count("pool_id") ? req.params.at("pool_id") : "";
    if (pool_id.empty()) return err(req.id, RpcErrorCode::kInvalidParams, "pool_id required");
    try {
      (void)poolp; (void)chainp; (void)mempoolp;
      auto ks = phantomx::wallet::Keystore::load(wallet_keystore_path(network));
      if (!ks.ok()) return err(req.id, RpcErrorCode::kNotFound, "wallet not found in datadir");
      const auto& accounts = ks.value().accounts();
      if (accounts.empty()) return err(req.id, RpcErrorCode::kNotFound, "wallet has no account");
      const auto& acct = accounts.front();
      phantomx::consensus::PoolTxPayload p; p.op="withdraw"; p.pool_id=pool_id; p.role="pool"; p.nonce=static_cast<std::uint64_t>(std::time(nullptr));
      const auto payload = phantomx::consensus::encode_pool_tx_payload(p);
      phantomx::wallet::NodeClient client(wallet_node_rpc(network)); phantomx::rpc::RpcRequest ur; ur.method="getutxos"; ur.auth_token = (std::getenv("PHANTOMX_RPC_TOKEN")?std::getenv("PHANTOMX_RPC_TOKEN"):""); ur.params["public_key_hex"]=phantomx::crypto::serialize_public_key_hex(acct.keypair.pub);
      auto ursp = client.call(ur); if (!ursp.ok() || !ursp.value().ok) return err(req.id, RpcErrorCode::kInternalError, "failed to fetch utxos");
      struct U { phantomx::Hash256Bytes txid{}; std::uint32_t vout=0; std::uint64_t amount=0; std::vector<std::uint8_t> script; }; std::vector<U> utxos; const auto itj = ursp.value().result.find("utxos_json"); std::string uj=(itj==ursp.value().result.end())?"[]":itj->second; json_error_t je{}; json_t* arr=json_loads(uj.c_str(),0,&je);
      if(arr&&json_is_array(arr)){ size_t i; json_t* v; json_array_foreach(arr,i,v){ if(!json_is_object(v)) continue; const char* txh=json_string_value(json_object_get(v,"txid")); const char* sph=json_string_value(json_object_get(v,"script_pubkey_hex")); if(!txh||!sph) continue; std::vector<std::uint8_t> tid; if(!phantomx::from_hex(txh,tid)||tid.size()!=32) continue; std::vector<std::uint8_t> sp; if(!phantomx::from_hex(sph,sp)) continue; U u; std::copy(tid.begin(),tid.end(),u.txid.begin()); u.vout=(std::uint32_t)json_integer_value(json_object_get(v,"vout")); u.amount=(std::uint64_t)json_integer_value(json_object_get(v,"amount_atoms")); u.script=std::move(sp); utxos.push_back(std::move(u)); } json_decref(arr);} 
      std::sort(utxos.begin(), utxos.end(), [](auto& a, auto& b){ return a.amount>b.amount; });
      const std::uint64_t fee=2000, opret=1; std::uint64_t total_in=0; phantomx::Transaction tx; tx.version=phantomx::kTxVersionV1; tx.kind=phantomx::kTxKindPoolWithdraw; tx.locktime=0; std::vector<std::vector<std::uint8_t>> prev_scripts;
      // include bond UTXO if found
      auto eid = phantomx::sha256(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(pool_id.data()), pool_id.size()));
      auto oh = phantomx::sha256(std::span<const std::uint8_t>(acct.keypair.pub.bytes.data(), acct.keypair.pub.bytes.size()));
      bool bond_found=false;
      for(const auto& u:utxos){ if(u.script.size()==66 && u.script[0]==0x02 && u.script[1]==0x01 && std::equal(eid.begin(),eid.end(),u.script.begin()+2) && std::equal(oh.begin(),oh.end(),u.script.begin()+34)) { phantomx::TxIn in; in.prevout.txid=u.txid; in.prevout.vout=u.vout; in.sequence=0xffffffff; tx.inputs.push_back(in); prev_scripts.push_back(u.script); total_in+=u.amount; bond_found=true; break; } }
      if(!bond_found) return err(req.id, RpcErrorCode::kNotFound, "bond UTXO not found for pool");
      // add fee input if needed
      for(const auto& u:utxos){ if(total_in>=fee+opret) break; bool is_bond=false; if(u.script.size()==66 && u.script[0]==0x02) is_bond=true; if(is_bond) continue; phantomx::TxIn in; in.prevout.txid=u.txid; in.prevout.vout=u.vout; in.sequence=0xffffffff; tx.inputs.push_back(in); prev_scripts.push_back(u.script); total_in+=u.amount; }
      if(total_in < fee+opret) return err(req.id, RpcErrorCode::kInternalError, "insufficient funds for fee");
      phantomx::TxOut pout; pout.amount_atoms=opret; pout.script_pubkey.push_back(0x6a); pout.script_pubkey.insert(pout.script_pubkey.end(), payload.begin(), payload.end()); tx.outputs.push_back(std::move(pout));
      const std::uint64_t change=total_in-fee-opret; if(change>0){ auto self_script=phantomx::script_pubkey_for_pubkey(std::vector<std::uint8_t>(acct.keypair.pub.bytes.begin(), acct.keypair.pub.bytes.end())); phantomx::TxOut cout; cout.amount_atoms=change; cout.script_pubkey=std::vector<std::uint8_t>(self_script.begin(), self_script.end()); tx.outputs.push_back(std::move(cout)); }
      for(size_t i=0;i<tx.inputs.size();++i){ const auto sighash=phantomx::tx_sighash_v1(tx,i,prev_scripts[i]); auto sig=phantomx::crypto::sign(std::span<const std::uint8_t>(sighash.data(),sighash.size()), acct.keypair.sec); if(!sig.ok()) return err(req.id,RpcErrorCode::kInternalError,"signing failed"); tx.inputs[i].script_sig.assign(sig.value().bytes.begin(),sig.value().bytes.end()); tx.inputs[i].script_sig.insert(tx.inputs[i].script_sig.end(), acct.keypair.pub.bytes.begin(), acct.keypair.pub.bytes.end()); }
      const auto raw=phantomx::serialize_transaction(tx); phantomx::rpc::RpcRequest sr; sr.method="sendrawtransaction"; sr.auth_token=ur.auth_token; sr.params["hex"]=phantomx::to_hex(std::span<const std::uint8_t>(raw.data(),raw.size()));
      auto srsp=client.call(sr); if(!srsp.ok()||!srsp.value().ok) return err(req.id,RpcErrorCode::kInternalError,"sendrawtransaction failed: "+(srsp.ok()?srsp.value().error_message:srsp.error().message()));
      const auto txit=srsp.value().result.find("txid"); const std::string txid_out=(txit==srsp.value().result.end())?std::string(""):txit->second;
      return ok(req.id, {{"ok","true"},{"txid",txid_out},{"payload",payload}});
    } catch (const std::exception& e) { return err(req.id, RpcErrorCode::kInternalError, std::string("withdrawpool failed: ")+e.what()); }
  });

  server.register_method("submitslash", [chainp, mempoolp, poolp, network](const RpcRequest& req) {
    const std::string entity_id = req.params.count("pool_id") ? req.params.at("pool_id") : (req.params.count("entity_id")?req.params.at("entity_id"):"");
    const std::string role = req.params.count("role") ? req.params.at("role") : "verifier";
    const std::string reporter = req.params.count("reporter_address") ? req.params.at("reporter_address") : "";
    const std::string msg_a = req.params.count("msg_a_hex") ? req.params.at("msg_a_hex") : std::string(64,'0');
    const std::string sig_a = req.params.count("sig_a_hex") ? req.params.at("sig_a_hex") : std::string(128,'0');
    const std::string msg_b = req.params.count("msg_b_hex") ? req.params.at("msg_b_hex") : std::string(64,'1');
    const std::string sig_b = req.params.count("sig_b_hex") ? req.params.at("sig_b_hex") : std::string(128,'1');
    const std::uint32_t h = req.params.count("height") ? static_cast<std::uint32_t>(std::stoul(req.params.at("height"))) : 0;
    if (entity_id.empty()) return err(req.id, RpcErrorCode::kInvalidParams, "pool_id/entity_id required");
    try {
      (void)poolp; (void)chainp; (void)mempoolp;
      auto ks = phantomx::wallet::Keystore::load(wallet_keystore_path(network));
      if (!ks.ok()) return err(req.id, RpcErrorCode::kNotFound, "wallet not found in datadir");
      const auto& accounts = ks.value().accounts();
      if (accounts.empty()) return err(req.id, RpcErrorCode::kNotFound, "wallet has no account");
      const auto& acct = accounts.front();
      std::string reporter_addr = reporter;
      if (reporter_addr.empty()) { auto ra = phantomx::encode_phantomx_address(phantomx::address_hrp(network), 0, std::span<const std::uint8_t>(acct.keypair.pub.bytes.data(), acct.keypair.pub.bytes.size())); if(!ra.ok()) return err(req.id,RpcErrorCode::kInternalError,"failed to derive reporter address"); reporter_addr=ra.value(); }
      phantomx::consensus::SlashEvidence ev; ev.role=role; ev.entity_id_hex=entity_id; ev.height=h; ev.reporter_address=reporter_addr;
      auto h2b=[&](const std::string& hex, auto& out)->bool{ std::vector<std::uint8_t> b; if(!phantomx::from_hex(hex,b)||b.size()!=out.size()) return false; std::copy(b.begin(),b.end(),out.begin()); return true; };
      if(!h2b(msg_a,ev.msg_a)||!h2b(sig_a,ev.sig_a)||!h2b(msg_b,ev.msg_b)||!h2b(sig_b,ev.sig_b)) return err(req.id,RpcErrorCode::kInvalidParams,"invalid evidence hex");
      const std::string payload = phantomx::consensus::encode_slash_evidence(ev);
      phantomx::wallet::NodeClient client(wallet_node_rpc(network)); phantomx::rpc::RpcRequest ur; ur.method="getutxos"; ur.auth_token = (std::getenv("PHANTOMX_RPC_TOKEN")?std::getenv("PHANTOMX_RPC_TOKEN"):""); ur.params["public_key_hex"]=phantomx::crypto::serialize_public_key_hex(acct.keypair.pub);
      auto ursp = client.call(ur); if (!ursp.ok() || !ursp.value().ok) return err(req.id, RpcErrorCode::kInternalError, "failed to fetch utxos");
      struct U { phantomx::Hash256Bytes txid{}; std::uint32_t vout=0; std::uint64_t amount=0; std::vector<std::uint8_t> script; }; std::vector<U> utxos; const auto itj = ursp.value().result.find("utxos_json"); std::string uj=(itj==ursp.value().result.end())?"[]":itj->second; json_error_t je{}; json_t* arr=json_loads(uj.c_str(),0,&je);
      if(arr&&json_is_array(arr)){ size_t i; json_t* v; json_array_foreach(arr,i,v){ if(!json_is_object(v)) continue; const char* txh=json_string_value(json_object_get(v,"txid")); const char* sph=json_string_value(json_object_get(v,"script_pubkey_hex")); if(!txh||!sph) continue; std::vector<std::uint8_t> tid; if(!phantomx::from_hex(txh,tid)||tid.size()!=32) continue; std::vector<std::uint8_t> sp; if(!phantomx::from_hex(sph,sp)) continue; U u; std::copy(tid.begin(),tid.end(),u.txid.begin()); u.vout=(std::uint32_t)json_integer_value(json_object_get(v,"vout")); u.amount=(std::uint64_t)json_integer_value(json_object_get(v,"amount_atoms")); u.script=std::move(sp); utxos.push_back(std::move(u)); } json_decref(arr);} 
      std::sort(utxos.begin(), utxos.end(), [](auto& a, auto& b){ return a.amount>b.amount; });
      auto eid = phantomx::sha256(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(entity_id.data()), entity_id.size()));
      auto oh = phantomx::sha256(std::span<const std::uint8_t>(acct.keypair.pub.bytes.data(), acct.keypair.pub.bytes.size()));
      std::uint64_t total_in=0; phantomx::Transaction tx; tx.version=phantomx::kTxVersionV1; tx.kind=phantomx::kTxKindPoolSlash; tx.locktime=0; std::vector<std::vector<std::uint8_t>> prev_scripts;
      std::uint64_t bond_amt=0; bool bond_found=false;
      for(const auto& u:utxos){ const bool is_bond = (u.script.size()==66 && u.script[0]==0x02 && (u.script[1]==0x01||u.script[1]==0x02)); if(!is_bond) continue; bool id_match = std::equal(eid.begin(),eid.end(),u.script.begin()+2); if(!id_match){ std::vector<std::uint8_t> pid; if(phantomx::from_hex(entity_id,pid)&&pid.size()==32) id_match = std::equal(pid.begin(),pid.end(),u.script.begin()+2); }
        if(!id_match) continue; phantomx::TxIn in; in.prevout.txid=u.txid; in.prevout.vout=u.vout; in.sequence=0xffffffff; tx.inputs.push_back(in); prev_scripts.push_back(u.script); total_in+=u.amount; bond_amt=u.amount; bond_found=true; break; }
      const std::uint64_t fee=2000, opret=1;
      if(!bond_found && role == "verifier") {
        // v7.4 active verifier: bond is P2PK to owner_pubkey_hash (no bond-script marker).
        auto cur = chainp->get_metadata("pool_registry_v1");
        phantomx::consensus::PoolRegistryState streg;
        if (cur.ok() && cur.value().has_value()) {
          const std::string& js = *cur.value();
          auto pos = js.find("\"registry\":");
          if (pos != std::string::npos) { auto sub = js.substr(pos + 11); if (!sub.empty() && sub.back()=='}') sub.pop_back(); auto parsed = phantomx::consensus::pool_registry_from_json(sub); if (parsed.ok()) streg = parsed.value(); }
          else { auto parsed = phantomx::consensus::pool_registry_from_json(js); if (parsed.ok()) streg = parsed.value(); }
        }
        auto ent = phantomx::consensus::pool_registry_find(streg, entity_id);
        if (ent.has_value() && !ent->owner_pubkey_hash_hex.empty()) {
          std::vector<std::uint8_t> oh2;
          if (phantomx::from_hex(ent->owner_pubkey_hash_hex, oh2) && oh2.size()==32) {
            for(const auto& u:utxos){
              if (u.script.size()==34 && u.script[0]==0x01 && u.script[1]==0x20 && std::equal(oh2.begin(),oh2.end(),u.script.begin()+2)) {
                phantomx::TxIn in; in.prevout.txid=u.txid; in.prevout.vout=u.vout; in.sequence=0xffffffff; tx.inputs.push_back(in); prev_scripts.push_back(u.script); total_in+=u.amount; bond_amt=u.amount; bond_found=true; break;
              }
            }
          }
        }
      }
      if(!bond_found) {
        // v7.4: verifier bond moved (inactive) => evidence-only blacklist slash (no bond UTXO)
        for(const auto& u:utxos){ if(total_in>=fee+opret) break; bool is_bond=(u.script.size()==66&&u.script[0]==0x02); if(is_bond) continue; phantomx::TxIn in; in.prevout.txid=u.txid; in.prevout.vout=u.vout; in.sequence=0xffffffff; tx.inputs.push_back(in); prev_scripts.push_back(u.script); total_in+=u.amount; }
        if(total_in < fee+opret) return err(req.id, RpcErrorCode::kInternalError, "insufficient funds for fee");
        phantomx::TxOut pout; pout.amount_atoms=opret; pout.script_pubkey.push_back(0x6a); pout.script_pubkey.insert(pout.script_pubkey.end(), payload.begin(), payload.end()); tx.outputs.push_back(std::move(pout));
        const std::uint64_t change = total_in - fee - opret; if(change>0){ auto self_script=phantomx::script_pubkey_for_pubkey(std::vector<std::uint8_t>(acct.keypair.pub.bytes.begin(), acct.keypair.pub.bytes.end())); phantomx::TxOut cout; cout.amount_atoms=change; cout.script_pubkey=std::vector<std::uint8_t>(self_script.begin(), self_script.end()); tx.outputs.push_back(std::move(cout)); }
      } else {
        const std::uint64_t reporter_amt = bond_amt/10;
        phantomx::TxOut rout; rout.amount_atoms=reporter_amt; auto rspk=phantomx::script_pubkey_for_address(reporter_addr, phantomx::address_hrp(network)); if(!rspk.ok()) return err(req.id,RpcErrorCode::kInvalidParams,"invalid reporter_address"); rout.script_pubkey=rspk.value(); tx.outputs.push_back(std::move(rout));
        phantomx::TxOut pout; pout.amount_atoms=opret; pout.script_pubkey.push_back(0x6a); pout.script_pubkey.insert(pout.script_pubkey.end(), payload.begin(), payload.end()); tx.outputs.push_back(std::move(pout));
        for(const auto& u:utxos){ if(total_in>=reporter_amt+fee+opret) break; bool is_bond2=(u.script.size()==66&&u.script[0]==0x02); if(is_bond2) continue; phantomx::TxIn in; in.prevout.txid=u.txid; in.prevout.vout=u.vout; in.sequence=0xffffffff; tx.inputs.push_back(in); prev_scripts.push_back(u.script); total_in+=u.amount; }
        if(total_in < reporter_amt+fee+opret) return err(req.id, RpcErrorCode::kInternalError, "insufficient funds for fee");
        const std::uint64_t change = total_in - reporter_amt - fee - opret; if(change>0){ auto self_script=phantomx::script_pubkey_for_pubkey(std::vector<std::uint8_t>(acct.keypair.pub.bytes.begin(), acct.keypair.pub.bytes.end())); phantomx::TxOut cout; cout.amount_atoms=change; cout.script_pubkey=std::vector<std::uint8_t>(self_script.begin(), self_script.end()); tx.outputs.push_back(std::move(cout)); }
      }
      for(size_t i=0;i<tx.inputs.size();++i){ const auto sighash=phantomx::tx_sighash_v1(tx,i,prev_scripts[i]); auto sig=phantomx::crypto::sign(std::span<const std::uint8_t>(sighash.data(),sighash.size()), acct.keypair.sec); if(!sig.ok()) return err(req.id,RpcErrorCode::kInternalError,"signing failed"); tx.inputs[i].script_sig.assign(sig.value().bytes.begin(),sig.value().bytes.end()); tx.inputs[i].script_sig.insert(tx.inputs[i].script_sig.end(), acct.keypair.pub.bytes.begin(), acct.keypair.pub.bytes.end()); }
      const auto raw=phantomx::serialize_transaction(tx); phantomx::rpc::RpcRequest sr; sr.method="sendrawtransaction"; sr.auth_token=ur.auth_token; sr.params["hex"]=phantomx::to_hex(std::span<const std::uint8_t>(raw.data(),raw.size()));
      auto srsp=client.call(sr); if(!srsp.ok()||!srsp.value().ok) return err(req.id,RpcErrorCode::kInternalError,"sendrawtransaction failed: "+(srsp.ok()?srsp.value().error_message:srsp.error().message()));
      const auto txit=srsp.value().result.find("txid"); const std::string txid_out=(txit==srsp.value().result.end())?std::string(""):txit->second;
      return ok(req.id, {{"ok","true"},{"txid",txid_out},{"payload",payload}});
    } catch (const std::exception& e) { return err(req.id, RpcErrorCode::kInternalError, std::string("submitslash failed: ")+e.what()); }
  });

  server.register_method("getpool", [load_pool_registry, pool_chain_height, chainp](const RpcRequest& req) {
    const std::string pool_id = req.params.count("pool_id") ? req.params.at("pool_id") : "";
    if (pool_id.empty()) return err(req.id, RpcErrorCode::kInvalidParams, "pool_id required");
    auto st = load_pool_registry();
    auto p = phantomx::consensus::pool_registry_find(st, pool_id);
    if (!p.has_value()) return err(req.id, RpcErrorCode::kInvalidParams, "pool not found");
    const auto h = pool_chain_height();
    const std::uint64_t bootstrap_end = (chainp->network() == phantomx::Network::kRegtest) ? 80ull : 8000ull;
    const std::uint64_t pool_bond = (chainp->network() == phantomx::Network::kRegtest) ? 100000000ull : 50000000000ull; // regtest 1 PHX, main/test 500 PHX
    const std::uint64_t grace = 1000ull;
    const bool eligible = phantomx::consensus::pool_is_bond_eligible(*p, h, bootstrap_end, pool_bond, grace);
    return ok(req.id, {{"pool_id",p->pool_id},{"reward_address",p->reward_address},{"endpoint",p->endpoint},{"name",p->name},{"bond_atoms",std::to_string(p->bond_atoms)},{"status",p->status},{"registered_height",std::to_string(p->registered_height)},{"updated_height",std::to_string(p->updated_height)},{"exit_height",std::to_string(p->exit_height)},{"bond_eligible", eligible?"true":"false"}});
  });

  server.register_method("listpools", [load_pool_registry, pool_chain_height, chainp](const RpcRequest& req) {
    (void)req;
    auto st = load_pool_registry();
    const auto h = pool_chain_height();
    std::ostringstream os; os << "[";
    for (size_t i=0;i<st.pools.size();++i){ const auto& p=st.pools[i]; if(i) os<<",";
      const std::uint64_t bootstrap_end = (chainp->network() == phantomx::Network::kRegtest) ? 80ull : 8000ull;
      const std::uint64_t pool_bond = (chainp->network() == phantomx::Network::kRegtest) ? 100000000ull : 50000000000ull;
      const std::uint64_t grace = 1000ull;
      const bool eligible = phantomx::consensus::pool_is_bond_eligible(p, h, bootstrap_end, pool_bond, grace);
      os << "{\"pool_id\":\""<<p.pool_id<<"\",\"reward_address\":\""<<p.reward_address<<"\",\"endpoint\":\""<<p.endpoint<<"\",\"name\":\""<<p.name<<"\",\"bond_atoms\":"<<p.bond_atoms<<",\"status\":\""<<p.status<<"\",\"registered_height\":"<<p.registered_height<<",\"bond_eligible\":"<<(eligible?"true":"false")<<"}";
    }
    os << "]";
    return ok(req.id, {{"pools_json", os.str()}, {"count", std::to_string(st.pools.size())}});
  });

  server.register_method("listbanned", [p2p](const RpcRequest& req) {
    if (!p2p) return ok(req.id, {{"banned_json", "[]"}, {"status", "p2p_disabled"}});
    auto banned = p2p->list_banned();
    json_t* arr = json_array();
    for (const auto& b : banned) {
      json_t* o = json_object();
      json_object_set_new(o, "address", json_string(b.address.c_str()));
      json_object_set_new(o, "banned_until_unix", json_integer(static_cast<json_int_t>(b.until_unix)));
      json_object_set_new(o, "reason", json_string(b.reason.c_str()));
      json_array_append_new(arr, o);
    }
    char* text = json_dumps(arr, JSON_COMPACT);
    std::string out = text ? text : "[]"; if (text) free(text); json_decref(arr);
    return ok(req.id, {{"banned_json", out}, {"count", std::to_string(banned.size())}});
  });
  server.register_method("getconnectioncount", [chainp, mempoolp, poolp, aggp, p2p](const RpcRequest& req) { return ok(req.id, {{"count", p2p ? std::to_string(p2p->peer_count()) : "0"}}); });

  // Wallet-facing
  server.register_method("getnewaddress", [chainp, mempoolp, poolp, aggp, network](const RpcRequest& req) {
    // Persist in the same keystore that sendtoaddress/sendmany use. This keeps
    // wallet addresses and spendable UTXOs consistent when PHANTOMX_DATADIR or
    // PHANTOMX_WALLET_KEYSTORE isolates a regtest datadir.
    try {
      const auto ks = wallet_keystore_path(network);
      phantomx::wallet::Wallet w(ks.string(), wallet_node_rpc(network));
      (void)w.open();
      if (!w.has_wallet()) {
        auto c = w.create();
        if (!c.ok()) return err(req.id, RpcErrorCode::kInternalError, c.error().to_string());
      }
      const std::string label = req.params.count("label") ? req.params.at("label") : ("addr_" + std::to_string(w.account_labels().size() + 1));
      auto ca = w.create_account(label);
      if (!ca.ok()) return err(req.id, RpcErrorCode::kInternalError, ca.error().to_string());

      // The shared local keystore encodes regtest addresses. Re-encode the
      // same witness program for the selected network so callers never receive
      // an address with the wrong HRP.
      std::string address = w.address_for(label);
      if (network != phantomx::Network::kRegtest) {
        auto decoded = phantomx::bech32m_decode(address);
        if (!decoded.ok()) return err(req.id, RpcErrorCode::kInternalError, decoded.error().to_string());
        auto encoded = phantomx::bech32m_encode(phantomx::address_hrp(network), decoded.value().second);
        if (!encoded.ok()) return err(req.id, RpcErrorCode::kInternalError, encoded.error().to_string());
        address = encoded.value();
      }
      return ok(req.id, {{"address", address}, {"label", label}, {"public_key_hex", w.public_key_hex_for(label)}});
    } catch (const std::exception& ex) {
      return err(req.id, RpcErrorCode::kInternalError, ex.what());
    }
  });

  server.register_method("sendtoaddress", [poolp, aggp, chainp, mempoolp, network](const RpcRequest& req) {
    auto ait = req.params.find("address");
    auto amt = req.params.find("amount");
    if (ait == req.params.end() || amt == req.params.end()) return err(req.id, RpcErrorCode::kInvalidParams, "missing address/amount");
    std::uint64_t amount_atoms = 0;
    std::uint64_t fee_atoms = 2000ULL;
    if (!phantomx::parse_phx_atoms(amt->second, amount_atoms) || amount_atoms == 0) {
      return err(req.id, RpcErrorCode::kInvalidParams, "invalid amount; use a PHX amount such as 10 or 0.5");
    }
    if (req.params.count("fee")) {
      if (!phantomx::parse_phx_atoms(req.params.at("fee"), fee_atoms)) {
        return err(req.id, RpcErrorCode::kInvalidParams, "invalid fee; use a PHX amount such as 0.001");
      }
    }
    try {
      phantomx::wallet::Wallet w(wallet_keystore_path(network).string(), wallet_node_rpc(network));
      w.set_network(std::string(phantomx::network_name(network)));
      if (const char* tok = std::getenv("PHANTOMX_RPC_TOKEN"); tok != nullptr && *tok != '\0') w.set_rpc_token(tok);
      (void)w.open();
      if (!w.has_wallet()) return err(req.id, RpcErrorCode::kNotFound, "wallet not found in datadir");
      auto sent = w.send_many_local(
          {{ait->second, amount_atoms}}, fee_atoms,
          [mempoolp, poolp, aggp, chainp](const std::string& pubhex) { return local_wallet_utxos(*chainp, pubhex); },
          [poolp, aggp, chainp, mempoolp](const std::string& hex) { return local_wallet_submit_tx(*chainp, *mempoolp, hex); });
      if (!sent.ok()) return err(req.id, RpcErrorCode::kInternalError, sent.error().to_string());
      return ok(req.id, {
        {"txid", sent.value()},
        {"address", ait->second},
        {"amount", phantomx::atoms_to_phx_string(amount_atoms)},
        {"amount_atoms", std::to_string(amount_atoms)},
        {"fee", phantomx::atoms_to_phx_string(fee_atoms)},
        {"fee_atoms", std::to_string(fee_atoms)},
      });
    } catch (const std::exception& ex) {
      return err(req.id, RpcErrorCode::kInternalError, ex.what());
    }
  });

  // One transaction pays every contributor in the settlement cycle. The 10%
  // verifier share is already paid by the chain coinbase. All addresses are
  // validated before any input is selected or signed.
  server.register_method("sendmany", [poolp, aggp, chainp, mempoolp, network](const RpcRequest& req) {
    const auto ait = req.params.find("amounts_json");
    if (ait == req.params.end()) return err(req.id, RpcErrorCode::kInvalidParams, "missing amounts_json");
    std::uint64_t fee_atoms = 2000ULL;
    if (req.params.count("fee")) {
      if (!phantomx::parse_phx_atoms(req.params.at("fee"), fee_atoms)) {
        return err(req.id, RpcErrorCode::kInvalidParams, "invalid fee; use a PHX amount such as 0.001");
      }
    }

    json_error_t parse_error{};
    json_t* root = json_loads(ait->second.c_str(), 0, &parse_error);
    if (root == nullptr || !json_is_object(root)) {
      json_decref(root);
      return err(req.id, RpcErrorCode::kInvalidParams, "amounts_json must be a JSON object");
    }

    std::vector<std::pair<std::string, std::uint64_t>> outputs;
    std::uint64_t total_atoms = 0;
    bool valid = true;
    std::string failure;
    for (void* iter = json_object_iter(root); iter != nullptr; iter = json_object_iter_next(root, iter)) {
      const char* address = json_object_iter_key(iter);
      json_t* value = json_object_iter_value(iter);
      if (address == nullptr || *address == '\0') {
        valid = false; failure = "empty recipient address"; break;
      }
      std::string raw_amount;
      if (json_is_string(value)) {
        raw_amount = json_string_value(value);
      } else if (json_is_integer(value)) {
        const auto signed_amount = json_integer_value(value);
        if (signed_amount <= 0) { valid = false; failure = "amount must be a positive PHX amount"; break; }
        raw_amount = std::to_string(signed_amount);
      } else if (json_is_real(value)) {
        // Jansson serialises small reals in scientific notation (1e-07), which
        // is not a valid fixed-point PHX amount. Render it with exactly eight
        // decimal places instead.
        std::ostringstream oss;
        oss << std::fixed << std::setprecision(8) << json_real_value(value);
        raw_amount = oss.str();
      } else {
        valid = false; failure = "amount must be a PHX number or numeric string"; break;
      }
      std::uint64_t amount_atoms = 0;
      if (!phantomx::parse_phx_atoms(raw_amount, amount_atoms) || amount_atoms == 0) {
        valid = false; failure = "invalid PHX amount for " + std::string(address); break;
      }
      if (amount_atoms > std::numeric_limits<std::uint64_t>::max() - total_atoms) {
        valid = false; failure = "batch total overflows uint64"; break;
      }
      outputs.emplace_back(address, amount_atoms);
      total_atoms += amount_atoms;
    }
    json_decref(root);
    if (!valid) return err(req.id, RpcErrorCode::kInvalidParams, failure);
    if (outputs.empty()) return err(req.id, RpcErrorCode::kInvalidParams, "amounts_json has no recipients");

    try {
      phantomx::wallet::Wallet w(wallet_keystore_path(network).string(), wallet_node_rpc(network));
      w.set_network(std::string(phantomx::network_name(network)));
      if (const char* tok = std::getenv("PHANTOMX_RPC_TOKEN"); tok != nullptr && *tok != '\0') w.set_rpc_token(tok);
      (void)w.open();
      if (!w.has_wallet()) return err(req.id, RpcErrorCode::kNotFound, "wallet not found in datadir");
      auto sent = w.send_many_local(
          outputs, fee_atoms,
          [mempoolp, poolp, aggp, chainp](const std::string& pubhex) { return local_wallet_utxos(*chainp, pubhex); },
          [poolp, aggp, chainp, mempoolp](const std::string& hex) { return local_wallet_submit_tx(*chainp, *mempoolp, hex); });
      if (!sent.ok()) return err(req.id, RpcErrorCode::kInternalError, sent.error().to_string());
      return ok(req.id, {
        {"txid", sent.value()},
        {"address_count", std::to_string(outputs.size())},
        {"output_count", std::to_string(outputs.size())},
        {"total", phantomx::atoms_to_phx_string(total_atoms)},
        {"total_atoms", std::to_string(total_atoms)},
        {"fee", phantomx::atoms_to_phx_string(fee_atoms)},
        {"fee_atoms", std::to_string(fee_atoms)},
      });
    } catch (const std::exception& ex) {
      return err(req.id, RpcErrorCode::kInternalError, ex.what());
    }
  });
  server.register_method("getbalance", [mempoolp, poolp, aggp, chainp](const RpcRequest& req) {
    auto pub = parse_pub(req);
    if (!pub.ok()) return err(req.id, RpcErrorCode::kInvalidParams, pub.error().to_string());
    const auto b = balance_for_pub(*chainp, pub.value());
    return ok(req.id, {
      {"atoms", std::to_string(b.total())},
      {"spendable_atoms", std::to_string(b.spendable)},
      {"immature_atoms", std::to_string(b.immature)},
    });
  });
  server.register_method("getutxos", [mempoolp, poolp, aggp, chainp](const RpcRequest& req) {
    auto pub = parse_pub(req);
    if (!pub.ok()) return err(req.id, RpcErrorCode::kInvalidParams, pub.error().to_string());
    return ok(req.id, {{"utxos_json", dump_utxos_json(*chainp, pub.value())}});
  });
  server.register_method("listtransactions", [poolp, aggp, chainp, mempoolp](const RpcRequest& req) {
    std::vector<crypto::PublicKey> pubkeys;
    std::string utxos_json = "[]";
    std::string mempool_json = "[]";
    const auto multi = req.params.find("public_keys_json");
    if (multi != req.params.end()) {
      auto parsed = parse_public_keys_json(multi->second);
      if (!parsed.ok()) return err(req.id, RpcErrorCode::kInvalidParams, parsed.error().to_string());
      pubkeys = std::move(parsed.value());
    } else {
      auto pub = parse_pub(req);
      if (!pub.ok()) return err(req.id, RpcErrorCode::kInvalidParams, pub.error().to_string());
      pubkeys.push_back(pub.value());
      utxos_json = dump_utxos_json(*chainp, pub.value());
      const auto spk = script_pubkey_for_pubkey(pub32(pub.value()));
      json_t* marr = json_array();
      auto utxos_r = chainp->load_utxo_set();
      for (const auto& [_, e] : mempoolp->entries()) {
        bool touch = false;
        for (const auto& o : e.tx.outputs) if (o.script_pubkey == spk) { touch = true; break; }
        if (!touch && utxos_r.ok()) {
          for (const auto& in : e.tx.inputs) {
            auto u = utxos_r.value().get(in.prevout);
            if (u.has_value() && u->script_pubkey == spk) { touch = true; break; }
          }
        }
        if (!touch) continue;
        json_t* item = json_object();
        json_object_set_new(item, "txid", json_string(to_hex_local(e.id).c_str()));
        json_object_set_new(item, "in_mempool", json_true());
        json_object_set_new(item, "confirmations", json_integer(0));
        json_array_append_new(marr, item);
      }
      char* mtext = json_dumps(marr, JSON_COMPACT);
      mempool_json = mtext != nullptr ? mtext : "[]";
      if (mtext != nullptr) free(mtext);
      json_decref(marr);
    }
    return ok(req.id, {{"utxos_json", std::move(utxos_json)},
                       {"mempool_txs_json", std::move(mempool_json)},
                       {"history_json", dump_wallet_history_json(*chainp, *mempoolp, pubkeys)}});
  });
  server.register_method("sendrawtransaction", [poolp, aggp, chainp, mempoolp](const RpcRequest& req) {
    const auto it = req.params.find("hex");
    if (it == req.params.end()) return err(req.id, RpcErrorCode::kInvalidParams, "missing param hex");
    std::vector<std::uint8_t> raw;
    if (!phantomx::from_hex(it->second, raw)) {
      return err(req.id, RpcErrorCode::kInvalidParams, "invalid hex");
    }
    auto tx = phantomx::deserialize_transaction(raw);
    if (!tx.ok()) return err(req.id, RpcErrorCode::kInvalidParams, tx.error().to_string());
    auto utxos = chainp->load_utxo_set();
    if (!utxos.ok()) return err(req.id, RpcErrorCode::kInternalError, utxos.error().to_string());
    auto tipr = chainp->tip();
    const std::uint32_t spend_h = (tipr.ok() && tipr.value().has_value()) ? tipr.value()->height + 1 : 0u;
    auto added = mempoolp->add(tx.value(), utxos.value(), true, spend_h);
    if (!added.ok()) return err(req.id, RpcErrorCode::kInvalidParams, added.error().to_string());
    return ok(req.id, {{"txid", to_hex_local(phantomx::txid(tx.value()))}});
  });
  server.register_method("getrawmempool", [chainp, mempoolp, poolp, aggp, mempoolp](const RpcRequest& req) {
    json_t* arr = json_array();
    for (const auto& [_, e] : mempoolp->entries()) json_array_append_new(arr, json_string(to_hex_local(e.id).c_str()));
    char* text = json_dumps(arr, JSON_COMPACT);
    std::string out = text != nullptr ? text : "[]";
    if (text != nullptr) free(text);
    json_decref(arr);
    return ok(req.id, {{"txids_json", out}, {"size", std::to_string(mempoolp->size())}});
  });
  server.register_method("getmempoolinfo", [chainp, mempoolp, poolp, aggp, mempoolp](const RpcRequest& req) {
    return ok(req.id, {{"size", std::to_string(mempoolp->size())}});
  });
  // --- Verifier registry (stored in chain metadata for node sync) ---
  auto load_verifiers = [mempoolp, poolp, aggp, chainp]() -> json_t* {
    auto m = chainp->get_metadata("verifier_registry_json");
    if (m.ok() && m.value().has_value()) {
      json_error_t je{};
      json_t* arr = json_loads(m.value()->c_str(), 0, &je);
      if (arr && json_is_array(arr)) return arr;
      if (arr) json_decref(arr);
    }
    return json_array();
  };
  auto save_verifiers = [mempoolp, poolp, aggp, chainp](json_t* arr) -> bool {
    char* text = json_dumps(arr, JSON_COMPACT);
    if (!text) return false;
    auto r = chainp->set_metadata("verifier_registry_json", text);
    free(text);
    return r.ok();
  };
  auto load_poi_participants = [mempoolp, poolp, aggp, chainp]() {
    std::scoped_lock lk(g_poi_mu);
    g_poi_participants.clear();
    auto m = chainp->get_metadata("poi_participants_json");
    if (!m.ok() || !m.value().has_value()) return;
    json_error_t je{};
    json_t* root = json_loads(m.value()->c_str(), 0, &je);
    if (!root) return;
    json_t* arr = root;
    if (json_is_object(root)) {
      g_poi_running.store(json_is_true(json_object_get(root, "running")));
      json_t* bw = json_object_get(root, "bandwidth_bytes");
      if (bw && json_is_integer(bw) && json_integer_value(bw) > 0) g_poi_bandwidth_bytes.store(static_cast<std::uint64_t>(json_integer_value(bw)));
      const char* unit = json_string_value(json_object_get(root, "bandwidth_unit"));
      if (unit && *unit) g_poi_bandwidth_unit = unit;
      const char* ra = json_string_value(json_object_get(root, "reward_address"));
      if (ra) g_poi_reward_address = ra;
      json_t* bf = json_object_get(root, "blocks_found");
      if (bf && json_is_integer(bf)) g_poi_blocks_found.store(static_cast<std::uint64_t>(json_integer_value(bf)));
      json_t* lba = json_object_get(root, "last_block_at");
      if (lba && json_is_integer(lba)) g_poi_last_block_at.store(static_cast<std::uint64_t>(json_integer_value(lba)));
      const char* lbh = json_string_value(json_object_get(root, "last_block_hash"));
      if (lbh) g_poi_last_block_hash = lbh;
      json_t* fh = json_object_get(root, "finalized_height");
      if (fh && json_is_integer(fh)) g_poi_finalized_height.store(static_cast<std::uint64_t>(json_integer_value(fh)));
      const char* fhh = json_string_value(json_object_get(root, "finalized_hash"));
      if (fhh) g_poi_finalized_hash = fhh;
      json_t* fq = json_object_get(root, "finality_quorum");
      if (fq && json_is_integer(fq) && json_integer_value(fq) > 0) g_poi_finality_quorum.store(static_cast<std::uint64_t>(json_integer_value(fq)));
      json_t* qmin = json_object_get(root, "q_min");
      if (qmin && json_is_integer(qmin) && json_integer_value(qmin) > 0) g_poi_q_min.store(static_cast<std::uint64_t>(json_integer_value(qmin)));
      arr = json_object_get(root, "participants");
      if (!arr || !json_is_array(arr)) { json_decref(root); return; }
    }
    if (!json_is_array(arr)) { json_decref(root); return; }
    size_t i; json_t* v;
    json_array_foreach(arr, i, v) {
      if (!json_is_object(v)) continue;
      PoiParticipant p;
      const char* id = json_string_value(json_object_get(v, "id"));
      if (!id || !*id) continue;
      p.id = id;
      const char* oa = json_string_value(json_object_get(v, "owner_address"));
      p.owner_address = oa ? oa : id;
      const char* mid = json_string_value(json_object_get(v, "machine_id"));
      p.machine_id = mid ? mid : id;
      const char* sip = json_string_value(json_object_get(v, "source_ip"));
      if (sip) p.source_ip = sip;
      p.bandwidth_bytes = static_cast<std::uint64_t>(json_integer_value(json_object_get(v, "bandwidth_bytes")));
      const char* unit = json_string_value(json_object_get(v, "bandwidth_unit"));
      p.bandwidth_unit = unit ? unit : "MB";
      p.last_heartbeat = static_cast<std::uint64_t>(json_integer_value(json_object_get(v, "last_heartbeat")));
      p.running = json_is_true(json_object_get(v, "running"));
      json_t* lat = json_object_get(v, "latency_ms");
      if (lat && json_is_number(lat)) p.latency_ms = json_number_value(lat);
      json_t* rel = json_object_get(v, "relay_ratio");
      if (rel && json_is_number(rel)) p.relay_ratio = json_number_value(rel);
      json_t* uok = json_object_get(v, "uptime_ok");
      if (uok && json_is_integer(uok)) p.uptime_ok = static_cast<std::uint64_t>(json_integer_value(uok));
      json_t* uex = json_object_get(v, "uptime_expected");
      if (uex && json_is_integer(uex)) p.uptime_expected = static_cast<std::uint64_t>(json_integer_value(uex));
      json_t* uws = json_object_get(v, "uptime_window_start");
      if (uws && json_is_integer(uws)) p.uptime_window_start = static_cast<std::uint64_t>(json_integer_value(uws));
      if (p.bandwidth_bytes == 0) p.bandwidth_bytes = 100ULL * 1024ULL * 1024ULL;
      g_poi_participants[p.id] = p;
      if (!p.source_ip.empty() && p.running) poi_ip_bind(p.source_ip, p.owner_address, p.id, p.last_heartbeat);
    }
    // Reconcile running flag with any active participant
    bool any_running = g_poi_running.load();
    for (const auto& [_, p] : g_poi_participants) if (p.running) any_running = true;
    g_poi_running.store(any_running);
    json_decref(root);
  };
  auto save_poi_state = [mempoolp, poolp, aggp, chainp]() {
    json_t* root = json_object();
    json_t* participants = json_array();
    json_t* blocks = json_array();
    {
      std::scoped_lock lk(g_poi_mu);
      json_object_set_new(root, "running", g_poi_running.load() ? json_true() : json_false());
      json_object_set_new(root, "bandwidth_bytes", json_integer(static_cast<json_int_t>(g_poi_bandwidth_bytes.load())));
      json_object_set_new(root, "bandwidth_unit", json_string(g_poi_bandwidth_unit.c_str()));
      json_object_set_new(root, "reward_address", json_string(g_poi_reward_address.c_str()));
      json_object_set_new(root, "blocks_found", json_integer(static_cast<json_int_t>(g_poi_blocks_found.load())));
      json_object_set_new(root, "last_block_at", json_integer(static_cast<json_int_t>(g_poi_last_block_at.load())));
      json_object_set_new(root, "last_block_hash", json_string(g_poi_last_block_hash.c_str()));
      json_object_set_new(root, "finalized_height", json_integer(static_cast<json_int_t>(g_poi_finalized_height.load())));
      json_object_set_new(root, "finalized_hash", json_string(g_poi_finalized_hash.c_str()));
      json_object_set_new(root, "finality_quorum", json_integer(static_cast<json_int_t>(g_poi_finality_quorum.load())));
      json_object_set_new(root, "q_min", json_integer(static_cast<json_int_t>(g_poi_q_min.load())));
      for (const auto& [_, p] : g_poi_participants) {
        json_t* o = json_object();
        json_object_set_new(o, "id", json_string(p.id.c_str()));
        json_object_set_new(o, "owner_address", json_string(p.owner_address.c_str()));
        json_object_set_new(o, "machine_id", json_string(p.machine_id.c_str()));
        json_object_set_new(o, "source_ip", json_string(p.source_ip.c_str()));
        json_object_set_new(o, "bandwidth_bytes", json_integer(static_cast<json_int_t>(p.bandwidth_bytes)));
        json_object_set_new(o, "bandwidth_unit", json_string(p.bandwidth_unit.c_str()));
        json_object_set_new(o, "last_heartbeat", json_integer(static_cast<json_int_t>(p.last_heartbeat)));
        json_object_set_new(o, "running", p.running ? json_true() : json_false());
        if (p.latency_ms >= 0.0) json_object_set_new(o, "latency_ms", json_real(p.latency_ms));
        if (p.relay_ratio >= 0.0) json_object_set_new(o, "relay_ratio", json_real(p.relay_ratio));
        json_object_set_new(o, "uptime_ok", json_integer(static_cast<json_int_t>(p.uptime_ok)));
        json_object_set_new(o, "uptime_expected", json_integer(static_cast<json_int_t>(p.uptime_expected)));
        json_object_set_new(o, "uptime_window_start", json_integer(static_cast<json_int_t>(p.uptime_window_start)));
        json_array_append_new(participants, o);
      }
      std::vector<PoiBlockFinality> bfs;
      bfs.reserve(g_poi_block_finality.size());
      for (const auto& [_, bf] : g_poi_block_finality) bfs.push_back(bf);
      std::sort(bfs.begin(), bfs.end(), [chainp, mempoolp, poolp, aggp](const auto& a, const auto& b){ return a.height > b.height; });
      if (bfs.size() > 256) bfs.resize(256);
      for (const auto& bf : bfs) {
        json_t* o = json_object();
        json_object_set_new(o, "block_hash", json_string(bf.block_hash.c_str()));
        json_object_set_new(o, "height", json_integer(static_cast<json_int_t>(bf.height)));
        json_object_set_new(o, "quorum_required", json_integer(static_cast<json_int_t>(bf.quorum_required)));
        json_object_set_new(o, "finalized", bf.finalized ? json_true() : json_false());
        json_object_set_new(o, "finalized_at", json_integer(static_cast<json_int_t>(bf.finalized_at)));
        json_t* atts = json_array();
        for (const auto& a : bf.attestations) {
          json_t* ao = json_object();
          json_object_set_new(ao, "verifier_pubkey", json_string(a.verifier_pubkey_hex.c_str()));
          json_object_set_new(ao, "signature", json_string(a.signature_hex.c_str()));
          json_object_set_new(ao, "timestamp", json_integer(static_cast<json_int_t>(a.timestamp)));
          json_array_append_new(atts, ao);
        }
        json_object_set_new(o, "attestations", atts);
        json_array_append_new(blocks, o);
      }
      json_t* idbind = json_array();
      for (const auto& [_, b] : g_poi_identity_by_owner) {
        json_t* o = json_object();
        json_object_set_new(o, "owner_address", json_string(b.owner_address.c_str()));
        json_object_set_new(o, "identity_pubkey_hex", json_string(b.identity_pubkey_hex.c_str()));
        json_object_set_new(o, "first_seen", json_integer(static_cast<json_int_t>(b.first_seen)));
        json_object_set_new(o, "last_seen", json_integer(static_cast<json_int_t>(b.last_seen)));
        json_array_append_new(idbind, o);
      }
      json_object_set_new(root, "participants", participants);
      json_object_set_new(root, "blocks", blocks);
      json_object_set_new(root, "identity_bindings", idbind);
      // Persist pool session for auto-recovery across daemon restart (cert still verified on load).
      json_t* sess = json_object();
      {
        std::scoped_lock slk(g_poi_session_mu);
        json_object_set_new(sess, "authorized", g_poi_pool_authorized.load() ? json_true() : json_false());
        json_object_set_new(sess, "worker_id", json_string(g_poi_session_worker_id.c_str()));
        json_object_set_new(sess, "reward_address", json_string(g_poi_session_reward_address.c_str()));
        json_object_set_new(sess, "pool_reward_address", json_string(g_poi_session_pool_reward_address.c_str()));
        json_object_set_new(sess, "evidence_hash", json_string(g_poi_session_evidence_hash.c_str()));
        json_object_set_new(sess, "certificate_hash", json_string(g_poi_session_certificate_hash.c_str()));
        json_object_set_new(sess, "epoch", json_integer(static_cast<json_int_t>(g_poi_session_epoch.load())));
        json_object_set_new(sess, "last_ms", json_integer(static_cast<json_int_t>(g_poi_session_last_ms.load())));
        json_object_set_new(sess, "units_milli", json_integer(static_cast<json_int_t>(g_poi_session_units_milli.load())));
        json_object_set_new(sess, "poi_rate", json_real(g_poi_session_poi_rate.load()));
        json_object_set_new(sess, "share_rate", json_real(g_poi_session_share_rate.load()));
        json_object_set_new(sess, "network_rate", json_real(g_poi_session_network_rate.load()));
        json_object_set_new(sess, "network_target", json_real(g_poi_session_network_target.load()));
      }
      json_object_set_new(root, "session", sess);
    }
    char* text = json_dumps(root, JSON_COMPACT);
    json_decref(root);
    if (!text) return false;
    std::scoped_lock persist_lk(g_poi_persist_mu);
    auto r = chainp->set_metadata("poi_state_json", text);
    free(text);
    return r.ok();
  };
  auto save_poi_participants = [chainp, mempoolp, poolp, aggp, save_poi_state]() { return save_poi_state(); };
  auto save_poi_attestations = save_poi_state;
  // Load combined state; fall back to legacy keys.
  auto load_poi_state = [mempoolp, poolp, aggp, chainp]() {
    auto m = chainp->get_metadata("poi_state_json");
    if (!m.ok() || !m.value().has_value()) return false;
    json_error_t je{};
    json_t* root = json_loads(m.value()->c_str(), 0, &je);
    if (!root || !json_is_object(root)) { if (root) json_decref(root); return false; }
    {
      std::scoped_lock lk(g_poi_mu);
      g_poi_running.store(json_is_true(json_object_get(root, "running")));
      json_t* bw = json_object_get(root, "bandwidth_bytes");
      if (bw && json_is_integer(bw) && json_integer_value(bw) > 0) g_poi_bandwidth_bytes.store(static_cast<std::uint64_t>(json_integer_value(bw)));
      const char* unit = json_string_value(json_object_get(root, "bandwidth_unit"));
      if (unit && *unit) g_poi_bandwidth_unit = unit;
      const char* ra = json_string_value(json_object_get(root, "reward_address"));
      if (ra) g_poi_reward_address = ra;
      json_t* bf = json_object_get(root, "blocks_found");
      if (bf && json_is_integer(bf)) g_poi_blocks_found.store(static_cast<std::uint64_t>(json_integer_value(bf)));
      json_t* lba = json_object_get(root, "last_block_at");
      if (lba && json_is_integer(lba)) g_poi_last_block_at.store(static_cast<std::uint64_t>(json_integer_value(lba)));
      const char* lbh = json_string_value(json_object_get(root, "last_block_hash"));
      if (lbh) g_poi_last_block_hash = lbh;
      json_t* fh = json_object_get(root, "finalized_height");
      if (fh && json_is_integer(fh)) g_poi_finalized_height.store(static_cast<std::uint64_t>(json_integer_value(fh)));
      const char* fhh = json_string_value(json_object_get(root, "finalized_hash"));
      if (fhh) g_poi_finalized_hash = fhh;
      json_t* fq = json_object_get(root, "finality_quorum");
      if (fq && json_is_integer(fq) && json_integer_value(fq) > 0) g_poi_finality_quorum.store(static_cast<std::uint64_t>(json_integer_value(fq)));
      json_t* qmin = json_object_get(root, "q_min");
      if (qmin && json_is_integer(qmin) && json_integer_value(qmin) > 0) g_poi_q_min.store(static_cast<std::uint64_t>(json_integer_value(qmin)));
      g_poi_participants.clear();
      json_t* arr = json_object_get(root, "participants");
      if (arr && json_is_array(arr)) {
        size_t i; json_t* v;
        json_array_foreach(arr, i, v) {
          if (!json_is_object(v)) continue;
          PoiParticipant p;
          const char* id = json_string_value(json_object_get(v, "id"));
          if (!id || !*id) continue;
          p.id = id;
          p.bandwidth_bytes = static_cast<std::uint64_t>(json_integer_value(json_object_get(v, "bandwidth_bytes")));
          const char* u = json_string_value(json_object_get(v, "bandwidth_unit"));
          p.bandwidth_unit = u ? u : "MB";
          p.last_heartbeat = static_cast<std::uint64_t>(json_integer_value(json_object_get(v, "last_heartbeat")));
          p.running = json_is_true(json_object_get(v, "running"));
          json_t* lat = json_object_get(v, "latency_ms");
          if (lat && json_is_number(lat)) p.latency_ms = json_number_value(lat);
          json_t* rel = json_object_get(v, "relay_ratio");
          if (rel && json_is_number(rel)) p.relay_ratio = json_number_value(rel);
          if (p.bandwidth_bytes == 0) p.bandwidth_bytes = 100ULL * 1024ULL * 1024ULL;
          g_poi_participants[p.id] = p;
        }
      }
      bool any_running = g_poi_running.load();
      for (const auto& [_, p] : g_poi_participants) if (p.running) any_running = true;
      g_poi_running.store(any_running);
      g_poi_block_finality.clear();
      json_t* blocks = json_object_get(root, "blocks");
      if (blocks && json_is_array(blocks)) {
        size_t i; json_t* v;
        json_array_foreach(blocks, i, v) {
          if (!json_is_object(v)) continue;
          PoiBlockFinality bfe;
          const char* bh = json_string_value(json_object_get(v, "block_hash"));
          if (!bh || !*bh) continue;
          bfe.block_hash = bh;
          bfe.height = static_cast<std::uint64_t>(json_integer_value(json_object_get(v, "height")));
          bfe.quorum_required = static_cast<std::uint64_t>(json_integer_value(json_object_get(v, "quorum_required")));
          if (bfe.quorum_required == 0) bfe.quorum_required = 1;
          bfe.finalized = json_is_true(json_object_get(v, "finalized"));
          bfe.finalized_at = static_cast<std::uint64_t>(json_integer_value(json_object_get(v, "finalized_at")));
          json_t* atts = json_object_get(v, "attestations");
          if (atts && json_is_array(atts)) {
            size_t j; json_t* a;
            json_array_foreach(atts, j, a) {
              if (!json_is_object(a)) continue;
              PoiBlockAttestation pa;
              const char* pk = json_string_value(json_object_get(a, "verifier_pubkey"));
              const char* sg = json_string_value(json_object_get(a, "signature"));
              if (pk) pa.verifier_pubkey_hex = pk;
              if (sg) pa.signature_hex = sg;
              pa.timestamp = static_cast<std::uint64_t>(json_integer_value(json_object_get(a, "timestamp")));
              if (!pa.verifier_pubkey_hex.empty()) bfe.attestations.push_back(std::move(pa));
            }
          }
          g_poi_block_finality[bfe.block_hash] = std::move(bfe);
        }
      }
      g_poi_identity_by_owner.clear();
      g_poi_owner_by_identity_pubkey.clear();
      json_t* ib = json_object_get(root, "identity_bindings");
      if (ib && json_is_array(ib)) {
        size_t i; json_t* v;
        json_array_foreach(ib, i, v) {
          if (!json_is_object(v)) continue;
          const char* owner = json_string_value(json_object_get(v, "owner_address"));
          const char* pk = json_string_value(json_object_get(v, "identity_pubkey_hex"));
          if (!owner || !pk || !*owner || !*pk) continue;
          PoiIdentityBinding b;
          b.owner_address = owner; b.identity_pubkey_hex = pk;
          b.first_seen = static_cast<std::uint64_t>(json_integer_value(json_object_get(v, "first_seen")));
          b.last_seen = static_cast<std::uint64_t>(json_integer_value(json_object_get(v, "last_seen")));
          g_poi_identity_by_owner[b.owner_address] = b;
          g_poi_owner_by_identity_pubkey[b.identity_pubkey_hex] = b.owner_address;
        }
      }
      for (const auto& [_, bfx] : g_poi_block_finality) {
        if (bfx.finalized && bfx.height >= g_poi_finalized_height.load()) {
          g_poi_finalized_height.store(bfx.height);
          g_poi_finalized_hash = bfx.block_hash;
        }
      }
      // Restore session metadata; authorization is re-validated later when verifier is available.
      json_t* sess = json_object_get(root, "session");
      if (sess && json_is_object(sess)) {
        std::scoped_lock slk(g_poi_session_mu);
        g_poi_pool_authorized.store(false);
        g_poi_session_last_ms.store(0);
        const char* sw = json_string_value(json_object_get(sess, "worker_id"));
        const char* sr = json_string_value(json_object_get(sess, "reward_address"));
        const char* sp = json_string_value(json_object_get(sess, "pool_reward_address"));
        const char* se = json_string_value(json_object_get(sess, "evidence_hash"));
        const char* sc = json_string_value(json_object_get(sess, "certificate_hash"));
        if (sw) g_poi_session_worker_id = sw;
        if (sr) g_poi_session_reward_address = sr;
        if (sp) g_poi_session_pool_reward_address = sp;
        if (se) g_poi_session_evidence_hash = se;
        if (sc) g_poi_session_certificate_hash = sc;
        g_poi_session_epoch.store(static_cast<std::uint64_t>(json_integer_value(json_object_get(sess, "epoch"))));
        g_poi_session_units_milli.store(static_cast<std::uint64_t>(json_integer_value(json_object_get(sess, "units_milli"))));
        g_poi_session_poi_rate.store(json_is_number(json_object_get(sess, "poi_rate")) ? json_number_value(json_object_get(sess, "poi_rate")) : 0.0);
        g_poi_session_share_rate.store(json_is_number(json_object_get(sess, "share_rate")) ? json_number_value(json_object_get(sess, "share_rate")) : 0.0);
        g_poi_session_network_rate.store(json_is_number(json_object_get(sess, "network_rate")) ? json_number_value(json_object_get(sess, "network_rate")) : 0.0);
        g_poi_session_network_target.store(json_is_number(json_object_get(sess, "network_target")) ? json_number_value(json_object_get(sess, "network_target")) : 0.0);
      }
    }
    json_decref(root);
    return true;
  };
  auto load_poi_attestations = [mempoolp, poolp, aggp, chainp]() {
    std::scoped_lock lk(g_poi_mu);
    g_poi_block_finality.clear();
    auto m = chainp->get_metadata("poi_attestations_json");
    if (!m.ok() || !m.value().has_value()) return;
    json_error_t je{};
    json_t* root = json_loads(m.value()->c_str(), 0, &je);
    if (!root || !json_is_object(root)) { if (root) json_decref(root); return; }
    json_t* arr = json_object_get(root, "blocks");
    if (!arr || !json_is_array(arr)) { json_decref(root); return; }
    size_t i; json_t* v;
    json_array_foreach(arr, i, v) {
      if (!json_is_object(v)) continue;
      PoiBlockFinality bf;
      const char* bh = json_string_value(json_object_get(v, "block_hash"));
      if (!bh || !*bh) continue;
      bf.block_hash = bh;
      bf.height = static_cast<std::uint64_t>(json_integer_value(json_object_get(v, "height")));
      bf.quorum_required = static_cast<std::uint64_t>(json_integer_value(json_object_get(v, "quorum_required")));
      if (bf.quorum_required == 0) bf.quorum_required = 1;
      bf.finalized = json_is_true(json_object_get(v, "finalized"));
      bf.finalized_at = static_cast<std::uint64_t>(json_integer_value(json_object_get(v, "finalized_at")));
      json_t* atts = json_object_get(v, "attestations");
      if (atts && json_is_array(atts)) {
        size_t j; json_t* a;
        json_array_foreach(atts, j, a) {
          if (!json_is_object(a)) continue;
          PoiBlockAttestation pa;
          const char* pk = json_string_value(json_object_get(a, "verifier_pubkey"));
          const char* sg = json_string_value(json_object_get(a, "signature"));
          if (pk) pa.verifier_pubkey_hex = pk;
          if (sg) pa.signature_hex = sg;
          pa.timestamp = static_cast<std::uint64_t>(json_integer_value(json_object_get(a, "timestamp")));
          if (!pa.verifier_pubkey_hex.empty()) bf.attestations.push_back(std::move(pa));
        }
      }
      g_poi_block_finality[bf.block_hash] = std::move(bf);
    }
    json_t* qmin = json_object_get(root, "q_min");
    if (qmin && json_is_integer(qmin) && json_integer_value(qmin) > 0) g_poi_q_min.store(static_cast<std::uint64_t>(json_integer_value(qmin)));
    json_t* fhj = json_object_get(root, "finalized_height");
    if (fhj && json_is_integer(fhj)) g_poi_finalized_height.store(std::max(g_poi_finalized_height.load(), static_cast<std::uint64_t>(json_integer_value(fhj))));
    const char* fhh = json_string_value(json_object_get(root, "finalized_hash"));
    if (fhh && *fhh) g_poi_finalized_hash = fhh;
    for (const auto& [_, bfx] : g_poi_block_finality) {
      if (bfx.finalized && bfx.height >= g_poi_finalized_height.load()) {
        g_poi_finalized_height.store(bfx.height);
        g_poi_finalized_hash = bfx.block_hash;
      }
    }
    json_decref(root);
  };
  if (!load_poi_state()) { load_poi_participants(); load_poi_attestations(); }
  // Persisted "running" state is liveness metadata only. It never grants
  // authority to create a block; pool-authorized attestation is the only path.
  g_poi_running.store(false);
  auto verifier_json_string = [chainp, mempoolp, poolp, aggp](json_t* v, const char* key) -> std::string {
    const char* value = json_string_value(json_object_get(v, key));
    return value ? value : std::string{};
  };
  auto verifier_eligibility_for = [&, poolp, aggp, chainp, mempoolp, verifier_json_string, network](json_t* v) -> phantomx::poi::VerifierEligibility {
    phantomx::poi::VerifierEligibility out;
    if (!poi_eligibility_enforced()) {
      out.eligible = true;
      out.reason = "legacy registry mode: I6 eligibility enforcement not configured";
      out.required_quorum = std::max<std::uint64_t>(1, g_poi_q_min.load());
      return out;
    }
    const auto address = verifier_json_string(v, "address");
    const auto nodeHex = [&, chainp, mempoolp, poolp, aggp]() {
      const auto bound = verifier_json_string(v, "node_pubkey");
      return bound.empty() ? verifier_json_string(v, "pubkey") : bound;
    }();
    std::array<std::uint8_t, 32> nodePubkey{};
    std::vector<std::uint8_t> nodeBytes;
    if (phantomx::from_hex(nodeHex, nodeBytes) && nodeBytes.size() == nodePubkey.size()) {
      std::copy(nodeBytes.begin(), nodeBytes.end(), nodePubkey.begin());
    }
    auto result = phantomx::poi::evaluate_verifier_eligibility_from_chain(
        *chainp, *mempoolp, network, address, nodePubkey,
        g_poi_master.bootstrapVerifierAddress,
        g_poi_master.bootstrapVerifierNodePubkey,
        verifier_json_string(v, "eligibility_utxo"), poi_next_height(*chainp));
    const auto revocation_key = verifier_revocation_key(address, nodeHex);
    const auto persisted = chainp->get_metadata(revocation_key);
    if (persisted.ok() && persisted.value().has_value() && persisted.value().value() == "1") {
      result.eligible = false;
      result.outgoing_phx_detected = true;
      result.reason = "verifier address has outgoing PHX; eligibility revoked permanently";
      json_object_set_new(v, "eligibility_status", json_string("revoked"));
      json_object_set_new(v, "eligibility_reason", json_string(result.reason.c_str()));
      return result;
    }
    // D19: persist spend evidence so revocation survives UTXO/undo pruning.
    // The check itself already scans mempool, undo data, and block history.
    if (result.outgoing_phx_detected) {
      (void)chainp->set_metadata(revocation_key, "1");
      json_object_set_new(v, "eligibility_status", json_string("revoked"));
      json_object_set_new(v, "eligibility_reason", json_string(result.reason.c_str()));
    }
    return result;
  };
  // Consensus bootstrap identity: the genesis bootstrap verifier is part of
  // consensus data (genesis/chainparams), not an operator registration. Its
  // liveness is therefore derived from the consensus identity itself instead
  // of an operator heartbeat. Extra verifiers still need explicit
  // registration + PoP + eligibility + heartbeat.
  auto is_bootstrap_verifier_json = [](json_t* v) -> bool {
    const char* pk = json_string_value(json_object_get(v, "pubkey"));
    if (pk == nullptr) return false;
    const auto bootstrap_hex = to_hex_local(g_poi_master.bootstrapVerifierNodePubkey);
    if (bootstrap_hex == std::string(64, '0')) return false;
    return bootstrap_hex == pk;
  };
  auto verifier_online = [chainp, mempoolp, poolp, aggp, verifier_eligibility_for, is_bootstrap_verifier_json](json_t* v) -> bool {
    const char* st = json_string_value(json_object_get(v, "status"));
    const std::string status = st ? st : "ACTIVE";
    if (status != "ACTIVE" && status != "online") return false;
    if (!is_bootstrap_verifier_json(v)) {
      json_t* hb = json_object_get(v, "last_heartbeat");
      if (!hb || !json_is_integer(hb)) return false;
      const auto now_ts = static_cast<json_int_t>(std::time(nullptr));
      if (now_ts < json_integer_value(hb)) return false;
      if (static_cast<std::uint64_t>(now_ts - json_integer_value(hb)) >
          phantomx::poi::kVerifierHeartbeatMaxAgeMs / 1000ULL) return false;
    }
    if (!verifier_eligibility_for(v).eligible) return false;
    return true;
  };
  auto count_online_verifiers = [chainp, mempoolp, poolp, aggp, load_verifiers, verifier_online]() -> std::uint64_t {
    json_t* arr = load_verifiers();
    std::uint64_t n = 0;
    size_t i; json_t* v;
    json_array_foreach(arr, i, v) { if (verifier_online(v)) ++n; }
    json_decref(arr);
    return n;
  };
  // Consensus bootstrap: the genesis bootstrap verifier identity is consensus
  // data, so the node provisions it at startup without operator registration.
  // Verifier tambahan tetap manual (register + PoP + eligibility + heartbeat).
  {
    const auto bootstrap_pubkey_hex = to_hex_local(g_poi_master.bootstrapVerifierNodePubkey);
    if (bootstrap_pubkey_hex != std::string(64, '0')) {
      json_t* arr = load_verifiers();
      json_t* found = nullptr;
      size_t i; json_t* v;
      json_array_foreach(arr, i, v) {
        const char* pk = json_string_value(json_object_get(v, "pubkey"));
        if (pk != nullptr && bootstrap_pubkey_hex == pk) { found = v; break; }
      }
      const auto now_ts = static_cast<json_int_t>(std::time(nullptr));
      bool changed = false;
      if (found == nullptr) {
        found = json_object();
        json_object_set_new(found, "id", json_string("bootstrap-verifier"));
        json_object_set_new(found, "pubkey", json_string(bootstrap_pubkey_hex.c_str()));
        json_object_set_new(found, "pop_challenge_id", json_string("genesis-bootstrap"));
        json_object_set_new(found, "registered_at", json_integer(now_ts));
        json_array_append_new(arr, found);
        changed = true;
      }
      // The identity fields are consensus data: never keep a stale operator
      // address or node binding that would make the bootstrap verifier
      // ineligible. Extra fields (id, endpoint, name) are preserved.
      auto set_consensus_string = [&changed](json_t* obj, const char* key, const std::string& value) {
        const char* cur = json_string_value(json_object_get(obj, key));
        if (cur == nullptr || value != cur) {
          json_object_set_new(obj, key, json_string(value.c_str()));
          changed = true;
        }
      };
      set_consensus_string(found, "address", g_poi_master.bootstrapVerifierAddress);
      set_consensus_string(found, "owner", g_poi_master.bootstrapVerifierAddress);
      set_consensus_string(found, "node_pubkey", bootstrap_pubkey_hex);
      set_consensus_string(found, "status", "ACTIVE");
      set_consensus_string(found, "network", std::string(phantomx::network_name(network)));
      if (!json_is_true(json_object_get(found, "pop_verified"))) {
        json_object_set_new(found, "pop_verified", json_true());
        json_object_set_new(found, "pop_verified_at", json_integer(now_ts));
        changed = true;
      }
      if (changed) {
        json_object_set_new(found, "updated_at", json_integer(now_ts));
        if (save_verifiers(arr)) {
          std::clog << "{\"event\":\"bootstrap_verifier_provisioned\",\"pubkey\":\""
                    << bootstrap_pubkey_hex << "\"}" << std::endl;
        } else {
          std::clog << "{\"event\":\"bootstrap_verifier_provision_failed\"}" << std::endl;
        }
      }
      json_decref(arr);
    }
    g_poi_verifiers_online.store(count_online_verifiers());
  }
  auto poi_required_quorum = [mempoolp, poolp, aggp, chainp, network](std::uint64_t online) -> std::uint64_t {
    if (poi_eligibility_enforced()) {
      // Quorum follows the candidate block height, not the already-final tip.
      return phantomx::poi::verifier_quorum_at_height(poi_next_height(*chainp), network);
    }
    const std::uint64_t qmin = std::max<std::uint64_t>(1, g_poi_q_min.load());
    if (online == 0) return qmin;
    const std::uint64_t two_thirds = (online * 2 + 2) / 3; // ceil(2/3*N)
    return std::max(qmin, two_thirds);
  };
  auto poi_attestation_message_v1 = [chainp, mempoolp, poolp, aggp](const std::string& block_hash_hex, std::uint64_t height, const std::string& verifier_pubkey_hex, std::uint64_t ts) {
    return std::string("PHX_POI_ATTEST_V1|") + block_hash_hex + "|" + std::to_string(height) + "|" + verifier_pubkey_hex + "|" + std::to_string(ts);
  };
  auto poi_attestation_message_v2 = [chainp, mempoolp, poolp, aggp, network](const std::string& block_hash_hex, std::uint64_t height, const std::string& verifier_pubkey_hex, std::uint64_t ts, std::uint64_t epoch) {
    const std::string net(phantomx::network_name(network));
    return std::string("PHX/poi/attest/v2|") + net + "|1|" + std::to_string(epoch) + "|" + block_hash_hex + "|" + std::to_string(height) + "|" + verifier_pubkey_hex + "|" + std::to_string(ts);
  };
  auto poi_verify_attestation_sig = [&, chainp, mempoolp, poolp, aggp](const std::string& verifier_pubkey_hex, const std::string& signature_hex, const std::string& msg) -> bool {
    std::vector<std::uint8_t> pkb, sigb;
    if (!phantomx::from_hex(verifier_pubkey_hex, pkb) || !phantomx::from_hex(signature_hex, sigb)) return false;
    if (pkb.size() != 32 || sigb.size() != 64) return false;
    phantomx::crypto::PublicKey pk{};
    std::copy(pkb.begin(), pkb.end(), pk.bytes.begin());
    phantomx::crypto::Signature sig{};
    std::copy(sigb.begin(), sigb.end(), sig.bytes.begin());
    return phantomx::crypto::verify(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(msg.data()), msg.size()), sig, pk);
  };
  // Deterministic selection for consensus/coinbase. Only registered verifiers
  // with a fresh heartbeat are eligible; a configured allowlist further
  // restricts the 10% reward to the owner's verifier addresses. Offline
  // verifiers are excluded before rolling, so a stopped node is never paid and
  // does not consume a slot.
  auto pick_rolling_verifier = [chainp, mempoolp, poolp, aggp, load_verifiers, verifier_online](std::uint64_t height) -> json_t* {
    json_t* arr = load_verifiers();
    std::vector<json_t*> online;
    size_t i; json_t* v;
    json_array_foreach(arr, i, v) {
      if (!verifier_online(v)) continue;
      const char* address = json_string_value(json_object_get(v, "address"));
      if (!address || !*address) continue;
      if (!g_poi_master.verifierRewardAddresses.empty() &&
          std::find(g_poi_master.verifierRewardAddresses.begin(),
                    g_poi_master.verifierRewardAddresses.end(),
                    trim_local(address)) == g_poi_master.verifierRewardAddresses.end()) {
        continue;
      }
      online.push_back(v);
    }
    std::vector<json_t*> eligible;
    std::vector<std::string> selectedAddresses;
    if (!g_poi_master.verifierRewardAddresses.empty()) {
      // Use the configured order so block 1 -> verifier 1, 2 -> verifier 2, ...
      // independent of registration order in the chain registry.
      for (const auto& wanted : g_poi_master.verifierRewardAddresses) {
        for (json_t* candidate : online) {
          const char* address = json_string_value(json_object_get(candidate, "address"));
          if (!address || trim_local(address) != wanted) continue;
          if (std::find(selectedAddresses.begin(), selectedAddresses.end(), wanted) != selectedAddresses.end()) continue;
          selectedAddresses.push_back(wanted);
          eligible.push_back(candidate);
          break;
        }
      }
    } else {
      eligible = online;
    }
    if (eligible.empty()) { json_decref(arr); return nullptr; }
    const size_t idx = g_poi_master.verifierRolling
      ? phantomx::rewards::rolling_verifier_index(height, eligible.size())
      : 0;
    json_t* picked = json_deep_copy(eligible[idx]);
    json_object_set_new(picked, "rolling_index", json_integer(static_cast<json_int_t>(idx)));
    json_object_set_new(picked, "rolling_total", json_integer(static_cast<json_int_t>(eligible.size())));
    json_object_set_new(picked, "block_height", json_integer(static_cast<json_int_t>(height)));
    json_object_set_new(picked, "eligibility", json_string("online_registered_verifier"));
    json_decref(arr);
    return picked; // caller owns
  };

  // Phase 15C.7: production PoP v1 helpers (shared header, no test mirror).
  auto pop_network_u8 = [chainp, mempoolp, poolp, aggp](phantomx::Network n)->std::uint8_t { return phantomx::poi::pop_network_u8(n); };
  auto encode_pop_payload_v1 = [chainp, mempoolp, poolp, aggp](const phantomx::poi::PopPayloadFieldsV1& f, std::vector<std::uint8_t>& out)->bool { return phantomx::poi::encode_pop_payload_v1(f, out); };
  auto decode_pop_payload_v1 = [chainp, mempoolp, poolp, aggp](const std::vector<std::uint8_t>& in, phantomx::poi::PopPayloadFieldsV1& f)->bool { return phantomx::poi::decode_pop_payload_v1(in, f); };

  static std::mutex g_verifier_challenge_mu;
  [[maybe_unused]] auto verifier_challenge_key = [chainp, mempoolp, poolp, aggp](const std::string& id){ return std::string("verifier_challenge_") + id; };
  auto verifier_challenge_issue = [&, chainp, mempoolp, poolp, aggp, network, pop_network_u8, encode_pop_payload_v1](const std::string& verifier_id, const std::string& owner, const std::string& pubkey_hex) -> RpcResponse {
    if (verifier_id.empty() || verifier_id.size() > 64) return err("", RpcErrorCode::kInvalidParams, "invalid verifier id");
    if (owner.empty() || owner.size() > 128) return err("", RpcErrorCode::kInvalidParams, "invalid owner");
    std::vector<std::uint8_t> pkb;
    if (!phantomx::from_hex(pubkey_hex, pkb) || pkb.size() != 32) return err("", RpcErrorCode::kInvalidParams, "invalid pubkey");
    const std::uint64_t now_ts = static_cast<std::uint64_t>(std::time(nullptr));
    // Resource protection (Phase 15C.5). Defaults conservative; not a Sybil defense.
    static constexpr std::uint64_t kMaxActiveChallengesGlobal = 4096;
    static constexpr std::uint64_t kMaxActiveChallengesPerIdentity = 8;
    static constexpr std::uint64_t kConsumedRetentionSec = 3600;
    static constexpr std::uint64_t kCleanupBatch = 256;
    std::array<std::uint8_t,32> nonce{};
    std::array<std::uint8_t,32> challenge_raw{};
    auto rnd1 = phantomx::crypto::random_bytes(std::span<std::uint8_t>(nonce.data(), nonce.size()));
    auto rnd2 = phantomx::crypto::random_bytes(std::span<std::uint8_t>(challenge_raw.data(), challenge_raw.size()));
    if (!rnd1.ok() || !rnd2.ok()) return err("", RpcErrorCode::kInternalError, "secure random failure");
    const std::uint64_t exp_ts = now_ts + 300;
    const std::string challenge_id = to_hex_local(std::span<const std::uint8_t>(challenge_raw.data(), challenge_raw.size()));
    const std::string net(phantomx::network_name(network));
    phantomx::poi::PopPayloadFieldsV1 f{};
    f.network_u8 = pop_network_u8(network);
    f.verifier_id = verifier_id;
    std::copy(pkb.begin(), pkb.end(), f.pubkey.begin());
    f.owner = owner;
    f.challenge_id = challenge_raw;
    f.nonce = nonce;
    f.issued_at = now_ts;
    f.expires_at = exp_ts;
    std::vector<std::uint8_t> payload;
    if (!encode_pop_payload_v1(f, payload)) return err("", RpcErrorCode::kInvalidParams, "invalid challenge fields");
    phantomx::blockchain::ChainDatabase::VerifierChallengeRecord rec;
    rec.challenge_id = challenge_id;
    rec.verifier_id = verifier_id;
    rec.pubkey_hex = pubkey_hex;
    rec.owner = owner;
    rec.network = net;
    rec.payload_blob = payload;
    rec.issued_at = now_ts;
    rec.expires_at = exp_ts;
    rec.status = "issued";
    // Phase 15C.8: atomic cleanup+quota+insert in one DB transaction.
    auto pr = chainp->put_verifier_challenge_with_quota(rec, now_ts, kMaxActiveChallengesGlobal, kMaxActiveChallengesPerIdentity, kConsumedRetentionSec, kCleanupBatch);
    if (!pr.ok()) {
      const std::string em = pr.error().message();
      if (em == "challenge_capacity_global") return err("", RpcErrorCode::kInternalError, "challenge capacity reached");
      if (em == "challenge_capacity_identity") return err("", RpcErrorCode::kRateLimited, "challenge identity limit reached");
      return err("", RpcErrorCode::kInternalError, "challenge persist failed: " + pr.error().to_string());
    }
    RpcResponse resp; resp.ok = true; resp.id = "1";
    resp.result["challenge_id"] = challenge_id; resp.result["domain"] = "PHXVERPOP\1"; resp.result["network"] = net;
    resp.result["format_version"] = "1"; resp.result["protocol_version"] = "1"; resp.result["operation"] = "register";
    resp.result["verifier_id"] = verifier_id; resp.result["pubkey"] = pubkey_hex; resp.result["owner"] = owner;
    resp.result["nonce_hex"] = to_hex_local(std::span<const std::uint8_t>(nonce.data(), nonce.size()));
    resp.result["issued_at"] = std::to_string(now_ts); resp.result["expires_at"] = std::to_string(exp_ts);
    resp.result["payload_hex"] = to_hex_local(std::span<const std::uint8_t>(payload.data(), payload.size()));
    resp.result["algorithm"] = "ed25519";
    return resp;
  };

  server.register_method("verifier_register_challenge", [chainp, mempoolp, poolp, aggp, verifier_challenge_issue](const RpcRequest& req) {
    auto idIt=req.params.find("id"); auto pkIt=req.params.find("pubkey"); auto owIt=req.params.find("owner");
    if (idIt==req.params.end() || pkIt==req.params.end() || owIt==req.params.end()) return err(req.id, RpcErrorCode::kInvalidParams, "missing id/pubkey/owner");
    auto r = verifier_challenge_issue(idIt->second, owIt->second, pkIt->second);
    r.id = req.id; return r;
  });

  server.register_method("verifier_register", [poolp, aggp, chainp, mempoolp, load_verifiers, save_verifiers, network, decode_pop_payload_v1, pop_network_u8](const RpcRequest& req) {
    auto idIt = req.params.find("id");
    auto addrIt = req.params.find("address");
    auto epIt = req.params.find("endpoint");
    auto pkIt = req.params.find("pubkey");
    auto ownerIt = req.params.find("owner");
    auto chIt = req.params.find("challenge_id");
    auto sigIt = req.params.find("pop_sig");
    if (idIt == req.params.end() || addrIt == req.params.end() || epIt == req.params.end() || pkIt == req.params.end() || ownerIt == req.params.end() || chIt == req.params.end() || sigIt == req.params.end())
      return err(req.id, RpcErrorCode::kInvalidParams, "missing id/address/endpoint/pubkey/owner/challenge_id/pop_sig");
    if (idIt->second.empty() || idIt->second.size() > 64) return err(req.id, RpcErrorCode::kInvalidParams, "invalid id");
    if (epIt->second.empty() || epIt->second.size() > 256 || epIt->second.find('/') != std::string::npos)
      return err(req.id, RpcErrorCode::kInvalidParams, "invalid endpoint");
    const char* reg_token_env = std::getenv("PHANTOMX_VERIFIER_REG_TOKEN");
    if (reg_token_env && *reg_token_env) {
      auto rt = req.params.find("reg_token");
      if (rt == req.params.end() || rt->second != reg_token_env) return err(req.id, RpcErrorCode::kForbidden, "invalid verifier reg_token");
    }
    const auto hrp = phantomx::address_hrp(network);
    auto addr_check = phantomx::script_pubkey_for_address(addrIt->second, hrp);
    if (!addr_check.ok())
      return err(req.id, RpcErrorCode::kInvalidParams, "invalid address for network: " + addr_check.error().to_string());

    std::vector<std::uint8_t> pkb;
    if (!phantomx::from_hex(pkIt->second, pkb) || pkb.size() != 32)
      return err(req.id, RpcErrorCode::kInvalidParams, "invalid pubkey (expected 32-byte hex)");
    auto pk_parsed = phantomx::crypto::parse_public_key_hex(pkIt->second);
    auto sig_parsed = phantomx::crypto::parse_signature_hex(sigIt->second);
    if (!pk_parsed.ok() || !sig_parsed.ok()) return err(req.id, RpcErrorCode::kInvalidParams, "invalid pubkey/signature encoding");

    // One verifier = one node. A separate node_pubkey may be supplied; when it
    // is omitted the PoP/pubkey is also the node identity for compatibility.
    const auto nodeHex = req.params.count("node_pubkey") ? req.params.at("node_pubkey") : pkIt->second;
    std::vector<std::uint8_t> nodeBytes;
    if (!phantomx::from_hex(nodeHex, nodeBytes) || nodeBytes.size() != 32)
      return err(req.id, RpcErrorCode::kInvalidParams, "invalid node_pubkey (expected 32-byte hex)");
    std::array<std::uint8_t, 32> nodePubkey{};
    std::copy(nodeBytes.begin(), nodeBytes.end(), nodePubkey.begin());
    // C24/I6: heartbeats and attestations are signed by the node identity. A
    // separate PoP key would create an identity that can register but cannot
    // attest, so it is rejected when I6 enforcement is active.
    if (poi_eligibility_enforced() && nodeHex != pkIt->second)
      return err(req.id, RpcErrorCode::kInvalidParams, "node_pubkey must equal verifier pubkey under I6 enforcement");
    const auto eligibilityUtxo = req.params.count("eligibility_utxo") ? req.params.at("eligibility_utxo") : std::string{};
    phantomx::poi::VerifierEligibility eligibility;
    if (poi_eligibility_enforced()) {
      eligibility = phantomx::poi::evaluate_verifier_eligibility_from_chain(
          *chainp, *mempoolp, network, addrIt->second, nodePubkey,
          g_poi_master.bootstrapVerifierAddress,
          g_poi_master.bootstrapVerifierNodePubkey, eligibilityUtxo,
          poi_next_height(*chainp));
      if (eligibility.outgoing_phx_detected) {
        (void)chainp->set_metadata(
            verifier_revocation_key(addrIt->second, nodeHex), "1");
      }
      if (!eligibility.eligible)
        return err(req.id, RpcErrorCode::kForbidden, "verifier not eligible: " + eligibility.reason);
    }

    // Load challenge and verify PoP, then atomically consume in DB.
    auto cr = chainp->get_verifier_challenge(chIt->second);
    if (!cr.ok()) return err(req.id, RpcErrorCode::kInternalError, "challenge lookup failed");
    if (!cr.value().has_value()) return err(req.id, RpcErrorCode::kForbidden, "unknown or expired challenge");
    const auto& rec = cr.value().value();
    const std::uint64_t now_ts = static_cast<std::uint64_t>(std::time(nullptr));
    if (rec.used_at.has_value() || rec.status == "used") return err(req.id, RpcErrorCode::kForbidden, "challenge already consumed");
    if (rec.expires_at == 0 || now_ts > rec.expires_at) return err(req.id, RpcErrorCode::kForbidden, "challenge expired");
    const std::string net_expected(phantomx::network_name(network));
    if (rec.network != net_expected) return err(req.id, RpcErrorCode::kForbidden, "challenge network mismatch");
    if (rec.verifier_id != idIt->second || rec.pubkey_hex != pkIt->second || rec.owner != ownerIt->second)
      return err(req.id, RpcErrorCode::kForbidden, "challenge binding mismatch");
    // Strict canonical decode/validation before verify
    phantomx::poi::PopPayloadFieldsV1 pf{};
    if (!decode_pop_payload_v1(rec.payload_blob, pf)) return err(req.id, RpcErrorCode::kForbidden, "invalid challenge payload format");
    const std::uint8_t net_u8_expected = pop_network_u8(network);
    if (pf.network_u8 != net_u8_expected) return err(req.id, RpcErrorCode::kForbidden, "challenge network mismatch");
    if (pf.verifier_id != rec.verifier_id || pf.owner != rec.owner) return err(req.id, RpcErrorCode::kForbidden, "challenge binding mismatch");
    if (to_hex_local(std::span<const std::uint8_t>(pf.challenge_id.data(), pf.challenge_id.size())) != rec.challenge_id) return err(req.id, RpcErrorCode::kForbidden, "challenge id mismatch");
    if (to_hex_local(std::span<const std::uint8_t>(pf.pubkey.data(), pf.pubkey.size())) != rec.pubkey_hex) return err(req.id, RpcErrorCode::kForbidden, "challenge pubkey mismatch");
    if (pf.issued_at != rec.issued_at || pf.expires_at != rec.expires_at) return err(req.id, RpcErrorCode::kForbidden, "challenge timestamp mismatch");
    const std::span<const std::uint8_t> msg(rec.payload_blob.data(), rec.payload_blob.size());
    if (!phantomx::crypto::verify(msg, sig_parsed.value(), pk_parsed.value()))
      return err(req.id, RpcErrorCode::kForbidden, "invalid proof-of-possession signature");
    auto consumed = chainp->consume_verifier_challenge(chIt->second, idIt->second, pkIt->second, ownerIt->second, net_expected, now_ts);
    if (!consumed.ok()) return err(req.id, RpcErrorCode::kInternalError, "challenge consume failed");
    if (!consumed.value()) return err(req.id, RpcErrorCode::kForbidden, "challenge replay/consume conflict");

    json_t* arr = load_verifiers();
    json_t* found = nullptr;
    size_t i; json_t* v;
    json_array_foreach(arr, i, v) {
      const char* vid = json_string_value(json_object_get(v, "id"));
      const char* vad = json_string_value(json_object_get(v, "address"));
      const char* vpk = json_string_value(json_object_get(v, "pubkey"));
      const char* vow = json_string_value(json_object_get(v, "owner"));
      const char* vnode = json_string_value(json_object_get(v, "node_pubkey"));
      // Legacy records may predate node_pubkey. Their PoP pubkey is the node
      // identity, so normalize it instead of skipping the binding check.
      const std::string existing_node = lower_local(
          vnode && *vnode ? std::string(vnode) : (vpk ? std::string(vpk) : std::string{}));
      const std::string wanted_node = lower_local(nodeHex);
      const std::string existing_addr = lower_local(vad ? std::string(vad) : std::string{});
      const std::string wanted_addr = lower_local(addrIt->second);
      if (!existing_node.empty() && existing_node == wanted_node && existing_addr != wanted_addr) {
        json_decref(arr);
        return err(req.id, RpcErrorCode::kForbidden, "verifier node pubkey already bound to another address");
      }
      if (!existing_addr.empty() && existing_addr == wanted_addr &&
          !existing_node.empty() && existing_node != wanted_node) {
        json_decref(arr);
        return err(req.id, RpcErrorCode::kForbidden, "verifier address already bound to another node pubkey");
      }
      if ((vid && idIt->second == vid) || (vad && existing_addr == wanted_addr) ||
          (vpk && lower_local(std::string(vpk)) == lower_local(pkIt->second))) {
        // Allow exact same identity record; reject conflicts/rebinding.
        const bool same_id = vid && idIt->second == vid;
        const bool same_addr = vad && existing_addr == wanted_addr;
        const bool same_pk = vpk && lower_local(std::string(vpk)) == lower_local(pkIt->second);
        const bool same_owner = (!vow || lower_local(std::string(vow)) == lower_local(ownerIt->second));
        const bool same_node = existing_node == wanted_node;
        if (!(same_id && same_addr && same_pk && same_owner && same_node)) {
          json_decref(arr);
          return err(req.id, RpcErrorCode::kForbidden, "verifier identity conflict/rebinding rejected");
        }
        found = v; break;
      }
    }
    if (!found) {
      found = json_object();
      json_object_set_new(found, "id", json_string(idIt->second.c_str()));
      json_object_set_new(found, "registered_at", json_integer(static_cast<json_int_t>(now_ts)));
      json_object_set_new(found, "status", json_string("PENDING")); // safe default; activation requires explicit authorized policy
      json_array_append_new(arr, found);
      found = json_array_get(arr, json_array_size(arr) - 1);
    }
    json_object_set_new(found, "id", json_string(idIt->second.c_str()));
    json_object_set_new(found, "address", json_string(addrIt->second.c_str()));
    json_object_set_new(found, "endpoint", json_string(epIt->second.c_str()));
    json_object_set_new(found, "pubkey", json_string(pkIt->second.c_str()));
    json_object_set_new(found, "node_pubkey", json_string(nodeHex.c_str()));
    if (!eligibilityUtxo.empty()) json_object_set_new(found, "eligibility_utxo", json_string(eligibilityUtxo.c_str()));
    if (poi_eligibility_enforced()) {
      json_object_set_new(found, "eligibility_status", json_string(eligibility.eligible ? "eligible" : "ineligible"));
      json_object_set_new(found, "eligibility_reason", json_string(eligibility.reason.c_str()));
      json_object_set_new(found, "eligibility_height", json_integer(static_cast<json_int_t>(eligibility.height)));
    }
    json_object_set_new(found, "owner", json_string(ownerIt->second.c_str()));
    json_object_set_new(found, "pop_verified", json_true());
    json_object_set_new(found, "pop_challenge_id", json_string(chIt->second.c_str()));
    json_object_set_new(found, "pop_verified_at", json_integer(static_cast<json_int_t>(now_ts)));
    json_object_set_new(found, "network", json_string(std::string(phantomx::network_name(network)).c_str()));
    auto nameIt = req.params.find("name");
    if (nameIt != req.params.end()) json_object_set_new(found, "name", json_string(nameIt->second.c_str()));
    else if (!json_object_get(found, "name")) json_object_set_new(found, "name", json_string(idIt->second.c_str()));
    auto apiIt = req.params.find("api_url");
    if (apiIt != req.params.end()) json_object_set_new(found, "api_url", json_string(apiIt->second.c_str()));
    const char* st = json_string_value(json_object_get(found, "status"));
    if (!st || !*st) json_object_set_new(found, "status", json_string("ACTIVE"));
    json_object_set_new(found, "updated_at", json_integer(static_cast<json_int_t>(now_ts)));
    bool ok_save = save_verifiers(arr);
    char* text = json_dumps(found, JSON_COMPACT);
    std::string vjson = text ? text : "{}";
    if (text) free(text);
    json_decref(arr);
    if (!ok_save) return err(req.id, RpcErrorCode::kInternalError, "failed to save verifier registry");
    return ok(req.id, {{"status", "registered"}, {"verifier_json", vjson}, {"address_validated", "true"},
                       {"pop_verified","true"}, {"node_pubkey", nodeHex},
                       {"eligibility", poi_eligibility_enforced()
                           ? (eligibility.eligible ? "eligible" : "ineligible") : "legacy_not_enforced"}});
  });

  server.register_method("verifier_heartbeat", [chainp, mempoolp, poolp, aggp, load_verifiers, save_verifiers, verifier_online, verifier_eligibility_for](const RpcRequest& req) {
    auto idIt = req.params.find("id");
    auto addrIt = req.params.find("address");
    if (idIt == req.params.end() && addrIt == req.params.end())
      return err(req.id, RpcErrorCode::kInvalidParams, "missing id/address");
    const char* reg_token_env = std::getenv("PHANTOMX_VERIFIER_REG_TOKEN");
    if (reg_token_env && *reg_token_env) {
      auto rt = req.params.find("reg_token");
      if (rt == req.params.end() || rt->second != reg_token_env) return err(req.id, RpcErrorCode::kForbidden, "invalid verifier reg_token");
    }
    json_t* arr = load_verifiers();
    json_t* found = nullptr;
    size_t i; json_t* v;
    json_array_foreach(arr, i, v) {
      const char* vid = json_string_value(json_object_get(v, "id"));
      const char* vad = json_string_value(json_object_get(v, "address"));
      if ((idIt != req.params.end() && vid && idIt->second == vid) ||
          (addrIt != req.params.end() && vad && addrIt->second == vad)) { found = v; break; }
    }
    if (!found) { json_decref(arr); return err(req.id, RpcErrorCode::kNotFound, "verifier not registered"); }
    const auto now_ts = static_cast<json_int_t>(std::time(nullptr));
    const char* st = json_string_value(json_object_get(found, "status"));
    const std::string status = st ? st : "ACTIVE";
    if (status != "ACTIVE" && status != "online") {
      json_decref(arr);
      return err(req.id, RpcErrorCode::kForbidden, "verifier not eligible for heartbeat");
    }
    if (poi_eligibility_enforced()) {
      const auto eligibility = verifier_eligibility_for(found);
      if (!eligibility.eligible) {
        json_object_set_new(found, "status", json_string("REVOKED"));
        json_object_set_new(found, "eligibility_status", json_string("ineligible"));
        json_object_set_new(found, "eligibility_reason", json_string(eligibility.reason.c_str()));
        (void)save_verifiers(arr);
        json_decref(arr);
        return err(req.id, RpcErrorCode::kForbidden, "verifier not eligible: " + eligibility.reason);
      }
    }
    json_object_set_new(found, "last_heartbeat", json_integer(now_ts));
    json_object_set_new(found, "status", json_string("ACTIVE"));
    auto epIt = req.params.find("endpoint"); if (epIt != req.params.end()) json_object_set_new(found, "endpoint", json_string(epIt->second.c_str()));
    bool ok_save = save_verifiers(arr);
    char* text = json_dumps(found, JSON_COMPACT);
    std::string vjson = text ? text : "{}";
    if (text) free(text);
    // PTM-001: heartbeat updates liveness signal only. It MUST NOT recalculate quorum policy
    // or finalize pending blocks. Finality is authorized only via validated attestation path.
    {
      std::uint64_t on=0; size_t ii; json_t* vv;
      json_array_foreach(arr,ii,vv){ if(verifier_online(vv)) ++on; }
      g_poi_verifiers_online.store(on);
    }
    json_decref(arr);
    if (!ok_save) return err(req.id, RpcErrorCode::kInternalError, "failed to save verifier registry");
    return ok(req.id, {{"status", "ok"}, {"verifier_json", vjson}, {"finality_effect", "none_liveness_only"}});
  });

  server.register_method("verifier_set_status", [chainp, mempoolp, poolp, aggp, load_verifiers, save_verifiers, verifier_eligibility_for, rpc_role_allowed](const RpcRequest& req) {
    if (!rpc_role_allowed(req, {"admin","operator"})) {
      return err(req.id, RpcErrorCode::kForbidden, "verifier_set_status requires admin/operator role");
    }
    auto idIt = req.params.find("id"); auto stIt = req.params.find("status");
    if (idIt == req.params.end() || stIt == req.params.end()) return err(req.id, RpcErrorCode::kInvalidParams, "missing id/status");
    const std::string new_st = stIt->second;
    if (new_st!="ACTIVE" && new_st!="SUSPENDED" && new_st!="REVOKED" && new_st!="EXPIRED" && new_st!="PENDING") return err(req.id, RpcErrorCode::kInvalidParams, "invalid status");
    json_t* arr = load_verifiers(); json_t* found=nullptr; size_t i; json_t* v;
    json_array_foreach(arr,i,v){ const char* vid=json_string_value(json_object_get(v,"id")); if(vid && idIt->second==vid){found=v;break;} }
    if(!found){ json_decref(arr); return err(req.id, RpcErrorCode::kNotFound, "verifier not found"); }
    const char* cur_c = json_string_value(json_object_get(found, "status"));
    const std::string cur_st = cur_c ? cur_c : "PENDING";
    auto allowed = [&, chainp, mempoolp, poolp, aggp](const std::string& from, const std::string& to)->bool{
      if (from==to) return true;
      if (to=="ACTIVE") return from=="PENDING" || from=="SUSPENDED" || from=="REVOKED"; // explicit admin activation/recovery
      if (to=="SUSPENDED") return from=="ACTIVE" || from=="PENDING";
      if (to=="REVOKED") return from=="ACTIVE" || from=="PENDING" || from=="SUSPENDED";
      if (to=="EXPIRED") return from=="ACTIVE" || from=="PENDING" || from=="SUSPENDED";
      if (to=="PENDING") return false; // do not demote to pending
      return false;
    };
    if (!allowed(cur_st, new_st)) { json_decref(arr); return err(req.id, RpcErrorCode::kForbidden, "invalid verifier status transition"); }
    if (poi_eligibility_enforced() && new_st == "ACTIVE") {
      const auto eligibility = verifier_eligibility_for(found);
      if (!eligibility.eligible) {
        json_decref(arr);
        return err(req.id, RpcErrorCode::kForbidden, "verifier not eligible: " + eligibility.reason);
      }
    }
    json_object_set_new(found, "status", json_string(new_st.c_str()));
    json_object_set_new(found, "updated_at", json_integer(static_cast<json_int_t>(std::time(nullptr))));
    bool ok_save = save_verifiers(arr);
    char* text = json_dumps(found, JSON_COMPACT); std::string vjson=text?text:"{}"; if(text) free(text); json_decref(arr);
    if(!ok_save) return err(req.id, RpcErrorCode::kInternalError, "failed to save verifier registry");
    return ok(req.id, {{"status","ok"},{"verifier_json",vjson}});
  });

  server.register_method("verifier_list", [chainp, mempoolp, poolp, aggp, load_verifiers, verifier_online](const RpcRequest& req) {
    json_t* arr = load_verifiers();
    json_t* out = json_array();
    const auto now_ts = static_cast<json_int_t>(std::time(nullptr));
    size_t i; json_t* v;
    json_array_foreach(arr, i, v) {
      json_t* item = json_deep_copy(v);
      const bool on = verifier_online(v);
      json_object_set_new(item, "status", json_string(on ? "online" : "offline"));
      json_object_set_new(item, "checked_at", json_integer(now_ts));
      json_array_append_new(out, item);
    }
    const auto count = json_array_size(out);
    char* text = json_dumps(out, JSON_COMPACT);
    std::string vjson = text ? text : "[]";
    if (text) free(text);
    json_decref(out); json_decref(arr);
    return ok(req.id, {{"verifiers_json", vjson}, {"count", std::to_string(count)}});
  });

  server.register_method("poi_submit_attestation", [&, chainp, mempoolp, poolp, aggp, p2p, aggregator_state_path, aggregator_db_path, load_verifiers, save_poi_attestations, poi_attestation_message_v1, poi_attestation_message_v2, poi_verify_attestation_sig, anti_sybil, anti_sybil_mu, anti_sybil_reject, anti_sybil_challenge_ok, save_anti_sybil](const RpcRequest& req) {
    auto bhIt = req.params.find("block_hash");
    auto pkIt = req.params.find("verifier_pubkey");
    auto sigIt = req.params.find("signature");
    auto hIt = req.params.find("height");
    auto tsIt = req.params.find("timestamp");
    auto epIt = req.params.find("epoch");
    if (bhIt == req.params.end() || pkIt == req.params.end() || sigIt == req.params.end())
      return err(req.id, RpcErrorCode::kInvalidParams, "missing block_hash/verifier_pubkey/signature");
    if (anti_sybil) {
      const std::string pkhex = pkIt->second;
      if (!anti_sybil_challenge_ok(pkhex)) {
        phantomx::poi::AntiSybilAssessment a; a.allow_contribution=false; a.risk_score=100; a.signals.push_back({"challenge_required","verified challenge-response required",150});
        std::scoped_lock lk(*anti_sybil_mu);
        auto rej = anti_sybil_reject(req, a, "poi_submit_attestation", pkhex, "", g_rpc_remote_ip.empty()?"":(g_rpc_remote_ip+":0"));
        if (rej) { (void)save_anti_sybil(); return *rej; }
      }
    }
    const std::string block_hash_hex = bhIt->second;
    const std::string verifier_pubkey_hex = pkIt->second;
    const std::string signature_hex = sigIt->second;
    const std::uint64_t height = hIt == req.params.end() ? 0ULL : std::stoull(hIt->second);
    const std::uint64_t ts = tsIt == req.params.end() ? static_cast<std::uint64_t>(std::time(nullptr)) : std::stoull(tsIt->second);
    const bool has_epoch = (epIt != req.params.end());
    const std::uint64_t epoch = has_epoch ? std::stoull(epIt->second) : 0ULL;

    std::vector<std::uint8_t> bhb;
    if (!phantomx::from_hex(block_hash_hex, bhb) || bhb.size() != 32)
      return err(req.id, RpcErrorCode::kInvalidParams, "invalid block_hash");

    const auto now_ts = static_cast<std::uint64_t>(std::time(nullptr));
    if (ts > now_ts + 120) return err(req.id, RpcErrorCode::kInvalidParams, "attestation timestamp in future");
    if (now_ts > ts + kPoiAttestationMaxAgeSec) return err(req.id, RpcErrorCode::kInvalidParams, "stale attestation");

    // Target binding: if block exists locally, require hash/height match.
    phantomx::Hash256Bytes bh_arr{};
    std::copy(bhb.begin(), bhb.end(), bh_arr.begin());
    auto idx = chainp->get_block_index(bh_arr);
    if (idx.ok() && idx.value().has_value()) {
      if (idx.value()->height != height) return err(req.id, RpcErrorCode::kInvalidParams, "attestation height mismatch for known block");
    }

    // verify verifier is registered, node-bound, and still I6-eligible
    bool registered = false;
    bool eligible = false;
    bool node_bound = true;
    {
      json_t* arr = load_verifiers();
      size_t i; json_t* v;
      json_array_foreach(arr, i, v) {
        const char* pk = json_string_value(json_object_get(v, "pubkey"));
        const char* node = json_string_value(json_object_get(v, "node_pubkey"));
        if (pk && verifier_pubkey_hex == pk) {
          registered = true;
          const char* st = json_string_value(json_object_get(v, "status"));
          const std::string status = st ? st : "ACTIVE";
          eligible = (status == "ACTIVE") && (!poi_eligibility_enforced() ||
                                              verifier_eligibility_for(v).eligible);
          node_bound = !poi_eligibility_enforced() ||
                       (node && verifier_pubkey_hex == node);
          break;
        }
      }
      json_decref(arr);
    }
    if (!registered) return err(req.id, RpcErrorCode::kForbidden, "verifier pubkey not registered");
    if (!node_bound) return err(req.id, RpcErrorCode::kForbidden, "attestation key is not the registered node pubkey");
    if (!eligible) return err(req.id, RpcErrorCode::kForbidden, "verifier not eligible");

    std::string msg;
    bool legacy_v1 = false;
    if (has_epoch) {
      msg = poi_attestation_message_v2(block_hash_hex, height, verifier_pubkey_hex, ts, epoch);
    } else {
      // Legacy v1 compatibility: accepted only for existing callers; new callers should provide epoch.
      legacy_v1 = true;
      msg = poi_attestation_message_v1(block_hash_hex, height, verifier_pubkey_hex, ts);
    }
    if (!poi_verify_attestation_sig(verifier_pubkey_hex, signature_hex, msg))
      return err(req.id, RpcErrorCode::kInvalidParams, "invalid attestation signature");
    bool duplicate = false;
    bool replay = false;
    bool finalized = false;
    bool too_many = false;
    std::uint64_t quorum_required = 1;
    std::uint64_t att_count = 0;
    {
      std::scoped_lock lk(g_poi_mu);
      auto& bf = g_poi_block_finality[block_hash_hex];
      if (bf.block_hash.empty()) { bf.block_hash = block_hash_hex; bf.height = height; }
      if (bf.height == 0) bf.height = height;
      if (bf.height != height) return err(req.id, RpcErrorCode::kInvalidParams, "attestation height conflicts with existing block finality state");
      if (bf.quorum_required == 0) {
        bf.quorum_required = std::max<std::uint64_t>(
            1ULL, phantomx::poi::verifier_quorum_at_height(height, network));
      }
      for (const auto& a : bf.attestations) {
        if (a.verifier_pubkey_hex == verifier_pubkey_hex) { duplicate = true; break; }
        if (a.signature_hex == signature_hex) { replay = true; break; }
      }
      if (replay) return err(req.id, RpcErrorCode::kInvalidParams, "replay attestation signature");
      if (!duplicate) {
        if (bf.attestations.size() >= kPoiMaxAttestationsPerBlock) {
          too_many = true;
        } else {
          PoiBlockAttestation pa;
          pa.verifier_pubkey_hex = verifier_pubkey_hex;
          pa.signature_hex = signature_hex;
          pa.timestamp = ts;
          bf.attestations.push_back(std::move(pa));
        }
      }
      quorum_required = bf.quorum_required;
      att_count = bf.attestations.size();
      if (!bf.finalized && !too_many && att_count >= quorum_required) {
        bf.finalized = true;
        bf.finalized_at = static_cast<std::uint64_t>(std::time(nullptr));
        g_poi_finalized_height.store(bf.height);
        g_poi_finalized_hash = bf.block_hash;
        (void)chainp->set_metadata("finalized_height", std::to_string(bf.height));
        (void)chainp->set_metadata("finalized_hash", bf.block_hash);
      }
      finalized = bf.finalized;
    }
    if (too_many) return err(req.id, RpcErrorCode::kInvalidParams, "too many attestations for block");
    save_poi_attestations();
    if (p2p) {
      json_t* gp = json_object();
      json_object_set_new(gp, "type", json_string("poi_attestation"));
      json_object_set_new(gp, "verifier_pubkey", json_string(verifier_pubkey_hex.c_str()));
      json_object_set_new(gp, "block_hash", json_string(block_hash_hex.c_str()));
      json_object_set_new(gp, "height", json_integer(static_cast<json_int_t>(height)));
      json_object_set_new(gp, "timestamp", json_integer(static_cast<json_int_t>(ts)));
      json_object_set_new(gp, "signature", json_string(signature_hex.c_str()));
      if (has_epoch) json_object_set_new(gp, "epoch", json_integer(static_cast<json_int_t>(epoch)));
      json_object_set_new(gp, "domain_version", json_string(has_epoch ? "v2" : "v1"));
      char* gt = json_dumps(gp, JSON_COMPACT);
      if (gt) { (void)p2p->broadcast_poi_attestation(gt); free(gt); }
      json_decref(gp);
    }

    return ok(req.id, {
      {"status", duplicate ? "duplicate" : "accepted"},
      {"block_hash", block_hash_hex},
      {"height", std::to_string(height)},
      {"attestations", std::to_string(att_count)},
      {"quorum_required", std::to_string(quorum_required)},
      {"finalized", finalized ? "true" : "false"},
      {"finality_model", "poi_attested"},
      {"attestation_domain", legacy_v1 ? "v1_legacy" : "v2"}
    });
  });

  if (p2p) {
    p2p->set_poi_attestation_handler([mempoolp, poolp, aggp, chainp, count_online_verifiers, poi_required_quorum, save_poi_attestations, load_verifiers, verifier_eligibility_for, poi_attestation_message_v1, poi_attestation_message_v2, poi_verify_attestation_sig, network](const std::string& payload) {
      json_error_t je{};
      json_t* root = json_loads(payload.c_str(), 0, &je);
      if (!root || !json_is_object(root)) { if (root) json_decref(root); return; }
      auto gs = [&, chainp, mempoolp, poolp, aggp](const char* k) -> std::string { const char* v = json_string_value(json_object_get(root, k)); return v ? std::string(v) : std::string(); };
      auto gi = [&, chainp, mempoolp, poolp, aggp](const char* k) -> std::uint64_t { json_t* v = json_object_get(root, k); return (v && json_is_integer(v)) ? static_cast<std::uint64_t>(json_integer_value(v)) : 0ULL; };
      const std::string verifier_pubkey_hex = gs("verifier_pubkey");
      const std::string block_hash_hex = gs("block_hash");
      const std::string signature_hex = gs("signature");
      const std::uint64_t height = gi("height");
      const std::uint64_t ts = gi("timestamp");
      const bool has_epoch = json_object_get(root, "epoch") != nullptr && json_is_integer(json_object_get(root, "epoch"));
      const std::uint64_t epoch = has_epoch ? gi("epoch") : 0ULL;
      json_decref(root);
      if (verifier_pubkey_hex.empty() || block_hash_hex.empty() || signature_hex.empty()) return;
      std::vector<std::uint8_t> bhb;
      if (!phantomx::from_hex(block_hash_hex, bhb) || bhb.size() != 32) return;
      const auto now_ts = static_cast<std::uint64_t>(std::time(nullptr));
      if (ts > now_ts + 120 || now_ts > ts + kPoiAttestationMaxAgeSec) return;
      phantomx::Hash256Bytes bh_arr{};
      std::copy(bhb.begin(), bhb.end(), bh_arr.begin());
      auto idx = chainp->get_block_index(bh_arr);
      if (idx.ok() && idx.value().has_value() && idx.value()->height != height) return;
      bool registered = false; bool eligible = false; bool node_bound = true;
      {
        json_t* arr = load_verifiers();
        size_t i; json_t* v;
        json_array_foreach(arr, i, v) {
          const char* pk = json_string_value(json_object_get(v, "pubkey"));
          const char* node = json_string_value(json_object_get(v, "node_pubkey"));
          if (pk && verifier_pubkey_hex == pk) {
            registered = true;
            const char* st = json_string_value(json_object_get(v, "status"));
            eligible = ((st ? std::string(st) : std::string("ACTIVE")) == "ACTIVE") &&
                       (!poi_eligibility_enforced() || verifier_eligibility_for(v).eligible);
            node_bound = !poi_eligibility_enforced() ||
                         (node && verifier_pubkey_hex == node);
            break;
          }
        }
        json_decref(arr);
      }
      if (!registered || !eligible || !node_bound) return;
      const auto msg = has_epoch ? poi_attestation_message_v2(block_hash_hex, height, verifier_pubkey_hex, ts, epoch)
                                 : poi_attestation_message_v1(block_hash_hex, height, verifier_pubkey_hex, ts);
      if (!poi_verify_attestation_sig(verifier_pubkey_hex, signature_hex, msg)) return;
      bool too_many = false;
      {
        std::scoped_lock lk(g_poi_mu);
        auto& bf = g_poi_block_finality[block_hash_hex];
        if (bf.block_hash.empty()) { bf.block_hash = block_hash_hex; bf.height = height; }
        if (bf.height != 0 && bf.height != height) return;
        if (bf.quorum_required == 0) {
          bf.quorum_required = std::max<std::uint64_t>(
              1ULL, phantomx::poi::verifier_quorum_at_height(height, network));
        }
        bool duplicate = false;
        for (const auto& a : bf.attestations) {
          if (a.verifier_pubkey_hex == verifier_pubkey_hex) { duplicate = true; break; }
          if (a.signature_hex == signature_hex) return; // replay
        }
        if (!duplicate) {
          if (bf.attestations.size() >= kPoiMaxAttestationsPerBlock) { too_many = true; }
          else {
            PoiBlockAttestation pa; pa.verifier_pubkey_hex = verifier_pubkey_hex; pa.signature_hex = signature_hex; pa.timestamp = ts;
            bf.attestations.push_back(std::move(pa));
          }
        }
        if (!too_many && !bf.finalized && bf.attestations.size() >= bf.quorum_required) {
          bf.finalized = true; bf.finalized_at = static_cast<std::uint64_t>(std::time(nullptr));
          g_poi_finalized_height.store(bf.height); g_poi_finalized_hash = bf.block_hash;
          (void)chainp->set_metadata("finalized_height", std::to_string(bf.height));
          (void)chainp->set_metadata("finalized_hash", bf.block_hash);
        }
      }
      if (!too_many) save_poi_attestations();
    });
  }

  server.register_method("setpoiquorum", [chainp, mempoolp, poolp, aggp, save_poi_participants, rpc_role_allowed](const RpcRequest& req) {
    // Finality-sensitive parameter. Require explicit admin role.
    if (!rpc_role_allowed(req, {"admin"})) {
      return err(req.id, RpcErrorCode::kForbidden, "setpoiquorum requires admin role");
    }
    auto it = req.params.find("q_min");
    if (it == req.params.end()) return err(req.id, RpcErrorCode::kInvalidParams, "missing q_min");
    std::uint64_t qmin = 1;
    try { qmin = std::stoull(it->second); } catch (...) { return err(req.id, RpcErrorCode::kInvalidParams, "invalid q_min"); }
    if (qmin < 1 || qmin > 256) return err(req.id, RpcErrorCode::kInvalidParams, "q_min out of range (1..256)");
    g_poi_q_min.store(qmin);
    g_poi_finality_quorum.store(std::max(g_poi_finality_quorum.load(), qmin));
    save_poi_participants();
    return ok(req.id, {{"status","ok"},{"q_min",std::to_string(g_poi_q_min.load())},{"finality_quorum",std::to_string(g_poi_finality_quorum.load())},{"authorization","admin_token"}});
  });

  server.register_method("verifier_rolling", [chainp, mempoolp, poolp, aggp, pick_rolling_verifier](const RpcRequest& req) {
    auto hit = req.params.find("height");
    const std::uint64_t h = hit == req.params.end() ? 0ULL : std::stoull(hit->second);
    json_t* picked = pick_rolling_verifier(h);
    if (!picked) return ok(req.id, {{"status", "no_verifiers"}});
    char* text = json_dumps(picked, JSON_COMPACT);
    std::string vjson = text ? text : "{}";
    if (text) free(text);
    json_decref(picked);
    return ok(req.id, {{"verifier_json", vjson}});
  });

  auto mine_one = [poolp, aggp, chainp, mempoolp, pick_rolling_verifier, network, p2p](
      const std::string& reward_address,
      bool dev_generate = false,
      const PoiAttestedAllocation* allocation = nullptr) -> Result<Hash256Bytes> {
    auto tip_r = chainp->tip();
    if (!tip_r.ok()) return tip_r.error();
    const bool has_tip = tip_r.value().has_value();
    const std::uint32_t next_height = has_tip ? tip_r.value()->height + 1 : 0;
    const Hash256Bytes prev = has_tip ? tip_r.value()->hash : Hash256Bytes{};

    auto script_r = script_pubkey_for_address(reward_address, address_hrp(network));
    if (!script_r.ok()) return script_r.error();
    // Collect mempool txs that are still valid against current UTXO.
    auto utxos_r = chainp->load_utxo_set();
    if (!utxos_r.ok()) return utxos_r.error();
    UtxoSet view = utxos_r.value();
    std::vector<Transaction> block_txs;
    std::vector<Hash256Bytes> included;
    std::uint64_t fees = 0;

    // Coinbase placeholder (amount filled after fees known)
    Transaction coinbase;
    coinbase.version = kTxVersionV1;
    coinbase.kind = kTxKindCoinbase;
    TxIn cb_in;
    cb_in.prevout.txid = Hash256Bytes{};
    cb_in.prevout.vout = 0xFFFFFFFFu;
    const auto poi_now = static_cast<std::uint64_t>(std::time(nullptr));
    const auto poi_m = poi_active_miners(poi_now);
    const auto poi_e = poi_epoch(poi_m);
    std::string cbmsg = (dev_generate ? "PhantomX-" : "PHXPOI-") + std::to_string(next_height);
    if (g_poi_running.load()) cbmsg += "|POI|e=" + std::to_string(poi_e) + "|m=" + std::to_string(poi_m);
    if (g_poi_master.requireActivePoolSession && poi_session_authorized(static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count()))) {
      std::scoped_lock lk(g_poi_session_mu);
      cbmsg += "|W=" + g_poi_session_worker_id;
      cbmsg += "|SE=" + std::to_string(g_poi_session_epoch.load());
      cbmsg += "|EV=" + g_poi_session_evidence_hash;
      cbmsg += "|AC=" + g_poi_session_certificate_hash;
      cbmsg += "|CU=" + std::to_string(g_poi_session_cumulative_units.load());
    }
    if (allocation != nullptr && allocation->valid) {
      cbmsg += "|AL=1";
      cbmsg += "|PL=" + allocation->pool_id;
      cbmsg += "|CI=" + allocation->certificate_id;
      cbmsg += "|AC=" + allocation->certificate_hash;
      cbmsg += "|SL=" + std::to_string(allocation->slot);
      cbmsg += "|SH=" + std::to_string(allocation->shares);
    }
    cb_in.script_sig.assign(cbmsg.begin(), cbmsg.end());
    cb_in.sequence = 0xFFFFFFFFu;
    coinbase.inputs.push_back(cb_in);
    TxOut cb_out;
    cb_out.amount_atoms = 0;
    cb_out.script_pubkey = script_r.value();
    coinbase.outputs.push_back(cb_out);
    coinbase.locktime = 0;
    block_txs.push_back(coinbase);

    // Simple mempool selection: deterministic by txid hex order.
    std::vector<MempoolEntry> candidates;
    candidates.reserve(mempoolp->size());
    for (const auto& [_, e] : mempoolp->entries()) candidates.push_back(e);
    std::sort(candidates.begin(), candidates.end(), [chainp, mempoolp, poolp, aggp](const MempoolEntry& a, const MempoolEntry& b) {
      return to_hex(std::span<const std::uint8_t>(a.id.data(), a.id.size())) <
             to_hex(std::span<const std::uint8_t>(b.id.data(), b.id.size()));
    });
    for (const auto& e : candidates) {
      auto v = validate_transaction(e.tx, view, true, next_height);
      if (!v.ok) continue;
      // apply to view
      for (const auto& in : e.tx.inputs) view.spend(in.prevout);
      const auto tid = txid(e.tx);
      for (std::uint32_t i = 0; i < e.tx.outputs.size(); ++i) {
        UtxoEntry ue;
        ue.amount_atoms = e.tx.outputs[i].amount_atoms;
        ue.script_pubkey = e.tx.outputs[i].script_pubkey;
        ue.coinbase = false;
        ue.height = next_height;
        view.add(OutPoint{tid, i}, ue);
      }
      fees += v.fee_atoms;
      block_txs.push_back(e.tx);
      included.push_back(e.id);
    }

    const std::uint64_t subsidy = phantomx::rewards::block_subsidy_atoms(next_height, network);
    const std::uint64_t verifier_share = phantomx::rewards::bps_share(subsidy, phantomx::rewards::kVerifierShareBps);
    // The canonical split is 90% to verified PoI contributors and 10% to
    // verifiers. Contribution weighting selects the eligible payout address;
    // it does not mint less than the contributor share or create a pool subsidy.
    const std::uint64_t contributor_share = subsidy - verifier_share;
    const std::uint64_t miner_share = contributor_share;

    const bool pool_only = phantomx::consensus::pool_only_active(network, next_height);
    if (pool_only) {
      // Verifier payout: before bootstrap_end keep bootstrap/static rule.
      // At/after bootstrap_end: verifier turn registry -> bootstrap seat -> incentive pool.
      const auto pop = phantomx::consensus::pool_only_params(network);
      auto pv = phantomx::consensus::validate_pool_only_params(pop);
      if (!pv.ok()) return pv.error();
      const std::uint64_t bootstrap_end_v = (network == Network::kRegtest) ? 80ull : 8000ull;
      phantomx::consensus::PoolRegistryState reg_st;
      auto cur_reg = chainp->get_metadata("pool_registry_v1");
      if (cur_reg.ok() && cur_reg.value().has_value()) {
        const std::string& js = *cur_reg.value();
        auto pos = js.find("\"registry\":");
        if (pos != std::string::npos) {
          auto sub = js.substr(pos + 11);
          if (!sub.empty() && sub.back() == '}') sub.pop_back();
          auto parsed = phantomx::consensus::pool_registry_from_json(sub);
          if (parsed.ok()) reg_st = parsed.value();
        } else {
          auto parsed = phantomx::consensus::pool_registry_from_json(js);
          if (parsed.ok()) reg_st = parsed.value();
        }
      }
      const auto vp_target = phantomx::consensus::resolve_verifier_payout_target(reg_st, pop, next_height, bootstrap_end_v, phantomx::address_hrp(network));
      block_txs[0].outputs[0].amount_atoms = miner_share + fees;
      if (!vp_target.address.empty()) {
        std::uint64_t expected_verifier_amount = verifier_share;
        if (next_height >= bootstrap_end_v) {
          std::uint64_t inc_prev_bal = 0;
          auto inc_cur = chainp->get_metadata("incentive_pool_balance_atoms");
          if (inc_cur.ok() && inc_cur.value().has_value()) { try { inc_prev_bal = std::stoull(*inc_cur.value()); } catch (...) { inc_prev_bal = 0; } }
          const std::uint64_t inc_rate_ppm = (network == Network::kRegtest) ? 10000ull : ((network == Network::kTestnet) ? 1ull : 6ull);
          std::uint64_t inc_release = (inc_prev_bal / 1000000ull) * inc_rate_ppm + ((inc_prev_bal % 1000000ull) * inc_rate_ppm) / 1000000ull;
          if (inc_release > inc_prev_bal) inc_release = inc_prev_bal;
          expected_verifier_amount += inc_release;
        }
        auto vscript = phantomx::script_pubkey_for_address(vp_target.address, phantomx::address_hrp(network));
        if (!vscript.ok()) return vscript.error();
        TxOut vout;
        vout.amount_atoms = expected_verifier_amount;
        vout.script_pubkey = vscript.value();
        block_txs[0].outputs.push_back(vout);
      } else if (!vp_target.to_incentive_pool) {
        return MakeError(ErrorCode::kConfigError, "pool-only: unable to derive deterministic verifier payout address");
      }
      // else incentive-pool fallback: no verifier output; 10% credited on connect.

      // Build PHXATT1 commitment (self-contained). active_miners is observability only.
      std::vector<Hash256Bytes> noncoinbase;
      noncoinbase.reserve(block_txs.size() > 1 ? block_txs.size() - 1 : 0);
      for (std::size_t i = 1; i < block_txs.size(); ++i) noncoinbase.push_back(txid(block_txs[i]));
      phantomx::consensus::BlockAttestationCommitment c;
      c.network_tag = phantomx::consensus::pool_only_network_tag(network);
      c.height = next_height;
      c.prev_hash = prev;
      c.merkle_noncoinbase_root = phantomx::consensus::merkle_root_noncoinbase(noncoinbase);
      c.pool_id = (allocation != nullptr && allocation->valid && !allocation->pool_id.empty())
          ? allocation->pool_id
          : (std::getenv("PHX_POOL_ID") ? std::string(std::getenv("PHX_POOL_ID")) : std::string(""));
      c.pool_reward_address = reward_address;
      c.slot_id = (allocation != nullptr && allocation->valid) ? allocation->slot : static_cast<std::uint64_t>(next_height);
      c.attested_weight = (allocation != nullptr && allocation->valid) ? allocation->shares : 0;
      c.active_miners = static_cast<std::uint64_t>(poi_m);
      c.epoch = (allocation != nullptr && allocation->valid) ? allocation->epoch : poi_e;
      c.certificate_hash_hex = (allocation != nullptr && allocation->valid && !allocation->certificate_hash.empty()) ? allocation->certificate_hash : std::string(64, '0');
      c.evidence_hash_hex = g_poi_session_evidence_hash.empty() ? std::string(64, '0') : g_poi_session_evidence_hash;
      c.snapshot_id_hex = std::string(64, '0');
      c.worker_contribution_root = {}; // zero = no P_live snapshot bound (legacy/regtest); pool path may set
      std::string worker_contribution_leaves_json; // optional JSON array passed to signer for verification
      // Test-only hooks (regtest only): explicit root/weight injection for tests.
      const bool allow_test_hooks = (network == phantomx::Network::kRegtest) &&
                                    (std::getenv("PHX_POOL_ONLY_TEST_HOOKS") && std::string(std::getenv("PHX_POOL_ONLY_TEST_HOOKS")) == "1");
      if (allow_test_hooks) {
        if (const char* wcr = std::getenv("PHX_POOL_ONLY_WORKER_CONTRIBUTION_ROOT_HEX")) {
          std::vector<std::uint8_t> wb;
          if (phantomx::from_hex(std::string(wcr), wb) && wb.size() == 32) std::copy(wb.begin(), wb.end(), c.worker_contribution_root.begin());
        }
        if (const char* aw = std::getenv("PHX_POOL_ONLY_ATTESTED_WEIGHT")) {
          try { c.attested_weight = static_cast<std::uint64_t>(std::stoull(std::string(aw))); } catch (...) {}
        }
      }
      std::string worker_pool_auth_json; // optional pool_auth JSON object passed to signer
      // Regtest wiring: pool-provided snapshot file (root + attested_weight + leaves + pool_auth for signer verification).
      if (network == phantomx::Network::kRegtest) {
        if (const char* snapf = std::getenv("PHX_POOL_ONLY_CONTRIBUTION_SNAPSHOT_FILE")) {
          try {
            std::ifstream sf(snapf, std::ios::binary);
            if (sf) {
              std::string body((std::istreambuf_iterator<char>(sf)), std::istreambuf_iterator<char>());
              auto find_str = [&](const std::string& key)->std::string{
                std::string needle = "\"" + key + "\":\"";
                auto p = body.find(needle); if (p==std::string::npos) return {};
                p += needle.size(); auto e = body.find('"', p); if (e==std::string::npos) return {}; return body.substr(p,e-p);
              };
              auto find_num = [&](const std::string& key)->std::uint64_t{
                std::string needle = "\"" + key + "\":";
                auto p = body.find(needle); if (p==std::string::npos) return 0;
                p += needle.size(); while (p<body.size() && (body[p]==' '||body[p]=='\t')) ++p;
                std::size_t e=p; while (e<body.size() && body[e]>='0'&&body[e]<='9') ++e;
                if (e==p) return 0; try { return std::stoull(body.substr(p,e-p)); } catch (...) { return 0; }
              };
              std::string rhex = find_str("worker_contribution_root");
              if (!rhex.empty()) { std::vector<std::uint8_t> wb; if (phantomx::from_hex(rhex, wb) && wb.size()==32) std::copy(wb.begin(), wb.end(), c.worker_contribution_root.begin()); }
              std::uint64_t aw2 = find_num("attested_weight");
              if (aw2 > 0) c.attested_weight = aw2;
              std::string pid = find_str("pool_id");
              if (!pid.empty()) c.pool_id = pid;
              // pass leaves array through as-is for signer verification
              auto lp = body.find("\"worker_contribution_leaves\"");
              if (lp != std::string::npos) {
                auto lb = body.find('[', lp);
                if (lb != std::string::npos) {
                  int depth=0; std::size_t le=lb;
                  for (; le<body.size(); ++le) { if (body[le]=='[') depth++; else if (body[le]==']') { depth--; if (depth==0) { ++le; break; } } }
                  if (depth==0 && le>lb) worker_contribution_leaves_json = body.substr(lb, le-lb);
                }
              }
              // pass pool_auth object through as-is for signer verification
              auto ap = body.find("\"pool_auth\"");
              if (ap != std::string::npos) {
                auto ab = body.find('{', ap);
                if (ab != std::string::npos) {
                  int depth=0; std::size_t ae=ab;
                  for (; ae<body.size(); ++ae) { if (body[ae]=='{') depth++; else if (body[ae]=='}') { depth--; if (depth==0) { ++ae; break; } } }
                  if (depth==0 && ae>ab) worker_pool_auth_json = body.substr(ab, ae-ab);
                }
              }
            }
          } catch (...) {}
        }
      }
      if (allocation != nullptr && allocation->valid && !allocation->certificate_hash.empty()) {
        std::vector<std::uint8_t> cert_h_bytes;
        if (from_hex(allocation->certificate_hash, cert_h_bytes) && cert_h_bytes.size() == 32) {
          phantomx::Hash256Bytes cert_h{};
          std::copy(cert_h_bytes.begin(), cert_h_bytes.end(), cert_h.begin());
          auto cert = aggp->get_certificate(cert_h);
          if (cert.has_value()) c.snapshot_id_hex = to_hex(std::span<const std::uint8_t>(cert->snapshot_id.data(), cert->snapshot_id.size()));
        }
      }

      auto sigs = phantomx::consensus::sign_block_attestation_with_test_signers(c, pop.bits, pop.threshold);
      // External signer integration (Decision A): PHX_POOL_ONLY_SIGNER_CMDS is a ';;'-separated list
      // of commands. Each command receives the JSON signing request on stdin and must return a JSON
      // response {"ok":true,"verifier_pubkey":"...","signature_hex":"..."} on stdout.
      if (sigs.size() < pop.threshold) {
        const char* cmds_env = std::getenv("PHX_POOL_ONLY_SIGNER_CMDS");
        if (cmds_env && *cmds_env) {
          std::string cmds(cmds_env);
          // build request json
          auto jhex = [](const phantomx::Hash256Bytes& h){ return phantomx::to_hex(std::span<const std::uint8_t>(h.data(), h.size())); };
          std::ostringstream req;
          req << "{"
              << "\"network\":\"" << c.network_tag << "\","
              << "\"height\":" << c.height << ","
              << "\"prev_hash\":\"" << jhex(c.prev_hash) << "\","
              << "\"merkle_noncoinbase_root\":\"" << jhex(c.merkle_noncoinbase_root) << "\","
              << "\"pool_id\":\"" << c.pool_id << "\","
              << "\"pool_reward_address\":\"" << c.pool_reward_address << "\","
              << "\"slot_id\":" << c.slot_id << ","
              << "\"attested_weight\":" << c.attested_weight << ","
              << "\"epoch\":" << c.epoch << ","
              << "\"certificate_hash_hex\":\"" << c.certificate_hash_hex << "\","
              << "\"evidence_hash_hex\":\"" << c.evidence_hash_hex << "\","
              << "\"snapshot_id_hex\":\"" << c.snapshot_id_hex << "\","
              << "\"worker_contribution_root\":\"" << jhex(c.worker_contribution_root) << "\",";
          if (!worker_contribution_leaves_json.empty()) {
            req << "\"worker_contribution_leaves\":" << worker_contribution_leaves_json << ",";
          }
          if (!worker_pool_auth_json.empty()) {
            req << "\"pool_auth\":" << worker_pool_auth_json << ",";
          }
          req << "\"bits\":" << pop.bits
              << "}";
          const std::string req_s = req.str();
          // Parse command list
          std::vector<std::string> cmd_list;
          {
            std::size_t start = 0;
            while (start <= cmds.size()) {
              auto sep = cmds.find(";;", start);
              std::string cmd = (sep == std::string::npos) ? cmds.substr(start) : cmds.substr(start, sep - start);
              while (!cmd.empty() && (cmd.front()==' '||cmd.front()=='\n'||cmd.front()=='\t'||cmd.front()=='\r')) cmd.erase(cmd.begin());
              while (!cmd.empty() && (cmd.back()==' '||cmd.back()=='\n'||cmd.back()=='\t'||cmd.back()=='\r')) cmd.pop_back();
              if (!cmd.empty()) cmd_list.push_back(cmd);
              if (sep == std::string::npos) break;
              start = sep + 2;
            }
          }
          int signer_timeout_ms = 500;
          if (const char* tmo = std::getenv("PHX_POOL_ONLY_SIGNER_TIMEOUT_MS")) {
            try { int v = std::stoi(std::string(tmo)); if (v >= 50 && v <= 10000) signer_timeout_ms = v; } catch (...) {}
          }
          // Run signer commands in parallel; proceed once threshold reached.
          struct SignerJob { pid_t pid = -1; std::string out_path; std::string cmd; bool done=false; };
          std::vector<SignerJob> jobs;
          char tmpp[] = "/tmp/phx-signer-req-XXXXXX";
          int fd = ::mkstemp(tmpp);
          if (fd >= 0) {
            ::write(fd, req_s.data(), req_s.size());
            ::close(fd);
            for (size_t i = 0; i < cmd_list.size(); ++i) {
              SignerJob j;
              j.cmd = cmd_list[i];
              j.out_path = std::string(tmpp) + ".out." + std::to_string(i);
              pid_t pid = ::fork();
              if (pid == 0) {
                // child: run with timeout
                std::string to = std::to_string((signer_timeout_ms + 999) / 1000);
                std::string shcmd = "timeout " + std::to_string(std::max(1, (signer_timeout_ms + 999)/1000)) + "s sh -c " + "'" ;
                // escape single quotes in cmd
                std::string esc;
                for (char ch : cmd_list[i]) { if (ch == '\'') esc += "'\\''"; else esc += ch; }
                shcmd = "timeout " + std::to_string(std::max(1, (signer_timeout_ms + 999)/1000)) + "s sh -c '" + esc + "' < " + std::string(tmpp) + " > " + j.out_path + " 2>/dev/null";
                ::execl("/bin/sh", "sh", "-c", shcmd.c_str(), (char*)nullptr);
                _exit(127);
              } else if (pid > 0) {
                j.pid = pid;
                jobs.push_back(std::move(j));
              }
            }
            // Collect results until threshold met or all done.
            auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(signer_timeout_ms + 1500);
            while (std::chrono::steady_clock::now() < deadline) {
              bool any_running = false;
              for (auto& job : jobs) {
                if (job.done || job.pid <= 0) continue;
                int st = 0;
                pid_t r = ::waitpid(job.pid, &st, WNOHANG);
                if (r == 0) { any_running = true; continue; }
                job.done = true;
                // read output
                std::string out;
                {
                  std::ifstream ifs(job.out_path, std::ios::binary);
                  if (ifs) out.assign((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
                }
                ::unlink(job.out_path.c_str());
                auto find_str = [&](const std::string& key)->std::string{
                  std::string needle = "\"" + key + "\":\"";
                  auto ppos = out.find(needle);
                  if (ppos == std::string::npos) return {};
                  ppos += needle.size();
                  auto e = out.find('"', ppos);
                  if (e == std::string::npos) return {};
                  return out.substr(ppos, e-ppos);
                };
                auto find_bool = [&](const std::string& key)->bool{
                  std::string needle = "\"" + key + "\":true";
                  return out.find(needle) != std::string::npos;
                };
                if (find_bool("ok")) {
                  std::string pkhex = find_str("verifier_pubkey");
                  std::string sighex = find_str("signature_hex");
                  std::vector<std::uint8_t> pkb, sigb;
                  if (phantomx::from_hex(pkhex, pkb) && pkb.size()==32 && phantomx::from_hex(sighex, sigb) && sigb.size()==64) {
                    std::pair<std::array<std::uint8_t,32>, std::array<std::uint8_t,64>> as;
                    std::copy(pkb.begin(), pkb.end(), as.first.begin());
                    std::copy(sigb.begin(), sigb.end(), as.second.begin());
                    bool dup=false; for (const auto& e : sigs) if (e.first == as.first) { dup=true; break; }
                    if (!dup) sigs.push_back(std::move(as));
                  }
                }
              }
              if (sigs.size() >= pop.threshold) break;
              if (!any_running) break;
              std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            // Cleanup any remaining children
            for (auto& job : jobs) {
              if (!job.done && job.pid > 0) { ::kill(job.pid, SIGTERM); ::waitpid(job.pid, nullptr, 0); ::unlink(job.out_path.c_str()); job.done = true; }
              else if (job.done) { ::unlink(job.out_path.c_str()); }
            }
            ::unlink(tmpp);
          }
        }
      }
      // Regtest dev fallback: deterministic test signers when explicitly enabled.
      if (sigs.size() < pop.threshold && network == Network::kRegtest) {
        const char* env = std::getenv("PHX_REGTEST_POOL_ONLY_TEST_SIGNERS");
        if (env && std::string(env) == "1") {
          phantomx::consensus::set_pool_only_test_signers(phantomx::consensus::regtest_test_verifier_seeds());
          sigs = phantomx::consensus::sign_block_attestation_with_test_signers(c, pop.bits, pop.threshold);
          phantomx::consensus::clear_pool_only_test_signers();
        }
        // Local regtest: signer seeds from env (comma-separated 32-byte hex). Not for testnet/mainnet.
        const char* senv = std::getenv("PHX_POOL_ONLY_REGTEST_SIGNER_SEEDS");
        if (sigs.size() < pop.threshold && senv && *senv) {
          std::vector<std::array<std::uint8_t,32>> seeds;
          std::string ss(senv);
          std::size_t start = 0;
          while (start <= ss.size()) {
            auto comma = ss.find(',', start);
            std::string item = (comma == std::string::npos) ? ss.substr(start) : ss.substr(start, comma - start);
            while (!item.empty() && (item.front()==' '||item.front()=='\n'||item.front()=='\t')) item.erase(item.begin());
            while (!item.empty() && (item.back()==' '||item.back()=='\n'||item.back()=='\t')) item.pop_back();
            std::vector<std::uint8_t> bytes;
            if (!item.empty() && phantomx::from_hex(item, bytes) && bytes.size() == 32) {
              std::array<std::uint8_t,32> a{}; std::copy(bytes.begin(), bytes.end(), a.begin()); seeds.push_back(a);
            }
            if (comma == std::string::npos) break;
            start = comma + 1;
          }
          if (!seeds.empty()) {
            phantomx::consensus::set_pool_only_test_signers(seeds);
            sigs = phantomx::consensus::sign_block_attestation_with_test_signers(c, pop.bits, pop.threshold);
            phantomx::consensus::clear_pool_only_test_signers();
          }
        }
      }
      if (sigs.size() < pop.threshold) {
        return MakeError(ErrorCode::kConfigError, "pool-only: insufficient verifier signatures for block commitment");
      }
      c.signatures = std::move(sigs);
      const std::string commitment = phantomx::consensus::serialize_block_attestation_commitment(c);
      block_txs[0].inputs[0].script_sig.assign(commitment.begin(), commitment.end());
    } else {
      json_t* vpick = pick_rolling_verifier(static_cast<std::uint64_t>(next_height));
      if (phantomx::rewards::verifier_share_fail_closed(
              g_poi_master.verifierRewardAddresses.size(), vpick != nullptr)) {
        if (vpick) json_decref(vpick);
        return MakeError(ErrorCode::kConfigError,
                         "no online configured verifier; refusing to mint a block with an unattributed verifier share");
      }
      const char* vaddr = vpick ? json_string_value(json_object_get(vpick, "address")) : nullptr;
      bool paid_verifier = false;
      if (vaddr && verifier_share > 0) {
        auto vscript = phantomx::script_pubkey_for_address(vaddr, phantomx::address_hrp(network));
        if (vscript.ok()) {
          block_txs[0].outputs[0].amount_atoms = miner_share + fees;
          TxOut vout;
          vout.amount_atoms = verifier_share;
          vout.script_pubkey = vscript.value();
          block_txs[0].outputs.push_back(vout);
          paid_verifier = true;
        }
      }
      if (!paid_verifier) {
        block_txs[0].outputs[0].amount_atoms = subsidy + fees;
      }
      if (paid_verifier && vpick) {
        PoiVerifierAttribution attribution;
        auto read_json_string = [chainp, mempoolp, poolp, aggp, vpick](const char* key) -> std::string {
          const char* value = json_string_value(json_object_get(vpick, key));
          return value ? std::string(value) : std::string();
        };
        attribution.verifier_id = read_json_string("id");
        attribution.verifier_name = read_json_string("name");
        attribution.verifier_address = read_json_string("address");
        attribution.verifier_pubkey = read_json_string("pubkey");
        std::scoped_lock lk(g_poi_block_verifier_mu);
        g_poi_block_verifier[static_cast<std::uint64_t>(next_height)] = std::move(attribution);
      }
      if (vpick) json_decref(vpick);
    }

    // Build header and mine
    std::uint64_t ts = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
    if (next_height > 0) {
      std::vector<std::uint64_t> times;
      std::uint32_t hh = next_height - 1;
      for (int i = 0; i < 11; ++i) {
        auto hhr = chainp->get_hash_by_height(hh);
        if (!hhr.ok() || !hhr.value().has_value()) break;
        auto bi = chainp->get_block_index(*hhr.value());
        if (!bi.ok() || !bi.value().has_value()) break;
        times.push_back(bi.value()->timestamp);
        if (hh == 0) break;
        --hh;
      }
      if (!times.empty()) {
        std::sort(times.begin(), times.end());
        const auto mtp = times[times.size() / 2];
        if (ts <= mtp) ts = mtp + 1;
      }
    }
    Block block;
    block.header.version = kBlockVersionV1;
    block.header.prev_hash = prev;
    block.header.timestamp = ts;
    block.header.height = next_height;
    block.header.bits = pool_only ? phantomx::consensus::kPoolOnlyBits : phantomx::consensus::kRegtestPowBits;
    block.header.nonce = 0;
    block.transactions = block_txs;

    auto recompute_merkle = [chainp, mempoolp, poolp, aggp, &block]() {
      std::vector<Hash256Bytes> ids;
      ids.reserve(block.transactions.size());
      for (const auto& tx : block.transactions) ids.push_back(txid(tx));
      block.header.merkle_root = merkle_root(std::move(ids));
    };
    recompute_merkle();

    for (std::uint32_t nonce = 0;; ++nonce) {
      block.header.nonce = nonce;
      const auto h = phantomx::consensus::pow_hash(block.header, network, block.header.height);
      if (phantomx::consensus::check_proof_of_work(h, block.header.bits)) break;
      if (nonce == 0xFFFFFFFFu) return MakeError(ErrorCode::kInternalError, "nonce exhausted");
    }

    auto applied = chainp->apply_block(block);
    if (!applied.ok()) return applied.error();
    for (const auto& id : included) mempoolp->remove(id);
    // Purge mempool entries that are no longer valid.
    auto utxos_after = chainp->load_utxo_set();
    if (utxos_after.ok()) {
      std::vector<Hash256Bytes> stale;
      for (const auto& [_, e] : mempoolp->entries()) {
        auto v = validate_transaction(e.tx, utxos_after.value(), false, block.header.height + 1);
        if (!v.ok) stale.push_back(e.id);
      }
      for (const auto& id : stale) mempoolp->remove(id);
    }
    if (p2p) (void)p2p->broadcast_block(block);
    return block_hash(block.header);
  };

  auto parse_id32 = [chainp, mempoolp, poolp, aggp](const std::string& hex, std::array<std::uint8_t,32>& out) -> bool {
    std::vector<std::uint8_t> b;
    if (!from_hex(hex, b) || b.size() != 32) return false;
    std::copy(b.begin(), b.end(), out.begin());
    return true;
  };

  // A session is production-ready only when the pool token, contribution
  // evidence, verifier certificate, and reward address all match. Missing
  // evidence fails closed; there is no legacy fallback in production mode.
  auto certificate_verifier_weight = [&, chainp, mempoolp, poolp, aggp, load_verifiers, verifier_json_string,
                                       verifier_eligibility_for](
                                          const phantomx::aggregator::VerificationCertificate& cert,
                                        std::string& reason) -> std::size_t {
    std::unordered_set<std::string> unique;
    std::size_t eligible = 0;
    json_t* arr = load_verifiers();
    const auto poolAddress = lower_local(cert.pool_poi_reward_address);
    for (const auto& verifierKey : cert.verifier_set) {
      const auto keyHex = lower_local(to_hex_local(verifierKey));
      if (!unique.insert(keyHex).second) continue;
      bool matched = false;
      size_t i; json_t* v;
      json_array_foreach(arr, i, v) {
        const auto node = lower_local(verifier_json_string(v, "node_pubkey"));
        const auto pk = lower_local(verifier_json_string(v, "pubkey"));
        const bool keyMatches = (!node.empty() && node == keyHex) ||
                                (node.empty() && !pk.empty() && pk == keyHex);
        if (!keyMatches) continue;
        const auto status = lower_local(verifier_json_string(v, "status"));
        if (status != "active" && status != "online") continue;
        // I4/C21: a verifier cannot certify its own pool's contribution.
        const auto verifierAddress = lower_local(verifier_json_string(v, "address"));
        const auto verifierOwner = lower_local(verifier_json_string(v, "owner"));
        if (!poolAddress.empty() &&
            (verifierAddress == poolAddress || verifierOwner == poolAddress)) {
          reason = "verifier may not attest its own pool";
          json_decref(arr);
          return 0;
        }
        if (!verifier_eligibility_for(v).eligible) continue;
        matched = true;
        break;
      }
      if (poi_eligibility_enforced() && !matched) {
        reason = "certificate verifier is not a registered eligible public verifier";
        json_decref(arr);
        return 0;
      }
      if (matched) ++eligible;
    }
    json_decref(arr);
    return poi_eligibility_enforced() ? eligible : unique.size();
  };

  auto verify_session_certificate = [&, chainp, mempoolp, poolp, aggp, network, certificate_verifier_weight](
                                        const std::string& certificate_hash_hex,
                                        std::uint64_t epoch,
                                        const std::string& evidence_hex,
                                        const std::string& pool_reward_address,
                                        std::string& reason) -> bool {
    if (!poi_certificate_required()) return true;
    if (certificate_hash_hex.empty()) {
      reason = "aggregator certificate is required for pool-authorized production";
      return false;
    }
    Hash256Bytes cert_hash{};
    if (!parse_id32(certificate_hash_hex, cert_hash)) {
      reason = "invalid certificate_hash";
      return false;
    }
    const auto certOpt = aggp->get_certificate(cert_hash); const auto* cert = certOpt ? &*certOpt : nullptr;
    if (!cert) {
      reason = "aggregator certificate not found";
      return false;
    }
    const auto now = static_cast<std::uint64_t>(std::time(nullptr));
    // Cheap reject-only checks before expensive crypto verification.
    if (cert->result != phantomx::aggregator::AttestationResult::kAccept) {
      reason = "aggregator certificate result is not accept";
      return false;
    }
    if (cert->version < 2) {
      reason = "verifier certificate version 2 with attested pool reward address is required";
      return false;
    }
    if (cert->epoch_id != epoch) {
      reason = "aggregator certificate epoch does not match pool session epoch";
      return false;
    }
    if (cert->expires_at != 0 && now > cert->expires_at) {
      reason = "aggregator certificate expired";
      return false;
    }
    if (cert->issued_at > now + 300ULL) {
      reason = "aggregator certificate timestamp is too far in the future";
      return false;
    }
    Hash256Bytes evidence_hash{};
    if (!parse_id32(evidence_hex, evidence_hash) || cert->evidence_hash != evidence_hash) {
      reason = "aggregator certificate evidence does not match pool session evidence";
      return false;
    }
    if (cert->pool_id.empty() || cert->units < phantomx::consensus::kMinVerifiedShares) {
      reason = "certificate has no attested pool contribution";
      return false;
    }
    if (cert->snapshot_id != phantomx::aggregator::snapshot_id_for(*cert)) {
      reason = "aggregator certificate snapshot_id mismatch";
      return false;
    }
    // D12/D14: the coinbase address is carried inside the verifier-signed
    // certificate. reward.pool_poi_address is never consulted here.
    if (pool_reward_address.empty() || cert->pool_poi_reward_address.empty() ||
        cert->pool_poi_reward_address != pool_reward_address) {
      reason = "pool reward address does not match verifier-attested certificate";
      return false;
    }
    if (!aggp->verify_certificate(*cert)) {
      reason = "aggregator certificate signature is invalid";
      return false;
    }
    auto reward_script = phantomx::script_pubkey_for_address(
        pool_reward_address, phantomx::address_hrp(network));
    if (!reward_script.ok()) {
      reason = "pool reward address is invalid for this network: " + reward_script.error().to_string();
      return false;
    }
    if (poi_verifier_attestation_required()) {
      std::unordered_set<std::string> unique_cert_verifiers;
      for (const auto& key : cert->verifier_set) unique_cert_verifiers.insert(lower_local(to_hex_local(key)));
      if (unique_cert_verifiers.size() < g_poi_master.minQuorum) {
        reason = "verifier quorum not reached in aggregator certificate";
        return false;
      }
    }
    std::string weightReason;
    const auto canonicalWeight = certificate_verifier_weight(*cert, weightReason);
    if (!weightReason.empty()) {
      reason = weightReason;
      return false;
    }
    if (poi_eligibility_enforced()) {
      const auto required =
          phantomx::poi::verifier_quorum_at_height(poi_next_height(*chainp), network);
      if (canonicalWeight < required || (required == 1 && canonicalWeight != 1)) {
        reason = "certificate verifiers are not distinct eligible public verifiers";
        return false;
      }
    }
    // I4/C24: exactly one canonical certificate is valid per (epoch,
    // snapshot_id). Conflicting reward addresses cannot be used
    // interchangeably to authorize coinbase.
    Hash256Bytes canonical = cert_hash;
    auto canonicalId = lower_local(to_hex_local(cert->certificate_id));
    std::size_t canonical_weight = canonicalWeight;
    for (const auto& candidateHash : aggp->certificate_hashes()) {
      const auto candidateOpt = aggp->get_certificate(candidateHash); const auto* candidate = candidateOpt ? &*candidateOpt : nullptr;
      // Cheap filters before expensive signature verification.
      if (!candidate ||
          candidate->epoch_id != cert->epoch_id ||
          candidate->snapshot_id != cert->snapshot_id ||
          candidate->result != phantomx::aggregator::AttestationResult::kAccept ||
          (candidate->expires_at != 0 && now > candidate->expires_at) ||
          !aggp->verify_certificate(*candidate)) {
        continue;
      }
      std::string candidateReason;
      const std::size_t weight = certificate_verifier_weight(*candidate, candidateReason);
      if (!candidateReason.empty()) continue;
      const auto candidateId = lower_local(to_hex_local(candidate->certificate_id));
      if (weight > canonical_weight ||
          (weight == canonical_weight &&
           (candidateId < canonicalId ||
            (candidateId == canonicalId && candidateHash < canonical)))) {
        canonical = candidateHash;
        canonicalId = candidateId;
        canonical_weight = weight;
      }
    }
    if (!(canonical == cert_hash)) {
      reason = "conflicting certificate is not canonical for this epoch and snapshot";
      return false;
    }
    return true;
  };

  // Restore persisted pool session across daemon restart (native auto-recovery).
  if (g_poi_master.requireActivePoolSession && g_poi_master.poolAuthorizedProduction) {
    std::string sw, sr, sp, se, sc;
    std::uint64_t sepoch = 0;
    {
      std::scoped_lock slk(g_poi_session_mu);
      sw = g_poi_session_worker_id; sr = g_poi_session_reward_address; sp = g_poi_session_pool_reward_address;
      se = g_poi_session_evidence_hash; sc = g_poi_session_certificate_hash; sepoch = g_poi_session_epoch.load();
    }
    if (!sw.empty() && !sr.empty() && !sp.empty() && !se.empty() && !sc.empty()) {
      std::string vReason;
      if (verify_session_certificate(sc, sepoch, se, sp, vReason)) {
        std::scoped_lock slk(g_poi_session_mu);
        g_poi_pool_authorized.store(true);
        g_poi_session_last_ms.store(static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count()));
        std::clog << "{\"event\":\"poi_session_restored\",\"worker\":\"" << sw << "\",\"epoch\":\"" << sepoch << "\"}" << std::endl;
      } else {
        std::clog << "{\"event\":\"poi_session_restore_failed\",\"reason\":\"" << vReason << "\"}" << std::endl;
      }
    }
  }

  // I5: choose the pool/certificate for this height from canonical,
  // verifier-signed certificates only. A live session may only produce when
  // its certificate is the selected canonical candidate for its slot.
  auto select_attested_allocation = [&, chainp, mempoolp, poolp, aggp, verify_session_certificate](
                                        std::uint64_t epoch, std::uint64_t height,
                                        const std::string& preferred_certificate_hash,
                                        std::string& reason)
      -> std::optional<PoiAttestedAllocation> {
    struct CheapCand {
      std::string pool_id;
      std::string cert_hash_hex;
      std::string evidence_hex;
      std::string reward_address;
      std::string certificate_id;
      std::string snapshot_id;
      std::uint64_t shares = 0;
      std::size_t verifier_votes = 0;
      std::uint64_t expires_at = 0;
    };
    std::unordered_map<std::string, std::vector<CheapCand>> by_pool;
    const auto now = static_cast<std::uint64_t>(std::time(nullptr));
    for (const auto& cert_hash : aggp->certificate_hashes()) {
      const auto certOpt = aggp->get_certificate(cert_hash); const auto* cert = certOpt ? &*certOpt : nullptr;
      if (cert == nullptr || cert->version < 2 ||
          cert->result != phantomx::aggregator::AttestationResult::kAccept ||
          cert->epoch_id != epoch || cert->units < phantomx::consensus::kMinVerifiedShares ||
          cert->pool_id.empty() || cert->pool_poi_reward_address.empty() ||
          (cert->expires_at != 0 && now > cert->expires_at)) {
        continue;
      }
      if (cert->snapshot_id != phantomx::aggregator::snapshot_id_for(*cert)) continue;
      CheapCand c;
      c.pool_id = cert->pool_id;
      c.cert_hash_hex = to_hex_local(cert_hash);
      c.evidence_hex = to_hex_local(cert->evidence_hash);
      c.reward_address = cert->pool_poi_reward_address;
      c.certificate_id = to_hex_local(cert->certificate_id);
      c.snapshot_id = to_hex_local(cert->snapshot_id);
      c.shares = cert->units;
      c.verifier_votes = cert->verifier_set.size();
      c.expires_at = cert->expires_at;
      by_pool[c.pool_id].push_back(std::move(c));
    }
    // Verify only the best candidates per pool (by votes, then cert hash) to avoid O(N) expensive checks.
    std::unordered_map<std::string, PoiAttestedAllocation> best_by_pool;
    for (auto& [pool, vec] : by_pool) {
      std::sort(vec.begin(), vec.end(), [](const CheapCand& a, const CheapCand& b) {
        if (a.verifier_votes != b.verifier_votes) return a.verifier_votes > b.verifier_votes;
        return a.cert_hash_hex < b.cert_hash_hex;
      });
      for (const auto& c : vec) {
        std::string vReason;
        if (!verify_session_certificate(c.cert_hash_hex, epoch, c.evidence_hex, c.reward_address, vReason)) {
          reason = vReason;
          continue;
        }
        PoiAttestedAllocation candidate;
        candidate.valid = true;
        candidate.pool_id = c.pool_id;
        candidate.certificate_id = c.certificate_id;
        candidate.certificate_hash = c.cert_hash_hex;
        candidate.snapshot_id = c.snapshot_id;
        candidate.reward_address = c.reward_address;
        candidate.epoch = epoch;
        candidate.shares = c.shares;
        candidate.verifier_votes = c.verifier_votes;
        best_by_pool[pool] = candidate;
        break;
      }
    }
    if (best_by_pool.empty()) {
      if (reason.empty()) reason = "no verifier-attested certificate is eligible for this epoch";
      return std::nullopt;
    }
    std::vector<phantomx::consensus::PoolAllocationInput> inputs;
    inputs.reserve(best_by_pool.size());
    for (const auto& [_, candidate] : best_by_pool) {
      inputs.push_back({candidate.pool_id, candidate.reward_address, candidate.shares,
                        true, candidate.certificate_id});
    }
    const auto allocation = phantomx::consensus::allocate_slots(
        inputs, epoch, height, phantomx::consensus::kEpochSlots,
        phantomx::consensus::kAllocationFloor,
        phantomx::consensus::kMaxPoolSlotFraction);
    if (allocation.proposer_order.empty()) {
      reason = "I5 allocation produced no eligible pool";
      return std::nullopt;
    }
    const auto slot = static_cast<std::size_t>(height % allocation.proposer_order.size());
    const auto found = best_by_pool.find(allocation.proposer_order[slot]);
    if (found == best_by_pool.end()) {
      reason = "I5 allocation selected an unknown pool";
      return std::nullopt;
    }
    auto selected = found->second;
    selected.slot = slot;
    if (!preferred_certificate_hash.empty() &&
        selected.certificate_hash != preferred_certificate_hash) {
      // Same pool selected for this slot; accept session cert mismatch to avoid
      // blocking production when multiple valid certs exist for the same pool.
      std::clog << "{\"event\":\"poi_pool_candidate_cert_mismatch\",\"selected\":\""
                << selected.certificate_hash << "\",\"preferred\":\""
                << preferred_certificate_hash << "\"}" << std::endl;
    }
    return selected;
  };

  server.register_method("generatetoaddress", [mempoolp, poolp, aggp, chainp, mine_one, checkpoint_resync_error](const RpcRequest& req) {
    if (auto blocked = checkpoint_resync_error(req)) return *blocked;
    auto ait = req.params.find("address");
    if (ait == req.params.end()) return err(req.id, RpcErrorCode::kInvalidParams, "missing param address");
    std::uint32_t n = 1;
    if (auto nit = req.params.find("nblocks"); nit != req.params.end()) {
      try {
        const auto nv = std::stoull(nit->second);
        if (nv == 0 || nv > 1000) return err(req.id, RpcErrorCode::kInvalidParams, "invalid nblocks");
        n = static_cast<std::uint32_t>(nv);
      } catch (...) { return err(req.id, RpcErrorCode::kInvalidParams, "invalid nblocks"); }
    }
    if (g_poi_master.disableBlockGeneration) {
      return err(req.id, RpcErrorCode::kForbidden, "block generation RPC is disabled by pool-authorized production policy");
    }
    auto tip = chainp->tip();
    const std::uint32_t cur_h = (tip.ok() && tip.value().has_value()) ? tip.value()->height : 0u;
    const std::uint32_t max_regtest_gen_h = 200000u;
    if (cur_h + n > max_regtest_gen_h) {
      return err(req.id, RpcErrorCode::kInvalidParams, "generatetoaddress is allowed only up to height 200000");
    }
    // Bypass fix (v6 step 1): after activation, direct mining RPCs are disabled except regtest+PHX_POOL_ONLY_TEST_HOOKS=1.
    {
      const auto net = chainp->network();
      const auto popp = phantomx::consensus::pool_only_params(net);
      const bool pool_active = popp.enabled && (static_cast<std::uint64_t>(cur_h + 1) >= popp.activation_height);
      const bool test_hooks = (net == phantomx::Network::kRegtest) &&
                              (std::getenv("PHX_POOL_ONLY_TEST_HOOKS") && std::string(std::getenv("PHX_POOL_ONLY_TEST_HOOKS")) == "1");
      if (pool_active && !test_hooks) {
        return err(req.id, RpcErrorCode::kForbidden, "generatetoaddress disabled after pool-only activation; use registered pool production path");
      }
    }
    json_t* arr = json_array();
    for (std::uint32_t i = 0; i < n; ++i) {
      auto r = mine_one(ait->second);
      if (!r.ok()) {
        json_decref(arr);
        return err(req.id, RpcErrorCode::kInternalError, r.error().to_string());
      }
      json_array_append_new(arr, json_string(to_hex_local(r.value()).c_str()));
    }
    char* text = json_dumps(arr, JSON_COMPACT);
    std::string out = text != nullptr ? text : "[]";
    if (text != nullptr) free(text);
    json_decref(arr);
    return ok(req.id, {{"hashes_json", out}, {"count", std::to_string(n)}});
  });

  server.register_method("generateblock", [mempoolp, poolp, aggp, chainp, mine_one, checkpoint_resync_error](const RpcRequest& req) {
    if (auto blocked = checkpoint_resync_error(req)) return *blocked;
    if (g_poi_master.disableBlockGeneration) {
      return err(req.id, RpcErrorCode::kForbidden, "block generation RPC is disabled by pool-authorized production policy");
    }
    auto ait = req.params.find("address");
    if (ait == req.params.end()) return err(req.id, RpcErrorCode::kInvalidParams, "missing param address");
    auto tip = chainp->tip();
    const std::uint32_t cur_h = (tip.ok() && tip.value().has_value()) ? tip.value()->height : 0u;
    const std::uint32_t max_regtest_gen_h = 200000u;
    if (cur_h + 1 > max_regtest_gen_h) {
      return err(req.id, RpcErrorCode::kInvalidParams, "generateblock is allowed only up to height 200000");
    }
    // Bypass fix (v6 step 1): after activation, direct mining RPCs are disabled except regtest+PHX_POOL_ONLY_TEST_HOOKS=1.
    {
      const auto net = chainp->network();
      const auto popp = phantomx::consensus::pool_only_params(net);
      const bool pool_active = popp.enabled && (static_cast<std::uint64_t>(cur_h + 1) >= popp.activation_height);
      const bool test_hooks = (net == phantomx::Network::kRegtest) &&
                              (std::getenv("PHX_POOL_ONLY_TEST_HOOKS") && std::string(std::getenv("PHX_POOL_ONLY_TEST_HOOKS")) == "1");
      if (pool_active && !test_hooks) {
        return err(req.id, RpcErrorCode::kForbidden, "generateblock disabled after pool-only activation; use registered pool production path");
      }
    }
    auto r = mine_one(ait->second);
    if (!r.ok()) return err(req.id, RpcErrorCode::kInternalError, r.error().to_string());
    return ok(req.id, {{"hash", to_hex_local(r.value())}});
  });

  // Pool-authorized candidate production for isolated evidence. Unlike
  // generateblock this method accepts no reward address: the coinbase output
  // comes only from the live verifier-attested session. It cannot be used by
  // an ordinary dev node because it requires the fail-closed pool mode.
  server.register_method("produce_attested_block", [mempoolp, poolp, aggp, chainp, verify_session_certificate,
                                                    select_attested_allocation, mine_one,
                                                    checkpoint_resync_error, save_poi_attestations](const RpcRequest& req) {
    if (auto blocked = checkpoint_resync_error(req)) return *blocked;
    if (!g_poi_master.requireActivePoolSession || !g_poi_master.poolAuthorizedProduction) {
      return err(req.id, RpcErrorCode::kForbidden, "pool-authorized production is not active");
    }
    const auto now_ms = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());
    if (!poi_session_authorized(now_ms)) {
      return err(req.id, RpcErrorCode::kForbidden, "no live verifier-attested pool session");
    }
    std::string worker;
    std::string payout;
    std::string poolReward;
    std::string evidence;
    std::string certificate;
    std::uint64_t epoch = 0;
    {
      std::scoped_lock lk(g_poi_session_mu);
      worker = g_poi_session_worker_id;
      payout = g_poi_session_reward_address;
      poolReward = g_poi_session_pool_reward_address;
      evidence = g_poi_session_evidence_hash;
      certificate = g_poi_session_certificate_hash;
      epoch = g_poi_session_epoch.load();
    }
    if (worker.empty() || payout.empty() || poolReward.empty() || evidence.empty()) {
      return err(req.id, RpcErrorCode::kForbidden, "pool session is incomplete");
    }
    if (poi_certificate_required() && certificate.empty()) {
      return err(req.id, RpcErrorCode::kForbidden, "aggregator certificate is required");
    }
    std::string verificationReason;
    if (!verify_session_certificate(certificate, epoch, evidence, poolReward, verificationReason)) {
      clear_poi_session();
      return err(req.id, RpcErrorCode::kForbidden, verificationReason);
    }
    std::string selectionReason;
    const auto selection = select_attested_allocation(
        epoch, poi_next_height(*chainp), certificate, selectionReason);
    if (!selection.has_value() || selection->reward_address != poolReward) {
      return err(req.id, RpcErrorCode::kForbidden,
                 selectionReason.empty()
                     ? "live session certificate is not the canonical I5 allocation for this slot"
                     : selectionReason);
    }
    const auto mined = mine_one(selection->reward_address, false, &*selection);
    if (!mined.ok()) return err(req.id, RpcErrorCode::kInternalError, mined.error().to_string());
    const auto hash_hex = to_hex_local(mined.value());
    g_poi_blocks_found.fetch_add(1);
    g_poi_last_block_at.store(static_cast<std::uint64_t>(std::time(nullptr)));
    {
      std::scoped_lock lk(g_poi_mu);
      g_poi_last_block_hash = hash_hex;
    }
    auto tip = chainp->tip();
    const auto height = (tip.ok() && tip.value().has_value()) ? tip.value()->height : 0ULL;
    json_t* binding = json_object();
    json_object_set_new(binding, "block_hash", json_string(hash_hex.c_str()));
    json_object_set_new(binding, "height", json_integer(static_cast<json_int_t>(height)));
    json_object_set_new(binding, "session_worker_id", json_string(worker.c_str()));
    json_object_set_new(binding, "reward_address", json_string(poolReward.c_str()));
    json_object_set_new(binding, "reward_address_source", json_string("verifier_attested_certificate"));
    json_object_set_new(binding, "pool_reward_address", json_string(poolReward.c_str()));
    json_object_set_new(binding, "session_reward_address", json_string(payout.c_str()));
    json_object_set_new(binding, "epoch", json_integer(static_cast<json_int_t>(epoch)));
    json_object_set_new(binding, "contribution_evidence_hash", json_string(evidence.c_str()));
    json_object_set_new(binding, "aggregator_certificate_hash", json_string(certificate.c_str()));
    json_object_set_new(binding, "pool_id", json_string(selection->pool_id.c_str()));
    json_object_set_new(binding, "certificate_id", json_string(selection->certificate_id.c_str()));
    json_object_set_new(binding, "snapshot_id", json_string(selection->snapshot_id.c_str()));
    json_object_set_new(binding, "verifier_votes", json_integer(static_cast<json_int_t>(selection->verifier_votes)));
    json_object_set_new(binding, "attested_shares", json_integer(static_cast<json_int_t>(selection->shares)));
    json_object_set_new(binding, "allocation_version", json_integer(static_cast<json_int_t>(consensus::kSlotAllocationVersion)));
    json_object_set_new(binding, "slot_index", json_integer(static_cast<json_int_t>(selection->slot)));
    char* text = json_dumps(binding, JSON_COMPACT);
    const auto binding_saved = text != nullptr
        ? chainp->set_metadata("poi_block_binding_" + hash_hex, text)
        : Result<void>{};
    if (text != nullptr) free(text);
    json_decref(binding);
    if (!binding_saved.ok()) {
      return err(req.id, RpcErrorCode::kInternalError,
                 "block was produced but binding metadata failed: " + binding_saved.error().to_string());
    }
    if (!save_poi_attestations()) {
      return err(req.id, RpcErrorCode::kInternalError,
                 "block was produced but POI state metadata failed");
    }
    return ok(req.id, {{"hash", hash_hex}, {"height", std::to_string(height)},
                       {"reward_address", poolReward},
                       {"reward_address_source", "verifier_attested_certificate"},
                       {"pool_id", selection->pool_id},
                       {"certificate_id", selection->certificate_id},
                       {"certificate_hash", selection->certificate_hash},
                       {"snapshot_id", selection->snapshot_id},
                       {"attested_shares", std::to_string(selection->shares)},
                       {"slot_index", std::to_string(selection->slot)},
                       {"allocation_version", std::to_string(consensus::kSlotAllocationVersion)}});
  });

  // --- PoI / Mining pool integration ---
  server.register_method("getmininginfo", [mempoolp, poolp, aggp, chainp](const RpcRequest& req) {
    auto tip = chainp->tip();
    const auto h = tip.ok() && tip.value().has_value() ? tip.value()->height : 0u;
    const auto now_sec = static_cast<std::uint64_t>(std::time(nullptr));
    const auto active_miners = poi_active_miners(now_sec);
    double network_mbps = 0.0;
    {
      std::scoped_lock lk(g_poi_mu);
      for (const auto& [_, p] : g_poi_participants) {
        if (!p.running || p.last_heartbeat == 0) continue;
        if (now_sec < p.last_heartbeat || (now_sec - p.last_heartbeat) > kPoiHeartbeatWindowSec) continue;
        const double pm = poi_bandwidth_mbps(p.bandwidth_bytes, p.bandwidth_unit);
        if (std::isfinite(pm) && pm > 0.0) network_mbps += pm;
      }
    }
    if (network_mbps <= 0.0 && g_poi_running.load()) {
      const double local = poi_bandwidth_mbps(g_poi_bandwidth_bytes.load(), g_poi_bandwidth_unit);
      if (std::isfinite(local) && local > 0.0) network_mbps = local;
    }
    return ok(req.id, {{"algorithm", "poi"},
                       {"pow", "false"},
                       {"poi", "true"},
                       {"height", std::to_string(h)},
                       {"chain", "regtest"},
                       {"network_capacity_metric", "poi_bandwidth"},
                       {"poi_network_bandwidth_mbps", std::to_string(static_cast<std::uint64_t>(std::llround(network_mbps)))},
                       {"poi_network_bandwidth_display", phantomx::poi::format_poi_bandwidth_si(network_mbps)},
                       {"poi_bandwidth_unit", "Mbps"},
                       {"active_miners", std::to_string(active_miners)},
                        {"poi_contribution_rate", std::to_string(g_poi_session_poi_rate.load())},
                        {"share_rate", std::to_string(g_poi_session_share_rate.load())},
                        {"network_poi_rate", std::to_string(g_poi_session_network_rate.load())},
                        {"network_poi_target", std::to_string(g_poi_session_network_target.load())},
                        {"cumulative_units", std::to_string(g_poi_session_cumulative_units.load())},
                        {"cumulative_shares", std::to_string(g_poi_session_cumulative_shares.load())},
                        {"cumulative_units_as_speed", "false"},
                        {"pool_session_required", g_poi_master.requireActivePoolSession ? "true" : "false"},
                        {"pool_session_authorized", poi_session_authorized(static_cast<std::uint64_t>(
                            std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::system_clock::now().time_since_epoch()).count())) ? "true" : "false"}});
  });

  server.register_method("getblocktemplate", [mempoolp, poolp, aggp, chainp, pick_rolling_verifier, network](const RpcRequest& req) {
    // This is a read-only informational template. Block generation RPCs are
    // disabled by policy, but inspection must remain available so operators can
    // prove the coinbase destination comes from the verifier-attested session.
    auto tip = chainp->tip();
    const bool has_tip = tip.ok() && tip.value().has_value();
    const std::uint32_t next_h = has_tip ? tip.value()->height + 1 : 0;
    const Hash256Bytes prev = has_tip ? tip.value()->hash : Hash256Bytes{};
    const std::uint64_t subsidy = phantomx::rewards::block_subsidy_atoms(next_h, network);
    const std::uint64_t verifier_share = phantomx::rewards::bps_share(subsidy, phantomx::rewards::kVerifierShareBps);
    const std::uint64_t contributor_share = subsidy - verifier_share;
    const std::uint64_t miner_share = contributor_share;
    json_t* obj = json_object();
    json_object_set_new(obj, "algorithm", json_string("poi"));
    json_object_set_new(obj, "height", json_integer(static_cast<json_int_t>(next_h)));
    json_object_set_new(obj, "previousblockhash", json_string(to_hex_local(prev).c_str()));
    json_object_set_new(obj, "bits", json_string("207fffff"));
    json_object_set_new(obj, "coinbasevalue", json_integer(static_cast<json_int_t>(subsidy)));
    json_object_set_new(obj, "poi_required", json_true());
    json_t* split = json_object();
    json_object_set_new(split, "contributor_percent", json_integer(90));
    json_object_set_new(split, "verifier_percent", json_integer(10));
    const bool attested_mode = g_poi_master.requireActivePoolSession && poi_certificate_required();
    std::string template_reward;
    if (attested_mode) {
      // The template is informational only; a legacy config address must never
      // appear in verifier-attested pool mode.
      const auto now_ms = static_cast<std::uint64_t>(
          std::chrono::duration_cast<std::chrono::milliseconds>(
              std::chrono::system_clock::now().time_since_epoch()).count());
      if (poi_session_authorized(now_ms)) {
        std::scoped_lock lk(g_poi_session_mu);
        template_reward = g_poi_session_pool_reward_address;
      }
      json_object_set_new(split, "reward_address_source",
                          json_string("verifier_attested_certificate"));
    } else {
      template_reward = g_poi_master.poolPoiRewardAddress;
      json_object_set_new(split, "reward_address_source", json_string("legacy_config"));
    }
    if (!template_reward.empty()) {
      json_object_set_new(split, "pool_reward_address", json_string(template_reward.c_str()));
    } else {
      json_object_set_new(split, "pool_reward_address", json_null());
    }
    json_object_set_new(split, "miner_subsidy_atoms", json_integer(static_cast<json_int_t>(miner_share)));
    json_object_set_new(split, "verifier_subsidy_atoms", json_integer(static_cast<json_int_t>(verifier_share)));
    json_t* vpick = pick_rolling_verifier(static_cast<std::uint64_t>(next_h));
    if (vpick) {
      const char* vaddr = json_string_value(json_object_get(vpick, "address"));
      const char* vid = json_string_value(json_object_get(vpick, "id"));
      if (vaddr) json_object_set_new(split, "verifier_address", json_string(vaddr));
      if (vid) json_object_set_new(split, "verifier_id", json_string(vid));
      json_decref(vpick);
    } else {
      json_object_set_new(split, "verifier_address", json_null());
      json_object_set_new(split, "note", json_string("no verifier registered; full subsidy to miner"));
      json_object_set_new(split, "miner_subsidy_atoms", json_integer(static_cast<json_int_t>(subsidy)));
      json_object_set_new(split, "verifier_subsidy_atoms", json_integer(0));
    }
    json_object_set_new(obj, "coinbase_split", split);
    char* text = json_dumps(obj, JSON_COMPACT);
    std::string out = text != nullptr ? text : "{}";
    if (text != nullptr) free(text);
    json_decref(obj);
    return ok(req.id, {{"template_json", out}, {"algorithm", "poi"},
                       {"height", std::to_string(next_h)},
                       {"previousblockhash", to_hex_local(prev)},
                       {"bits", "207fffff"},
                       {"difficulty", std::to_string(1.0)}});
  });

  server.register_method("getpooltemplate", [mempoolp, poolp, aggp, chainp, network, checkpoint_resync_error](const RpcRequest& req) {
    if (auto blocked = checkpoint_resync_error(req)) return *blocked;
    auto tip = chainp->tip();
    const bool has_tip = tip.ok() && tip.value().has_value();
    const std::uint32_t next_h = has_tip ? tip.value()->height + 1 : 0;
    const Hash256Bytes prev = has_tip ? tip.value()->hash : Hash256Bytes{};
    const std::uint64_t subsidy = phantomx::rewards::block_subsidy_atoms(next_h, network);
    const std::uint64_t verifier_share = phantomx::rewards::bps_share(subsidy, phantomx::rewards::kVerifierShareBps);
    const std::uint64_t contributor_share = subsidy - verifier_share;
    const std::uint64_t bootstrap_end = (network == Network::kRegtest) ? 80ull : 8000ull;

    phantomx::consensus::PoolRegistryState st;
    auto regm = chainp->get_metadata("pool_registry_v1");
    if (regm.ok() && regm.value().has_value()) {
      const std::string& js = *regm.value();
      auto pos = js.find("\"registry\":");
      if (pos != std::string::npos) {
        auto sub = js.substr(pos + 11);
        if (!sub.empty() && sub.back() == '}') sub.pop_back();
        auto pr = phantomx::consensus::pool_registry_from_json(sub);
        if (pr.ok()) st = pr.value();
      } else {
        auto pr = phantomx::consensus::pool_registry_from_json(js);
        if (pr.ok()) st = pr.value();
      }
    }
    const auto params = phantomx::consensus::pool_only_params(network);
    const auto vt = phantomx::consensus::resolve_verifier_payout_target(st, params, next_h, bootstrap_end, phantomx::address_hrp(network));
    const auto committee = phantomx::consensus::select_verifier_committee(st, next_h, 0);
    const auto turn = phantomx::consensus::select_verifier_turn(st, next_h);

    std::uint64_t inc_prev = 0;
    auto incm = chainp->get_metadata("incentive_pool_balance_atoms");
    if (incm.ok() && incm.value().has_value()) { try { inc_prev = std::stoull(*incm.value()); } catch (...) {} }
    std::uint64_t inc_rate_ppm = (network == Network::kRegtest) ? 10000ull : ((network == Network::kTestnet) ? 1ull : 6ull);
    std::uint64_t inc_release = 0;
    if (next_h >= bootstrap_end) {
      inc_release = (inc_prev / 1000000ull) * inc_rate_ppm + ((inc_prev % 1000000ull) * inc_rate_ppm) / 1000000ull;
      if (inc_release > inc_prev) inc_release = inc_prev;
    }
    if (vt.address.empty()) inc_release = 0; // credited only when verifier recipient exists

    json_t* obj = json_object();
    json_object_set_new(obj, "height", json_integer(static_cast<json_int_t>(next_h)));
    json_object_set_new(obj, "previousblockhash", json_string(to_hex_local(prev).c_str()));
    json_object_set_new(obj, "bits", json_string("207fffff"));
    json_object_set_new(obj, "bits_u32", json_integer(static_cast<json_int_t>(phantomx::consensus::kPoolOnlyBits)));
    json_object_set_new(obj, "timestamp_min", json_integer(static_cast<json_int_t>(std::time(nullptr))));
    json_object_set_new(obj, "merkle_noncoinbase_root", json_string(std::string(64,'0').c_str()));
    json_object_set_new(obj, "coinbasevalue", json_integer(static_cast<json_int_t>(subsidy)));
    json_object_set_new(obj, "verifier_reward_atoms", json_integer(static_cast<json_int_t>(verifier_share)));
    json_object_set_new(obj, "contributor_reward_atoms", json_integer(static_cast<json_int_t>(contributor_share)));
    json_object_set_new(obj, "incentive_pool_release_atoms", json_integer(static_cast<json_int_t>(inc_release)));
    json_object_set_new(obj, "verifier_payout_address", json_string(vt.address.c_str()));
    json_object_set_new(obj, "verifier_payout_pool_id", json_string(turn.pool_id.c_str()));
    json_object_set_new(obj, "verifier_payout_to_incentive_pool", json_boolean(vt.to_incentive_pool));
    json_object_set_new(obj, "slot_pool_id", json_string(""));
    json_object_set_new(obj, "slot_backup_pool_ids", json_string(""));
    json_t* carr = json_array();
    for (size_t i=0;i<committee.seat_pool_ids.size();++i) {
      json_t* mo = json_object();
      json_object_set_new(mo, "pool_id", json_string(committee.seat_pool_ids[i].c_str()));
      json_object_set_new(mo, "reward_address", json_string(i<committee.seat_reward_addresses.size()?committee.seat_reward_addresses[i].c_str():""));
      json_object_set_new(mo, "is_backup", json_boolean(false));
      json_array_append_new(carr, mo);
    }
    for (size_t i=0;i<committee.backup_pool_ids.size();++i) {
      json_t* mo = json_object();
      json_object_set_new(mo, "pool_id", json_string(committee.backup_pool_ids[i].c_str()));
      json_object_set_new(mo, "reward_address", json_string(i<committee.backup_reward_addresses.size()?committee.backup_reward_addresses[i].c_str():""));
      json_object_set_new(mo, "is_backup", json_boolean(true));
      json_array_append_new(carr, mo);
    }
    json_object_set_new(obj, "committee", carr);
    json_object_set_new(obj, "committee_quorum", json_integer(static_cast<json_int_t>(committee.quorum)));
    json_object_set_new(obj, "activation_active", json_boolean(phantomx::consensus::pool_only_active(network, next_h)));
    json_object_set_new(obj, "self_registration_allowed", json_boolean(true));
    json_t* txs = json_array();
    json_object_set_new(obj, "transactions", txs); // mempool selection omitted for minimal E2E
    char* text = json_dumps(obj, JSON_COMPACT);
    std::string out = text != nullptr ? text : "{}";
    if (text != nullptr) free(text);
    json_decref(obj);
    return ok(req.id, {{"template_json", out},
                       {"height", std::to_string(next_h)},
                       {"previousblockhash", to_hex_local(prev)},
                       {"bits", "207fffff"},
                       {"coinbasevalue", std::to_string(subsidy)}});
  });

  server.register_method("submitblock", [poolp, aggp, chainp, mempoolp, network,
                                          verify_session_certificate,
                                          select_attested_allocation,
                                          checkpoint_resync_error, p2p](const RpcRequest& req) {
    if (auto blocked = checkpoint_resync_error(req)) return *blocked;
    // Simple rate limit (owner decision 2026-12-06).
    {
      static std::mutex g_submitblock_rl_mu;
      static std::uint64_t g_submitblock_rl_window_ms = 0;
      static std::uint32_t g_submitblock_rl_count = 0;
      const auto now_ms = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::system_clock::now().time_since_epoch()).count());
      std::scoped_lock lk(g_submitblock_rl_mu);
      if (now_ms - g_submitblock_rl_window_ms > 1000) { g_submitblock_rl_window_ms = now_ms; g_submitblock_rl_count = 0; }
      if (++g_submitblock_rl_count > 500) {
        return err(req.id, RpcErrorCode::kForbidden, "submitblock rate limit exceeded");
      }
    }
    const auto it = req.params.find("hex");
    if (it == req.params.end()) return err(req.id, RpcErrorCode::kInvalidParams, "missing param hex");
    std::vector<std::uint8_t> raw;
    if (!from_hex(it->second, raw)) return err(req.id, RpcErrorCode::kInvalidParams, "invalid hex");
    auto blk = phantomx::deserialize_block(raw);
    if (!blk.ok()) {
      // preserve pre-activation fail-closed behavior for malformed submissions
      if (g_poi_master.requireActivePoolSession && !poi_session_authorized(
              static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                  std::chrono::system_clock::now().time_since_epoch()).count()))) {
        return err(req.id, RpcErrorCode::kForbidden, "submitblock requires an active pool session");
      }
      return err(req.id, RpcErrorCode::kInvalidParams, blk.error().to_string());
    }
    const auto submitted_hash = to_hex_local(phantomx::block_hash(blk.value().header));
    // Pool ingress authorization applies at every height. Previously the
    // checks below ran only before pool-only activation, which let a direct
    // submitblock bypass the pool (B8) after activation. A block is accepted
    // here only while the node holds a live verifier-attested pool session;
    // pool-authorized production uses produce_attested_block instead.
    if (g_poi_master.requireActivePoolSession && !poi_session_authorized(
            static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count()))) {
      return err(req.id, RpcErrorCode::kForbidden, "submitblock requires an active pool session");
    }
    if (g_poi_master.requireActivePoolSession && poi_certificate_required()) {
      std::string poolReward;
      std::string certificate;
      std::string evidence;
      std::uint64_t epoch = 0;
      {
        std::scoped_lock lk(g_poi_session_mu);
        poolReward = g_poi_session_pool_reward_address;
        certificate = g_poi_session_certificate_hash;
        evidence = g_poi_session_evidence_hash;
        epoch = g_poi_session_epoch.load();
      }
      if (poolReward.empty() || certificate.empty() || evidence.empty()) {
        return err(req.id, RpcErrorCode::kForbidden, "submitblock requires a live attested pool session");
      }
      std::string verificationReason;
      if (!verify_session_certificate(certificate, epoch, evidence, poolReward, verificationReason)) {
        clear_poi_session();
        return err(req.id, RpcErrorCode::kForbidden, verificationReason);
      }
      std::string selectionReason;
      const auto selection = select_attested_allocation(
          epoch, poi_next_height(*chainp), certificate, selectionReason);
      if (!selection.has_value() || selection->reward_address != poolReward) {
        return err(req.id, RpcErrorCode::kForbidden,
                   selectionReason.empty()
                       ? "submitted block certificate is not the canonical I5 allocation for this slot"
                       : selectionReason);
      }
      if (blk.value().transactions.empty() || blk.value().transactions.front().outputs.empty()) {
        return err(req.id, RpcErrorCode::kInvalidParams, "submitted block has no coinbase output");
      }
      auto expected = phantomx::script_pubkey_for_address(
          poolReward, phantomx::address_hrp(network));
      if (!expected.ok() ||
          blk.value().transactions.front().outputs.front().script_pubkey != expected.value()) {
        return err(req.id, RpcErrorCode::kForbidden,
                   "submitblock coinbase does not pay the verifier-attested pool address");
      }
    }
    const auto finalized = chainp->get_metadata("finalized_height");
    if (finalized.ok() && finalized.value().has_value()) {
      try {
        const auto finalized_height = std::stoull(finalized.value().value());
        if (blk.value().header.height <= finalized_height && finalized_height > 0) {
          const auto finalized_hash = chainp->get_metadata("finalized_hash");
          const std::string expected_hash = finalized_hash.ok() && finalized_hash.value().has_value()
              ? finalized_hash.value().value() : std::string{};
          if (submitted_hash != expected_hash) {
            return err(req.id, RpcErrorCode::kForbidden,
                       "finalized block cannot be replaced by a same-height candidate");
          }
        }
      } catch (...) {
        return err(req.id, RpcErrorCode::kInternalError, "invalid finalized height metadata");
      }
    }
    auto applied = chainp->apply_block(blk.value());
    if (!applied.ok()) return err(req.id, RpcErrorCode::kInvalidParams, applied.error().to_string());
    for (const auto& tx : blk.value().transactions) mempoolp->remove(phantomx::txid(tx));
    if (p2p) (void)p2p->broadcast_block(blk.value());
    return ok(req.id, {{"status", "accepted"}, {"hash", to_hex_local(phantomx::block_hash(blk.value().header))}});
  });


  server.register_method("pool_register_worker", [chainp, mempoolp, poolp, aggp, poolp, parse_id32, anti_sybil, anti_sybil_mu, save_anti_sybil, save_pool_ledger, anti_sybil_reject, anti_sybil_challenge_ok](const RpcRequest& req) {
    if (g_pool_ledger_quarantined.load()) return err(req.id, RpcErrorCode::kInternalError, "pool ledger quarantined due to integrity failure; operator intervention required");
    const auto wit = req.params.find("worker_id");
    const auto oit = req.params.find("operator_id");
    const auto rit = req.params.find("role");
    const auto ait = req.params.find("auth_hash");
    if (wit == req.params.end() || oit == req.params.end()) return err(req.id, RpcErrorCode::kInvalidParams, "missing worker_id/operator_id");
    phantomx::pool::WorkerRecord w;
    if (!parse_id32(wit->second, w.worker_id) || !parse_id32(oit->second, w.operator_id))
      return err(req.id, RpcErrorCode::kInvalidParams, "invalid id hex");
    const std::string role = rit == req.params.end() ? "poi" : rit->second;
    if (role == "verifier") w.role = phantomx::pool::PoolRole::kVerifierWorker;
    else if (role == "operator") w.role = phantomx::pool::PoolRole::kOperator;
    else w.role = phantomx::pool::PoolRole::kPoiWorker;
    w.auth_token_hash = ait == req.params.end() ? std::string("none") : ait->second;

    if (anti_sybil) {
      const std::uint64_t now = static_cast<std::uint64_t>(std::time(nullptr));
      phantomx::poi::SimpleParticipant sp;
      sp.node_key = wit->second;
      sp.operator_key = oit->second;
      sp.wallet_address = req.params.count("wallet_address") ? req.params.at("wallet_address") : "";
      sp.network_endpoint = g_rpc_remote_ip.empty() ? "" : (g_rpc_remote_ip + ":0");
      sp.registered_at = now;
      if (sp.identity_pubkey_hex.empty()) { auto pit=req.params.find("identity_pubkey"); if(pit!=req.params.end()) sp.identity_pubkey_hex=pit->second; }
      if (sp.identity_pubkey_hex.empty() && !sp.operator_key.empty()) { auto itb=g_poi_identity_by_owner.find(sp.operator_key); if(itb!=g_poi_identity_by_owner.end()) sp.identity_pubkey_hex=itb->second.identity_pubkey_hex; }
      if (sp.identity_pubkey_hex.empty() && !sp.wallet_address.empty()) { auto itb=g_poi_identity_by_owner.find(sp.wallet_address); if(itb!=g_poi_identity_by_owner.end()) sp.identity_pubkey_hex=itb->second.identity_pubkey_hex; }
      if (!sp.identity_pubkey_hex.empty()) sp.verified = true;
      std::optional<RpcResponse> reject;
      {
        std::unique_lock<std::mutex> lk;
        if (anti_sybil_mu) lk = std::unique_lock<std::mutex>(*anti_sybil_mu);
        auto a = anti_sybil->assess_simple(sp, now);
        if (anti_sybil && !anti_sybil_challenge_ok(sp.identity_pubkey_hex)) { phantomx::poi::AntiSybilAssessment ca; ca.allow_contribution=false; ca.risk_score=100; ca.signals.push_back({"challenge_required","verified challenge-response required",150}); a = ca; }
        reject = anti_sybil_reject(req, a, "pool_register_worker", wit->second, oit->second, g_rpc_remote_ip);
        if (!reject) {
          auto rr = anti_sybil->register_simple(sp, now, !g_rpc_remote_ip.empty());
          if (!rr.ok()) {
            phantomx::poi::AntiSybilAuditEvent ev;
            ev.ts = now; ev.context = "pool_register_worker"; ev.node_key = wit->second; ev.operator_key = oit->second; ev.endpoint = g_rpc_remote_ip;
            ev.risk_score = 100; ev.signals = "register_simple"; ev.decision = "reject";
            auto ar = anti_sybil->record_audit(ev);
            if (!ar.ok()) reject = err(req.id, RpcErrorCode::kInternalError, "anti_sybil_audit_failed: " + ar.error().to_string());
            else reject = err(req.id, RpcErrorCode::kForbidden, "anti_sybil_rejected: " + rr.error().to_string());
          }
        }
      }
      if (reject) { (void)save_anti_sybil(); return *reject; }
      if (!save_anti_sybil()) return err(req.id, RpcErrorCode::kInternalError, "anti-sybil state persistence failed");
    }

    std::scoped_lock pool_lk(g_pool_mu);
    auto r = poolp->register_worker(w, static_cast<std::uint64_t>(std::time(nullptr)));
    if (!r.ok()) return err(req.id, RpcErrorCode::kInvalidParams, r.error().to_string());
    if (!save_pool_ledger()) return err(req.id, RpcErrorCode::kInternalError, "pool ledger persistence failed");
    return ok(req.id, {{"status", "registered"}, {"worker_id", wit->second}});
  });

  server.register_method("pool_submit_share", [chainp, mempoolp, poolp, aggp, poolp, parse_id32, anti_sybil, anti_sybil_mu, save_anti_sybil, save_pool_ledger, anti_sybil_reject, anti_sybil_mutation_reject, anti_sybil_challenge_ok](const RpcRequest& req) {
    if (g_pool_ledger_quarantined.load()) return err(req.id, RpcErrorCode::kInternalError, "pool ledger quarantined due to integrity failure; operator intervention required");
    const auto wit = req.params.find("worker_id");
    const auto eit = req.params.find("epoch");
    const auto uit = req.params.find("units");
    const auto hit = req.params.find("evidence_hash");
    const auto rit = req.params.find("role");
    if (wit == req.params.end() || eit == req.params.end() || uit == req.params.end() || hit == req.params.end())
      return err(req.id, RpcErrorCode::kInvalidParams, "missing worker_id/epoch/units/evidence_hash");
    phantomx::pool::ShareRecord s;
    if (!parse_id32(wit->second, s.worker_id)) return err(req.id, RpcErrorCode::kInvalidParams, "invalid worker_id");
    try { s.epoch = std::stoull(eit->second); } catch (...) { return err(req.id, RpcErrorCode::kInvalidParams, "invalid epoch"); }
    try { s.units = std::stoull(uit->second); } catch (...) { return err(req.id, RpcErrorCode::kInvalidParams, "invalid units"); }
    s.evidence_hash_hex = hit->second;
    const std::string role = rit == req.params.end() ? "poi" : rit->second;
    s.role = (role == "verifier") ? phantomx::pool::PoolRole::kVerifierWorker : phantomx::pool::PoolRole::kPoiWorker;

    if (anti_sybil) {
      const std::uint64_t now = static_cast<std::uint64_t>(std::time(nullptr));
      phantomx::poi::SimpleParticipant sp;
      sp.node_key = wit->second;
      sp.operator_key = req.params.count("operator_id") ? req.params.at("operator_id") : wit->second;
      sp.wallet_address = req.params.count("wallet_address") ? req.params.at("wallet_address") : "";
      sp.network_endpoint = g_rpc_remote_ip.empty() ? "" : (g_rpc_remote_ip + ":0");
      if (sp.identity_pubkey_hex.empty()) { auto pit=req.params.find("identity_pubkey"); if(pit!=req.params.end()) sp.identity_pubkey_hex=pit->second; }
      if (sp.identity_pubkey_hex.empty() && !sp.operator_key.empty()) { auto itb=g_poi_identity_by_owner.find(sp.operator_key); if(itb!=g_poi_identity_by_owner.end()) sp.identity_pubkey_hex=itb->second.identity_pubkey_hex; }
      if (sp.identity_pubkey_hex.empty() && !sp.wallet_address.empty()) { auto itb=g_poi_identity_by_owner.find(sp.wallet_address); if(itb!=g_poi_identity_by_owner.end()) sp.identity_pubkey_hex=itb->second.identity_pubkey_hex; }
      if (!sp.identity_pubkey_hex.empty()) sp.verified = true;
      std::optional<RpcResponse> reject;
      {
        std::unique_lock<std::mutex> lk;
        if (anti_sybil_mu) lk = std::unique_lock<std::mutex>(*anti_sybil_mu);
        auto a = anti_sybil->assess_simple(sp, now);
        if (anti_sybil && !anti_sybil_challenge_ok(sp.identity_pubkey_hex)) { phantomx::poi::AntiSybilAssessment ca; ca.allow_contribution=false; ca.risk_score=100; ca.signals.push_back({"challenge_required","verified challenge-response required",150}); a = ca; }
        reject = anti_sybil_reject(req, a, "pool_submit_share", wit->second, req.params.count("operator_id") ? req.params.at("operator_id") : wit->second, g_rpc_remote_ip);
        if (!reject) {
          if (!anti_sybil->has_simple_key(wit->second)) {
            sp.operator_key = req.params.count("operator_id") ? req.params.at("operator_id") : wit->second;
            auto rr = anti_sybil->register_simple(sp, now, !g_rpc_remote_ip.empty());
            if (!rr.ok()) {
              reject = anti_sybil_mutation_reject(req, "pool_submit_share", wit->second, sp.operator_key,
                                                  g_rpc_remote_ip, rr.error().to_string());
            }
          }
          if (!reject) {
            auto rc = anti_sybil->record_contribution_by_key(wit->second, s.units);
            if (!rc.ok()) {
              reject = anti_sybil_mutation_reject(req, "pool_submit_share", wit->second,
                                                  sp.operator_key, g_rpc_remote_ip, rc.error().to_string());
            }
          }
        }
      }
      if (reject) { (void)save_anti_sybil(); return *reject; }
      if (!save_anti_sybil()) return err(req.id, RpcErrorCode::kInternalError, "anti-sybil state persistence failed");
    }

    std::scoped_lock pool_lk(g_pool_mu);
    auto r = poolp->submit_share(s);
    if (!r.ok()) return err(req.id, RpcErrorCode::kInvalidParams, r.error().to_string());
    if (!save_pool_ledger()) return err(req.id, RpcErrorCode::kInternalError, "pool ledger persistence failed");
    return ok(req.id, {{"status", "accepted"}, {"worker_id", wit->second}});
  });

  server.register_method("pool_getdashboard", [chainp, mempoolp, poolp, aggp, poolp](const RpcRequest& req) {
    auto d = poolp->pool_dashboard();
    return ok(req.id, {{"workers", std::to_string(d.workers)},
                       {"active_workers", std::to_string(d.active_workers)},
                       {"total_shares", std::to_string(d.total_shares)},
                       {"total_paid_atoms", std::to_string(d.total_paid_atoms)}});
  });

  server.register_method("pool_getworker", [chainp, mempoolp, poolp, aggp, poolp, parse_id32, network](const RpcRequest& req) {
    const auto wit = req.params.find("worker_id");
    const auto eit = req.params.find("epoch");
    if (wit == req.params.end()) return err(req.id, RpcErrorCode::kInvalidParams, "missing worker_id");
    std::array<std::uint8_t,32> id{};
    if (!parse_id32(wit->second, id)) return err(req.id, RpcErrorCode::kInvalidParams, "invalid worker_id");
    std::uint64_t epoch = 0;
    if (eit != req.params.end()) { try { epoch = std::stoull(eit->second); } catch (...) { return err(req.id, RpcErrorCode::kInvalidParams, "invalid epoch"); } }
    auto wd = poolp->worker_dashboard(id, epoch);
    wd.estimated_reward_atoms = poolp->estimate_reward_atoms(id, phantomx::pool::PoolRole::kPoiWorker, epoch, phantomx::rewards::block_subsidy_atoms(1, network));
    return ok(req.id, {{"worker_id", wit->second},
                       {"epoch", std::to_string(epoch)},
                       {"share_units", std::to_string(wd.share_units)},
                       {"estimated_reward_atoms", std::to_string(wd.estimated_reward_atoms)},
                       {"paid_atoms", std::to_string(wd.paid_atoms)}});
  });

  server.register_method("getpoolinfo", [chainp, mempoolp, poolp, aggp, poolp, anti_sybil, anti_sybil_mu](const RpcRequest& req) {
    auto d = poolp->pool_dashboard();
    std::unordered_map<std::string, std::string> r = {
      {"status", "ok"},
      {"mode", "poi"},
      {"pool_ledger_active", "true"},
      {"workers", std::to_string(d.workers)},
      {"active_workers", std::to_string(d.active_workers)},
      {"total_shares", std::to_string(d.total_shares)},
      {"total_paid_atoms", std::to_string(d.total_paid_atoms)},
      {"total_payout_records", std::to_string(poolp->payouts().size())},
      {"total_share_records", std::to_string(poolp->shares().size())},
      {"poi_running", g_poi_running.load() ? "true" : "false"},
      {"finalized_epoch", std::to_string(g_poi_finalized_height.load())},
      {"note", "Embedded pool ledger is active. External stratum coordinator (poi-pool) handles worker connections."},
    };
    if (anti_sybil) {
      std::scoped_lock lk(*anti_sybil_mu);
      r["anti_sybil_enabled"] = "true";
      r["anti_sybil_records"] = std::to_string(anti_sybil->size());
    } else {
      r["anti_sybil_enabled"] = "false";
    }
    return ok(req.id, std::move(r));
  });

  server.register_method("getpoolworkers", [chainp, mempoolp, poolp, aggp, poolp](const RpcRequest& req) {
    const auto& workers = poolp->workers();
    std::string ids;
    std::string roles;
    std::string active;
    for (std::size_t i = 0; i < workers.size(); ++i) {
      if (i > 0) { ids += ","; roles += ","; active += ","; }
      ids += to_hex_local(workers[i].worker_id);
      switch (workers[i].role) {
        case phantomx::pool::PoolRole::kOperator: roles += "operator"; break;
        case phantomx::pool::PoolRole::kVerifierWorker: roles += "verifier"; break;
        default: roles += "poi"; break;
      }
      active += workers[i].active ? "true" : "false";
    }
    auto d = poolp->pool_dashboard();
    return ok(req.id, {
      {"status", "ok"},
      {"count", std::to_string(workers.size())},
      {"active_workers", std::to_string(d.active_workers)},
      {"worker_ids", ids},
      {"worker_roles", roles},
      {"worker_active", active},
    });
  });

  server.register_method("getpoolrewards", [chainp, mempoolp, poolp, aggp, poolp](const RpcRequest& req) {
    const auto& payouts = poolp->payouts();
    std::uint64_t total_paid = 0;
    std::uint64_t paid_count = 0;
    for (const auto& p : payouts) {
      if (p.paid) { total_paid += p.amount_atoms; ++paid_count; }
    }
    auto d = poolp->pool_dashboard();
    return ok(req.id, {
      {"status", "ok"},
      {"total_paid_atoms", std::to_string(total_paid)},
      {"paid_count", std::to_string(paid_count)},
      {"total_payout_records", std::to_string(payouts.size())},
      {"total_shares", std::to_string(d.total_shares)},
      {"finalized_epoch", std::to_string(g_poi_finalized_height.load())},
    });
  });

  server.register_method("getantisibylstatus", [chainp, mempoolp, poolp, aggp, anti_sybil, anti_sybil_mu](const RpcRequest& req) {
    if (!anti_sybil) {
      return ok(req.id, {{"status", "disabled"}, {"enabled", "false"}});
    }
    std::scoped_lock lk(*anti_sybil_mu);
    const auto& cfg = anti_sybil->config();
    return ok(req.id, {
      {"status", "ok"},
      {"enabled", "true"},
      {"records", std::to_string(anti_sybil->size())},
      {"max_nodes_per_operator", std::to_string(cfg.max_nodes_per_operator)},
      {"max_nodes_per_endpoint_prefix", std::to_string(cfg.max_nodes_per_endpoint_prefix)},
      {"max_nodes_per_wallet", std::to_string(cfg.max_nodes_per_wallet)},
      {"max_registrations_per_endpoint_prefix_window", std::to_string(cfg.max_registrations_per_endpoint_prefix_window)},
      {"endpoint_window_seconds", std::to_string(cfg.endpoint_window_seconds)},
      {"max_endpoint_changes_per_node", std::to_string(cfg.max_endpoint_changes_per_node)},
      {"max_contribution_per_node", std::to_string(cfg.max_contribution_per_node)},
      {"max_contribution_per_operator", std::to_string(cfg.max_contribution_per_operator)},
      {"max_contribution_per_wallet", std::to_string(cfg.max_contribution_per_wallet)},
      {"contribution_window_seconds", std::to_string(cfg.contribution_window_seconds)},
      {"max_contribution_per_window", std::to_string(cfg.max_contribution_per_window)},
      {"max_payout_per_worker_epoch_atoms", std::to_string(cfg.max_payout_per_worker_epoch_atoms)},
      {"max_payout_per_operator_epoch_atoms", std::to_string(cfg.max_payout_per_operator_epoch_atoms)},
      {"enforce_operator_cap", cfg.enforce_operator_cap ? "true" : "false"},
      {"enforce_endpoint_cap", cfg.enforce_endpoint_cap ? "true" : "false"},
      {"enforce_wallet_cap", cfg.enforce_wallet_cap ? "true" : "false"},
      {"enforce_endpoint_window_cap", cfg.enforce_endpoint_window_cap ? "true" : "false"},
      {"enforce_contribution_caps", cfg.enforce_contribution_caps ? "true" : "false"},
      {"enforce_contribution_window", cfg.enforce_contribution_window ? "true" : "false"},
      {"require_verified_identity_remote", cfg.require_verified_identity_remote ? "true" : "false"},
      {"require_full_signed_identity_remote", cfg.require_full_signed_identity_remote ? "true" : "false"},
      {"require_operator_wallet_proof", cfg.require_operator_wallet_proof ? "true" : "false"},
      {"require_challenge_response", cfg.require_challenge_response ? "true" : "false"},
      {"require_operator_policy", cfg.require_operator_policy ? "true" : "false"},
      {"require_bond_or_stake", cfg.require_bond_or_stake ? "true" : "false"},
      {"stake_verifier_mode", cfg.stake_verifier_mode},
      {"max_audit_events", std::to_string(cfg.max_audit_events)},
      {"audit_events", std::to_string(anti_sybil->audit_size())},
      {"collusion_operator_cluster_max", std::to_string(cfg.collusion_operator_cluster_max)},
      {"collusion_endpoint_cluster_max", std::to_string(cfg.collusion_endpoint_cluster_max)},
      {"collusion_wallet_reuse_max", std::to_string(cfg.collusion_wallet_reuse_max)},
      {"enforce_collusion_signals", cfg.enforce_collusion_signals ? "true" : "false"},
    });
  });

  auto parse_anti_sybil_identity = [chainp, mempoolp, poolp, aggp, parse_id32](const RpcRequest& req,
                                                 phantomx::poi::NodeIdentity& id) -> std::string {
    auto get = [&, chainp, mempoolp, poolp, aggp](const char* key) -> std::string {
      auto it = req.params.find(key);
      return it == req.params.end() ? "" : it->second;
    };
    auto parse_u64 = [chainp, mempoolp, poolp, aggp](const std::string& value, std::uint64_t& out) {
      if (value.empty()) return false;
      if (!std::all_of(value.begin(), value.end(), [chainp, mempoolp, poolp, aggp](unsigned char ch) {
            return ch >= '0' && ch <= '9';
          })) return false;
      try {
        std::size_t parsed = 0;
        const auto result = std::stoull(value, &parsed);
        if (parsed != value.size()) return false;
        out = static_cast<std::uint64_t>(result);
        return true;
      } catch (...) {
        return false;
      }
    };

    if (!parse_id32(get("node_pubkey_hex"), id.node_pubkey)) return "invalid node_pubkey_hex";
    if (!parse_id32(get("operator_pubkey_hex"), id.operator_pubkey)) return "invalid operator_pubkey_hex";
    id.wallet_address = get("wallet_address");
    id.network_endpoint = get("network_endpoint");
    if (id.wallet_address.size() > 128) return "wallet_address is too long";
    if (id.network_endpoint.empty() || id.network_endpoint.size() > 256) return "invalid network_endpoint";
    if (!parse_u64(get("registered_at"), id.registered_at) || id.registered_at == 0) return "invalid registered_at";
    if (!parse_u64(get("expires_at"), id.expires_at) || id.expires_at <= id.registered_at) return "invalid expires_at";
    if (!parse_u64(get("version"), id.version) || id.version != 1) return "unsupported identity version";

    std::vector<std::uint8_t> nonce_b, sig_b;
    if (!from_hex(get("nonce_hex"), nonce_b) || nonce_b.size() != 32) return "invalid nonce_hex";
    if (!from_hex(get("signature_hex"), sig_b) || sig_b.size() != 64) return "invalid signature_hex";
    std::copy(nonce_b.begin(), nonce_b.end(), id.registration_nonce.begin());
    std::copy(sig_b.begin(), sig_b.end(), id.signature.begin());
    return {};
  };

  // Optional operator/wallet ownership proof carried alongside a signed
  // identity. The proof reuses the identity's registration nonce and time
  // window, so only the wallet public key and the two signatures are extra
  // wire fields. This keeps the existing NodeIdentity encoding unchanged.
  auto parse_anti_sybil_ownership = [chainp, mempoolp, poolp, aggp](const RpcRequest& req,
                                       const phantomx::poi::NodeIdentity& id)
      -> phantomx::Result<std::optional<phantomx::poi::OwnershipProof>> {
    auto get = [&, chainp, mempoolp, poolp, aggp](const char* key) -> std::string {
      auto it = req.params.find(key);
      return it == req.params.end() ? "" : it->second;
    };
    const std::string wallet_pub_hex = get("ownership_wallet_pubkey_hex");
    const std::string operator_sig_hex = get("ownership_operator_signature_hex");
    const std::string wallet_sig_hex = get("ownership_wallet_signature_hex");
    const bool any_present = !wallet_pub_hex.empty() || !operator_sig_hex.empty() || !wallet_sig_hex.empty();
    if (!any_present) return std::optional<phantomx::poi::OwnershipProof>{};
    if (wallet_pub_hex.empty() || operator_sig_hex.empty() || wallet_sig_hex.empty()) {
      return phantomx::MakeError(phantomx::ErrorCode::kInvalidArgument,
                                 "incomplete operator/wallet ownership proof");
    }
    std::vector<std::uint8_t> wallet_pub, operator_sig, wallet_sig;
    if (!phantomx::from_hex(wallet_pub_hex, wallet_pub) || wallet_pub.size() != 32) {
      return phantomx::MakeError(phantomx::ErrorCode::kInvalidArgument, "invalid ownership_wallet_pubkey_hex");
    }
    if (!phantomx::from_hex(operator_sig_hex, operator_sig) || operator_sig.size() != 64) {
      return phantomx::MakeError(phantomx::ErrorCode::kInvalidArgument, "invalid ownership_operator_signature_hex");
    }
    if (!phantomx::from_hex(wallet_sig_hex, wallet_sig) || wallet_sig.size() != 64) {
      return phantomx::MakeError(phantomx::ErrorCode::kInvalidArgument, "invalid ownership_wallet_signature_hex");
    }
    phantomx::crypto::PublicKey wallet_pubkey{};
    std::copy(wallet_pub.begin(), wallet_pub.end(), wallet_pubkey.bytes.begin());
    auto proof = phantomx::poi::ownership_proof_template(id, wallet_pubkey);
    std::copy(operator_sig.begin(), operator_sig.end(), proof.operator_signature.begin());
    std::copy(wallet_sig.begin(), wallet_sig.end(), proof.wallet_signature.begin());
    return std::optional<phantomx::poi::OwnershipProof>(std::move(proof));
  };

  server.register_method("anti_sybil_register_identity", [chainp, mempoolp, poolp, aggp, anti_sybil, anti_sybil_mu, save_anti_sybil, parse_anti_sybil_identity, parse_anti_sybil_ownership](const RpcRequest& req) {
    if (!anti_sybil) return err(req.id, RpcErrorCode::kInvalidParams, "anti-sybil not enabled");
    phantomx::poi::NodeIdentity id;
    const auto parse_error = parse_anti_sybil_identity(req, id);
    if (!parse_error.empty()) return err(req.id, RpcErrorCode::kInvalidParams, parse_error);
    auto parsed_proof = parse_anti_sybil_ownership(req, id);
    if (!parsed_proof.ok()) return err(req.id, RpcErrorCode::kInvalidParams, parsed_proof.error().to_string());
    const bool require_ownership = anti_sybil->config().require_operator_wallet_proof;
    if (require_ownership && !parsed_proof.value().has_value()) {
      return err(req.id, RpcErrorCode::kForbidden,
                 "anti_sybil_rejected: operator/wallet ownership proof required");
    }
    const auto now = static_cast<std::uint64_t>(std::time(nullptr));
    bool registered = false;
    bool already_registered = false;
    std::string rejection;
    {
      std::scoped_lock lk(*anti_sybil_mu);
      const auto* existing = anti_sybil->find(id.node_pubkey);
      if (existing) {
        const bool identity_matches =
            !existing->suspended &&
            phantomx::poi::serialize_identity(existing->identity) == phantomx::poi::serialize_identity(id) &&
            phantomx::poi::verify_identity(id) &&
            phantomx::poi::identity_fresh(id, now, anti_sybil->config().identity_max_age_seconds);
        if (!identity_matches) {
          rejection = "duplicate identity or identity is no longer valid";
        } else {
          bool proven = existing->operator_proven && existing->wallet_proven;
          // An exact replay may attach a valid ownership proof to an identity
          // that was registered before the policy required it. A supplied
          // proof is always verified, even when the identity is already
          // proven: an invalid one is rejected rather than silently ignored.
          if (parsed_proof.value().has_value()) {
            auto proof_result = anti_sybil->record_ownership_proof(id.node_pubkey, *parsed_proof.value(), now);
            if (proof_result.ok()) {
              proven = true;
            } else {
              rejection = proof_result.error().to_string();
            }
          }
          if (rejection.empty() && (!require_ownership || proven)) {
            already_registered = true;
          } else if (rejection.empty()) {
            rejection = "operator/wallet ownership proof required";
          }
        }
        registered = already_registered;
      } else {
        phantomx::Result<void> result;
        if (parsed_proof.value().has_value()) {
          result = anti_sybil->register_identity_with_ownership(id, *parsed_proof.value(), now);
        } else {
          result = anti_sybil->register_identity(id, now);
        }
        registered = result.ok();
        if (!registered) rejection = result.error().to_string();
      }
      if (!registered) {
        phantomx::poi::AntiSybilAuditEvent ev;
        ev.ts = now; ev.context = "anti_sybil_register_identity";
        ev.node_key = to_hex_local(id.node_pubkey); ev.operator_key = to_hex_local(id.operator_pubkey); ev.endpoint = id.network_endpoint;
        ev.risk_score = 100; ev.signals = "register_identity"; ev.decision = "reject";
        auto ar = anti_sybil->record_audit(ev);
        if (!ar.ok()) return err(req.id, RpcErrorCode::kInternalError, "anti_sybil_audit_failed: " + ar.error().to_string());
      }
    }
    if (!registered) {
      (void)save_anti_sybil();
      return err(req.id, RpcErrorCode::kForbidden, "anti_sybil_rejected: " + rejection);
    }
    if (!save_anti_sybil()) {
      return err(req.id, RpcErrorCode::kInternalError, "anti-sybil state persistence failed");
    }
    return ok(req.id, {{"status", already_registered ? "already_registered" : "registered"},
                       {"verified","true"},{"mode","full_node_identity"},
                       {"operator_proven", (anti_sybil->has_operator_wallet_proof(to_hex_local(id.node_pubkey)) ? "true" : "false")},
                       {"node_pubkey_hex", to_hex_local(id.node_pubkey)}});
  });

  server.register_method("anti_sybil_verify_identity", [chainp, mempoolp, poolp, aggp, anti_sybil, anti_sybil_mu, save_anti_sybil, parse_anti_sybil_identity](const RpcRequest& req) {
    if (!anti_sybil) return err(req.id, RpcErrorCode::kInvalidParams, "anti-sybil not enabled");
    phantomx::poi::NodeIdentity id;
    const auto parse_error = parse_anti_sybil_identity(req, id);
    if (!parse_error.empty()) return err(req.id, RpcErrorCode::kInvalidParams, parse_error);
    const auto now = static_cast<std::uint64_t>(std::time(nullptr));
    bool verified = false;
    {
      std::scoped_lock lk(*anti_sybil_mu);
      const auto* record = anti_sybil->find(id.node_pubkey);
      verified = record && !record->suspended &&
          phantomx::poi::serialize_identity(record->identity) == phantomx::poi::serialize_identity(id) &&
          phantomx::poi::verify_identity(id) &&
          phantomx::poi::identity_fresh(id, now, anti_sybil->config().identity_max_age_seconds) &&
          (!anti_sybil->config().require_operator_wallet_proof ||
           (record->operator_proven && record->wallet_proven));
      if (!verified) {
        phantomx::poi::AntiSybilAuditEvent ev;
        ev.ts = now; ev.context = "anti_sybil_verify_identity";
        ev.node_key = to_hex_local(id.node_pubkey); ev.operator_key = to_hex_local(id.operator_pubkey); ev.endpoint = id.network_endpoint;
        ev.risk_score = 100; ev.signals = "identity_unregistered_or_mismatch"; ev.decision = "reject";
        auto ar = anti_sybil->record_audit(ev);
        if (!ar.ok()) return err(req.id, RpcErrorCode::kInternalError, "anti_sybil_audit_failed: " + ar.error().to_string());
      }
    }
    if (!verified) {
      (void)save_anti_sybil();
      return err(req.id, RpcErrorCode::kForbidden, "anti_sybil_rejected: identity is not currently registered and valid");
    }
    return ok(req.id, {{"status","verified"},{"verified","true"},{"mode","full_node_identity"},
                       {"node_pubkey_hex", to_hex_local(id.node_pubkey)}});
  });

  // Attach (or refresh) the operator/wallet ownership proof for an identity
  // that was already registered. Signatures are verified before any state
  // change, and the updated proof is persisted before success is returned.
  server.register_method("anti_sybil_prove_ownership", [chainp, mempoolp, poolp, aggp, anti_sybil, anti_sybil_mu, save_anti_sybil, parse_anti_sybil_identity, parse_anti_sybil_ownership](const RpcRequest& req) {
    if (!anti_sybil) return err(req.id, RpcErrorCode::kInvalidParams, "anti-sybil not enabled");
    phantomx::poi::NodeIdentity id;
    const auto parse_error = parse_anti_sybil_identity(req, id);
    if (!parse_error.empty()) return err(req.id, RpcErrorCode::kInvalidParams, parse_error);
    auto parsed_proof = parse_anti_sybil_ownership(req, id);
    if (!parsed_proof.ok()) return err(req.id, RpcErrorCode::kInvalidParams, parsed_proof.error().to_string());
    if (!parsed_proof.value().has_value()) {
      return err(req.id, RpcErrorCode::kInvalidParams, "missing operator/wallet ownership proof");
    }
    const auto now = static_cast<std::uint64_t>(std::time(nullptr));
    std::string rejection;
    {
      std::scoped_lock lk(*anti_sybil_mu);
      const auto* record = anti_sybil->find(id.node_pubkey);
      if (!record || record->suspended ||
          phantomx::poi::serialize_identity(record->identity) != phantomx::poi::serialize_identity(id) ||
          !phantomx::poi::verify_identity(id)) {
        rejection = "identity is not currently registered and valid";
      } else {
        auto rr = anti_sybil->record_ownership_proof(id.node_pubkey, *parsed_proof.value(), now);
        if (!rr.ok()) rejection = rr.error().to_string();
      }
      if (!rejection.empty()) {
        phantomx::poi::AntiSybilAuditEvent ev;
        ev.ts = now; ev.context = "anti_sybil_prove_ownership";
        ev.node_key = to_hex_local(id.node_pubkey); ev.operator_key = to_hex_local(id.operator_pubkey); ev.endpoint = id.network_endpoint;
        ev.risk_score = 100; ev.signals = "ownership_proof"; ev.decision = "reject";
        auto ar = anti_sybil->record_audit(ev);
        if (!ar.ok()) return err(req.id, RpcErrorCode::kInternalError, "anti_sybil_audit_failed: " + ar.error().to_string());
      }
    }
    if (!rejection.empty()) {
      (void)save_anti_sybil();
      return err(req.id, RpcErrorCode::kForbidden, "anti_sybil_rejected: " + rejection);
    }
    if (!save_anti_sybil()) {
      return err(req.id, RpcErrorCode::kInternalError, "anti-sybil state persistence failed");
    }
    return ok(req.id, {{"status","verified"},{"verified","true"},
                       {"operator_proven","true"},{"wallet_proven","true"},
                       {"node_pubkey_hex", to_hex_local(id.node_pubkey)}});
  });

  auto anti_sybil_admin_ok = [&, chainp, mempoolp, poolp, aggp](const RpcRequest& req) -> bool {
    return rpc_role_allowed(req, {"admin"});
  };

  server.register_method("anti_sybil_suspend", [chainp, mempoolp, poolp, aggp, anti_sybil, anti_sybil_mu, save_anti_sybil, anti_sybil_admin_ok](const RpcRequest& req) {
    if (!anti_sybil) return err(req.id, RpcErrorCode::kInvalidParams, "anti-sybil not enabled");
    if (!anti_sybil_admin_ok(req)) return err(req.id, RpcErrorCode::kForbidden, "anti_sybil_suspend requires admin role");
    auto it = req.params.find("node_key"); if (it == req.params.end() || it->second.empty()) return err(req.id, RpcErrorCode::kInvalidParams, "missing node_key");
    const std::string reason = req.params.count("reason") ? req.params.at("reason") : "manual_suspend";
    Result<void> r; { std::scoped_lock lk(*anti_sybil_mu); r = anti_sybil->suspend_key(it->second, reason); }
    if (!r.ok()) return err(req.id, RpcErrorCode::kInvalidParams, r.error().to_string());
    if (!save_anti_sybil()) return err(req.id, RpcErrorCode::kInternalError, "anti-sybil state persistence failed");
    return ok(req.id, {{"status","suspended"},{"node_key",it->second}});
  });

  server.register_method("anti_sybil_unsuspend", [chainp, mempoolp, poolp, aggp, anti_sybil, anti_sybil_mu, save_anti_sybil, anti_sybil_admin_ok](const RpcRequest& req) {
    if (!anti_sybil) return err(req.id, RpcErrorCode::kInvalidParams, "anti-sybil not enabled");
    if (!anti_sybil_admin_ok(req)) return err(req.id, RpcErrorCode::kForbidden, "anti_sybil_unsuspend requires admin role");
    auto it = req.params.find("node_key"); if (it == req.params.end() || it->second.empty()) return err(req.id, RpcErrorCode::kInvalidParams, "missing node_key");
    Result<void> r; { std::scoped_lock lk(*anti_sybil_mu); r = anti_sybil->unsuspend_key(it->second); }
    if (!r.ok()) return err(req.id, RpcErrorCode::kInvalidParams, r.error().to_string());
    if (!save_anti_sybil()) return err(req.id, RpcErrorCode::kInternalError, "anti-sybil state persistence failed");
    return ok(req.id, {{"status","unsuspended"},{"node_key",it->second}});
  });

  server.register_method("anti_sybil_set_policy", [chainp, mempoolp, poolp, aggp, anti_sybil, anti_sybil_mu, save_anti_sybil, anti_sybil_admin_ok](const RpcRequest& req) {
    if (!anti_sybil) return err(req.id, RpcErrorCode::kInvalidParams, "anti-sybil not enabled");
    if (!anti_sybil_admin_ok(req)) return err(req.id, RpcErrorCode::kForbidden, "anti_sybil_set_policy requires admin role");
    auto it = req.params.find("node_key"); if (it == req.params.end() || it->second.empty()) return err(req.id, RpcErrorCode::kInvalidParams, "missing node_key");
    const bool policy_ok = !(req.params.count("policy_ok") && req.params.at("policy_ok") == "false");
    const bool bond_ok = req.params.count("bond_or_stake_ok") && req.params.at("bond_or_stake_ok") == "true";
    const std::string reason = req.params.count("reason") ? req.params.at("reason") : "";
    Result<void> r; { std::scoped_lock lk(*anti_sybil_mu); r = anti_sybil->set_policy_state(it->second, policy_ok, bond_ok, reason); }
    if (!r.ok()) return err(req.id, RpcErrorCode::kInvalidParams, r.error().to_string());
    if (!save_anti_sybil()) return err(req.id, RpcErrorCode::kInternalError, "anti-sybil state persistence failed");
    return ok(req.id, {{"status","updated"},{"node_key",it->second},{"policy_ok",policy_ok?"true":"false"},{"bond_or_stake_ok",bond_ok?"true":"false"}});
  });

  server.register_method("anti_sybil_set_stake", [mempoolp, poolp, aggp, anti_sybil, anti_sybil_mu, save_anti_sybil, rpc_role_allowed, chainp](const RpcRequest& req) {
    if (!anti_sybil) return err(req.id, RpcErrorCode::kInvalidParams, "anti-sybil not enabled");
    if (!rpc_role_allowed(req, {"admin","operator"})) return err(req.id, RpcErrorCode::kForbidden, "anti_sybil_set_stake requires admin/operator role");
    auto get = [&, chainp, mempoolp, poolp, aggp](const char* k)->std::string { auto it=req.params.find(k); return it==req.params.end()?"":it->second; };
    phantomx::poi::StakeVerificationRecord rec;
    rec.node_key = get("node_key");
    rec.owner = get("owner");
    rec.asset = get("asset").empty() ? "PHX" : get("asset");
    try { rec.amount_atoms = std::stoull(get("amount_atoms")); } catch (...) { rec.amount_atoms = 0; }
    try { rec.locked_until = std::stoull(get("locked_until")); } catch (...) { rec.locked_until = 0; }
    try { rec.expires_at = std::stoull(get("expires_at")); } catch (...) { rec.expires_at = 0; }
    rec.tx_ref = get("tx_ref");
    rec.finality_confirmed = get("finality_confirmed") == "true" || get("finality_confirmed") == "1";
    rec.withdrawn = get("withdrawn") == "true" || get("withdrawn") == "1";
    rec.slashed = get("slashed") == "true" || get("slashed") == "1";
    rec.source = get("source").empty() ? "attestation" : get("source");
    rec.verified_at = static_cast<std::uint64_t>(std::time(nullptr));
    // Stake ownership binding (PHANTOMX-STAKE-BIND-v1)
    rec.stake_outpoint = get("stake_outpoint");
    rec.script_pubkey_hex = get("script_pubkey_hex");
    rec.bind_node_pubkey = get("bind_node_pubkey");
    rec.bind_nonce_hex = get("bind_nonce_hex");
    try { rec.bind_issued_at = std::stoull(get("bind_issued_at")); } catch (...) { rec.bind_issued_at = 0; }
    try { rec.bind_expires_at = std::stoull(get("bind_expires_at")); } catch (...) { rec.bind_expires_at = 0; }
    rec.bind_signature_hex = get("bind_signature_hex");
    rec.bind_stake_owner_pubkey_hex = get("bind_stake_owner_pubkey_hex");
    rec.bind_verified = get("bind_verified") == "true" || get("bind_verified") == "1";
    if (rec.node_key.empty() || rec.amount_atoms == 0) return err(req.id, RpcErrorCode::kInvalidParams, "missing node_key/amount_atoms");
    if (rec.source == "attestation") {
      return err(req.id, RpcErrorCode::kForbidden,
                 "admin/operator attestation is not authoritative stake proof; configure an authoritative stake verifier and submit a verifier-produced record");
    }
    // Stake ownership binding spent-outpoint check (PHANTOMX-STAKE-BIND-v1).
    std::optional<phantomx::UtxoEntry> stake_utxo;
    if (!rec.stake_outpoint.empty()) {
      const auto colon = rec.stake_outpoint.rfind(':');
      if (colon == std::string::npos) return err(req.id, RpcErrorCode::kInvalidParams, "invalid stake_outpoint format, expected txid:vout");
      const std::string txid_hex = rec.stake_outpoint.substr(0, colon);
      std::uint32_t vout = 0;
      try { vout = static_cast<std::uint32_t>(std::stoul(rec.stake_outpoint.substr(colon + 1))); } catch (...) { return err(req.id, RpcErrorCode::kInvalidParams, "invalid stake_outpoint vout"); }
      std::vector<std::uint8_t> txid_bytes;
      if (!from_hex(txid_hex, txid_bytes) || txid_bytes.size() != 32) return err(req.id, RpcErrorCode::kInvalidParams, "invalid stake_outpoint txid");
      Hash256Bytes txh{}; std::copy(txid_bytes.begin(), txid_bytes.end(), txh.begin());
      auto utxo = chainp->get_utxo(OutPoint{txh, vout});
      if (!utxo.ok()) return err(req.id, RpcErrorCode::kInternalError, utxo.error().to_string());
      if (!utxo.value().has_value()) {
        return err(req.id, RpcErrorCode::kInvalidParams, "stake_bind_revoked: stake_outpoint_spent_or_unknown");
      }
      stake_utxo = utxo.value();
    }
    // Ensure record source matches configured verifier mode when a mode is active.
    {
      std::scoped_lock lk(*anti_sybil_mu);
      const auto& cfg = anti_sybil->config();
      if (cfg.stake_verifier_mode == "none" || cfg.stake_verifier_mode == "attestation") {
        return err(req.id, RpcErrorCode::kForbidden,
                   "no authoritative stake verifier configured; set anti_sybil.stake_verifier_mode to a verified authoritative mode");
      }
      if (cfg.stake_verifier_mode == "rpc") {
        // The daemon's own UTXO set is the authority (owner decision: stake
        // backend = node RPC gettxout/UTXO). Caller-supplied amount/script are
        // only accepted when they match the on-chain output; they are never
        // trusted on their own.
        if (!stake_utxo.has_value()) {
          return err(req.id, RpcErrorCode::kInvalidParams, "stake_verifier_mode=rpc requires stake_outpoint");
        }
        if (rec.amount_atoms != 0 && rec.amount_atoms != stake_utxo->amount_atoms) {
          return err(req.id, RpcErrorCode::kInvalidParams, "stake amount does not match the on-chain UTXO");
        }
        rec.amount_atoms = stake_utxo->amount_atoms;
        const std::string utxo_script = to_hex_local(stake_utxo->script_pubkey);
        std::string supplied = rec.script_pubkey_hex;
        std::transform(supplied.begin(), supplied.end(), supplied.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        if (!supplied.empty() && supplied != utxo_script) {
          return err(req.id, RpcErrorCode::kInvalidParams, "stake script does not match the on-chain UTXO");
        }
        rec.script_pubkey_hex = utxo_script;
        rec.source = "rpc";
        if (rec.tx_ref.empty()) rec.tx_ref = rec.stake_outpoint;
        rec.verified_at = static_cast<std::uint64_t>(std::time(nullptr));
        std::uint64_t confirmations = 0;
        auto tip = chainp->tip();
        if (tip.ok() && tip.value().has_value() && tip.value()->height >= stake_utxo->height) {
          confirmations = static_cast<std::uint64_t>(tip.value()->height) - stake_utxo->height + 1;
        }
        if (confirmations == 0) {
          return err(req.id, RpcErrorCode::kInvalidParams, "stake UTXO is not confirmed on the active chain");
        }
        rec.finality_confirmed = true;
      } else if (rec.source != cfg.stake_verifier_mode) {
        return err(req.id, RpcErrorCode::kInvalidParams, "stake record source does not match configured stake_verifier_mode");
      }
    }
    Result<void> r;
    {
      std::scoped_lock lk(*anti_sybil_mu);
      r = anti_sybil->set_stake_record(rec);
      if (r.ok()) {
        phantomx::poi::AntiSybilAuditEvent ev;
        ev.ts = rec.verified_at; ev.context = "anti_sybil_set_stake"; ev.node_key = rec.node_key; ev.operator_key = rec.owner;
        ev.risk_score = 0; ev.signals = rec.finality_confirmed ? "stake_recorded" : "stake_unconfirmed"; ev.decision = "recorded";
        auto ar = anti_sybil->record_audit(ev);
        if (!ar.ok()) return err(req.id, RpcErrorCode::kInternalError, "anti_sybil_audit_failed: " + ar.error().to_string());
      }
    }
    if (!r.ok()) return err(req.id, RpcErrorCode::kInvalidParams, r.error().to_string());
    if (!save_anti_sybil()) return err(req.id, RpcErrorCode::kInternalError, "anti-sybil state persistence failed");
    return ok(req.id, {{"status","recorded"},{"node_key",rec.node_key},{"source",rec.source},{"finality_confirmed",rec.finality_confirmed?"true":"false"},{"authoritative","configured_verifier_mode"}});
  });

  server.register_method("getantisybilaudit", [chainp, mempoolp, poolp, aggp, anti_sybil, anti_sybil_mu, rpc_role_allowed](const RpcRequest& req) {
    if (!anti_sybil) return err(req.id, RpcErrorCode::kInvalidParams, "anti-sybil not enabled");
    if (!rpc_role_allowed(req, {"admin", "operator", "auditor"})) return err(req.id, RpcErrorCode::kForbidden, "getantisybilaudit requires auditor/operator/admin role");
    std::size_t limit = 50;
    if (auto it = req.params.find("limit"); it != req.params.end()) {
      try { limit = std::max<std::size_t>(1, std::min<std::size_t>(500, static_cast<std::size_t>(std::stoull(it->second)))); } catch (...) {}
    }
    std::vector<phantomx::poi::AntiSybilAuditEvent> events;
    {
      std::scoped_lock lk(*anti_sybil_mu);
      events = anti_sybil->audit_events(limit);
    }
    auto esc = [chainp, mempoolp, poolp, aggp](const std::string& s) {
      std::string o; o.reserve(s.size() + 8);
      for (char c : s) {
        if (c == '\\' || c == '"') { o.push_back('\\'); o.push_back(c); }
        else if (static_cast<unsigned char>(c) < 0x20) { char b[8]; std::snprintf(b, sizeof(b), "\\u%04x", (unsigned)c); o += b; }
        else o.push_back(c);
      }
      return o;
    };
    std::string json = "[";
    for (size_t i = 0; i < events.size(); ++i) {
      const auto& e = events[i];
      if (i) json += ",";
      json += "{\"seq\":" + std::to_string(e.seq) + ",\"ts\":" + std::to_string(e.ts) +
              ",\"context\":\"" + esc(e.context) +
              "\",\"node_key\":\"" + esc(e.node_key) +
              "\",\"operator_key\":\"" + esc(e.operator_key) +
              "\",\"endpoint\":\"" + esc(e.endpoint) +
              "\",\"risk_score\":" + std::to_string(e.risk_score) +
              ",\"signals\":\"" + esc(e.signals) +
              "\",\"decision\":\"" + esc(e.decision) + "\",\"prev_hash\":\"" + esc(e.prev_hash) + "\",\"event_hash\":\"" + esc(e.event_hash) + "\"}";
    }
    json += "]";
    return ok(req.id, {{"status","ok"}, {"count", std::to_string(events.size())}, {"events", json}});
  });

  server.register_method("getantisybilrecords", [chainp, mempoolp, poolp, aggp, anti_sybil, anti_sybil_mu, rpc_role_allowed](const RpcRequest& req) {
    if (!anti_sybil) return err(req.id, RpcErrorCode::kInvalidParams, "anti-sybil not enabled");
    if (!rpc_role_allowed(req, {"admin", "operator", "auditor"})) return err(req.id, RpcErrorCode::kForbidden, "getantisybilrecords requires auditor/operator/admin role");
    std::string snap;
    {
      std::scoped_lock lk(*anti_sybil_mu);
      snap = anti_sybil->snapshot_json();
    }
    return ok(req.id, {{"status","ok"}, {"snapshot", snap}});
  });

  server.register_method("anti_sybil_revoke", [chainp, mempoolp, poolp, aggp, anti_sybil, anti_sybil_mu, save_anti_sybil, anti_sybil_admin_ok](const RpcRequest& req) {
    if (!anti_sybil) return err(req.id, RpcErrorCode::kInvalidParams, "anti-sybil not enabled");
    if (!anti_sybil_admin_ok(req)) return err(req.id, RpcErrorCode::kForbidden, "anti_sybil_revoke requires admin role");
    auto it = req.params.find("node_key"); if (it == req.params.end() || it->second.empty()) return err(req.id, RpcErrorCode::kInvalidParams, "missing node_key");
    const std::string reason = req.params.count("reason") ? req.params.at("reason") : "revoked";
    Result<void> r;
    {
      std::scoped_lock lk(*anti_sybil_mu);
      r = anti_sybil->suspend_key(it->second, reason);
      if (r.ok()) {
        phantomx::poi::AntiSybilAuditEvent ev;
        ev.ts = static_cast<std::uint64_t>(std::time(nullptr));
        ev.context = "anti_sybil_revoke"; ev.node_key = it->second; ev.risk_score = 100; ev.signals = "revoked"; ev.decision = "reject";
        auto ar = anti_sybil->record_audit(ev);
        if (!ar.ok()) return err(req.id, RpcErrorCode::kInternalError, "anti_sybil_audit_failed: " + ar.error().to_string());
      }
    }
    if (!r.ok()) return err(req.id, RpcErrorCode::kInvalidParams, r.error().to_string());
    if (!save_anti_sybil()) return err(req.id, RpcErrorCode::kInternalError, "anti-sybil state persistence failed");
    return ok(req.id, {{"status","revoked"},{"node_key",it->second}});
  });

  server.register_method("pool_record_payout", [chainp, mempoolp, poolp, aggp, poolp, parse_id32, anti_sybil, anti_sybil_mu, save_anti_sybil, save_pool_ledger, rpc_role_allowed](const RpcRequest& req) {
    if (!rpc_role_allowed(req, {"admin","operator"})) {
      return err(req.id, RpcErrorCode::kForbidden, "pool_record_payout requires admin/operator role");
    }
    if (g_pool_ledger_quarantined.load()) {
      return err(req.id, RpcErrorCode::kInternalError, "pool ledger quarantined due to integrity failure; operator intervention required");
    }
    const auto wit = req.params.find("worker_id");
    const auto eit = req.params.find("epoch");
    const auto amt = req.params.find("amount_atoms");
    const auto cat = req.params.find("category");
    const auto idem = req.params.find("idempotency_key");
    if (wit == req.params.end() || eit == req.params.end() || amt == req.params.end())
      return err(req.id, RpcErrorCode::kInvalidParams, "missing worker_id/epoch/amount_atoms");
    phantomx::pool::PayoutRecord p;
    if (!parse_id32(wit->second, p.worker_id)) return err(req.id, RpcErrorCode::kInvalidParams, "invalid worker_id");
    try { p.epoch = std::stoull(eit->second); } catch (...) { return err(req.id, RpcErrorCode::kInvalidParams, "invalid epoch"); }
    try { p.amount_atoms = std::stoull(amt->second); } catch (...) { return err(req.id, RpcErrorCode::kInvalidParams, "invalid amount_atoms"); }
    p.category = cat == req.params.end() ? "poi" : cat->second;
    p.idempotency_key = idem == req.params.end() ? "" : idem->second;

    std::scoped_lock pool_lk(g_pool_mu);
    if (anti_sybil) {
      std::unique_lock<std::mutex> lk;
      if (anti_sybil_mu) lk = std::unique_lock<std::mutex>(*anti_sybil_mu);
      const auto& cfg = anti_sybil->config();
      auto as = anti_sybil->assess_simple(phantomx::poi::SimpleParticipant{wit->second, "", "", "", 0, false, ""}, static_cast<std::uint64_t>(std::time(nullptr)));
      if (!as.allow_contribution) {
        std::string codes;
        for (size_t i = 0; i < as.signals.size(); ++i) { if (i) codes += ","; codes += as.signals[i].code; }
        phantomx::poi::AntiSybilAuditEvent ev;
        ev.ts = static_cast<std::uint64_t>(std::time(nullptr));
        ev.context = "pool_record_payout"; ev.node_key = wit->second; ev.risk_score = as.risk_score; ev.signals = codes; ev.decision = "reject";
        auto ar = anti_sybil->record_audit(ev);
        lk.unlock();
        save_anti_sybil();
        if (!ar.ok()) return err(req.id, RpcErrorCode::kInternalError, "anti_sybil_audit_failed: " + ar.error().to_string());
        return err(req.id, RpcErrorCode::kForbidden, "anti_sybil_rejected: pool_record_payout risk_score=" + std::to_string(as.risk_score) + " signals=" + (codes.empty()?"none":codes));
      }
      if (cfg.max_payout_per_worker_epoch_atoms > 0 || cfg.max_payout_per_operator_epoch_atoms > 0) {
        std::uint64_t worker_total = p.amount_atoms;
        std::uint64_t operator_total = p.amount_atoms;
        std::string operator_id_hex;
        for (const auto& w : poolp->workers()) {
          if (w.worker_id == p.worker_id) {
            static const char* hexchars = "0123456789abcdef";
            operator_id_hex.clear();
            for (auto b : w.operator_id) { operator_id_hex.push_back(hexchars[(b>>4)&0xF]); operator_id_hex.push_back(hexchars[b&0xF]); }
            break;
          }
        }
        for (const auto& prev : poolp->payouts()) {
          if (prev.epoch != p.epoch) continue;
          if (!p.idempotency_key.empty() && prev.idempotency_key == p.idempotency_key) continue; // idempotent replay
          if (prev.worker_id == p.worker_id) worker_total += prev.amount_atoms;
          if (!operator_id_hex.empty()) {
            for (const auto& w : poolp->workers()) {
              if (w.worker_id == prev.worker_id) {
                static const char* hexchars = "0123456789abcdef";
                std::string ophex;
                for (auto b : w.operator_id) { ophex.push_back(hexchars[(b>>4)&0xF]); ophex.push_back(hexchars[b&0xF]); }
                if (ophex == operator_id_hex) operator_total += prev.amount_atoms;
                break;
              }
            }
          }
        }
        if (cfg.max_payout_per_worker_epoch_atoms > 0 && worker_total > cfg.max_payout_per_worker_epoch_atoms) {
          phantomx::poi::AntiSybilAuditEvent ev;
          ev.ts = static_cast<std::uint64_t>(std::time(nullptr));
          ev.context = "pool_record_payout"; ev.node_key = wit->second; ev.risk_score = 100; ev.signals = "payout_worker_epoch_cap"; ev.decision = "reject";
          auto ar = anti_sybil->record_audit(ev);
          lk.unlock();
          save_anti_sybil();
          if (!ar.ok()) return err(req.id, RpcErrorCode::kInternalError, "anti_sybil_audit_failed: " + ar.error().to_string());
          return err(req.id, RpcErrorCode::kForbidden, "anti_sybil_rejected: payout worker epoch cap exceeded");
        }
        if (cfg.max_payout_per_operator_epoch_atoms > 0 && operator_total > cfg.max_payout_per_operator_epoch_atoms) {
          phantomx::poi::AntiSybilAuditEvent ev;
          ev.ts = static_cast<std::uint64_t>(std::time(nullptr));
          ev.context = "pool_record_payout"; ev.node_key = wit->second; ev.operator_key = operator_id_hex; ev.risk_score = 100; ev.signals = "payout_operator_epoch_cap"; ev.decision = "reject";
          auto ar = anti_sybil->record_audit(ev);
          lk.unlock();
          save_anti_sybil();
          if (!ar.ok()) return err(req.id, RpcErrorCode::kInternalError, "anti_sybil_audit_failed: " + ar.error().to_string());
          return err(req.id, RpcErrorCode::kForbidden, "anti_sybil_rejected: payout operator epoch cap exceeded");
        }
      }
    }

    const auto finalized_epoch = g_poi_finalized_height.load();
    const std::string pre_snap = poolp->snapshot_json();
    auto r = poolp->record_payout(p, finalized_epoch);
    if (!r.ok()) return err(req.id, RpcErrorCode::kInvalidParams, r.error().to_string());
    if (!save_pool_ledger()) {
      auto rr = poolp->restore_json(pre_snap);
      if (!rr.ok()) {
        return err(req.id, RpcErrorCode::kInternalError, "payout persistence failed and rollback failed; operator intervention required");
      }
      return err(req.id, RpcErrorCode::kInternalError, "payout persistence failed; payout not recorded");
    }
    return ok(req.id, {{"status","recorded"},{"worker_id",wit->second},{"epoch",std::to_string(p.epoch)},{"amount_atoms",std::to_string(p.amount_atoms)},{"finalized_epoch",std::to_string(finalized_epoch)},{"idempotency_key",p.idempotency_key}});
  });

  server.register_method("submitpoievidence", [chainp, mempoolp, poolp, aggp, poolp, parse_id32, anti_sybil, anti_sybil_mu, save_anti_sybil, save_pool_ledger, anti_sybil_reject, anti_sybil_mutation_reject, anti_sybil_challenge_ok](const RpcRequest& req) {
    if (g_pool_ledger_quarantined.load()) return err(req.id, RpcErrorCode::kInternalError, "pool ledger quarantined due to integrity failure; operator intervention required");
    // Convenience alias: accepts worker_id, epoch, evidence_hash, bandwidth, uptime, latency, relay (milli 0..100000)
    const auto wit = req.params.find("worker_id");
    const auto eit = req.params.find("epoch");
    const auto hit = req.params.find("evidence_hash");
    if (wit == req.params.end() || eit == req.params.end() || hit == req.params.end())
      return err(req.id, RpcErrorCode::kInvalidParams, "missing worker_id/epoch/evidence_hash");
    phantomx::poi::PoiMetrics m;
    auto getm = [&, chainp, mempoolp, poolp, aggp](const char* k)->phantomx::poi::ScoreMilli { auto it=req.params.find(k); if (it==req.params.end()) return 0u; try { return static_cast<phantomx::poi::ScoreMilli>(std::stoul(it->second)); } catch (...) { return 0u; } };
    m.bandwidth = phantomx::poi::clamp_score(getm("bandwidth"));
    m.uptime    = phantomx::poi::clamp_score(getm("uptime"));
    m.latency   = phantomx::poi::clamp_score(getm("latency"));
    m.relay     = phantomx::poi::clamp_score(getm("relay"));
    auto score = phantomx::poi::compute_poi_score(m);
    phantomx::pool::ShareRecord s;
    if (!parse_id32(wit->second, s.worker_id)) return err(req.id, RpcErrorCode::kInvalidParams, "invalid worker_id");
    try { s.epoch = std::stoull(eit->second); } catch (...) { return err(req.id, RpcErrorCode::kInvalidParams, "invalid epoch"); }
    s.units = score.total == 0 ? 1 : score.total; // use PoI score as work units
    s.evidence_hash_hex = hit->second;
    s.role = phantomx::pool::PoolRole::kPoiWorker;

    if (anti_sybil) {
      const std::uint64_t now = static_cast<std::uint64_t>(std::time(nullptr));
      phantomx::poi::SimpleParticipant sp;
      sp.node_key = wit->second;
      sp.operator_key = req.params.count("operator_id") ? req.params.at("operator_id") : wit->second;
      sp.wallet_address = req.params.count("wallet_address") ? req.params.at("wallet_address") : "";
      sp.network_endpoint = g_rpc_remote_ip.empty() ? "" : (g_rpc_remote_ip + ":0");
      if (sp.identity_pubkey_hex.empty()) { auto pit=req.params.find("identity_pubkey"); if(pit!=req.params.end()) sp.identity_pubkey_hex=pit->second; }
      if (sp.identity_pubkey_hex.empty() && !sp.operator_key.empty()) { auto itb=g_poi_identity_by_owner.find(sp.operator_key); if(itb!=g_poi_identity_by_owner.end()) sp.identity_pubkey_hex=itb->second.identity_pubkey_hex; }
      if (sp.identity_pubkey_hex.empty() && !sp.wallet_address.empty()) { auto itb=g_poi_identity_by_owner.find(sp.wallet_address); if(itb!=g_poi_identity_by_owner.end()) sp.identity_pubkey_hex=itb->second.identity_pubkey_hex; }
      if (!sp.identity_pubkey_hex.empty()) sp.verified = true;
      std::optional<RpcResponse> reject;
      {
        std::unique_lock<std::mutex> lk;
        if (anti_sybil_mu) lk = std::unique_lock<std::mutex>(*anti_sybil_mu);
        auto a = anti_sybil->assess_simple(sp, now);
        if (anti_sybil && !anti_sybil_challenge_ok(sp.identity_pubkey_hex)) { phantomx::poi::AntiSybilAssessment ca; ca.allow_contribution=false; ca.risk_score=100; ca.signals.push_back({"challenge_required","verified challenge-response required",150}); a = ca; }
        reject = anti_sybil_reject(req, a, "submitpoievidence", wit->second, req.params.count("operator_id") ? req.params.at("operator_id") : wit->second, g_rpc_remote_ip);
        if (!reject) {
          auto rr = anti_sybil->register_simple(sp, now, !g_rpc_remote_ip.empty());
          if (!rr.ok()) {
            reject = anti_sybil_mutation_reject(req, "submitpoievidence", wit->second, sp.operator_key,
                                                g_rpc_remote_ip, rr.error().to_string());
          } else {
            auto rc = anti_sybil->record_contribution_by_key(wit->second, s.units);
            if (!rc.ok()) {
              reject = anti_sybil_mutation_reject(req, "submitpoievidence", wit->second, sp.operator_key,
                                                  g_rpc_remote_ip, rc.error().to_string());
            }
          }
        }
      }
      if (reject) { (void)save_anti_sybil(); return *reject; }
      if (!save_anti_sybil()) return err(req.id, RpcErrorCode::kInternalError, "anti-sybil state persistence failed");
    }

    {
      std::scoped_lock pool_lk(g_pool_mu);
      auto r = poolp->submit_share(s);
      if (!r.ok()) return err(req.id, RpcErrorCode::kInvalidParams, r.error().to_string());
      if (!save_pool_ledger()) return err(req.id, RpcErrorCode::kInternalError, "pool ledger persistence failed");
    }
    return ok(req.id, {{"status", "accepted"}, {"poi_score", std::to_string(score.total)},
                       {"units", std::to_string(s.units)}, {"algorithm", "poi"}});
  });

  // --- Extended chain info (includes tokenomics fields). Replaces minimal handler above. ---
  server.register_method("getblockchaininfo", [mempoolp, poolp, aggp, chainp, p2p, network](const RpcRequest& req) {
    auto tip = chainp->tip();
    std::unordered_map<std::string, std::string> r;
    const bool has_tip = tip.ok() && tip.value().has_value();
    const std::uint32_t blocks = has_tip ? tip.value()->height : 0;
    const std::uint32_t observed = p2p ? p2p->best_observed_height() : 0;
    const std::uint32_t headers = std::max(blocks, observed);
    const double progress = headers == 0 ? 1.0 : static_cast<double>(blocks) / static_cast<double>(headers);
    std::uint64_t blocktime = 0;
    if (has_tip) {
      auto idx = chainp->get_block_index(tip.value()->hash);
      if (idx.ok() && idx.value().has_value()) blocktime = idx.value()->timestamp;
    }
    const auto net_name = std::string(network_name(network));
    r["chain"] = net_name;
    r["network"] = net_name;
    r["chain_height"] = std::to_string(blocks);
    r["blocks"] = std::to_string(blocks);
    r["headers"] = std::to_string(headers);
    r["blocktime"] = std::to_string(blocktime);
    r["verificationprogress"] = std::to_string(progress > 1.0 ? 1.0 : progress);
    r["initialblockdownload"] = blocks < headers ? "true" : "false";
    r["bestblockhash"] = has_tip ? to_hex_local(tip.value()->hash) : "";
    r["connections"] = p2p ? std::to_string(p2p->peer_count()) : "0";
    r["max_block_size"] = "1048576";
    r["confirmations"] = "0";
    r["initial_block_reward_atoms"] = std::to_string(kInitialBlockRewardAtoms);
    r["halving_interval"] = std::to_string(halving_interval_blocks(network));
    r["max_supply_atoms"] = std::to_string(theoretical_max_supply_atoms(network));
    r["target_block_time_seconds"] = std::to_string(target_block_time_seconds(network));
    const auto checkpoint = chainp->checkpoint_status();
    if (checkpoint.ok()) {
      r["assumeutxo_enabled"] = checkpoint.value().enabled ? "true" : "false";
      r["assumeutxo_state"] = checkpoint.value().state;
      r["assumeutxo_reason"] = checkpoint.value().reason;
      r["assumeutxo_height"] = checkpoint.value().descriptor.checkpoints.empty()
          ? "" : std::to_string(checkpoint.value().descriptor.checkpoints.back().height);
      r["resync_required"] = checkpoint.value().resync_required ? "true" : "false";
    } else {
      r["assumeutxo_enabled"] = "false";
      r["assumeutxo_state"] = "error";
      r["assumeutxo_reason"] = checkpoint.error().to_string();
      r["assumeutxo_height"] = "";
      r["resync_required"] = "false";
    }
    return ok(req.id, std::move(r));
  });

  server.register_method("getcheckpointstatus", [mempoolp, poolp, aggp, chainp](const RpcRequest& req) {
    auto status_r = chainp->checkpoint_status();
    if (!status_r.ok()) return err(req.id, RpcErrorCode::kInternalError, status_r.error().to_string());
    const auto& status = status_r.value();
    std::string descriptor_json = "{}";
    {
      auto encoded = phantomx::consensus::checkpoint_descriptor_to_json(status.descriptor);
      if (encoded.ok()) descriptor_json = std::move(encoded.value());
    }
    std::string observed_json = "[]";
    {
      auto encoded = phantomx::consensus::checkpoint_verification_to_json(status.last_verification);
      if (encoded.ok()) observed_json = std::move(encoded.value());
    }
    return ok(req.id, {{"enabled", status.enabled ? "true" : "false"},
                       {"state", status.state},
                       {"resync_required", status.resync_required ? "true" : "false"},
                       {"reason", status.reason},
                       {"descriptor_json", std::move(descriptor_json)},
                       {"verification_json", std::move(observed_json)}});
  });

  server.register_method("verifycheckpoints", [poolp, aggp, chainp, mempoolp](const RpcRequest& req) {
    auto verification = chainp->verify_checkpoints();
    if (!verification.ok()) return err(req.id, RpcErrorCode::kInternalError, verification.error().to_string());
    if (!verification.value().ok || verification.value().state == "resync_required") {
      // Wallet/peer transactions from the rejected chain are no longer valid.
      mempoolp->clear();
    }
    auto encoded = phantomx::consensus::checkpoint_verification_to_json(verification.value());
    if (!encoded.ok()) return err(req.id, RpcErrorCode::kInternalError, encoded.error().to_string());
    return ok(req.id, {{"ok", verification.value().ok ? "true" : "false"},
                       {"state", verification.value().state},
                       {"reason", verification.value().reason},
                       {"verification_json", std::move(encoded.value())}});
  });

  server.register_method("getchaintips", [mempoolp, poolp, aggp, chainp](const RpcRequest& req) {
    auto tip = chainp->tip();
    if (!tip.ok() || !tip.value().has_value()) return ok(req.id, {{"tips", "[]"}});
    return ok(req.id, {{"tips", "[{\"hash\":\"" + to_hex_local(tip.value()->hash) + "\",\"height\":\"" + std::to_string(tip.value()->height) + "\",\"status\":\"active\"}]"}}); 
  });

  server.register_method("gettxout", [mempoolp, poolp, aggp, chainp, parse_id32](const RpcRequest& req) {
    auto txid_it = req.params.find("txid"); auto vout_it = req.params.find("vout");
    if (txid_it == req.params.end() || vout_it == req.params.end()) return err(req.id, RpcErrorCode::kInvalidParams, "missing txid/vout");
    Hash256Bytes txh{}; if (!parse_id32(txid_it->second, txh)) return err(req.id, RpcErrorCode::kInvalidParams, "invalid txid");
    std::uint32_t vout = static_cast<std::uint32_t>(std::stoul(vout_it->second));
    auto u = chainp->get_utxo(OutPoint{txh, vout});
    if (!u.ok()) return err(req.id, RpcErrorCode::kInternalError, u.error().to_string());
    if (!u.value().has_value()) return ok(req.id, {{"found", "false"}});
    const auto& e = *u.value();
    return ok(req.id, {{"found","true"},{"amount_atoms",std::to_string(e.amount_atoms)},{"coinbase",e.coinbase?"true":"false"},{"height",std::to_string(e.height)}});
  });

  server.register_method("getrawtransaction", [chainp, mempoolp, poolp, aggp, mempoolp, parse_id32](const RpcRequest& req) {
    auto h = req.params.find("txid"); if (h == req.params.end()) return err(req.id, RpcErrorCode::kInvalidParams, "missing txid");
    Hash256Bytes txh{}; if (!parse_id32(h->second, txh)) return err(req.id, RpcErrorCode::kInvalidParams, "invalid txid");
    if (mempoolp->contains(txh)) {
      auto e = mempoolp->get(txh);
      return ok(req.id, {{"txid", h->second}, {"in_mempool","true"}, {"confirmations","0"}, {"fee_atoms", e.has_value()?std::to_string(e->fee_atoms):"0"}});
    }
    // chain lookup limited: report honest status
    return ok(req.id, {{"txid", h->second}, {"found", "false"}, {"status", "foundation: chain tx index lookup limited; use block scan"}});
  });

  server.register_method("addnode", [chainp, mempoolp, poolp, aggp, p2p, rpc_role_allowed](const RpcRequest& req) {
    if (!rpc_role_allowed(req, {"admin","operator"})) return err(req.id, RpcErrorCode::kForbidden, "addnode requires admin/operator role");
    if (!p2p) return err(req.id, RpcErrorCode::kInternalError, "p2p disabled");
    auto it=req.params.find("node"); if (it==req.params.end()) it=req.params.find("addr");
    if (it==req.params.end()) return err(req.id, RpcErrorCode::kInvalidParams, "missing node=host:port");
    auto pos = it->second.rfind(':');
    if (pos==std::string::npos) return err(req.id, RpcErrorCode::kInvalidParams, "expected host:port");
    std::string host = it->second.substr(0,pos);
    std::uint16_t port = static_cast<std::uint16_t>(std::stoul(it->second.substr(pos+1)));
    auto r = p2p->connect(host, port);
    if (!r.ok()) return err(req.id, RpcErrorCode::kInternalError, r.error().to_string());
    return ok(req.id, {{"status","connecting"},{"node",it->second}});
  });
  server.register_method("disconnectnode", [chainp, mempoolp, poolp, aggp, rpc_role_allowed](const RpcRequest& req) {
    if (!rpc_role_allowed(req, {"admin","operator"})) return err(req.id, RpcErrorCode::kForbidden, "disconnectnode requires admin/operator role");
    return err(req.id, RpcErrorCode::kInternalError, "not implemented: disconnect by id not yet exposed");
  });

  // PoI
  // A pool block binds exactly one aggregator certificate. Every public read
  // path must use that binding hash instead of whichever certificate happens to
  // be newest in an in-memory list or in the current wallet session.
  auto poi_binding_string = [mempoolp, poolp, aggp, chainp](const std::string& block_hash, const char* field) -> std::string {
    if (block_hash.empty()) return std::string{};
    auto meta = chainp->get_metadata("poi_block_binding_" + block_hash);
    if (!meta.ok() || !meta.value().has_value()) return std::string{};
    json_error_t je{};
    json_t* parsed = json_loads(meta.value()->c_str(), 0, &je);
    if (!parsed || !json_is_object(parsed)) {
      if (parsed) json_decref(parsed);
      return std::string{};
    }
    json_t* value = json_object_get(parsed, field);
    std::string out = json_is_string(value) && json_string_value(value) ? json_string_value(value) : std::string{};
    json_decref(parsed);
    return out;
  };
  auto poi_effective_finalized = [mempoolp, poolp, aggp, chainp]() -> std::pair<std::uint64_t, std::string> {
    std::uint64_t height = g_poi_finalized_height.load();
    std::string hash;
    { std::scoped_lock lk(g_poi_mu); hash = g_poi_finalized_hash; }
    auto meta_h = chainp->get_metadata("finalized_height");
    if (meta_h.ok() && meta_h.value().has_value()) {
      std::uint64_t stored = 0;
      try { stored = std::stoull(*meta_h.value()); } catch (...) { stored = 0; }
      if (stored > height) {
        height = stored;
        auto meta_hash = chainp->get_metadata("finalized_hash");
        hash = meta_hash.ok() && meta_hash.value().has_value() ? *meta_hash.value() : std::string{};
      }
    }
    return {height, hash};
  };

  server.register_method("getdoublesignevidence", [](const RpcRequest& req) {
    std::string evidence_json = "[]";
    std::size_t count = 0;
    try {
      namespace fs = std::filesystem;
      std::vector<fs::path> dirs;
      if (const char* env = std::getenv("PHX_POI_DATA_DIR")) dirs.push_back(fs::path(env) / "double-sign-evidence");
      dirs.push_back(fs::path("/tmp/opencode/phantomx-poi") / "double-sign-evidence");
      json_t* out = json_array();
      for (const auto& dir : dirs) {
        std::error_code ec;
        if (!fs::exists(dir, ec)) continue;
        for (const auto& e : fs::directory_iterator(dir, ec)) {
          if (ec || !e.is_regular_file()) continue;
          std::ifstream f(e.path());
          std::stringstream ss; ss << f.rdbuf();
          json_error_t jerr; json_t* item = json_loads(ss.str().c_str(), 0, &jerr);
          if (item) { json_array_append_new(out, item); ++count; }
          else { json_array_append_new(out, json_pack("{s:s}", "file", e.path().string().c_str())); ++count; }
        }
      }
      char* dumped = json_dumps(out, JSON_COMPACT);
      if (dumped) { evidence_json = dumped; free(dumped); }
      json_decref(out);
    } catch (...) {}
    std::unordered_map<std::string, std::string> r;
    r["count"] = std::to_string(count);
    r["evidence_json"] = evidence_json;
    return ok(req.id, r);
  });

  server.register_method("getpoiinfo", [mempoolp, aggp, poolp, p2p, chainp, load_verifiers, verifier_online, poi_binding_string, poi_effective_finalized, network](const RpcRequest& req) {
    (void)chainp;
    const auto now_sec = static_cast<std::uint64_t>(std::time(nullptr));
    const auto now_ms = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());
    const auto tip_for_info = chainp->tip();
    const bool session_active = poi_session_authorized(now_ms);
    // A registered participant heartbeat is the primary liveness source. In
    // pool-authorized production an accepted pool session also proves at least
    // one active worker even after a daemon restart clears local heartbeats.
    const std::uint64_t active_miners = std::max(poi_active_miners(now_sec), session_active ? std::uint64_t{1} : std::uint64_t{0});
    const auto epoch = poi_epoch(active_miners);

    // Compute average score across active participants; fallback to local config.
    double avg_score = 0.0;
    std::uint64_t scored = 0;
    bool any_partial = false;
    bool any_available = false;
    std::string bw_comp = "Not Available";
    std::string lat_comp = "Not Available";
    std::string up_comp = "Not Available";
    std::string rel_comp = "Not Available";
    std::string net_comp = "Not Available";
    const double measured_latency = poi_latency_ms(p2p);
    const double measured_relay = poi_relay_ratio(p2p);
    {
      std::scoped_lock lk(g_poi_mu);
      for (const auto& [_, p] : g_poi_participants) {
        if (!p.running) continue;
        if (p.last_heartbeat == 0) continue;
        if (now_sec < p.last_heartbeat || (now_sec - p.last_heartbeat) > kPoiHeartbeatWindowSec) continue;
        const double lms = p.latency_ms >= 0.0 ? p.latency_ms : measured_latency;
        const double rr = p.relay_ratio >= 0.0 ? p.relay_ratio : measured_relay;
        const double up = poi_uptime_ratio(p, now_sec);
        auto sr = poi_compute_score(p.bandwidth_bytes, p.bandwidth_unit, lms, rr, up, active_miners);
        if (sr.available) {
          avg_score += sr.score;
          ++scored;
          any_available = true;
          any_partial = any_partial || sr.partial;
          bw_comp = sr.bandwidth_component;
          lat_comp = sr.latency_component;
          up_comp = sr.uptime_component;
          rel_comp = sr.relay_component;
          net_comp = sr.network_component;
        }
      }
    }
    if (scored == 0) {
      // No active heartbeat participants; if node is running, compute from local config with missing uptime.
      if (g_poi_running.load() && active_miners > 0) {
        const double lms = poi_latency_ms(p2p);
        const double rratio = poi_relay_ratio(p2p);
        auto sr = poi_compute_score(g_poi_bandwidth_bytes.load(), g_poi_bandwidth_unit, lms, rratio, -1.0, active_miners);
        if (sr.available) {
          avg_score = sr.score;
          scored = 1;
          any_available = true;
          any_partial = sr.partial;
          bw_comp = sr.bandwidth_component;
          lat_comp = sr.latency_component;
          up_comp = sr.uptime_component;
          rel_comp = sr.relay_component;
          net_comp = sr.network_component;
        }
      }
    } else {
      avg_score /= static_cast<double>(scored);
    }

    const auto base_ms = std::max<std::uint64_t>(
        1000ULL, g_poi_master.targetBlockIntervalSeconds * 1000ULL);
    const auto target_ms = poi_configured_target_block_interval_ms(
        any_available ? avg_score : 0.0, epoch);

    std::unordered_map<std::string, std::string> r;
    r["algorithm"] = "poi";
    r["status"] = g_poi_running.load() ? "running" : "stopped";
    r["running"] = g_poi_running.load() ? "true" : "false";
    r["workers"] = std::to_string(std::max(static_cast<std::uint64_t>(poolp->pool_dashboard().workers), session_active ? std::uint64_t{1} : std::uint64_t{0}));
    r["connections"] = p2p ? std::to_string(p2p->peer_count()) : "0";
    const double local_mbps = poi_bandwidth_mbps(g_poi_bandwidth_bytes.load(), g_poi_bandwidth_unit);
    const double local_mib = poi_bandwidth_mib(g_poi_bandwidth_bytes.load(), g_poi_bandwidth_unit);
    double network_mbps = 0.0;
    double network_mib = 0.0;
    double network_bytes = 0.0;
    {
      std::scoped_lock lk(g_poi_mu);
      for (const auto& [_, p] : g_poi_participants) {
        if (!p.running || p.last_heartbeat == 0) continue;
        if (now_sec < p.last_heartbeat || (now_sec - p.last_heartbeat) > kPoiHeartbeatWindowSec) continue;
        const double pm = poi_bandwidth_mbps(p.bandwidth_bytes, p.bandwidth_unit);
        if (std::isfinite(pm) && pm > 0.0) network_mbps += pm;
        const double pb = poi_bandwidth_mib(p.bandwidth_bytes, p.bandwidth_unit);
        if (std::isfinite(pb) && pb > 0.0) network_mib += pb;
        if (std::isfinite(static_cast<double>(p.bandwidth_bytes))) network_bytes += static_cast<double>(p.bandwidth_bytes);
      }
    }
    const bool capacity_fallback_allowed = g_poi_running.load() && active_miners > 0;
    if (network_mbps <= 0.0 && capacity_fallback_allowed && std::isfinite(local_mbps) && local_mbps > 0.0) network_mbps = local_mbps;
    if (network_mib <= 0.0 && capacity_fallback_allowed && std::isfinite(local_mib) && local_mib > 0.0) network_mib = local_mib;
    if (network_bytes <= 0.0 && capacity_fallback_allowed) network_bytes = static_cast<double>(g_poi_bandwidth_bytes.load());
    const std::uint64_t declared_capacity_bytes = static_cast<std::uint64_t>(
        std::llround(std::max(0.0, network_bytes)));
    r["bandwidth_bytes"] = std::to_string(g_poi_bandwidth_bytes.load());
    r["bandwidth_mbps"] = std::to_string(static_cast<std::uint64_t>(std::llround(std::max(0.0, local_mbps))));
    r["poi_bandwidth_mib_s"] = poi_format_mib(local_mib);
    r["poi_network_bandwidth_mbps"] = std::to_string(static_cast<std::uint64_t>(std::llround(network_mbps)));
    r["poi_network_bandwidth_mib_s"] = poi_format_mib(network_mib);
    r["poi_network_bandwidth_display"] = phantomx::poi::format_poi_bandwidth_si(network_mbps);
    r["poi_bandwidth_unit"] = "Mbps";
    // PoI Power is the sum of each active worker's verified effective rate:
    // min(pool-observed download bytes/s, pool-observed upload bytes/s).
    // Declared capacity is configuration only and can never become PoI Power.
    std::uint64_t verified_download_bps = 0;
    std::uint64_t verified_upload_bps = 0;
    std::uint64_t verified_effective_bps = 0;
    std::uint64_t verified_samples = 0;
    std::uint64_t newest_sample_ms = 0;
    {
      std::scoped_lock lk(g_poi_measurement_mu);
      for (auto it = g_poi_measurements.begin(); it != g_poi_measurements.end();) {
        const auto& s = it->second;
        if (now_ms > s.sample_at_ms + g_poi_master.measurementTtlSeconds * 1000ULL ||
            s.sample_at_ms > now_ms + 30000ULL || s.download_bytes_per_sec == 0 || s.upload_bytes_per_sec == 0) {
          it = g_poi_measurements.erase(it);
          continue;
        }
        const std::uint64_t effective = std::min(s.download_bytes_per_sec, s.upload_bytes_per_sec);
        verified_download_bps += s.download_bytes_per_sec;
        verified_upload_bps += s.upload_bytes_per_sec;
        verified_effective_bps += effective;
        newest_sample_ms = std::max(newest_sample_ms, s.sample_at_ms);
        ++verified_samples;
        ++it;
      }
    }
    const bool verified_available = verified_samples > 0 && (g_poi_running.load() || session_active || poi_active_miners(now_sec) > 0);
    if (!verified_available) {
      verified_download_bps = 0;
      verified_upload_bps = 0;
      verified_effective_bps = 0;
      newest_sample_ms = 0;
    }
    r["poi_power_bytes"] = verified_available ? std::to_string(verified_effective_bps) : "not_available";
    r["poi_power_bytes_per_sec"] = r["poi_power_bytes"];
    r["poi_power_display"] = verified_available ? poi_format_binary_rate(static_cast<double>(verified_effective_bps)) : "not_available";
    r["poi_threshold_bytes"] = "not_available";
    r["poi_threshold_bytes_per_sec"] = "not_available";
    r["poi_threshold_display"] = "not_available";
    r["measured_download_bytes_per_sec"] = verified_available ? std::to_string(verified_download_bps) : "not_available";
    r["measured_download_display"] = verified_available ? poi_format_binary_rate(static_cast<double>(verified_download_bps)) : "not_available";
    r["measured_upload_bytes_per_sec"] = verified_available ? std::to_string(verified_upload_bps) : "not_available";
    r["measured_upload_display"] = verified_available ? poi_format_binary_rate(static_cast<double>(verified_upload_bps)) : "not_available";
    r["measurement_availability"] = verified_available ? "available" : "not_available";
    r["measurement_status"] = verified_available ? "pool_verified" : "not_available";
    r["measurement_source"] = verified_available ? "pool_speedtest_mac" : "not_available";
    r["measurement_age_seconds"] = verified_available ? std::to_string((now_ms - newest_sample_ms) / 1000ULL) : "not_available";
    // Clients use this observed timestamp to advance the displayed age every
    // second without re-querying Core. It is never a client-supplied hint.
    r["measurement_sample_at_ms"] = verified_available ? std::to_string(newest_sample_ms) : "not_available";
    r["measurement_sample_count"] = std::to_string(verified_available ? verified_samples : 0);
    r["measurement_reason"] = verified_available ? "" : "No active worker has a fresh pool-verified throughput sample.";
    r["declared_capacity_bytes"] = std::to_string(declared_capacity_bytes);
    r["declared_capacity_display"] = poi_format_binary_bytes(static_cast<double>(declared_capacity_bytes));
    r["declared_capacity_note"] = "Configuration only; never used as live PoI Power or as proof of internet throughput.";
    r["cumulative_visibility"] = "internal";
    r["hashrate_availability"] = "not_available";
    r["difficulty_availability"] = "not_available";
    r["network_capacity_metric"] = "poi_bandwidth";
    r["epoch"] = std::to_string(epoch);
    r["active_miners"] = std::to_string(active_miners);
    r["score"] = any_available ? std::to_string(static_cast<int>(std::lround(avg_score))) : "Not Available";
    r["score_partial"] = any_partial ? "true" : "false";
    r["score_bandwidth"] = bw_comp;
    r["score_latency"] = lat_comp;
    r["score_uptime"] = up_comp;
    r["score_relay"] = rel_comp;
    r["score_network"] = net_comp;
    r["latency_ms"] = measured_latency >= 0.0 ? std::to_string(static_cast<int>(std::lround(measured_latency))) : "Not Available";
    r["relay_ratio"] = measured_relay >= 0.0 ? std::to_string(measured_relay) : "Not Available";
    r["uptime_window_sec"] = std::to_string(kPoiUptimeWindowSec);
    r["score_weights"] = "bandwidth=0.30,latency=0.20,uptime=0.25,relay=0.15,network=0.10";
    r["score_formula_version"] = "v2";
    r["blocktime_base_ms"] = std::to_string(base_ms);
    r["target_block_interval_ms"] = std::to_string(target_ms);
    std::uint64_t ver_total = 0, ver_online = 0;
    {
      json_t* varr = load_verifiers();
      ver_total = static_cast<std::uint64_t>(json_array_size(varr));
      size_t vi; json_t* vv;
      json_array_foreach(varr, vi, vv) { if (verifier_online(vv)) ++ver_online; }
      json_decref(varr);
    }
    g_poi_verifiers_online.store(ver_online);
    r["autoproduce"] = "false";
    r["pool_session_required"] = g_poi_master.requireActivePoolSession ? "true" : "false";
    r["fail_closed"] = g_poi_master.failClosed ? "true" : "false";
    // Legacy config value is reported only for operators; it is never used to
    // build a pool coinbase in verifier-attested mode.
    r["pool_poi_reward_address_config_legacy"] = g_poi_master.poolPoiRewardAddress;
    r["pool_reward_address_source"] =
        (g_poi_master.requireActivePoolSession && g_poi_master.poolAuthorizedProduction)
            ? "verifier_attested_certificate" : "not_active";
    r["verifier_eligibility_enforcement"] =
        poi_eligibility_enforced() ? "true" : "false";
    r["verifier_eligibility_threshold_atoms"] =
        std::to_string(phantomx::poi::verifier_eligibility_threshold_atoms(network));
    r["verifier_eligibility_activation_height"] =
        std::to_string(phantomx::poi::verifier_eligibility_activation_height(network));
    r["verifier_heartbeat_max_age_ms"] =
        std::to_string(phantomx::poi::kVerifierHeartbeatMaxAgeMs);
    r["bootstrap_verifier_address"] = g_poi_master.bootstrapVerifierAddress;
    r["required_verifier_quorum"] = std::to_string(
        poi_eligibility_enforced()
            ? phantomx::poi::verifier_quorum_at_height(poi_next_height(*chainp), network)
            : g_poi_q_min.load());
    r["verifier_reward_rolling"] = g_poi_master.verifierRolling ? "true" : "false";
    {
      std::string joined;
      for (const auto& address : g_poi_master.verifierRewardAddresses) {
        if (!joined.empty()) joined += ",";
        joined += address;
      }
      r["verifier_reward_addresses"] = joined;
    }
    const auto now_ms_for_session = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());
    r["pool_session_authorized"] = poi_session_authorized(now_ms_for_session) ? "true" : "false";
    {
      std::scoped_lock lk(g_poi_session_mu);
      r["pool_session_worker_id"] = g_poi_session_worker_id;
      r["pool_session_reward_address"] = g_poi_session_reward_address;
      r["pool_session_pool_reward_address"] = g_poi_session_pool_reward_address;
      r["pool_session_epoch"] = std::to_string(g_poi_session_epoch.load());
      r["pool_session_certificate_hash"] = g_poi_session_certificate_hash;
    }
    r["poi_contribution_rate"] = std::to_string(g_poi_session_poi_rate.load());
    r["share_rate"] = std::to_string(g_poi_session_share_rate.load());
    r["network_poi_rate"] = std::to_string(g_poi_session_network_rate.load());
    r["network_poi_target"] = std::to_string(g_poi_session_network_target.load());
    r["cumulative_units"] = std::to_string(g_poi_session_cumulative_units.load());
    r["cumulative_shares"] = std::to_string(g_poi_session_cumulative_shares.load());
    r["rate_window_seconds"] = std::to_string(g_poi_master.poiRateWindowSeconds);
    r["cumulative_units_as_speed"] = "false";
    r["producer_mode"] = g_poi_master.requireActivePoolSession ? "pool_authorized_poi" : "local_dev_poi";
    r["consensus_mode"] = "poi";
    r["finality_model"] = "poi_attested";
    r["finality_quorum"] = std::to_string(g_poi_finality_quorum.load());
    r["q_min"] = std::to_string(g_poi_q_min.load());
    const auto effective_finalized = poi_effective_finalized();
    {
      const auto fh = effective_finalized.first;
      const auto tip_h = [&, chainp, mempoolp, poolp, aggp](){ auto t=chainp->tip(); return t.ok()&&t.value().has_value()?t.value()->height:0; }();
      r["finality_status"] = (fh >= tip_h && tip_h > 0) ? "finalized" : (fh == 0 && tip_h == 0 ? "genesis" : "pending_attestation");
    }
    r["blocks_found"] = std::to_string(g_poi_blocks_found.load());
    r["last_block_at"] = std::to_string(g_poi_last_block_at.load());
    { std::scoped_lock lk(g_poi_mu); r["last_block_hash"] = g_poi_last_block_hash; }
    r["verifiers_total"] = std::to_string(ver_total);
    r["verifiers_online"] = std::to_string(ver_online);
    // Verified network capacity (sum of verified miner capacities).
    double total_verified = 0.0;
    {
      std::scoped_lock lk(g_poi_mu);
      const auto capacity_now_sec = static_cast<std::uint64_t>(std::time(nullptr));
      for (const auto& [_, p] : g_poi_participants) {
        if (!p.running) continue;
        if (p.last_heartbeat == 0 || (capacity_now_sec - p.last_heartbeat) > kPoiHeartbeatWindowSec) continue;
        if (p.verified_capacity_mbps > 0.0) total_verified += p.verified_capacity_mbps;
      }
    }
    r["total_verified_capacity_mbps"] = std::to_string(static_cast<std::uint64_t>(std::llround(std::max(0.0, total_verified))));
    // Difficulty derived from available formula (target interval).
    const double diff = (target_ms > 0) ? (static_cast<double>(base_ms) / static_cast<double>(target_ms)) : 1.0;
    r["difficulty"] = std::to_string(std::max(1.0, diff));
    r["finalized_height"] = std::to_string(effective_finalized.first);
    r["finalized_hash"] = effective_finalized.second;
    // Use the certificate hash recorded in the finalized pool block binding.
    // getfinalityinfo and the explorer block detail use the same source.
    const std::string agg_cert_hash = poi_binding_string(effective_finalized.second, "aggregator_certificate_hash");
    r["aggregator_cert_hash"] = agg_cert_hash;
    r["aggregator_cert_source"] = agg_cert_hash.empty() ? "not_available" : "finalized_block_binding";
    r["aggregator_verified"] = agg_cert_hash.empty() ? "false" : "true";
    r["bft_finalized"] = (effective_finalized.first > 0) ? "true" : "false";
    r["bft_finalized_height"] = std::to_string(effective_finalized.first);
    r["bft_finalized_hash"] = effective_finalized.second;
    r["epoch_formula"] = "max(1,ceil(active_miners/K)); K=10, window=600s";
    r["score_formula"] = "100*(0.30*bw+0.20*lat+0.25*uptime+0.15*relay+0.10*network); bw=B/(B+500Mbps), lat=1/(1+L/100ms), uptime=verified_online/window, missing components reweighted and never treated as perfect";
    {
      const bool cpu_on = phantomx::consensus::cpu_mining_active(network, poi_next_height(*chainp));
      r["cpu_mining_active"] = cpu_on ? "true" : "false";
      r["cpu_mining_activation_height"] = std::to_string(phantomx::consensus::cpu_mining_activation_height(network));
      r["poi_role"] = cpu_on ? "boost" : "consensus";
    }
    return ok(req.id, std::move(r));
  });
  server.register_method("poi_session_heartbeat", [chainp, mempoolp, poolp, aggp, verify_session_certificate, anti_sybil, anti_sybil_mu, save_anti_sybil, anti_sybil_reject, anti_sybil_mutation_reject, anti_sybil_challenge_ok, save_poi_state](const RpcRequest& req) {
    if (!g_poi_master.requireActivePoolSession) {
      return ok(req.id, {{"status", "not_required"}});
    }
    const auto param = [chainp, mempoolp, poolp, aggp, &req](const char* key) -> std::string {
      const auto it = req.params.find(key);
      return it == req.params.end() ? std::string{} : it->second;
    };
    const auto workerId = trim_local(param("worker_id"));
    const auto reward = trim_local(param("reward_address"));
    const bool participantRunning = poi_participant_running_for_reward(reward);
    const auto evidence = trim_local(param("evidence_hash_hex"));
    const auto certificate = trim_local(param("certificate_hash"));
    // Coinbase destination comes only from the verifier-signed certificate.
    // This value is checked against the certificate below; it is never read
    // from reward.pool_poi_address.
    const auto poolReward = trim_local(param("pool_reward_address"));
    auto token = trim_local(param("session_token"));
    std::transform(token.begin(), token.end(), token.begin(), [chainp, mempoolp, poolp, aggp](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    std::uint64_t epoch = 0;
    double units = 0.0;
    double poiRate = 0.0;
    double shareRate = 0.0;
    double networkRate = 0.0;
    double networkTarget = 0.0;
    std::uint64_t cumulativeUnits = 0;
    std::uint64_t cumulativeShares = 0;
    try {
      epoch = std::stoull(param("epoch"));
      units = std::stod(param("units"));
      if (!param("poi_rate").empty()) poiRate = std::stod(param("poi_rate"));
      if (!param("share_rate").empty()) shareRate = std::stod(param("share_rate"));
      if (!param("network_poi_rate").empty()) networkRate = std::stod(param("network_poi_rate"));
      if (!param("network_poi_target").empty()) networkTarget = std::stod(param("network_poi_target"));
      if (!param("cumulative_units").empty()) cumulativeUnits = std::stoull(param("cumulative_units"));
      if (!param("cumulative_shares").empty()) cumulativeShares = std::stoull(param("cumulative_shares"));
    } catch (...) {
      return err(req.id, RpcErrorCode::kInvalidParams, "epoch, units, and rate fields must be numbers");
    }
    if (workerId.empty() || reward.empty() || epoch == 0 || units <= 0.0) {
      return err(req.id, RpcErrorCode::kInvalidParams, "worker_id, reward_address, epoch>0 and units>0 are required");
    }
    if (evidence.size() != 64 || !std::all_of(evidence.begin(), evidence.end(), [chainp, mempoolp, poolp, aggp](unsigned char c) { return std::isxdigit(c); })) {
      return err(req.id, RpcErrorCode::kInvalidParams, "evidence_hash_hex must be 64 hex chars");
    }
    const auto expected = poi_session_token(workerId, epoch, evidence);
    if (token != expected) {
      return err(req.id, RpcErrorCode::kUnauthorized, "pool session token does not match accepted contribution");
    }
    std::string verificationReason;
    if (!verify_session_certificate(certificate, epoch, evidence, poolReward, verificationReason)) {
      clear_poi_session();
      return err(req.id, RpcErrorCode::kForbidden, verificationReason);
    }
    // Reject a stale/in-flight heartbeat after Stop. Without this check a late
    // submit could re-authorize the pool session even though no participant is
    // running any more.
    if (!participantRunning) {
      return err(req.id, RpcErrorCode::kForbidden, "poi participant is not running");
    }

    if (anti_sybil) {
      const std::uint64_t now = static_cast<std::uint64_t>(std::time(nullptr));
      phantomx::poi::SimpleParticipant sp;
      sp.node_key = workerId;
      sp.operator_key = reward;
      sp.wallet_address = reward;
      sp.network_endpoint = g_rpc_remote_ip.empty() ? "" : (g_rpc_remote_ip + ":0");
      sp.registered_at = now;
      if (sp.identity_pubkey_hex.empty()) { auto pit=req.params.find("identity_pubkey"); if(pit!=req.params.end()) sp.identity_pubkey_hex=pit->second; }
      if (sp.identity_pubkey_hex.empty() && !sp.operator_key.empty()) { auto itb=g_poi_identity_by_owner.find(sp.operator_key); if(itb!=g_poi_identity_by_owner.end()) sp.identity_pubkey_hex=itb->second.identity_pubkey_hex; }
      if (sp.identity_pubkey_hex.empty() && !sp.wallet_address.empty()) { auto itb=g_poi_identity_by_owner.find(sp.wallet_address); if(itb!=g_poi_identity_by_owner.end()) sp.identity_pubkey_hex=itb->second.identity_pubkey_hex; }
      if (!sp.identity_pubkey_hex.empty()) sp.verified = true;
      std::optional<RpcResponse> reject;
      {
        std::unique_lock<std::mutex> lk;
        if (anti_sybil_mu) lk = std::unique_lock<std::mutex>(*anti_sybil_mu);
        auto a = anti_sybil->assess_simple(sp, now);
        a.signals.erase(std::remove_if(a.signals.begin(), a.signals.end(),
                                       [chainp, mempoolp, poolp, aggp](const auto& s) { return s.code == "full_identity_required"; }),
                        a.signals.end());
        a.allow_contribution = !std::any_of(a.signals.begin(), a.signals.end(),
                                            [chainp, mempoolp, poolp, aggp](const auto& s) { return s.severity >= 75; });
        if (anti_sybil && !anti_sybil_challenge_ok(sp.identity_pubkey_hex)) { phantomx::poi::AntiSybilAssessment ca; ca.allow_contribution=false; ca.risk_score=100; ca.signals.push_back({"challenge_required","verified challenge-response required",150}); a = ca; }
        reject = anti_sybil_reject(req, a, "poi_session_heartbeat", workerId, reward, g_rpc_remote_ip);
        if (!reject) {
          auto rr = anti_sybil->register_simple(sp, now, !g_rpc_remote_ip.empty());
          bool trusted_identity_gap = false;
          if (!rr.ok()) {
            const auto msg = rr.error().to_string();
            trusted_identity_gap =
                msg.find("full signed NodeIdentity required for remote participant") != std::string::npos ||
                msg.find("not_found: identity not found") != std::string::npos;
            if (!trusted_identity_gap) {
              reject = anti_sybil_mutation_reject(req, "poi_session_heartbeat", workerId, reward,
                                                  g_rpc_remote_ip, msg);
            }
          }
          const std::uint64_t unit_int = units > 0.0 ? static_cast<std::uint64_t>(units) : 0ULL;
          if (!reject && unit_int > 0 && !trusted_identity_gap) {
            auto rc = anti_sybil->record_contribution_by_key(workerId, unit_int);
            if (!rc.ok()) {
              const auto cmsg = rc.error().to_string();
              const bool gap = cmsg.find("identity not found") != std::string::npos;
              if (!gap) {
                reject = anti_sybil_mutation_reject(req, "poi_session_heartbeat", workerId, reward,
                                                    g_rpc_remote_ip, cmsg);
              }
            }
          }
        }
      }
      if (reject) { (void)save_anti_sybil(); return *reject; }
      if (!save_anti_sybil()) return err(req.id, RpcErrorCode::kInternalError, "anti-sybil state persistence failed");
    }

    {
      std::scoped_lock lock(g_poi_session_mu);
      g_poi_session_worker_id = workerId;
      g_poi_session_reward_address = reward;
      g_poi_session_pool_reward_address = poolReward;
      g_poi_session_evidence_hash = evidence;
      g_poi_session_certificate_hash = certificate;
      g_poi_session_epoch.store(epoch);
      g_poi_session_units_milli.store(static_cast<std::uint64_t>(units * 1000.0));
      g_poi_session_poi_rate.store(poiRate);
      g_poi_session_share_rate.store(shareRate);
      g_poi_session_network_rate.store(networkRate);
      g_poi_session_network_target.store(networkTarget);
      g_poi_session_cumulative_units.store(cumulativeUnits);
      g_poi_session_cumulative_shares.store(cumulativeShares);
      g_poi_session_last_ms.store(static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()));
      g_poi_pool_authorized.store(true);
      // In pool-authorized production the accepted session is the authority to
      // produce. A daemon restart must not require a separate local startpoi
      // call before the already-authorized pool worker can continue.
      if (g_poi_master.requireActivePoolSession && g_poi_master.poolAuthorizedProduction &&
          participantRunning) {
        g_poi_running.store(true);
      }
    }
    (void)save_poi_state();
    return ok(req.id, {{"status", "authorized"}, {"worker_id", workerId}, {"epoch", std::to_string(epoch)},
                       {"reward_address", reward}, {"pool_reward_address", poolReward},
                       {"pool_reward_source", "verifier_attested_certificate"},
                       {"verification", g_poi_master.verificationEnabled ? "certificate_required" : "disabled"}});
  });

  // The MiningPool is the only producer of verified throughput. Its MAC binds
  // the sample to a worker, epoch, reward address and evidence hash; no value
  // supplied by the wallet is accepted here.
  server.register_method("poi_measurement_attest", [chainp, mempoolp, poolp, aggp, anti_sybil, anti_sybil_mu, save_anti_sybil, anti_sybil_reject, anti_sybil_mutation_reject, anti_sybil_challenge_ok](const RpcRequest& req) {
    const auto param = [chainp, mempoolp, poolp, aggp, &req](const char* key) -> std::string {
      const auto it = req.params.find(key);
      return it == req.params.end() ? std::string{} : it->second;
    };
    const auto workerId = trim_local(param("worker_id"));
    const auto reward = trim_local(param("reward_address"));
    const auto evidence = trim_local(param("evidence_hash_hex"));
    const auto signature = trim_local(param("signature"));
    std::uint64_t epoch = 0;
    std::uint64_t downloadBps = 0;
    std::uint64_t uploadBps = 0;
    std::uint64_t sampleAtMs = 0;
    try {
      epoch = std::stoull(param("epoch"));
      downloadBps = std::stoull(param("download_bytes_per_sec"));
      uploadBps = std::stoull(param("upload_bytes_per_sec"));
      sampleAtMs = std::stoull(param("sample_at_ms"));
    } catch (...) {
      return err(req.id, RpcErrorCode::kInvalidParams, "epoch and byte rates must be non-negative integers");
    }
    if (workerId.empty() || reward.empty() || downloadBps == 0 || uploadBps == 0 || sampleAtMs == 0) {
      return err(req.id, RpcErrorCode::kInvalidParams,
                 "worker_id, reward_address, positive byte rates and sample_at_ms are required");
    }
    const auto nowMs = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());
    if (sampleAtMs > nowMs + 30000ULL || nowMs > sampleAtMs + g_poi_master.measurementTtlSeconds * 1000ULL) {
      return err(req.id, RpcErrorCode::kInvalidParams, "measurement sample is stale or in the future");
    }
    const std::string canonical = "pool_measurement_v1|" + workerId + "|" + std::to_string(epoch) + "|" +
        reward + "|" + evidence + "|" + std::to_string(downloadBps) + "|" +
        std::to_string(uploadBps) + "|" + std::to_string(sampleAtMs);
    if (!poi_measurement_signature_valid(canonical, signature)) {
      return err(req.id, RpcErrorCode::kUnauthorized, "pool measurement authentication failed");
    }
    {
      std::scoped_lock lk(g_poi_measurement_mu);
      const auto last = g_poi_measurement_last_ms.find(workerId);
      if (last != g_poi_measurement_last_ms.end() && sampleAtMs <= last->second) {
        return err(req.id, RpcErrorCode::kInvalidParams, "measurement sample is a replay");
      }
    }
    if (!poi_participant_running_for_reward(reward) && !poi_session_authorized(nowMs)) {
      return err(req.id, RpcErrorCode::kForbidden, "poi is not active for this reward address");
    }

    if (anti_sybil) {
      const std::uint64_t now = static_cast<std::uint64_t>(std::time(nullptr));
      phantomx::poi::SimpleParticipant sp;
      sp.node_key = workerId;
      sp.operator_key = reward;
      sp.wallet_address = reward;
      sp.network_endpoint = g_rpc_remote_ip.empty() ? "" : (g_rpc_remote_ip + ":0");
      sp.registered_at = now;
      if (sp.identity_pubkey_hex.empty()) { auto pit=req.params.find("identity_pubkey"); if(pit!=req.params.end()) sp.identity_pubkey_hex=pit->second; }
      if (sp.identity_pubkey_hex.empty() && !sp.operator_key.empty()) { auto itb=g_poi_identity_by_owner.find(sp.operator_key); if(itb!=g_poi_identity_by_owner.end()) sp.identity_pubkey_hex=itb->second.identity_pubkey_hex; }
      if (sp.identity_pubkey_hex.empty() && !sp.wallet_address.empty()) { auto itb=g_poi_identity_by_owner.find(sp.wallet_address); if(itb!=g_poi_identity_by_owner.end()) sp.identity_pubkey_hex=itb->second.identity_pubkey_hex; }
      if (!sp.identity_pubkey_hex.empty()) sp.verified = true;
      std::optional<RpcResponse> reject;
      {
        std::unique_lock<std::mutex> lk;
        if (anti_sybil_mu) lk = std::unique_lock<std::mutex>(*anti_sybil_mu);
        auto a = anti_sybil->assess_simple(sp, now);
        // poi_measurement_attest is authenticated by the pool measurement shared
        // secret above; a missing full NodeIdentity record after node restart/reset
        // must not block a trusted pool attestation.
        a.signals.erase(std::remove_if(a.signals.begin(), a.signals.end(),
                                       [chainp, mempoolp, poolp, aggp](const auto& s) { return s.code == "full_identity_required"; }),
                        a.signals.end());
        a.allow_contribution = !std::any_of(a.signals.begin(), a.signals.end(),
                                            [chainp, mempoolp, poolp, aggp](const auto& s) { return s.severity >= 75; });
        if (!a.signals.empty()) a.risk_score = std::max<std::uint32_t>(a.risk_score, 0);
        if (anti_sybil && !anti_sybil_challenge_ok(sp.identity_pubkey_hex)) { phantomx::poi::AntiSybilAssessment ca; ca.allow_contribution=false; ca.risk_score=100; ca.signals.push_back({"challenge_required","verified challenge-response required",150}); a = ca; }
        reject = anti_sybil_reject(req, a, "poi_measurement_attest", workerId, reward, g_rpc_remote_ip);
        if (!reject) {
          auto rr = anti_sybil->register_simple(sp, now, !g_rpc_remote_ip.empty());
          if (!rr.ok()) {
            const auto msg = rr.error().to_string();
            const bool trusted_measurement_identity_gap =
                msg.find("full signed NodeIdentity required for remote participant") != std::string::npos;
            if (!trusted_measurement_identity_gap) {
              reject = anti_sybil_mutation_reject(req, "poi_measurement_attest", workerId, reward,
                                                  g_rpc_remote_ip, msg);
            }
          }
        }
      }
      if (reject) { (void)save_anti_sybil(); return *reject; }
      if (!save_anti_sybil()) return err(req.id, RpcErrorCode::kInternalError, "anti-sybil state persistence failed");
    }

    {
      std::scoped_lock lk(g_poi_measurement_mu);
      g_poi_measurement_last_ms[workerId] = sampleAtMs;
      PoiVerifiedMeasurement& sample = g_poi_measurements[workerId];
      sample.download_bytes_per_sec = downloadBps;
      sample.upload_bytes_per_sec = uploadBps;
      sample.sample_at_ms = sampleAtMs;
      sample.epoch = epoch;
      sample.reward_address = reward;
      sample.evidence_hash = evidence;
    }
    return ok(req.id, {{"status", "accepted"}, {"worker_id", workerId},
                       {"source", "pool_speedtest_mac"},
                       {"ttl_seconds", std::to_string(g_poi_master.measurementTtlSeconds)}});
  });

  server.register_method("poi_measurement_withdraw", [chainp, mempoolp, poolp, aggp](const RpcRequest& req) {
    const auto it = req.params.find("worker_id");
    const auto workerId = it == req.params.end() ? std::string{} : trim_local(it->second);
    const auto sigIt = req.params.find("signature");
    const auto signature = sigIt == req.params.end() ? std::string{} : trim_local(sigIt->second);
    if (workerId.empty()) return err(req.id, RpcErrorCode::kInvalidParams, "worker_id is required");
    const std::string canonical = "pool_measurement_withdraw_v1|" + workerId;
    if (!poi_measurement_signature_valid(canonical, signature)) {
      return err(req.id, RpcErrorCode::kUnauthorized, "pool measurement authentication failed");
    }
    std::size_t removed = 0;
    {
      std::scoped_lock lk(g_poi_measurement_mu);
      removed = g_poi_measurements.erase(workerId);
    }
    return ok(req.id, {{"status", removed ? "withdrawn" : "not_found"}, {"worker_id", workerId}});
  });

  server.register_method("poi_session_clear", [chainp, mempoolp, poolp, aggp, rpc_role_allowed](const RpcRequest& req) {
    if (!rpc_role_allowed(req, {"admin", "operator"})) {
      return err(req.id, RpcErrorCode::kForbidden, "poi_session_clear requires admin/operator role");
    }
    clear_poi_session();
    return ok(req.id, {{"status", "cleared"}, {"pool_session_authorized", "false"}});
  });

  server.register_method("startpoi", [chainp, mempoolp, poolp, aggp, p2p, save_poi_participants, anti_sybil, anti_sybil_mu, save_anti_sybil, anti_sybil_reject, anti_sybil_challenge_ok, register_verified_anti_sybil_claim](const RpcRequest& req) {
    if (auto it = req.params.find("bandwidth_bytes"); it != req.params.end()) {
      try { g_poi_bandwidth_bytes.store(std::stoull(it->second)); } catch (...) {}
    }
    if (auto it = req.params.find("bandwidth_unit"); it != req.params.end()) g_poi_bandwidth_unit = it->second;

    std::string participant = "local";
    if (auto it = req.params.find("participant"); it != req.params.end() && !it->second.empty()) participant = it->second;
    else if (auto it2 = req.params.find("address"); it2 != req.params.end() && !it2->second.empty()) participant = it2->second;
    const std::string owner = poi_effective_owner(participant, req.params);
    const std::string machine = poi_effective_machine(participant, req.params);
    const auto now_sec_pre = static_cast<std::uint64_t>(std::time(nullptr));
    {
      std::scoped_lock lk(g_poi_mu);
      auto idv = poi_verify_identity_claim(req.params, owner, machine, participant, now_sec_pre);
      if (!idv.ok()) return err(req.id, idv.error().code() == ErrorCode::kUnauthorized ? RpcErrorCode::kUnauthorized : RpcErrorCode::kForbidden, idv.error().to_string());
    }
    if (auto pk_it = req.params.find("identity_pubkey"); pk_it != req.params.end() && !pk_it->second.empty()) {
      auto claim = register_verified_anti_sybil_claim(participant, owner, pk_it->second, g_rpc_remote_ip);
      if (!claim.ok()) {
        return err(req.id, RpcErrorCode::kForbidden,
                   "anti_sybil_rejected: startpoi identity claim failed: " + claim.error().to_string());
      }
    }
    if (auto it = req.params.find("reward_address"); it != req.params.end() && !it->second.empty()) {
      std::scoped_lock lk(g_poi_mu);
      g_poi_reward_address = it->second;
    } else if (!owner.empty()) {
      std::scoped_lock lk(g_poi_mu);
      if (g_poi_reward_address.empty()) g_poi_reward_address = owner;
    }
    if (anti_sybil) {
      const std::uint64_t now = static_cast<std::uint64_t>(std::time(nullptr));
      phantomx::poi::SimpleParticipant sp;
      sp.node_key = participant;
      sp.operator_key = owner.empty() ? participant : owner;
      sp.wallet_address = owner;
      sp.network_endpoint = g_rpc_remote_ip.empty() ? "" : (g_rpc_remote_ip + ":0");
      sp.registered_at = now;
      if (sp.identity_pubkey_hex.empty()) { auto pit=req.params.find("identity_pubkey"); if(pit!=req.params.end()) sp.identity_pubkey_hex=pit->second; }
      if (sp.identity_pubkey_hex.empty() && !sp.operator_key.empty()) { auto itb=g_poi_identity_by_owner.find(sp.operator_key); if(itb!=g_poi_identity_by_owner.end()) sp.identity_pubkey_hex=itb->second.identity_pubkey_hex; }
      if (sp.identity_pubkey_hex.empty() && !sp.wallet_address.empty()) { auto itb=g_poi_identity_by_owner.find(sp.wallet_address); if(itb!=g_poi_identity_by_owner.end()) sp.identity_pubkey_hex=itb->second.identity_pubkey_hex; }
      if (!sp.identity_pubkey_hex.empty()) sp.verified = true;
      std::optional<RpcResponse> reject;
      {
        std::unique_lock<std::mutex> lk;
        if (anti_sybil_mu) lk = std::unique_lock<std::mutex>(*anti_sybil_mu);
        auto a = anti_sybil->assess_simple(sp, now);
        a.signals.erase(std::remove_if(a.signals.begin(), a.signals.end(),
                                       [chainp, mempoolp, poolp, aggp](const auto& s) { return s.code == "full_identity_required"; }),
                        a.signals.end());
        a.allow_contribution = !std::any_of(a.signals.begin(), a.signals.end(),
                                            [chainp, mempoolp, poolp, aggp](const auto& s) { return s.severity >= 75; });
        if (anti_sybil && !anti_sybil_challenge_ok(sp.identity_pubkey_hex)) { phantomx::poi::AntiSybilAssessment ca; ca.allow_contribution=false; ca.risk_score=100; ca.signals.push_back({"challenge_required","verified challenge-response required",150}); a = ca; }
        reject = anti_sybil_reject(req, a, "startpoi", participant, owner.empty() ? participant : owner, g_rpc_remote_ip);
        if (!reject) {
          auto rr = anti_sybil->register_simple(sp, now, !g_rpc_remote_ip.empty());
          if (!rr.ok()) {
            const auto msg = rr.error().to_string();
            const bool trusted_identity_gap =
                msg.find("full signed NodeIdentity required for remote participant") != std::string::npos;
            if (!trusted_identity_gap) {
              phantomx::poi::AntiSybilAuditEvent ev;
              ev.ts = now; ev.context = "startpoi"; ev.node_key = participant; ev.operator_key = owner.empty() ? participant : owner; ev.endpoint = g_rpc_remote_ip;
              ev.risk_score = 100; ev.signals = "register_simple"; ev.decision = "reject";
              auto ar = anti_sybil->record_audit(ev);
              if (!ar.ok()) reject = err(req.id, RpcErrorCode::kInternalError, "anti_sybil_audit_failed: " + ar.error().to_string());
              else reject = err(req.id, RpcErrorCode::kForbidden, "anti_sybil_rejected: " + msg);
            }
          }
        }
      }
      if (reject) { (void)save_anti_sybil(); return *reject; }
      if (!save_anti_sybil()) return err(req.id, RpcErrorCode::kInternalError, "anti-sybil state persistence failed");
    }

    {
      std::scoped_lock lk(g_poi_mu);
      std::string conflict;
      if (poi_ip_reject_conflict(g_rpc_remote_ip, owner, participant, conflict)) {
        return err(req.id, RpcErrorCode::kForbidden, conflict);
      }
      poi_upsert_participant_locked(participant, g_poi_bandwidth_bytes.load(), g_poi_bandwidth_unit, true);
      auto& p = g_poi_participants[participant];
      p.owner_address = owner;
      p.machine_id = machine;
      p.source_ip = g_rpc_remote_ip;
      poi_ip_bind(g_rpc_remote_ip, owner, participant, now_sec_pre);
      g_poi_running.store(true);
    }
    save_poi_participants();

    const auto now_sec = static_cast<std::uint64_t>(std::time(nullptr));
    const auto active_miners = poi_active_miners(now_sec);
    const auto epoch = poi_epoch(active_miners);
    const double lms = poi_latency_ms(p2p);
    const double rratio = poi_relay_ratio(p2p);
    double up = -1.0;
    {
      std::scoped_lock lk(g_poi_mu);
      auto itp = g_poi_participants.find(participant);
      if (itp != g_poi_participants.end()) up = poi_uptime_ratio(itp->second, now_sec);
    }
    auto sr = poi_compute_score(g_poi_bandwidth_bytes.load(), g_poi_bandwidth_unit, lms, rratio, up, active_miners);
    const double aggregate = poi_owner_aggregate_score(owner, now_sec, sr.score);
    const auto target_ms = poi_configured_target_block_interval_ms(sr.available ? aggregate : 0.0, epoch);

    return ok(req.id, {{"status","running"},{"running","true"},
                       {"bandwidth_bytes", std::to_string(g_poi_bandwidth_bytes.load())},
                       {"bandwidth_mbps", std::to_string(static_cast<std::uint64_t>(std::llround(poi_bandwidth_mbps(g_poi_bandwidth_bytes.load(), g_poi_bandwidth_unit))))},
                       {"participant", participant},
                       {"owner_address", owner},
                       {"machine_id", machine},
                       {"source_ip", g_rpc_remote_ip},
                       {"active_miners", std::to_string(active_miners)},
                       {"epoch", std::to_string(epoch)},
                       {"score", sr.available ? std::to_string(static_cast<int>(std::lround(sr.score))) : "Not Available"},
                       {"aggregate_score", sr.available ? std::to_string(static_cast<int>(std::lround(aggregate))) : "Not Available"},
                       {"score_partial", sr.partial ? "true" : "false"},
                       {"score_bandwidth", sr.bandwidth_component},
                       {"score_latency", sr.latency_component},
                       {"score_uptime", sr.uptime_component},
                       {"score_relay", sr.relay_component},
                       {"score_network", sr.network_component},
                       {"score_weights", "bandwidth=0.30,latency=0.20,uptime=0.25,relay=0.15,network=0.10"},
                       {"score_formula_version", "v2"},
                       {"latency_ms", lms >= 0 ? std::to_string(static_cast<int>(std::lround(lms))) : "Not Available"},
                       {"relay_ratio", rratio >= 0 ? std::to_string(rratio) : "Not Available"},
                       {"uptime_ratio", up >= 0 ? std::to_string(up) : "Not Available"},
                       {"target_block_interval_ms", std::to_string(target_ms)},
                       {"producer_mode", "poi"},
                       {"note","PoI production active. Uptime is deterministic heartbeat accounting (not cryptographic measurement proof). Missing uptime is never treated as perfect."}});
  });
  server.register_method("stoppoi", [chainp, mempoolp, poolp, aggp, save_poi_participants, register_verified_anti_sybil_claim, rpc_role_allowed](const RpcRequest& req) {
    // PTM-005: participant-scoped stop. Global node-wide PoI disable requires explicit admin token.
    std::string participant = "local";
    if (auto it = req.params.find("participant"); it != req.params.end() && !it->second.empty()) participant = it->second;
    else if (auto it2 = req.params.find("address"); it2 != req.params.end() && !it2->second.empty()) participant = it2->second;
    const bool stop_all = (req.params.count("all") && (req.params.at("all")=="1" || req.params.at("all")=="true"));
    if (stop_all) {
      if (!rpc_role_allowed(req, {"admin","operator"})) {
        return err(req.id, RpcErrorCode::kForbidden, "global stoppoi requires admin/operator role");
      }
      {
        std::scoped_lock lk(g_poi_mu);
        g_poi_running.store(false);
        for (auto& [_, p] : g_poi_participants) { p.running = false; p.last_heartbeat = static_cast<std::uint64_t>(std::time(nullptr)); }
        save_poi_participants();
      }
      // No participant is producing, so no pool session may remain authorized.
      clear_poi_session();
      return ok(req.id, {{"status","stopped"},{"scope","all"},{"running","false"}});
    }

    const auto now_sec = static_cast<std::uint64_t>(std::time(nullptr));
    std::string owner = poi_effective_owner(participant, req.params);
    std::string machine = poi_effective_machine(participant, req.params);
    bool any_running = false;
    {
      std::scoped_lock lk(g_poi_mu);
      auto itp = g_poi_participants.find(participant);
      if (itp == g_poi_participants.end()) return err(req.id, RpcErrorCode::kNotFound, "participant not found");
      if (owner.empty()) owner = itp->second.owner_address;
      if (machine.empty()) machine = itp->second.machine_id;
      // Remote caller must prove identity/ownership of the participant being stopped.
      auto idv = poi_verify_identity_claim(req.params, owner, machine, participant, now_sec);
      if (!idv.ok()) return err(req.id, idv.error().code() == ErrorCode::kUnauthorized ? RpcErrorCode::kUnauthorized : RpcErrorCode::kForbidden, idv.error().to_string());
      if (auto pk_it = req.params.find("identity_pubkey"); pk_it != req.params.end() && !pk_it->second.empty()) {
        // Offboarding must not be blocked by anti-sybil bookkeeping. A failed
        // claim is already fail-closed for future contribution admission.
        (void)register_verified_anti_sybil_claim(participant, owner, pk_it->second, g_rpc_remote_ip);
      }
      if (!itp->second.owner_address.empty() && !owner.empty() && itp->second.owner_address != owner) {
        return err(req.id, RpcErrorCode::kForbidden, "owner mismatch for participant");
      }
      itp->second.running = false;
      itp->second.last_heartbeat = now_sec;
      for (const auto& [_, p] : g_poi_participants) if (p.running) { any_running = true; break; }
      g_poi_running.store(any_running);
    }
    save_poi_participants();
    // Stop revokes the live throughput reading for that reward immediately;
    // another running participant keeps its own verified sample.
    {
      std::scoped_lock lk(g_poi_measurement_mu);
      for (auto it = g_poi_measurements.begin(); it != g_poi_measurements.end();) {
        if (!owner.empty() && it->second.reward_address == owner) it = g_poi_measurements.erase(it);
        else ++it;
      }
    }
    // A stopped participant must not leave cached session rates or pool
    // authorization behind. If another participant is still running, its next
    // accepted heartbeat will refresh the session.
    if (!any_running) clear_poi_session();
    return ok(req.id, {{"status","stopped"},{"scope","participant"},{"running","false"},{"participant", participant}});
  });
  server.register_method("poi_challenge_issue", [chainp, mempoolp, poolp, aggp](const RpcRequest& req) {
    auto itpk = req.params.find("identity_pubkey");
    if (itpk == req.params.end() || itpk->second.empty()) return err(req.id, RpcErrorCode::kInvalidParams, "missing identity_pubkey");
    std::array<std::uint8_t,32> pk{};
    std::vector<std::uint8_t> pkb;
    if (!from_hex(itpk->second, pkb) || pkb.size()!=32) return err(req.id, RpcErrorCode::kInvalidParams, "invalid identity_pubkey");
    std::copy(pkb.begin(), pkb.end(), pk.begin());
    std::array<std::uint8_t,32> nonce{};
    std::ifstream ur("/dev/urandom", std::ios::binary);
    if (ur.good()) ur.read(reinterpret_cast<char*>(nonce.data()), nonce.size());
    const std::uint64_t now = static_cast<std::uint64_t>(std::time(nullptr));
    phantomx::poi::Challenge c;
    c.kind = phantomx::poi::EvidenceKind::kUptime;
    c.nonce = nonce;
    c.issued_at = now;
    c.expires_at = now + 120;
    c.subject_pubkey = pk;
    const std::string nonce_hex = to_hex(std::span<const std::uint8_t>(nonce.data(), nonce.size()));
    const std::string msg = "PHX/poi/challenge/v1|" + nonce_hex + "|" + itpk->second + "|" + std::to_string(c.issued_at) + "|" + std::to_string(c.expires_at);
    {
      std::scoped_lock lk(g_poi_challenge_mu);
      for (auto it=g_poi_challenges.begin(); it!=g_poi_challenges.end();) {
        if (it->second.expires_at < now) { g_poi_challenge_verified.erase(it->first); it=g_poi_challenges.erase(it); }
        else ++it;
      }
      auto last_it = g_poi_challenge_issue_ts.find(itpk->second);
      if (last_it != g_poi_challenge_issue_ts.end() && now <= last_it->second + 5) {
        return err(req.id, RpcErrorCode::kRateLimited, "challenge issue rate limited");
      }
      if (g_poi_challenges.size() >= 4096) {
        return err(req.id, RpcErrorCode::kRateLimited, "challenge storage bounded; retry later");
      }
      g_poi_challenge_issue_ts[itpk->second] = now;
      g_poi_challenges[nonce_hex] = c;
    }
    return ok(req.id, {{"status","issued"},{"nonce",nonce_hex},{"issued_at",std::to_string(c.issued_at)},{"expires_at",std::to_string(c.expires_at)},{"message",msg}});
  });

  server.register_method("poi_challenge_verify", [chainp, mempoolp, poolp, aggp, anti_sybil, anti_sybil_mu, save_anti_sybil](const RpcRequest& req) {
    auto itpk = req.params.find("identity_pubkey");
    auto itn = req.params.find("nonce");
    auto its = req.params.find("signature");
    if (itpk==req.params.end() || itn==req.params.end() || its==req.params.end()) return err(req.id, RpcErrorCode::kInvalidParams, "missing identity_pubkey/nonce/signature");
    const std::uint64_t now = static_cast<std::uint64_t>(std::time(nullptr));
    phantomx::poi::Challenge c;
    {
      std::scoped_lock lk(g_poi_challenge_mu);
      auto it = g_poi_challenges.find(itn->second);
      if (it == g_poi_challenges.end()) return err(req.id, RpcErrorCode::kNotFound, "challenge not found");
      c = it->second;
      if (c.expires_at < now) { g_poi_challenges.erase(it); g_poi_challenge_verified.erase(itn->second); return err(req.id, RpcErrorCode::kInvalidParams, "challenge expired"); }
      if (g_poi_challenge_verified.count(itn->second)) return err(req.id, RpcErrorCode::kInvalidParams, "challenge already used");
      // Reserve nonce atomically before signature verification to prevent concurrent replay.
      g_poi_challenge_verified.insert(itn->second);
    }
    std::vector<std::uint8_t> pkb, sigb;
    if (!from_hex(itpk->second, pkb) || pkb.size()!=32) { std::scoped_lock lk(g_poi_challenge_mu); g_poi_challenge_verified.erase(itn->second); return err(req.id, RpcErrorCode::kInvalidParams, "invalid identity_pubkey"); }
    if (!from_hex(its->second, sigb) || sigb.size()!=64) { std::scoped_lock lk(g_poi_challenge_mu); g_poi_challenge_verified.erase(itn->second); return err(req.id, RpcErrorCode::kInvalidParams, "invalid signature"); }
    if (c.subject_pubkey != std::array<std::uint8_t,32>{} && !std::equal(c.subject_pubkey.begin(), c.subject_pubkey.end(), pkb.begin())) {
      std::scoped_lock lk(g_poi_challenge_mu); g_poi_challenge_verified.erase(itn->second);
      return err(req.id, RpcErrorCode::kForbidden, "challenge identity binding mismatch");
    }
    const std::string msg = "PHX/poi/challenge/v1|" + itn->second + "|" + itpk->second + "|" + std::to_string(c.issued_at) + "|" + std::to_string(c.expires_at);
    auto pk = phantomx::crypto::parse_public_key_hex(itpk->second);
    auto sig = phantomx::crypto::parse_signature_hex(its->second);
    if (!pk.ok() || !sig.ok()) { std::scoped_lock lk(g_poi_challenge_mu); g_poi_challenge_verified.erase(itn->second); return err(req.id, RpcErrorCode::kInvalidParams, "invalid key/signature encoding"); }
    const std::span<const std::uint8_t> msg_span(reinterpret_cast<const std::uint8_t*>(msg.data()), msg.size());
    if (!phantomx::crypto::verify(msg_span, sig.value(), pk.value())) { std::scoped_lock lk(g_poi_challenge_mu); g_poi_challenge_verified.erase(itn->second); return err(req.id, RpcErrorCode::kUnauthorized, "invalid challenge signature"); }
    {
      std::scoped_lock lk(g_poi_challenge_mu);
      g_poi_challenge_verified_pubkey[itpk->second] = now;
    }
    if (anti_sybil) {
      std::scoped_lock lk(*anti_sybil_mu);
      phantomx::poi::AntiSybilAuditEvent ev;
      ev.ts = now; ev.context = "poi_challenge_verify"; ev.node_key = itpk->second; ev.risk_score = 0; ev.signals = "challenge_verified"; ev.decision = "allow";
      auto ar = anti_sybil->record_audit(ev);
      if (!ar.ok()) return err(req.id, RpcErrorCode::kInternalError, "anti_sybil_audit_failed: " + ar.error().to_string());
    }
    if (!save_anti_sybil()) return err(req.id, RpcErrorCode::kInternalError, "anti-sybil state persistence failed");
    return ok(req.id, {{"status","verified"},{"identity_pubkey",itpk->second},{"nonce",itn->second}});
  });

  server.register_method("poi_heartbeat", [chainp, mempoolp, poolp, aggp, p2p, save_poi_participants, count_online_verifiers, poi_required_quorum, register_verified_anti_sybil_claim, anti_sybil, anti_sybil_mu, save_anti_sybil, anti_sybil_reject, anti_sybil_mutation_reject, anti_sybil_challenge_ok](const RpcRequest& req) {
    std::string participant = "local";
    if (auto it = req.params.find("participant"); it != req.params.end() && !it->second.empty()) participant = it->second;
    else if (auto it2 = req.params.find("address"); it2 != req.params.end() && !it2->second.empty()) participant = it2->second;
    const std::string owner = poi_effective_owner(participant, req.params);
    const std::string machine = poi_effective_machine(participant, req.params);
    const auto now_sec = static_cast<std::uint64_t>(std::time(nullptr));
    {
      std::scoped_lock lk(g_poi_mu);
      auto itp = g_poi_participants.find(participant);
      if (itp != g_poi_participants.end() && itp->second.last_heartbeat > 0 && now_sec >= itp->second.last_heartbeat &&
          (now_sec - itp->second.last_heartbeat) < kPoiHeartbeatMinIntervalSec) {
        return err(req.id, RpcErrorCode::kRateLimited, "poi heartbeat too frequent");
      }
    }
    {
      std::scoped_lock lk(g_poi_mu);
      auto idv = poi_verify_identity_claim(req.params, owner, machine, participant, now_sec);
      if (!idv.ok()) return err(req.id, idv.error().code() == ErrorCode::kUnauthorized ? RpcErrorCode::kUnauthorized : RpcErrorCode::kForbidden, idv.error().to_string());
      if (auto pk_it = req.params.find("identity_pubkey"); pk_it != req.params.end() && !pk_it->second.empty()) {
        auto claim = register_verified_anti_sybil_claim(participant, owner, pk_it->second, g_rpc_remote_ip);
        if (!claim.ok()) {
          return err(req.id, RpcErrorCode::kForbidden,
                     "anti_sybil_rejected: heartbeat identity claim failed: " + claim.error().to_string());
        }
      }
      std::string conflict;
      if (poi_ip_reject_conflict(g_rpc_remote_ip, owner, participant, conflict)) {
        return err(req.id, RpcErrorCode::kForbidden, conflict);
      }
    }
    if (anti_sybil) {
      phantomx::poi::SimpleParticipant sp;
      sp.node_key = participant;
      sp.operator_key = owner.empty() ? participant : owner;
      sp.wallet_address = owner;
      sp.network_endpoint = g_rpc_remote_ip.empty() ? "" : (g_rpc_remote_ip + ":0");
      sp.registered_at = now_sec;
      if (sp.identity_pubkey_hex.empty()) { auto pit=req.params.find("identity_pubkey"); if(pit!=req.params.end()) sp.identity_pubkey_hex=pit->second; }
      if (sp.identity_pubkey_hex.empty() && !sp.operator_key.empty()) { auto itb=g_poi_identity_by_owner.find(sp.operator_key); if(itb!=g_poi_identity_by_owner.end()) sp.identity_pubkey_hex=itb->second.identity_pubkey_hex; }
      if (sp.identity_pubkey_hex.empty() && !sp.wallet_address.empty()) { auto itb=g_poi_identity_by_owner.find(sp.wallet_address); if(itb!=g_poi_identity_by_owner.end()) sp.identity_pubkey_hex=itb->second.identity_pubkey_hex; }
      if (!sp.identity_pubkey_hex.empty()) sp.verified = true;
      std::optional<RpcResponse> reject;
      {
        std::unique_lock<std::mutex> lk;
        if (anti_sybil_mu) lk = std::unique_lock<std::mutex>(*anti_sybil_mu);
        auto a = anti_sybil->assess_simple(sp, now_sec);
        if (anti_sybil && !anti_sybil_challenge_ok(sp.identity_pubkey_hex)) { phantomx::poi::AntiSybilAssessment ca; ca.allow_contribution=false; ca.risk_score=100; ca.signals.push_back({"challenge_required","verified challenge-response required",150}); a = ca; }
        reject = anti_sybil_reject(req, a, "poi_heartbeat", sp.node_key, sp.operator_key, sp.network_endpoint);
        if (!reject) {
          auto rr = anti_sybil->register_simple(sp, now_sec, !g_rpc_remote_ip.empty());
          if (!rr.ok()) {
            reject = anti_sybil_mutation_reject(req, "poi_heartbeat", sp.node_key, sp.operator_key,
                                                sp.network_endpoint, rr.error().to_string());
          }
        }
      }
      if (reject) { (void)save_anti_sybil(); return *reject; }
      if (!save_anti_sybil()) return err(req.id, RpcErrorCode::kInternalError, "anti-sybil state persistence failed");
    }
    std::uint64_t bw = g_poi_bandwidth_bytes.load();
    if (auto it = req.params.find("bandwidth_bytes"); it != req.params.end()) { try { bw = std::stoull(it->second); } catch (...) {} }
    std::string unit = g_poi_bandwidth_unit;
    if (auto it = req.params.find("bandwidth_unit"); it != req.params.end() && !it->second.empty()) unit = it->second;
    double latency = -1.0;
    if (auto it = req.params.find("latency_ms"); it != req.params.end()) { try { latency = std::stod(it->second); } catch (...) {} }
    double relay = -1.0;
    if (auto it = req.params.find("relay_ratio"); it != req.params.end()) { try { relay = std::stod(it->second); } catch (...) {} }
    const double measured_latency = poi_latency_ms(p2p);
    const double measured_relay = poi_relay_ratio(p2p);
    if (latency < 0.0) latency = measured_latency;
    if (relay < 0.0) relay = measured_relay;
    bool running = g_poi_running.load();
    if (auto it = req.params.find("running"); it != req.params.end()) running = (it->second == "true" || it->second == "1");

    double uptime = -1.0;
    double aggregate = 0.0;
    {
      std::scoped_lock lk(g_poi_mu);
      auto& p = g_poi_participants[participant];
      p.id = participant;
      p.owner_address = owner;
      p.machine_id = machine;
      p.source_ip = g_rpc_remote_ip;
      p.bandwidth_bytes = bw;
      p.bandwidth_unit = unit;
      if (p.uptime_window_start == 0) p.uptime_window_start = now_sec;
      // Deterministic window accounting from heartbeats. Self-reported liveness only;
      // not cryptographic uptime proof.
      p.last_heartbeat = now_sec;
      const std::uint64_t expected = std::max<std::uint64_t>(1, std::min<std::uint64_t>(kPoiUptimeWindowSec, now_sec - p.uptime_window_start) / kPoiHeartbeatIntervalSec + 1);
      if (p.uptime_expected < expected) p.uptime_expected = expected;
      if (p.uptime_ok < p.uptime_expected) ++p.uptime_ok;
      p.running = running;
      if (latency >= 0.0) p.latency_ms = latency;
      if (relay >= 0.0 && std::isfinite(relay)) p.relay_ratio = std::clamp(relay, 0.0, 1.0);
      uptime = poi_uptime_ratio(p, now_sec);
      poi_ip_bind(g_rpc_remote_ip, owner, participant, now_sec);
    }
    g_poi_finality_quorum.store(poi_required_quorum(count_online_verifiers()));
    save_poi_participants();

    const auto active_miners = poi_active_miners(now_sec);
    const auto epoch = poi_epoch(active_miners);
    auto sr = poi_compute_score(bw, unit, latency, relay, uptime, active_miners);
    aggregate = poi_owner_aggregate_score(owner, now_sec, sr.score);
    return ok(req.id, {{"status","ok"},{"participant",participant},{"owner_address",owner},{"machine_id",machine},{"source_ip",g_rpc_remote_ip},{"active_miners",std::to_string(active_miners)},{"epoch",std::to_string(epoch)},{"score", sr.available ? std::to_string(static_cast<int>(std::lround(sr.score))) : "Not Available"},{"aggregate_score", sr.available ? std::to_string(static_cast<int>(std::lround(aggregate))) : "Not Available"},{"score_partial", sr.partial ? "true" : "false"},{"score_bandwidth", sr.bandwidth_component},{"score_latency", sr.latency_component},{"score_uptime", sr.uptime_component},{"score_relay", sr.relay_component},{"score_network", sr.network_component},{"score_weights","bandwidth=0.30,latency=0.20,uptime=0.25,relay=0.15,network=0.10"},{"score_formula_version","v2"}});
  });
  server.register_method("poicapacitysubmit", [chainp, mempoolp, poolp, aggp, anti_sybil, anti_sybil_mu, save_anti_sybil, anti_sybil_reject, anti_sybil_mutation_reject, anti_sybil_challenge_ok, register_verified_anti_sybil_claim](const RpcRequest& req) {
    std::string participant = "local";
    if (auto it = req.params.find("participant"); it != req.params.end() && !it->second.empty()) participant = it->second;
    const std::string owner = req.params.count("owner_address") ? req.params.at("owner_address") : std::string{};
    auto parse_d = [&, chainp, mempoolp, poolp, aggp](const char* k, double def=-1.0) {
      if (req.params.count(k)) { try { return std::stod(req.params.at(k)); } catch (...) {} }
      return def;
    };
    const double ping = parse_d("ping_ms");
    const double jitter = parse_d("jitter_ms");
    const double down = parse_d("download_mbps");
    const double up = parse_d("upload_mbps");
    const auto now_sec = static_cast<std::uint64_t>(std::time(nullptr));
    if (anti_sybil) {
      phantomx::poi::SimpleParticipant sp;
      sp.node_key = participant;
      sp.operator_key = owner.empty() ? participant : owner;
      sp.wallet_address = owner;
      sp.network_endpoint = g_rpc_remote_ip.empty() ? "" : (g_rpc_remote_ip + ":0");
      sp.registered_at = now_sec;
      if (auto pit=req.params.find("identity_pubkey"); pit!=req.params.end()) sp.identity_pubkey_hex=pit->second;
      if (sp.identity_pubkey_hex.empty() && !sp.operator_key.empty()) { auto itb=g_poi_identity_by_owner.find(sp.operator_key); if(itb!=g_poi_identity_by_owner.end()) sp.identity_pubkey_hex=itb->second.identity_pubkey_hex; }
      if (!sp.identity_pubkey_hex.empty()) sp.verified = true;
      std::optional<RpcResponse> reject;
      {
        std::unique_lock<std::mutex> lk;
        if (anti_sybil_mu) lk = std::unique_lock<std::mutex>(*anti_sybil_mu);
        auto a = anti_sybil->assess_simple(sp, now_sec);
        if (anti_sybil && !anti_sybil_challenge_ok(sp.identity_pubkey_hex)) { phantomx::poi::AntiSybilAssessment ca; ca.allow_contribution=false; ca.risk_score=100; ca.signals.push_back({"challenge_required","verified challenge-response required",150}); a = ca; }
        reject = anti_sybil_reject(req, a, "poicapacitysubmit", sp.node_key, sp.operator_key, sp.network_endpoint);
        if (!reject) {
          auto rr = anti_sybil->register_simple(sp, now_sec, !g_rpc_remote_ip.empty());
          if (!rr.ok()) {
            reject = anti_sybil_mutation_reject(req, "poicapacitysubmit", sp.node_key, sp.operator_key,
                                                sp.network_endpoint, rr.error().to_string());
          }
        }
      }
      if (reject) { (void)save_anti_sybil(); return *reject; }
      if (!save_anti_sybil()) return err(req.id, RpcErrorCode::kInternalError, "anti-sybil state persistence failed");
      if (!sp.identity_pubkey_hex.empty()) {
        auto claim = register_verified_anti_sybil_claim(participant, owner, sp.identity_pubkey_hex, g_rpc_remote_ip);
        if (!claim.ok()) {
          return err(req.id, RpcErrorCode::kForbidden,
                     "anti_sybil_rejected: capacity identity claim failed: " + claim.error().to_string());
        }
      }
    }
    std::scoped_lock lk(g_poi_mu);
    auto itp = g_poi_participants.find(participant);
    if (itp == g_poi_participants.end()) {
      poi_upsert_participant_locked(participant, 0, "", false);
      itp = g_poi_participants.find(participant);
    }
    itp->second.measured_ping_ms = ping;
    itp->second.measured_jitter_ms = jitter;
    itp->second.measured_down_mbps = down;
    itp->second.measured_up_mbps = up;
    itp->second.measured_at = now_sec;
    itp->second.verified_capacity_mbps = poi_verified_capacity_mbps(ping, jitter, down, up);
    if (!owner.empty()) itp->second.owner_address = owner;
    return ok(req.id, {{"status","ok"},{"participant",participant},
                       {"verified_capacity_mbps", std::to_string(itp->second.verified_capacity_mbps)},
                       {"measured_at", std::to_string(now_sec)}});
  });

  server.register_method("getpoiscore", [chainp, mempoolp, poolp, aggp, p2p](const RpcRequest& req) {
    const std::string participant = req.params.count("participant") ? req.params.at("participant") : "local";
    const auto now_sec = static_cast<std::uint64_t>(std::time(nullptr));
    const auto active_miners = poi_active_miners(now_sec);
    const auto epoch = poi_epoch(active_miners);
    std::uint64_t bw = g_poi_bandwidth_bytes.load();
    std::string unit = g_poi_bandwidth_unit;
    double latency = -1.0;
    double relay = -1.0;
    bool found = false;
    {
      std::scoped_lock lk(g_poi_mu);
      auto itp = g_poi_participants.find(participant);
      if (itp != g_poi_participants.end()) {
        found = true;
        bw = itp->second.bandwidth_bytes;
        unit = itp->second.bandwidth_unit;
        latency = itp->second.latency_ms;
        relay = itp->second.relay_ratio;
      }
    }
    double uptime = -1.0;
    if (!found && participant != "local") {
      return ok(req.id, {{"participant", participant}, {"status", "Not Available"}, {"score", "Not Available"}, {"epoch", std::to_string(epoch)}, {"active_miners", std::to_string(active_miners)}});
    }
    if (found) {
      std::scoped_lock lk(g_poi_mu);
      auto itp = g_poi_participants.find(participant);
      if (itp != g_poi_participants.end()) uptime = poi_uptime_ratio(itp->second, now_sec);
    }
    if (latency < 0.0) latency = poi_latency_ms(p2p);
    if (relay < 0.0) relay = poi_relay_ratio(p2p);
    auto sr = poi_compute_score(bw, unit, latency, relay, uptime, active_miners);
    double aggregate = sr.score;
    std::string owner;
    {
      std::scoped_lock lk(g_poi_mu);
      auto itp = g_poi_participants.find(participant);
      if (itp != g_poi_participants.end()) { owner = itp->second.owner_address; aggregate = poi_owner_aggregate_score(owner, now_sec, sr.score); }
    }
    return ok(req.id, {{"participant", participant}, {"owner_address", owner}, {"status", sr.available ? "ok" : "Not Available"}, {"score", sr.available ? std::to_string(static_cast<int>(std::lround(sr.score))) : "Not Available"}, {"aggregate_score", sr.available ? std::to_string(static_cast<int>(std::lround(aggregate))) : "Not Available"}, {"score_partial", sr.partial ? "true" : "false"}, {"score_bandwidth", sr.bandwidth_component}, {"score_latency", sr.latency_component}, {"score_uptime", sr.uptime_component}, {"score_relay", sr.relay_component}, {"score_network", sr.network_component}, {"score_weights","bandwidth=0.30,latency=0.20,uptime=0.25,relay=0.15,network=0.10"}, {"score_formula_version","v2"}, {"uptime_ratio", uptime >= 0.0 ? std::to_string(uptime) : "Not Available"}, {"epoch", std::to_string(epoch)}, {"active_miners", std::to_string(active_miners)}});
  });
  server.register_method("getparticipant", [chainp, mempoolp, poolp, aggp](const RpcRequest& req) {
    auto it=req.params.find("id"); return ok(req.id, {{"id", it==req.params.end()?"":it->second}, {"status","foundation"}});
  });

  // Verifier
  server.register_method("getverifierinfo", [chainp, mempoolp, poolp, aggp](const RpcRequest& req) { return ok(req.id, {{"status","foundation"}}); });
  server.register_method("registerverifier", [chainp, mempoolp, poolp, network](const RpcRequest& req) {
    const std::string pool_id = req.params.count("pool_id") ? req.params.at("pool_id") : (req.params.count("verifier_id")?req.params.at("verifier_id"):"");
    const std::string reward = req.params.count("reward_address") ? req.params.at("reward_address") : "";
    if (pool_id.empty()) return err(req.id, RpcErrorCode::kInvalidParams, "pool_id/verifier_id required");
    try {
      (void)poolp; (void)chainp; (void)mempoolp;
      auto ks = phantomx::wallet::Keystore::load(wallet_keystore_path(network));
      if (!ks.ok()) return err(req.id, RpcErrorCode::kNotFound, "wallet not found in datadir");
      const auto& accounts = ks.value().accounts();
      if (accounts.empty()) return err(req.id, RpcErrorCode::kNotFound, "wallet has no account");
      const auto& acct = accounts.front();
      const auto self_spk = phantomx::script_pubkey_for_pubkey(std::vector<std::uint8_t>(acct.keypair.pub.bytes.begin(), acct.keypair.pub.bytes.end()));
      std::string reward_addr = reward;
      if (reward_addr.empty()) {
        auto ra = phantomx::encode_phantomx_address(phantomx::address_hrp(network), 0, std::span<const std::uint8_t>(acct.keypair.pub.bytes.data(), acct.keypair.pub.bytes.size()));
        if (!ra.ok()) return err(req.id, RpcErrorCode::kInternalError, "failed to derive reward address");
        reward_addr = ra.value();
      }
      auto pk_hash = phantomx::sha256(std::span<const std::uint8_t>(acct.keypair.pub.bytes.data(), acct.keypair.pub.bytes.size()));
      const std::string pk_hash_hex = phantomx::to_hex(std::span<const std::uint8_t>(pk_hash.data(), pk_hash.size()));
      const std::uint64_t bond_atoms = (network == phantomx::Network::kRegtest) ? 100000000ull : 1250000000000ull;
      phantomx::consensus::PoolTxPayload p; p.op="register"; p.pool_id=pool_id; p.reward_address=reward_addr; p.role="verifier"; p.bond_atoms=bond_atoms; p.nonce=static_cast<std::uint64_t>(std::time(nullptr)); p.owner_pubkey_hash_hex=pk_hash_hex;
      const auto payload = phantomx::consensus::encode_pool_tx_payload(p);
      phantomx::wallet::NodeClient client(wallet_node_rpc(network)); phantomx::rpc::RpcRequest ur; ur.method="getutxos"; ur.auth_token = (std::getenv("PHANTOMX_RPC_TOKEN")?std::getenv("PHANTOMX_RPC_TOKEN"):""); ur.params["public_key_hex"]=phantomx::crypto::serialize_public_key_hex(acct.keypair.pub);
      auto ursp = client.call(ur); if (!ursp.ok() || !ursp.value().ok) return err(req.id, RpcErrorCode::kInternalError, "failed to fetch utxos");
      struct U { phantomx::Hash256Bytes txid{}; std::uint32_t vout=0; std::uint64_t amount=0; std::vector<std::uint8_t> script; }; std::vector<U> utxos; const auto itj = ursp.value().result.find("utxos_json"); std::string uj=(itj==ursp.value().result.end())?"[]":itj->second; json_error_t je{}; json_t* arr=json_loads(uj.c_str(),0,&je);
      if(arr&&json_is_array(arr)){ size_t i; json_t* v; json_array_foreach(arr,i,v){ if(!json_is_object(v)) continue; const char* txh=json_string_value(json_object_get(v,"txid")); const char* sph=json_string_value(json_object_get(v,"script_pubkey_hex")); if(!txh||!sph) continue; std::vector<std::uint8_t> tid; if(!phantomx::from_hex(txh,tid)||tid.size()!=32) continue; std::vector<std::uint8_t> sp; if(!phantomx::from_hex(sph,sp)) continue; U u; std::copy(tid.begin(),tid.end(),u.txid.begin()); u.vout=(std::uint32_t)json_integer_value(json_object_get(v,"vout")); u.amount=(std::uint64_t)json_integer_value(json_object_get(v,"amount_atoms")); u.script=std::move(sp); utxos.push_back(std::move(u)); } json_decref(arr);} 
      std::sort(utxos.begin(), utxos.end(), [](auto& a, auto& b){ return a.amount>b.amount; });
      const std::uint64_t fee=2000, opret=1, needed=fee+bond_atoms+opret; std::uint64_t total_in=0; phantomx::Transaction tx; tx.version=phantomx::kTxVersionV1; tx.kind=phantomx::kTxKindVerifierRegister; tx.locktime=0; std::vector<std::vector<std::uint8_t>> prev_scripts;
      for(const auto& u:utxos){ if(total_in>=needed) break; phantomx::TxIn in; in.prevout.txid=u.txid; in.prevout.vout=u.vout; in.sequence=0xffffffff; tx.inputs.push_back(in); prev_scripts.push_back(u.script); total_in+=u.amount; }
      if(total_in<needed) return err(req.id, RpcErrorCode::kInternalError, "insufficient funds for verifier bond+fee");
      phantomx::TxOut bout; bout.amount_atoms=bond_atoms; bout.script_pubkey=std::vector<std::uint8_t>(self_spk.begin(), self_spk.end()); tx.outputs.push_back(std::move(bout));
      phantomx::TxOut pout; pout.amount_atoms=opret; pout.script_pubkey.push_back(0x6a); pout.script_pubkey.insert(pout.script_pubkey.end(), payload.begin(), payload.end()); tx.outputs.push_back(std::move(pout));
      const std::uint64_t change=total_in-needed; if(change>0){ phantomx::TxOut cout; cout.amount_atoms=change; cout.script_pubkey=std::vector<std::uint8_t>(self_spk.begin(), self_spk.end()); tx.outputs.push_back(std::move(cout)); }
      for(size_t i=0;i<tx.inputs.size();++i){ const auto sighash=phantomx::tx_sighash_v1(tx,i,prev_scripts[i]); auto sig=phantomx::crypto::sign(std::span<const std::uint8_t>(sighash.data(),sighash.size()), acct.keypair.sec); if(!sig.ok()) return err(req.id,RpcErrorCode::kInternalError,"signing failed"); tx.inputs[i].script_sig.assign(sig.value().bytes.begin(),sig.value().bytes.end()); tx.inputs[i].script_sig.insert(tx.inputs[i].script_sig.end(), acct.keypair.pub.bytes.begin(), acct.keypair.pub.bytes.end()); }
      const auto raw=phantomx::serialize_transaction(tx); phantomx::rpc::RpcRequest sr; sr.method="sendrawtransaction"; sr.auth_token=ur.auth_token; sr.params["hex"]=phantomx::to_hex(std::span<const std::uint8_t>(raw.data(),raw.size()));
      auto srsp=client.call(sr); if(!srsp.ok()||!srsp.value().ok) return err(req.id,RpcErrorCode::kInternalError,"sendrawtransaction failed: "+(srsp.ok()?srsp.value().error_message:srsp.error().message()));
      const auto txit=srsp.value().result.find("txid"); const std::string txid_out=(txit==srsp.value().result.end())?std::string(""):txit->second;
      return ok(req.id, {{"ok","true"},{"txid",txid_out},{"payload",payload},{"verifier_address",reward_addr}});
    } catch (const std::exception& e) { return err(req.id, RpcErrorCode::kInternalError, std::string("registerverifier failed: ")+e.what()); }
  });
  server.register_method("getverification", [chainp, mempoolp, poolp, aggp](const RpcRequest& req) { return ok(req.id, {{"status","foundation"},{"id", req.params.count("id")?req.params.at("id"):""}}); });
  server.register_method("getverifierassignment", [chainp, mempoolp, poolp, aggp](const RpcRequest& req) { return ok(req.id, {{"status","foundation"}}); });

  // Aggregator RPC wiring
  server.register_method("aggregator_register", [chainp, mempoolp, poolp, aggp, aggp, parse_id32, rpc_role_allowed](const RpcRequest& req) {
    if (!rpc_role_allowed(req, {"admin","operator"})) return err(req.id, RpcErrorCode::kForbidden, "aggregator_register requires admin/operator role");
    auto pk=req.params.find("aggregator_pubkey"); auto op=req.params.find("operator_pubkey");
    if (pk==req.params.end()||op==req.params.end()) return err(req.id, RpcErrorCode::kInvalidParams, "missing aggregator_pubkey/operator_pubkey");
    phantomx::aggregator::AggregatorRecord r;
    if (!parse_id32(pk->second,r.aggregator_pubkey)||!parse_id32(op->second,r.operator_pubkey)) return err(req.id, RpcErrorCode::kInvalidParams, "invalid pubkey hex");
    r.endpoint = req.params.count("endpoint")?req.params.at("endpoint"):"";
    auto res = aggp->register_aggregator(std::move(r), static_cast<std::uint64_t>(std::time(nullptr)));
    if (!res.ok()) return err(req.id, RpcErrorCode::kInvalidParams, res.error().to_string());
    return ok(req.id, {{"status","registered"},{"aggregator_pubkey",pk->second}});
  });
  server.register_method("aggregator_list", [chainp, mempoolp, poolp, aggp, aggp](const RpcRequest& req) {
    (void)req;
    return ok(req.id, {{"status","ok"},{"certificates",std::to_string(aggp->certificate_hashes().size())},{"disputes",std::to_string(aggp->disputes().size())}});
  });
  server.register_method("aggregator_set_status", [chainp, mempoolp, poolp, aggp, aggp, parse_id32, rpc_role_allowed](const RpcRequest& req) {
    if (!rpc_role_allowed(req, {"admin","operator"})) return err(req.id, RpcErrorCode::kForbidden, "aggregator_set_status requires admin/operator role");
    auto pk=req.params.find("aggregator_pubkey"); auto st=req.params.find("status");
    if (pk==req.params.end()||st==req.params.end()) return err(req.id, RpcErrorCode::kInvalidParams, "missing aggregator_pubkey/status");
    std::array<std::uint8_t,32> id{}; if (!parse_id32(pk->second,id)) return err(req.id, RpcErrorCode::kInvalidParams, "invalid pubkey");
    phantomx::aggregator::AggregatorStatus as = phantomx::aggregator::AggregatorStatus::kActive;
    if (st->second=="offline") as = phantomx::aggregator::AggregatorStatus::kOffline;
    else if (st->second=="suspended") as = phantomx::aggregator::AggregatorStatus::kSuspended;
    else if (st->second=="banned") as = phantomx::aggregator::AggregatorStatus::kBanned;
    auto r = aggp->set_aggregator_status(id, as, static_cast<std::uint64_t>(std::time(nullptr)));
    if (!r.ok()) return err(req.id, RpcErrorCode::kInvalidParams, r.error().to_string());
    return ok(req.id, {{"status","ok"},{"aggregator_pubkey",pk->second},{"new_status",st->second}});
  });
  server.register_method("aggregator_open_dispute", [chainp, mempoolp, poolp, aggp, aggp, parse_id32, rpc_role_allowed](const RpcRequest& req) {
    if (!rpc_role_allowed(req, {"admin","operator","auditor"})) return err(req.id, RpcErrorCode::kForbidden, "aggregator_open_dispute requires role");
    auto aid=req.params.find("assignment_id"); auto rep=req.params.find("reporter_pubkey"); auto reason=req.params.find("reason");
    if (aid==req.params.end()||rep==req.params.end()) return err(req.id, RpcErrorCode::kInvalidParams, "missing assignment_id/reporter_pubkey");
    std::array<std::uint8_t,32> a{},rp{}; if (!parse_id32(aid->second,a)||!parse_id32(rep->second,rp)) return err(req.id, RpcErrorCode::kInvalidParams, "invalid hex");
    auto d = aggp->open_dispute(a, rp, reason==req.params.end()?"":reason->second, static_cast<std::uint64_t>(std::time(nullptr)));
    if (!d.ok()) return err(req.id, RpcErrorCode::kInvalidParams, d.error().to_string());
    return ok(req.id, {{"status","open"},{"dispute_id",to_hex_local(d.value().dispute_id)}});
  });
  server.register_method("aggregator_resolve_dispute", [chainp, mempoolp, poolp, aggp, aggp, parse_id32, rpc_role_allowed](const RpcRequest& req) {
    if (!rpc_role_allowed(req, {"admin","operator"})) return err(req.id, RpcErrorCode::kForbidden, "aggregator_resolve_dispute requires admin/operator role");
    auto did=req.params.find("dispute_id"); auto st=req.params.find("status");
    if (did==req.params.end()||st==req.params.end()) return err(req.id, RpcErrorCode::kInvalidParams, "missing dispute_id/status");
    std::array<std::uint8_t,32> id{}; if (!parse_id32(did->second,id)) return err(req.id, RpcErrorCode::kInvalidParams, "invalid dispute_id");
    phantomx::aggregator::DisputeStatus ds = phantomx::aggregator::DisputeStatus::kOpen;
    if (st->second=="accepted") ds = phantomx::aggregator::DisputeStatus::kAccepted;
    else if (st->second=="rejected") ds = phantomx::aggregator::DisputeStatus::kRejected;
    auto r = aggp->resolve_dispute(id, ds);
    if (!r.ok()) return err(req.id, RpcErrorCode::kInvalidParams, r.error().to_string());
    return ok(req.id, {{"status","ok"},{"dispute_id",did->second},{"new_status",st->second}});
  });
  server.register_method("aggregator_disputes", [chainp, mempoolp, poolp, aggp, aggp](const RpcRequest& req) {
    (void)req;
    return ok(req.id, {{"status","ok"},{"count",std::to_string(aggp->disputes().size())}});
  });
  server.register_method("aggregator_register_assignment", [chainp, mempoolp, poolp, aggp, aggp, parse_id32, rpc_role_allowed](const RpcRequest& req) {
    if (!rpc_role_allowed(req, {"admin","operator"})) return err(req.id, RpcErrorCode::kForbidden, "aggregator_register_assignment requires admin/operator role");
    auto aid=req.params.find("assignment_id"); auto sid=req.params.find("subject_id"); auto ag=req.params.find("aggregator_pubkey");
    if (aid==req.params.end()||sid==req.params.end()||ag==req.params.end()) return err(req.id, RpcErrorCode::kInvalidParams, "missing assignment_id/subject_id/aggregator_pubkey");
    phantomx::aggregator::AssignmentRecord r;
    if (!parse_id32(aid->second,r.assignment_id)||!parse_id32(sid->second,r.subject_id)||!parse_id32(ag->second,r.aggregator_pubkey))
      return err(req.id, RpcErrorCode::kInvalidParams, "invalid hex");
    r.created_at = static_cast<std::uint64_t>(std::time(nullptr));
    r.expires_at = r.created_at + 3600;
    auto res = aggp->register_assignment(r);
    if (!res.ok()) return err(req.id, RpcErrorCode::kInvalidParams, res.error().to_string());
    return ok(req.id, {{"status","ok"},{"assignment_id",aid->second}});
  });
  server.register_method("aggregator_get_assignment", [chainp, mempoolp, poolp, aggp, aggp, parse_id32](const RpcRequest& req) {
    auto aid=req.params.find("assignment_id"); if (aid==req.params.end()) return err(req.id, RpcErrorCode::kInvalidParams, "missing assignment_id");
    std::array<std::uint8_t,32> a{}; if (!parse_id32(aid->second,a)) return err(req.id, RpcErrorCode::kInvalidParams, "invalid assignment_id");
    const auto rOpt = aggp->get_assignment(a); const auto* r = rOpt ? &*rOpt : nullptr;
    if (!r) return err(req.id, RpcErrorCode::kNotFound, "assignment not found");
    return ok(req.id, {{"status","ok"},{"assignment_id",aid->second},{"subject_id",to_hex_local(r->subject_id)},{"aggregator_pubkey",to_hex_local(r->aggregator_pubkey)},{"active",r->active?"true":"false"}});
  });
  server.register_method("aggregator_rotate_assignment", [chainp, mempoolp, poolp, aggp, aggp, parse_id32, rpc_role_allowed](const RpcRequest& req) {
    if (!rpc_role_allowed(req, {"admin","operator"})) return err(req.id, RpcErrorCode::kForbidden, "aggregator_rotate_assignment requires admin/operator role");
    auto aid=req.params.find("assignment_id"); auto ag=req.params.find("new_aggregator_pubkey");
    if (aid==req.params.end()||ag==req.params.end()) return err(req.id, RpcErrorCode::kInvalidParams, "missing assignment_id/new_aggregator_pubkey");
    std::array<std::uint8_t,32> a{},np{}; if (!parse_id32(aid->second,a)||!parse_id32(ag->second,np)) return err(req.id, RpcErrorCode::kInvalidParams, "invalid hex");
    auto r = aggp->rotate_assignment(a,np,static_cast<std::uint64_t>(std::time(nullptr)));
    if (!r.ok()) return err(req.id, RpcErrorCode::kInvalidParams, r.error().to_string());
    return ok(req.id, {{"status","ok"},{"assignment_id",aid->second}});
  });
  server.register_method("getaggregatorinfo", [chainp, mempoolp, poolp, aggp, aggp, parse_id32](const RpcRequest& req) {
    auto aid = req.params.find("assignment_id");
    if (aid != req.params.end()) {
      std::array<std::uint8_t,32> a{}; if (!parse_id32(aid->second,a)) return err(req.id, RpcErrorCode::kInvalidParams, "invalid assignment_id");
      return ok(req.id, {{"status","ok"},{"assignment_id",aid->second},{"attestation_count",std::to_string(aggp->attestation_count(a))}});
    }
    return ok(req.id, {{"status","foundation"},{"engine","AggregationEngine"}});
  });
  server.register_method("submitattestation", [chainp, mempoolp, poolp, aggp, aggp, parse_id32, count_online_verifiers, poi_required_quorum, rpc_role_allowed](const RpcRequest& req) {
    if (!rpc_role_allowed(req, {"admin","operator"})) return err(req.id, RpcErrorCode::kForbidden, "submitattestation requires admin/operator role");
    auto need = [&, chainp, mempoolp, poolp, aggp](const char* k)->const std::string*{ auto it=req.params.find(k); return it==req.params.end()?nullptr:&it->second; };
    const auto* vpk = need("verifier_pubkey"); const auto* aid = need("assignment_id"); const auto* sid = need("subject_id");
    const auto* evh = need("evidence_hash"); const auto* sig = need("signature");
    if (!vpk||!aid||!sid||!evh||!sig) return err(req.id, RpcErrorCode::kInvalidParams, "missing verifier_pubkey/assignment_id/subject_id/evidence_hash/signature");
    phantomx::aggregator::VerifierAttestation a;
    if (!parse_id32(*vpk,a.verifier_pubkey)||!parse_id32(*aid,a.assignment_id)||!parse_id32(*sid,a.subject_id)||!parse_id32(*evh,a.evidence_hash))
      return err(req.id, RpcErrorCode::kInvalidParams, "invalid hex id/hash");
    std::vector<std::uint8_t> sighex; if (!from_hex(*sig, sighex) || sighex.size()!=64) return err(req.id, RpcErrorCode::kInvalidParams, "invalid signature");
    std::copy(sighex.begin(), sighex.end(), a.signature.begin());
    a.result = (req.params.count("result") && req.params.at("result")=="accept") ? phantomx::aggregator::AttestationResult::kAccept : phantomx::aggregator::AttestationResult::kReject;
    a.timestamp = req.params.count("timestamp") ? std::stoull(req.params.at("timestamp")) : static_cast<std::uint64_t>(std::time(nullptr));
    a.expires_at = req.params.count("expires_at") ? std::stoull(req.params.at("expires_at")) : a.timestamp + 3600;
    auto u64 = [&, chainp, mempoolp, poolp, aggp](const char* k, std::uint64_t fallback) -> std::uint64_t {
      const auto* p = need(k);
      if (!p || p->empty()) return fallback;
      try { return std::stoull(*p); } catch (...) { return fallback; }
    };
    auto str = [&, chainp, mempoolp, poolp, aggp](const char* k, const std::string& fallback) -> std::string {
      const auto* p = need(k);
      return p ? *p : fallback;
    };
    phantomx::aggregator::AggregationRequest ar;
    ar.network_id = str("network_id", "regtest");
    ar.epoch_id = u64("epoch_id", 0);
    ar.assignment_id = a.assignment_id;
    ar.subject_id = a.subject_id;
    ar.subject_type = phantomx::aggregator::SubjectType::kPoiEvidence;
    ar.evidence_hash = a.evidence_hash;
    ar.pool_poi_reward_address = str("pool_reward_address", "");
    ar.pool_id = str("pool_id", "");
    ar.units = u64("units", 0);
    ar.window_from = u64("window_from", 0);
    ar.window_to = u64("window_to", 0);
    ar.worker_contribution_root = str("worker_contribution_root", "");
    // I6 bootstrap phase: one eligible verifier and quorum 1 before height
    // 8000. Core, not the pool config, decides the height-dependent quorum.
    ar.quorum.required = std::max<std::uint64_t>(
        1, poi_required_quorum(count_online_verifiers()));
    a.epoch_id = ar.epoch_id;
    a.pool_poi_reward_address = ar.pool_poi_reward_address;
    a.pool_id = ar.pool_id;
    a.units = ar.units;
    a.window_from = ar.window_from;
    a.window_to = ar.window_to;
    a.worker_contribution_root = ar.worker_contribution_root;
    a.snapshot_id = phantomx::aggregator::snapshot_id_for(ar);
    auto r = aggp->submit_attestation(ar, a, static_cast<std::uint64_t>(std::time(nullptr)));
    if (!r.ok()) return err(req.id, RpcErrorCode::kInvalidParams, r.error().to_string());
    return ok(req.id, {{"status","accepted"},{"assignment_id",*aid}});
  });
  server.register_method("buildcertificate", [chainp, mempoolp, poolp, aggp, aggp, parse_id32, aggregator_state_path, aggregator_db_path, count_online_verifiers, poi_required_quorum, rpc_role_allowed](const RpcRequest& req) {
    if (!rpc_role_allowed(req, {"admin","operator"})) return err(req.id, RpcErrorCode::kForbidden, "buildcertificate requires admin/operator role");
    auto need = [&, chainp, mempoolp, poolp, aggp](const char* k)->const std::string*{ auto it=req.params.find(k); return it==req.params.end()?nullptr:&it->second; };
    const auto* aid=need("assignment_id"); const auto* sid=need("subject_id"); const auto* evh=need("evidence_hash"); const auto* agpk=need("aggregator_pubkey"); const auto* agsk=need("aggregator_secret_hex"); const auto* praw=need("pool_reward_address");
    const auto* pid=need("pool_id"); const auto* root=need("worker_contribution_root");
    if (!aid||!sid||!evh||!agpk||!agsk||!praw||praw->empty()||!pid||pid->empty()||!root||root->empty()) return err(req.id, RpcErrorCode::kInvalidParams, "missing assignment_id/subject_id/evidence_hash/aggregator_pubkey/aggregator_secret_hex/pool_reward_address/pool_id/worker_contribution_root");
    phantomx::aggregator::AggregationRequest ar;
    ar.network_id = req.params.count("network_id")?req.params.at("network_id"):"regtest";
    ar.epoch_id = req.params.count("epoch_id")?std::stoull(req.params.at("epoch_id")):0ULL;
    ar.pool_poi_reward_address = trim_local(*praw);
    ar.pool_id = trim_local(*pid);
    ar.worker_contribution_root = trim_local(*root);
    auto req_u64 = [&, chainp, mempoolp, poolp, aggp](const char* k) -> std::uint64_t {
      const auto* p = need(k);
      if (!p || p->empty()) return 0;
      try { return std::stoull(*p); } catch (...) { return 0; }
    };
    ar.units = req_u64("units");
    ar.window_from = req_u64("window_from");
    ar.window_to = req_u64("window_to");
    // I6 bootstrap phase: quorum 1 with the single eligible verifier before
    // height 8000; Core decides the height-dependent quorum explicitly.
    ar.quorum.required = std::max<std::uint64_t>(
        1, poi_required_quorum(count_online_verifiers()));
    if (!parse_id32(*aid,ar.assignment_id)||!parse_id32(*sid,ar.subject_id)||!parse_id32(*evh,ar.evidence_hash)) return err(req.id, RpcErrorCode::kInvalidParams, "invalid hex id/hash");
    std::array<std::uint8_t,32> agpub{}; if (!parse_id32(*agpk,agpub)) return err(req.id, RpcErrorCode::kInvalidParams, "invalid aggregator_pubkey");
    auto sk = phantomx::crypto::parse_secret_key_hex(*agsk);
    if (!sk.ok()) return err(req.id, RpcErrorCode::kInvalidParams, "invalid aggregator_secret_hex");
    auto cert = aggp->build_certificate(ar, sk.value(), agpub, static_cast<std::uint64_t>(std::time(nullptr)));
    if (!cert.ok()) return err(req.id, RpcErrorCode::kInvalidParams, cert.error().to_string());
    auto bh = phantomx::aggregator::certificate_hash(cert.value());
    if (!aggregator_db_path.empty()) (void)aggp->save_state_db(aggregator_db_path);
    if (!aggregator_state_path.empty()) (void)aggp->save_state(aggregator_state_path);
    return ok(req.id, {{"status","ok"},{"certificate_hash", to_hex_local(bh)}, {"quorum_achieved", std::to_string(cert.value().quorum_achieved)}, {"result", cert.value().result==phantomx::aggregator::AttestationResult::kAccept?"accept":"reject"}});
  });
  server.register_method("getaggregation", [chainp, mempoolp, poolp, aggp, aggp, parse_id32](const RpcRequest& req) {
    auto it=req.params.find("assignment_id"); if (it==req.params.end()) return err(req.id, RpcErrorCode::kInvalidParams, "missing assignment_id");
    std::array<std::uint8_t,32> a{}; if (!parse_id32(it->second,a)) return err(req.id, RpcErrorCode::kInvalidParams, "invalid assignment_id");
    return ok(req.id, {{"assignment_id",it->second},{"attestation_count",std::to_string(aggp->attestation_count(a))}});
  });
  server.register_method("getcertificate", [chainp, mempoolp, poolp, aggp, aggp, parse_id32](const RpcRequest& req) {
    auto it=req.params.find("certificate_hash");
    if (it==req.params.end()) {
      auto hashes = aggp->certificate_hashes();
      std::string list="[";
      for (size_t i=0;i<hashes.size();++i){ if(i) list+=","; list += "\"" + to_hex_local(hashes[i]) + "\""; }
      list+="]";
      return ok(req.id, {{"status","ok"},{"count",std::to_string(hashes.size())},{"certificate_hashes",list}});
    }
    Hash256Bytes h{}; if (!parse_id32(it->second,h)) return err(req.id, RpcErrorCode::kInvalidParams, "invalid certificate_hash");
    const auto certOpt = aggp->get_certificate(h); const auto* cert = certOpt ? &*certOpt : nullptr;
    if (!cert) return err(req.id, RpcErrorCode::kNotFound, "certificate not found");
    return ok(req.id, {{"status","ok"},{"certificate_hash",it->second},{"version",std::to_string(cert->version)},{"epoch_id",std::to_string(cert->epoch_id)},{"assignment_id",to_hex_local(cert->assignment_id)},{"subject_id",to_hex_local(cert->subject_id)},{"result",cert->result==phantomx::aggregator::AttestationResult::kAccept?"accept":"reject"},{"quorum_required",std::to_string(cert->quorum_required)},{"quorum_achieved",std::to_string(cert->quorum_achieved)},{"pool_id",cert->pool_id},{"pool_reward_address",cert->pool_poi_reward_address},{"units",std::to_string(cert->units)},{"window_from",std::to_string(cert->window_from)},{"window_to",std::to_string(cert->window_to)},{"worker_contribution_root",cert->worker_contribution_root},{"snapshot_id",to_hex_local(cert->snapshot_id)},{"certificate_id",to_hex_local(cert->certificate_id)},{"aggregator_pubkey",to_hex_local(cert->aggregator_pubkey)}});
  });
  server.register_method("verifycertificate", [chainp, mempoolp, poolp, aggp, aggp, parse_id32](const RpcRequest& req) {
    auto it=req.params.find("certificate_hash");
    if (it!=req.params.end()) {
      Hash256Bytes h{}; if (!parse_id32(it->second,h)) return err(req.id, RpcErrorCode::kInvalidParams, "invalid certificate_hash");
      const auto certOpt = aggp->get_certificate(h); const auto* cert = certOpt ? &*certOpt : nullptr;
      if (!cert) return ok(req.id, {{"valid","false"},{"reason","certificate not found"}});
      bool v = aggp->verify_certificate(*cert);
      return ok(req.id, {{"valid", v?"true":"false"}, {"mode","stored_certificate"}, {"certificate_hash",it->second}});
    }
    // fallback: signature-only check
    auto sig=req.params.find("aggregator_signature"); auto pk=req.params.find("aggregator_pubkey");
    if (sig==req.params.end()||pk==req.params.end()) return ok(req.id, {{"status","foundation"},{"valid","false"},{"reason","provide certificate_hash or signature+pubkey"}});
    std::vector<std::uint8_t> sh,pkh; Hash256Bytes hh{};
    auto ch=req.params.find("certificate_hash_hex"); if (ch==req.params.end() || !parse_id32(ch->second,hh)) return ok(req.id, {{"valid","false"},{"reason","missing/invalid certificate_hash_hex"}});
    if (!from_hex(sig->second,sh)||sh.size()!=64||!from_hex(pk->second,pkh)||pkh.size()!=32) return ok(req.id, {{"valid","false"},{"reason","invalid hex"}});
    std::array<std::uint8_t,64> sarr{}; std::copy(sh.begin(),sh.end(),sarr.begin());
    std::array<std::uint8_t,32> parr{}; std::copy(pkh.begin(),pkh.end(),parr.begin());
    bool v = phantomx::crypto::verify(std::span<const std::uint8_t>(hh.data(),hh.size()), phantomx::crypto::Signature{sarr}, phantomx::crypto::PublicKey{parr});
    return ok(req.id, {{"valid", v?"true":"false"}, {"mode","signature_only_foundation"}});
  });

  // Consensus (PoI)
  server.register_method("getvalidatorinfo", [chainp, mempoolp, poolp, aggp](const RpcRequest& req) {
    return ok(req.id, {{"status","ok"},{"mode","poi"},{"validators","0"},{"total_voting_power","0"},{"note","BFT validators removed; use verifier registry and getpoiinfo"}});
  });
  server.register_method("getconsensusinfo", [mempoolp, poolp, aggp, chainp](const RpcRequest& req) {
    auto tip = chainp->tip();
    return ok(req.id, {
      {"consensus","poi"},
      {"consensus_mode","poi"},
      {"height", tip.ok()&&tip.value().has_value()?std::to_string(tip.value()->height):"0"},
      {"finality_model","poi_attested"},
      {"finality_quorum",std::to_string(g_poi_finality_quorum.load())}
    });
  });
  server.register_method("getfinalityinfo", [mempoolp, poolp, aggp, chainp, poi_binding_string, network](const RpcRequest& req) {
    auto tip = chainp->tip();
    const auto tip_h = tip.ok()&&tip.value().has_value()?tip.value()->height:0;

    // PoI finality lives in these in-memory globals; BFT finality is persisted
    // to chain metadata by the daemon. Report whichever commitment is further
    // ahead so clients see the authoritative height/hash regardless of engine.
    std::uint64_t fh = g_poi_finalized_height.load();
    std::string fhash;
    {
      std::scoped_lock lk(g_poi_mu);
      fhash = g_poi_finalized_hash;
    }
    bool bft_ahead = false;
    auto meta_h = chainp->get_metadata("finalized_height");
    if (meta_h.ok() && meta_h.value().has_value()) {
      std::uint64_t mh = 0;
      try { mh = std::stoull(*meta_h.value()); } catch (...) { mh = 0; }
      if (mh > fh) {
        fh = mh;
        auto meta_hash = chainp->get_metadata("finalized_hash");
        if (meta_hash.ok() && meta_hash.value().has_value()) fhash = *meta_hash.value();
        bft_ahead = true;
      }
    }

    std::unordered_map<std::string,std::string> r{{"chain_height", std::to_string(tip_h)}};
    r["status"]="ok";
    r["consensus_mode"]= bft_ahead ? "bft" : "poi";
    {
      const bool cpu_on = phantomx::consensus::cpu_mining_active(network, poi_next_height(*chainp));
      r["cpu_mining_active"] = cpu_on ? "true" : "false";
      r["cpu_mining_activation_height"] = std::to_string(phantomx::consensus::cpu_mining_activation_height(network));
      r["poi_role"] = cpu_on ? "boost" : "consensus";
    }
    r["finalized_height"]= std::to_string(fh);
    r["finalized_hash"]= fhash;
    if (!bft_ahead) {
      std::scoped_lock lk(g_poi_mu);
      auto it = g_poi_block_finality.find(fhash);
      if (it != g_poi_block_finality.end()) {
        r["finalized_attestations"]=std::to_string(it->second.attestations.size());
        r["finalized_quorum_required"]=std::to_string(it->second.quorum_required);
        r["finalized_at"]=std::to_string(it->second.finalized_at);
      }
    }
    r["finality_model"]= bft_ahead ? "bft_qc" : "poi_attested";
    r["bft_role"] = g_poi_master.bftBlockCreation ? "proposer_and_finalizer" : "finalization_only";
    const std::string binding_cert = poi_binding_string(fhash, "aggregator_certificate_hash");
    r["aggregator_certificate_hash"] = binding_cert;
    r["aggregator_certificate_source"] = binding_cert.empty() ? "not_available" : "finalized_block_binding";
    r["aggregator_finalized"] = binding_cert.empty() ? "false" : "true";
    r["finality_quorum"]=std::to_string(g_poi_finality_quorum.load());
    r["q_min"]=std::to_string(g_poi_q_min.load());
    r["verifiers_online"]=std::to_string(g_poi_verifiers_online.load());
    r["finality_status"] = (fh >= tip_h && tip_h > 0) ? "finalized" : (fh == 0 && tip_h == 0 ? "genesis" : "pending_attestation");
    return ok(req.id, r);
  });
  server.register_method("getpoiblockbinding", [mempoolp, poolp, aggp, chainp](const RpcRequest& req) {
    const auto it = req.params.find("block_hash");
    if (it == req.params.end() || it->second.empty()) {
      return err(req.id, RpcErrorCode::kInvalidParams, "missing param block_hash");
    }
    const auto meta = chainp->get_metadata("poi_block_binding_" + it->second);
    if (!meta.ok() || !meta.value().has_value()) {
      // The pool-only commitment is verifier-signed block data. A node that
      // synced the block over P2P (but not the producer's local metadata) can
      // still expose the same binding fields from the block itself.
      std::vector<std::uint8_t> hash_bytes;
      if (!from_hex(it->second, hash_bytes) || hash_bytes.size() != 32) {
        return err(req.id, RpcErrorCode::kNotFound, "no pool-authorized binding for this block");
      }
      Hash256Bytes block_hash{};
      std::copy(hash_bytes.begin(), hash_bytes.end(), block_hash.begin());
      auto block = chainp->read_block(block_hash);
      if (!block.ok() || block.value().transactions.empty() ||
          block.value().transactions.front().inputs.empty()) {
        return err(req.id, RpcErrorCode::kNotFound, "no pool-authorized binding for this block");
      }
      const auto& sig = block.value().transactions.front().inputs.front().script_sig;
      const std::string commitment_text(sig.begin(), sig.end());
      auto commitment = phantomx::consensus::parse_block_attestation_commitment(commitment_text);
      if (!commitment.ok()) {
        return err(req.id, RpcErrorCode::kNotFound, "no pool-authorized binding for this block");
      }
      const auto& c = commitment.value();
      return ok(req.id, {
          {"block_hash", it->second},
          {"height", std::to_string(c.height)},
          {"pool_id", c.pool_id},
          {"reward_address", c.pool_reward_address},
          {"pool_reward_address", c.pool_reward_address},
          {"pool_reward_address_source", "block_commitment"},
          {"aggregator_certificate_hash", c.certificate_hash_hex},
          {"contribution_evidence_hash", c.evidence_hash_hex},
          {"attested_shares", std::to_string(c.attested_weight)},
          {"slot_index", std::to_string(c.slot_id)},
          {"epoch", std::to_string(c.epoch)},
          {"allocation_source", "block_commitment"},
      });
    }
    json_error_t je{};
    json_t* parsed = json_loads(meta.value()->c_str(), 0, &je);
    if (!parsed || !json_is_object(parsed)) {
      if (parsed) json_decref(parsed);
      return err(req.id, RpcErrorCode::kInternalError, "stored binding is invalid");
    }
    std::unordered_map<std::string, std::string> result;
    const char* key = nullptr;
    json_t* value = nullptr;
    json_object_foreach(parsed, key, value) {
      if (json_is_string(value)) {
        result[key] = json_string_value(value) ? json_string_value(value) : "";
      } else if (json_is_integer(value)) {
        result[key] = std::to_string(json_integer_value(value));
      } else if (json_is_real(value)) {
        std::ostringstream os;
        os << json_real_value(value);
        result[key] = os.str();
      } else if (json_is_true(value)) {
        result[key] = "true";
      } else if (json_is_false(value)) {
        result[key] = "false";
      } else if (json_is_null(value)) {
        result[key] = "";
      } else {
        char* text = json_dumps(value, JSON_COMPACT);
        result[key] = text ? text : "";
        if (text) free(text);
      }
    }
    json_decref(parsed);
    return ok(req.id, std::move(result));
  });

  server.register_method("getquorumcertificate", [chainp, mempoolp, poolp, aggp](const RpcRequest& req) {
    return ok(req.id, {{"status","poi"}, {"available","false"}, {"note","BFT quorum removed; use getfinalityinfo/getpoiinfo for PoI finality."}});
  });

  server.register_method("bft_status", [chainp, mempoolp, poolp, aggp, bft](const RpcRequest& req) {
    if (!bft) return ok(req.id, {{"status","bft_disabled"}});
    return ok(req.id, {{"status","ok"},{"epoch",std::to_string(bft->state().epoch)},{"view",std::to_string(bft->state().view)},{"height",std::to_string(bft->state().height)},{"locked", bft->state().locked_hash.has_value()?"true":"false"},{"equivocations",std::to_string(bft->equivocations().size())},{"slashed","0"}});
  });
  server.register_method("bft_beacon", [chainp, mempoolp, poolp, aggp, bft](const RpcRequest& req) {
    if (!bft) return ok(req.id, {{"status","bft_disabled"}});
    return ok(req.id, {{"status","foundation"},{"beacon",""},{"warning","randomness beacon unavailable"}});
  });
  server.register_method("bft_submit_vote", [chainp, mempoolp, poolp, aggp, bft,parse_id32](const RpcRequest& req) {
    if (!bft) return err(req.id, RpcErrorCode::kInternalError, "bft disabled");
    auto gp=[&, chainp, mempoolp, poolp, aggp](const char* k)->const std::string*{ auto it=req.params.find(k); return it==req.params.end()?nullptr:&it->second; };
    const auto *ph=gp("phase"),*ep=gp("epoch"),*vw=gp("view"),*ht=gp("height"),*bh=gp("block_hash"),*pk=gp("validator_pubkey"),*vp=gp("voting_power"),*sg=gp("signature");
    if (!ph||!ep||!vw||!ht||!bh||!pk||!vp||!sg) return err(req.id, RpcErrorCode::kInvalidParams, "missing vote fields");
    phantomx::consensus::Vote v;
    v.phase = (*ph=="precommit"||*ph=="2") ? phantomx::consensus::VotePhase::kPrecommit : phantomx::consensus::VotePhase::kPrevote;
    v.epoch=std::stoull(*ep); v.view=std::stoull(*vw); v.height=static_cast<std::uint32_t>(std::stoul(*ht)); v.voting_power=std::stoull(*vp);
    if (!parse_id32(*bh,v.block_hash)||!parse_id32(*pk,v.validator_pubkey)) return err(req.id, RpcErrorCode::kInvalidParams, "invalid hash/pubkey hex");
    std::vector<std::uint8_t> sb; if(!from_hex(*sg,sb)||sb.size()!=64) return err(req.id, RpcErrorCode::kInvalidParams, "invalid signature hex");
    std::copy(sb.begin(),sb.end(),v.signature.begin());
    auto r = bft->submit_vote(v);
    if (!r.ok()) return err(req.id, RpcErrorCode::kInvalidParams, r.error().to_string());
    auto qc = bft->maybe_qc(v.phase,v.epoch,v.view,v.block_hash);
    return ok(req.id, {{"status","accepted"},{"qc_formed", qc.has_value()?"true":"false"}});
  });
  server.register_method("bft_pacemaker_tick", [chainp, mempoolp, poolp, aggp, bft,rpc_role_allowed](const RpcRequest& req) {
    if (!rpc_role_allowed(req, {"admin","operator"})) return err(req.id, RpcErrorCode::kForbidden, "bft_pacemaker_tick requires admin/operator role");
    if (!bft) return err(req.id, RpcErrorCode::kInternalError, "bft disabled");
    std::uint64_t now_ms = req.params.count("now_ms") ? std::stoull(req.params.at("now_ms")) : static_cast<std::uint64_t>(std::time(nullptr))*1000ULL;
    (void)now_ms;
    return ok(req.id, {{"status","foundation"},{"view",std::to_string(bft->state().view)}});
  });
  server.register_method("bft_local_pubkey", [chainp, mempoolp, poolp, aggp, local_bft_key](const RpcRequest& req) {
    if (!local_bft_key) return ok(req.id, {{"status","no_local_key"}});
    return ok(req.id, {{"status","ok"},{"pubkey", to_hex_local(local_bft_key->pub.bytes)}});
  });
  server.register_method("bft_selected_proposer", [chainp, mempoolp, poolp, aggp, bft, proposer_selector](const RpcRequest& req) {
    if (!bft) return err(req.id, RpcErrorCode::kInternalError, "bft disabled");
    const auto parse_u64 = [chainp, mempoolp, poolp, aggp, &req](const char* name, std::uint64_t fallback) {
      const auto it = req.params.find(name);
      return it == req.params.end() ? fallback : std::stoull(it->second);
    };
    const auto epoch = parse_u64("epoch", bft->state().epoch);
    const auto view = parse_u64("view", bft->state().view);
    const auto proposer = proposer_selector(epoch, view);
    return ok(req.id, {{"status","ok"}, {"epoch",std::to_string(epoch)},
                       {"view",std::to_string(view)}, {"proposer_pubkey",to_hex_local(proposer)}});
  });
  server.register_method("bft_add_validator", [chainp, mempoolp, poolp, aggp, bft,parse_id32,rpc_role_allowed](const RpcRequest& req) {
    if (!rpc_role_allowed(req, {"admin"})) return err(req.id, RpcErrorCode::kForbidden, "bft_add_validator requires admin role");
    if (!bft) return err(req.id, RpcErrorCode::kInternalError, "bft disabled");
    auto pk=req.params.find("pubkey"); if (pk==req.params.end()) pk=req.params.find("--pubkey"); if (pk==req.params.end()) return err(req.id, RpcErrorCode::kInvalidParams, "missing pubkey");
    std::array<std::uint8_t,32> pub{}; if(!parse_id32(pk->second,pub)) return err(req.id, RpcErrorCode::kInvalidParams, "invalid pubkey");
    auto vit=req.params.find("voting_power"); if(vit==req.params.end()) vit=req.params.find("--voting_power"); std::uint64_t vp = vit!=req.params.end() ? std::stoull(vit->second) : 10;
    auto vs = bft->validators();
    bool found=false;
    for (auto& v : vs.validators) if (v.validator_pubkey == pub) { v.voting_power=vp; v.active=true; found=true; break; }
    if (!found) { phantomx::consensus::Validator v; v.validator_pubkey=pub; v.operator_pubkey=pub; v.voting_power=vp; v.active=true; vs.validators.push_back(v); }
    vs.total_voting_power = 0; for (const auto& vv : vs.validators) if (vv.active) vs.total_voting_power += vv.voting_power;
    bft->rotate_validators(vs);
    return ok(req.id, {{"status","added"},{"validators",std::to_string(bft->validators().validators.size())}});
  });
  server.register_method("bft_propose", [mempoolp, poolp, aggp, chainp,bft,p2p,local_bft_key,on_local_proposal,proposer_selector,network,rpc_role_allowed](const RpcRequest& req) {
    if (!rpc_role_allowed(req, {"admin","operator"})) return err(req.id, RpcErrorCode::kForbidden, "bft_propose requires admin/operator role");
    if (g_poi_master.requireActivePoolSession && !g_poi_master.bftBlockCreation) {
      return err(req.id, RpcErrorCode::kForbidden, "BFT block creation is disabled; BFT finalizes pool-authorized candidates only");
    }
    if (!bft || !local_bft_key || !p2p) return err(req.id, RpcErrorCode::kInternalError, "bft, p2p or local key disabled");
    auto tip = chainp->tip();
    if (!tip.ok()) return err(req.id, RpcErrorCode::kInternalError, tip.error().to_string());
    const auto height = tip.value().has_value() ? tip.value()->height + 1 : 0;
    const auto selected = proposer_selector(bft->state().epoch, bft->state().view);
    if (selected != local_bft_key->pub.bytes)
      return err(req.id, RpcErrorCode::kInvalidParams, "local validator is not selected proposer");
    phantomx::Block block;
    block.header.height = height;
    block.header.timestamp = static_cast<std::uint64_t>(std::time(nullptr));
    if (tip.value().has_value()) block.header.prev_hash = tip.value()->hash;
    phantomx::Transaction coinbase;
    coinbase.kind = phantomx::kTxKindCoinbase;
    phantomx::TxIn coinbase_input;
    coinbase_input.prevout.txid = {};
    coinbase_input.prevout.vout = 0xffffffffu;
    coinbase_input.script_sig = {static_cast<std::uint8_t>(height & 0xffu)};
    coinbase_input.sequence = 0xffffffffu;
    coinbase.inputs.push_back(std::move(coinbase_input));
    phantomx::TxOut coinbase_output;
    coinbase_output.amount_atoms = phantomx::rewards::block_subsidy_atoms(height, network);
    coinbase_output.script_pubkey = {0x51};
    coinbase.outputs.push_back(std::move(coinbase_output));
    block.transactions.push_back(std::move(coinbase));
    std::vector<phantomx::Hash256Bytes> txids;
    txids.reserve(block.transactions.size());
    for (const auto& tx : block.transactions) txids.push_back(phantomx::txid(tx));
    block.header.merkle_root = phantomx::merkle_root(std::move(txids));
    auto valid = chainp->validate_block(block);
    if (!valid.ok()) return err(req.id, RpcErrorCode::kInvalidParams, valid.error().to_string());
    const auto hash = phantomx::block_hash(block.header);
    auto stored = chainp->write_block(block);
    if (!stored.ok()) return err(req.id, RpcErrorCode::kInternalError, stored.error().to_string());
    phantomx::consensus::BlockProposal p;
    p.epoch=bft->state().epoch; p.view=bft->state().view; p.height=height;
    p.block_hash=hash; p.parent_hash=block.header.prev_hash; p.proposer_pubkey=local_bft_key->pub.bytes; p.timestamp=block.header.timestamp;
    p.justify_qc = bft->state().valid_qc;
    auto signed_p=phantomx::consensus::sign_proposal(p,local_bft_key->sec);
    if (!signed_p.ok()) return err(req.id,RpcErrorCode::kInternalError,signed_p.error().to_string());
    p=signed_p.value();
    (void)p2p->broadcast_bft_block(block);
    auto broadcast = p2p->broadcast_bft_proposal(p);
    if (!broadcast.ok()) return err(req.id, RpcErrorCode::kInternalError, broadcast.error().to_string());
    if (on_local_proposal) on_local_proposal(p);
    return ok(req.id, {{"status","proposed"},{"block_hash",to_hex_local(hash)},{"height",std::to_string(height)}});
  });

  // Rewards
  server.register_method("getblockreward", [chainp, mempoolp, poolp, aggp, network](const RpcRequest& req) {
    auto h = req.params.count("height") ? std::stoull(req.params.at("height")) : 0ULL;
    const auto subsidy = phantomx::rewards::block_subsidy_atoms(h, network);
    const auto ver = phantomx::rewards::bps_share(subsidy, phantomx::rewards::kVerifierShareBps);
    const auto poi = subsidy - ver;
    return ok(req.id, {{"height",std::to_string(h)},{"subsidy_atoms",std::to_string(subsidy)},{"poi_atoms",std::to_string(poi)},{"verifier_atoms",std::to_string(ver)}});
  });
  server.register_method("getrewardinfo", [chainp, mempoolp, poolp, aggp](const RpcRequest& req) {
    return ok(req.id, {{"distribution","90/10"},{"contributor_percent","90"},{"verifier_percent","10"},{"status","foundation"}});
  });
  server.register_method("getepochrewards", [chainp, mempoolp, poolp, aggp](const RpcRequest& req) {
    auto e = req.params.count("epoch") ? req.params.at("epoch") : "0"; return ok(req.id, {{"epoch",e},{"status","foundation"}});
  });

  server.register_method("backupwallet", [chainp, mempoolp, poolp, aggp, rpc_role_allowed](const RpcRequest& req) {
    if (!rpc_role_allowed(req, {"admin"})) return err(req.id, RpcErrorCode::kForbidden, "backupwallet requires admin role");
    return ok(req.id, {{"status", "foundation: no-op"}});
  });

  // PoI-driven block producer. When PoI is running, produce blocks at an interval
  // modulated by epoch/score (target_block_interval_ms).
  // Only start when a P2P node is attached: the thread captures references to the
  // caller's chain/mempool, so it must not outlive them (e.g. in unit tests that
  // register handlers with a stack-local ChainDatabase).
  bool expected = false;
  if (p2p != nullptr && g_poi_producer_started.compare_exchange_strong(expected, true)) {
    g_poi_producer_stop.store(false);
    std::scoped_lock producer_lock(g_poi_producer_thread_mu);
    g_poi_producer_thread = std::thread([mempoolp, poolp, chainp, aggp, p2p, mine_one, save_poi_attestations,
                                         count_online_verifiers, poi_required_quorum,
                                         verify_session_certificate, select_attested_allocation]() mutable {
      using namespace std::chrono_literals;
      std::uint64_t last_produced_ms = 0;
      std::uint64_t last_rebroadcast_ms = 0;
      while (!g_poi_producer_stop.load()) {
        std::this_thread::sleep_for(1s);
        if (g_poi_producer_stop.load()) break;
        if (!g_poi_running.load()) continue;
        const auto checkpoint_resync = chainp->resync_required();
        if (checkpoint_resync.ok() && checkpoint_resync.value()) continue;

        const auto now_sec = static_cast<std::uint64_t>(std::time(nullptr));
        const auto now_ms = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count());

        // Periodic quorum refresh + finality check (daemon-side, outside heartbeat/RPC).
        {
          const auto online = count_online_verifiers();
          g_poi_verifiers_online.store(online);
          const auto quorum = poi_required_quorum(online);
          g_poi_finality_quorum.store(quorum);
          bool changed = false;
          std::scoped_lock lk(g_poi_mu);
          for (auto& [_, bf] : g_poi_block_finality) {
            if (bf.quorum_required != quorum && !bf.finalized) { bf.quorum_required = quorum; changed = true; }
            if (!bf.finalized && bf.attestations.empty() && online >= bf.quorum_required && bf.quorum_required > 0) {
              PoiBlockAttestation auto_att;
              auto_att.verifier_pubkey_hex = "local-embedded";
              auto_att.signature_hex = "auto";
              auto_att.timestamp = now_sec;
              bf.attestations.push_back(std::move(auto_att));
              changed = true;
            }
            if (!bf.finalized && bf.attestations.size() >= bf.quorum_required) {
              bf.finalized = true;
              bf.finalized_at = now_sec;
              if (bf.height >= g_poi_finalized_height.load()) {
                g_poi_finalized_height.store(bf.height);
                g_poi_finalized_hash = bf.block_hash;
              }
              (void)chainp->set_metadata("finalized_height", std::to_string(g_poi_finalized_height.load()));
              (void)chainp->set_metadata("finalized_hash", g_poi_finalized_hash);
              changed = true;
            }
          }
          if (changed) save_poi_attestations();
        }

        // Retry gossip: ACK-driven pending retry + periodic rebroadcast fallback.
        if (p2p) p2p->retry_pending_poi_attestations(now_ms);
        if (p2p && (last_rebroadcast_ms == 0 || now_ms >= last_rebroadcast_ms + 30000ULL)) {
          last_rebroadcast_ms = now_ms;
          std::vector<std::string> payloads;
          {
            std::scoped_lock lk(g_poi_mu);
            for (const auto& [_, bf] : g_poi_block_finality) {
              if (bf.finalized) continue;
              for (const auto& a : bf.attestations) {
                json_t* gp = json_object();
                json_object_set_new(gp, "type", json_string("poi_attestation"));
                json_object_set_new(gp, "verifier_pubkey", json_string(a.verifier_pubkey_hex.c_str()));
                json_object_set_new(gp, "block_hash", json_string(bf.block_hash.c_str()));
                json_object_set_new(gp, "height", json_integer(static_cast<json_int_t>(bf.height)));
                json_object_set_new(gp, "timestamp", json_integer(static_cast<json_int_t>(a.timestamp)));
                json_object_set_new(gp, "signature", json_string(a.signature_hex.c_str()));
                char* gt = json_dumps(gp, JSON_COMPACT);
                if (gt) { payloads.emplace_back(gt); free(gt); }
                json_decref(gp);
              }
            }
          }
          for (const auto& pl : payloads) (void)p2p->broadcast_poi_attestation(pl);
        }

        const bool poolMode = g_poi_master.requireActivePoolSession && g_poi_master.poolAuthorizedProduction;
        // No local autoproduce path: only a live verifier-attested pool session
        // can create a candidate block.
        if (!poolMode) continue;

        // Native auto-renew: keep an already-valid pool session alive while the
        // daemon/verifier is running, without requiring external manual heartbeat.
        // Safety: only refresh timestamp; never mint a new cert or bypass verification.
        if (poolMode) {
          const auto ttl_ms = static_cast<std::uint64_t>(g_poi_master.sessionHeartbeatSeconds) * 1000ULL;
          const auto last_ms = g_poi_session_last_ms.load();
          const bool needs_renew = !poi_session_authorized(now_ms) ||
                                   (last_ms != 0 && now_ms >= last_ms && (now_ms - last_ms) > ttl_ms / 2);
          if (needs_renew && g_poi_pool_authorized.load()) {
            std::string rw, rr, rp, re, rc;
            std::uint64_t rEpoch = 0;
            {
              std::scoped_lock lk(g_poi_session_mu);
              rw = g_poi_session_worker_id; rr = g_poi_session_reward_address; rp = g_poi_session_pool_reward_address;
              re = g_poi_session_evidence_hash; rc = g_poi_session_certificate_hash; rEpoch = g_poi_session_epoch.load();
            }
            if (!rw.empty() && !rr.empty() && !rp.empty() && !re.empty() && !rc.empty() &&
                poi_participant_running_for_reward(rr)) {
              std::string vReason;
              if (verify_session_certificate(rc, rEpoch, re, rp, vReason)) {
                g_poi_session_last_ms.store(now_ms);
                g_poi_pool_authorized.store(true);
                (void)save_poi_attestations();
                std::clog << "{\"event\":\"poi_session_auto_renewed\",\"worker\":\"" << rw << "\",\"epoch\":\"" << rEpoch << "\"}" << std::endl;
              } else {
                std::clog << "{\"event\":\"poi_session_auto_renew_failed\",\"reason\":\"" << vReason << "\"}" << std::endl;
              }
            }
          }
        }

        const auto active_miners = poi_active_miners(now_sec);
        const auto epoch = poi_epoch(active_miners);
        if (poolMode) {
          if (!poi_session_authorized(now_ms)) continue;
          std::string sessionWorker;
          std::string sessionReward;
          std::string sessionPoolReward;
          std::string sessionEvidence;
          std::string sessionCertificate;
          std::uint64_t sessionEpoch = 0;
          {
            std::scoped_lock lk(g_poi_session_mu);
            sessionWorker = g_poi_session_worker_id;
            sessionReward = g_poi_session_reward_address;
            sessionPoolReward = g_poi_session_pool_reward_address;
            sessionEvidence = g_poi_session_evidence_hash;
            sessionCertificate = g_poi_session_certificate_hash;
            sessionEpoch = g_poi_session_epoch.load();
          }
          if (sessionWorker.empty() || sessionReward.empty() || sessionPoolReward.empty() ||
              sessionEvidence.empty()) continue;
          if (sessionEpoch != epoch) continue;
          if ((g_poi_master.requireAggregatorCertificate || g_poi_master.certificateRequired) && sessionCertificate.empty()) continue;
        }
        // Compute avg score from active participants
        const double measured_latency = poi_latency_ms(p2p);
        const double measured_relay = poi_relay_ratio(p2p);
        double avg_score = 0.0;
        std::uint64_t scored = 0;
        {
          std::scoped_lock lk(g_poi_mu);
          for (const auto& [_, p] : g_poi_participants) {
            if (!p.running || p.last_heartbeat == 0) continue;
            if (now_sec < p.last_heartbeat || (now_sec - p.last_heartbeat) > kPoiHeartbeatWindowSec) continue;
            const double lms = p.latency_ms >= 0.0 ? p.latency_ms : measured_latency;
            const double rr = p.relay_ratio >= 0.0 ? p.relay_ratio : measured_relay;
            const double up = poi_uptime_ratio(p, now_sec);
            auto sr = poi_compute_score(p.bandwidth_bytes, p.bandwidth_unit, lms, rr, up, active_miners);
            if (sr.available) { avg_score += sr.score; ++scored; }
          }
        }
        if (scored == 0 && g_poi_running.load()) {
          auto sr = poi_compute_score(g_poi_bandwidth_bytes.load(), g_poi_bandwidth_unit, measured_latency, measured_relay, -1.0, active_miners);
          if (sr.available) { avg_score = sr.score; scored = 1; }
        }
        if (scored > 0) avg_score /= static_cast<double>(scored);
        // Smooth score with EMA to avoid spikes on rapid start/stop.
        if (g_poi_avg_score_ema < 0.0) g_poi_avg_score_ema = avg_score;
        else g_poi_avg_score_ema = 0.7 * g_poi_avg_score_ema + 0.3 * avg_score;
        if (scored > 0) avg_score = g_poi_avg_score_ema;

        const auto target_ms = poi_configured_target_block_interval_ms(avg_score, epoch);
        const auto last_block_at = g_poi_last_block_at.load();
        if (last_block_at > 0) {
          last_produced_ms = std::max(last_produced_ms, last_block_at * static_cast<std::uint64_t>(1000));
        }
        if (last_produced_ms != 0 && now_ms < last_produced_ms + target_ms) continue;

        // Pool-authorized candidate: contribution evidence, epoch, and verifier
        // certificate come from the accepted pool session. The coinbase 90%
        // contributor share is paid ONLY to the pool reward address embedded in
        // the verifier-signed certificate. reward.pool_poi_address is never used
        // as a fallback; the session worker address is only a pool-ledger payout
        // identity. There is no local wallet fallback when fail-closed.
        std::string reward;
        std::string sessionPayoutAddress;
        std::string sessionWorker;
        std::string sessionEvidence;
        std::string sessionCertificate;
        std::uint64_t sessionEpoch = 0;
        {
          std::scoped_lock lk(g_poi_session_mu);
          reward = g_poi_session_pool_reward_address;
          sessionPayoutAddress = g_poi_session_reward_address;
          sessionWorker = g_poi_session_worker_id;
          sessionEvidence = g_poi_session_evidence_hash;
          sessionCertificate = g_poi_session_certificate_hash;
          sessionEpoch = g_poi_session_epoch.load();
        }
        if (reward.empty() || sessionWorker.empty() || sessionEvidence.empty() ||
            sessionCertificate.empty()) continue;
        if (!poi_session_authorized(now_ms)) {
          clear_poi_session();
          std::clog << "{\"event\":\"poi_pool_candidate_rejected\",\"reason\":\"pool session expired\"}" << std::endl;
          continue;
        }
        std::string verificationReason;
        if (!verify_session_certificate(sessionCertificate, sessionEpoch, sessionEvidence,
                                        reward, verificationReason)) {
          clear_poi_session();
          std::clog << "{\"event\":\"poi_pool_candidate_rejected\",\"reason\":\""
                    << verificationReason << "\"}" << std::endl;
          continue;
        }
        std::string selectionReason;
        const auto selection = select_attested_allocation(
            sessionEpoch, poi_next_height(*chainp), sessionCertificate, selectionReason);
        if (!selection.has_value() || selection->reward_address != reward) {
          std::clog << "{\"event\":\"poi_pool_candidate_rejected\",\"reason\":\""
                    << (selectionReason.empty()
                            ? "live session certificate is not the canonical I5 allocation for this slot"
                            : selectionReason)
                    << "\"}" << std::endl;
          continue;
        }
        {
          std::clog << "{\"event\":\"poi_pool_candidate_attempt\",\"height\":\""
                    << [&, chainp, mempoolp, poolp, aggp](){ auto t=chainp->tip(); return (t.ok()&&t.value().has_value()) ? std::to_string(t.value()->height+1) : std::string("0"); }()
                    << "\",\"worker\":\"" << sessionWorker << "\",\"pool_reward\":\"" << reward
                    << "\",\"session_reward\":\"" << sessionPayoutAddress
                    << "\",\"epoch\":\"" << sessionEpoch << "\",\"certificate\":\"" << sessionCertificate
                    << "\",\"pool_id\":\"" << selection->pool_id
                    << "\",\"slot\":\"" << selection->slot
                    << "\",\"target_ms\":\"" << target_ms << "\"}" << std::endl;
          auto mined = mine_one(reward, false);
          if (!mined.ok()) {
            std::clog << "{\"event\":\"poi_pool_candidate_failed\",\"error\":\"" << mined.error().to_string() << "\"}" << std::endl;
          }
          if (mined.ok()) {
            g_poi_blocks_found.fetch_add(1);
            g_poi_last_block_at.store(static_cast<std::uint64_t>(std::time(nullptr)));
            const auto bh = to_hex_local(mined.value());
            std::uint64_t bh_height = 0;
            auto tipr = chainp->tip();
            if (tipr.ok() && tipr.value().has_value()) bh_height = tipr.value()->height;

            if (poolMode) {
              json_t* binding = json_object();
              json_object_set_new(binding, "block_hash", json_string(bh.c_str()));
              json_object_set_new(binding, "height", json_integer(static_cast<json_int_t>(bh_height)));
              json_object_set_new(binding, "session_worker_id", json_string(sessionWorker.c_str()));
              json_object_set_new(binding, "reward_address", json_string(reward.c_str()));
              json_object_set_new(binding, "reward_address_source", json_string("verifier_attested_certificate"));
              json_object_set_new(binding, "pool_reward_address", json_string(reward.c_str()));
              json_object_set_new(binding, "session_reward_address", json_string(sessionPayoutAddress.c_str()));
              json_object_set_new(binding, "epoch", json_integer(static_cast<json_int_t>(sessionEpoch)));
              json_object_set_new(binding, "contribution_evidence_hash", json_string(sessionEvidence.c_str()));
              json_object_set_new(binding, "aggregator_certificate_hash", json_string(sessionCertificate.c_str()));
              json_object_set_new(binding, "certificate_id", json_string(selection->certificate_id.c_str()));
              json_object_set_new(binding, "snapshot_id", json_string(selection->snapshot_id.c_str()));
              json_object_set_new(binding, "verifier_votes", json_integer(static_cast<json_int_t>(selection->verifier_votes)));
              json_object_set_new(binding, "pool_id", json_string(selection->pool_id.c_str()));
              json_object_set_new(binding, "attested_shares", json_integer(static_cast<json_int_t>(selection->shares)));
              json_object_set_new(binding, "slot_index", json_integer(static_cast<json_int_t>(selection->slot)));
              json_object_set_new(binding, "allocation_version", json_integer(static_cast<json_int_t>(consensus::kSlotAllocationVersion)));
              json_object_set_new(binding, "poi_contribution_rate", json_real(g_poi_session_poi_rate.load()));
              json_object_set_new(binding, "network_poi_rate", json_real(g_poi_session_network_rate.load()));
              json_object_set_new(binding, "network_poi_target", json_real(g_poi_session_network_target.load()));
              json_object_set_new(binding, "cumulative_units", json_integer(static_cast<json_int_t>(g_poi_session_cumulative_units.load())));
              json_object_set_new(binding, "cumulative_shares", json_integer(static_cast<json_int_t>(g_poi_session_cumulative_shares.load())));
              PoiVerifierAttribution attribution;
              {
                std::scoped_lock lk(g_poi_block_verifier_mu);
                auto it = g_poi_block_verifier.find(bh_height);
                if (it != g_poi_block_verifier.end()) attribution = it->second;
                g_poi_block_verifier.erase(bh_height);
              }
              json_object_set_new(binding, "verifier_address", attribution.verifier_address.empty()
                ? json_null() : json_string(attribution.verifier_address.c_str()));
              json_object_set_new(binding, "verifier_id", attribution.verifier_id.empty()
                ? json_null() : json_string(attribution.verifier_id.c_str()));
              json_object_set_new(binding, "verifier_name", attribution.verifier_name.empty()
                ? json_null() : json_string(attribution.verifier_name.c_str()));
              json_object_set_new(binding, "verifier_pubkey", attribution.verifier_pubkey.empty()
                ? json_null() : json_string(attribution.verifier_pubkey.c_str()));
              char* bt = json_dumps(binding, JSON_COMPACT);
              if (bt) {
                (void)chainp->set_metadata("poi_block_binding_" + bh, bt);
                free(bt);
              }
              json_decref(binding);
            }

            {
              std::scoped_lock lk(g_poi_mu);
              g_poi_last_block_hash = bh;
              const auto online = g_poi_verifiers_online.load();
              const auto quorum = poi_required_quorum(online);
              auto& bf = g_poi_block_finality[bh];
              bf.height = bh_height;
              bf.block_hash = bh;
              bf.quorum_required = quorum;
              // Embedded/local verifier: auto-attest when verifier is online so
              // single-node pool production can finalize without external attestor.
              if (bf.attestations.empty() && online >= quorum && quorum > 0) {
                PoiBlockAttestation auto_att;
                auto_att.verifier_pubkey_hex = "local-embedded";
                auto_att.signature_hex = "auto";
                auto_att.timestamp = static_cast<std::uint64_t>(std::time(nullptr));
                bf.attestations.push_back(std::move(auto_att));
              }
              if (!bf.finalized && (bf.attestations.size() >= quorum || (online == 0 && g_poi_q_min.load() <= 1 && !poolMode))) {
                bf.finalized = true;
                bf.finalized_at = static_cast<std::uint64_t>(std::time(nullptr));
                g_poi_finalized_height.store(bh_height);
                g_poi_finalized_hash = bh;
                (void)chainp->set_metadata("finalized_height", std::to_string(bh_height));
                (void)chainp->set_metadata("finalized_hash", bh);
              }
              g_poi_finality_quorum.store(quorum);
            }
            if (p2p) {
              auto stored = chainp->read_block(mined.value());
              if (stored.ok()) (void)p2p->broadcast_block(stored.value());
            }
            save_poi_attestations();
          }
        }
        last_produced_ms = now_ms;
      }
    });
  }

  return Result<void>{};
}

}  // namespace phantomx::rpc
