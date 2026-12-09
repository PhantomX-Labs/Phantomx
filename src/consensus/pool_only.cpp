#include "phantomx/consensus/pool_only.hpp"

#include <algorithm>
#include <optional>
#include <cctype>
#include <set>
#include <sstream>

#include <jansson.h>

#include "phantomx/common/crypto.hpp"
#include "phantomx/common/serialization.hpp"
#include "phantomx/primitives/merkle.hpp"
#include "phantomx/primitives/bech32m.hpp"

namespace phantomx::consensus {
namespace {

bool is_hex(const std::string& s) {
  if (s.empty() || (s.size() % 2) != 0) return false;
  for (char c : s) if (!std::isxdigit(static_cast<unsigned char>(c))) return false;
  return true;
}

std::string to_hex32(const std::array<std::uint8_t, 32>& b) {
  return to_hex(std::span<const std::uint8_t>(b.data(), b.size()));
}
std::string to_hex64(const std::array<std::uint8_t, 64>& b) {
  return to_hex(std::span<const std::uint8_t>(b.data(), b.size()));
}

template <size_t N>
Result<std::array<std::uint8_t, N>> parse_hex_fixed(const std::string& s) {
  std::vector<std::uint8_t> out;
  if (!from_hex(s, out) || out.size() != N) return MakeError(ErrorCode::kInvalidArgument, "bad hex length");
  std::array<std::uint8_t, N> a{};
  std::copy(out.begin(), out.end(), a.begin());
  return a;
}

std::vector<std::string> split_pipe(const std::string& s) {
  std::vector<std::string> out;
  std::string cur;
  for (char c : s) {
    if (c == '|') { out.push_back(cur); cur.clear(); }
    else cur.push_back(c);
  }
  out.push_back(cur);
  return out;
}

void append_u64_le(std::vector<std::uint8_t>& out, std::uint64_t v) {
  for (int i = 0; i < 8; ++i) out.push_back(static_cast<std::uint8_t>((v >> (8 * i)) & 0xff));
}
void append_u32_le(std::vector<std::uint8_t>& out, std::uint32_t v) {
  for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>((v >> (8 * i)) & 0xff));
}
void append_str(std::vector<std::uint8_t>& out, std::string_view s) {
  append_u64_le(out, static_cast<std::uint64_t>(s.size()));
  out.insert(out.end(), s.begin(), s.end());
}
void append_bytes(std::vector<std::uint8_t>& out, const std::array<std::uint8_t, 32>& b) {
  out.insert(out.end(), b.begin(), b.end());
}

}  // namespace

std::string pool_only_network_tag(Network network) {
  return std::string(network_name(network));
}

static std::optional<PoolOnlyParams> g_test_override;
static std::vector<std::array<std::uint8_t, 32>> g_test_signer_seeds;

void set_pool_only_params_for_test(const PoolOnlyParams& p) { g_test_override = p; }
void clear_pool_only_params_for_test() { g_test_override.reset(); }
void set_pool_only_test_signers(const std::vector<std::array<std::uint8_t, 32>>& seeds) { g_test_signer_seeds = seeds; }
void clear_pool_only_test_signers() { g_test_signer_seeds.clear(); }

std::vector<std::pair<std::array<std::uint8_t, 32>, std::array<std::uint8_t, 64>>>
sign_block_attestation_with_test_signers(const BlockAttestationCommitment& c, std::uint32_t bits, std::size_t count) {
  std::vector<std::pair<std::array<std::uint8_t, 32>, std::array<std::uint8_t, 64>>> out;
  const auto msg = block_attestation_signing_message(c, bits);
  for (std::size_t i = 0; i < g_test_signer_seeds.size() && out.size() < count; ++i) {
    auto kp = crypto::keypair_from_seed(crypto::KeyRole::kVerifierIdentity,
                                        std::span<const std::uint8_t, 32>(g_test_signer_seeds[i].data(), g_test_signer_seeds[i].size()));
    if (!kp.ok()) continue;
    auto sig = crypto::sign(std::span<const std::uint8_t>(msg.data(), msg.size()), kp.value().sec);
    if (!sig.ok()) continue;
    std::array<std::uint8_t, 64> sigb{};
    std::copy(sig.value().bytes.begin(), sig.value().bytes.end(), sigb.begin());
    out.push_back({kp.value().pub.bytes, sigb});
  }
  return out;
}

PoolOnlyParams pool_only_params(Network network) {
  if (g_test_override.has_value() && g_test_override->network == network) return *g_test_override;
  PoolOnlyParams p;
  p.network = network;
  p.bits = kPoolOnlyBits;
  p.threshold = kPoolOnlyThreshold;
  // Activation heights (decision #2). Mainnet disabled. Testnet TBD (current+20000) => disabled for now.
  // Regtest activation is configurable by tests via override; default disabled.
  if (network == Network::kRegtest) {
    p.enabled = false;
    p.activation_height = 0;
    // Local/regtest-only activation override for end-to-end testing.
    if (const char* env = std::getenv("PHX_POOL_ONLY_REGTEST_ACTIVATION_HEIGHT")) {
      try {
        const auto h = static_cast<std::uint64_t>(std::stoull(std::string(env)));
        const char* en = std::getenv("PHX_POOL_ONLY_REGTEST_ENABLED");
        p.enabled = (en && std::string(en) == "1");
        p.activation_height = h;
      } catch (...) {}
    }
    // Real pool-only activation also enables B8 pool-allocation enforcement.
    p.require_pool_allocation = p.enabled;
    if (const char* rq = std::getenv("PHX_POOL_ONLY_REQUIRE_ALLOCATION")) {
      if (std::string(rq) == "0" && p.enabled) p.require_pool_allocation = false;
      if (std::string(rq) == "1") p.require_pool_allocation = true;
    }
    // Local/regtest-only verifier pubkeys (hex, comma-separated). Not for mainnet/testnet.
    if (const char* venv = std::getenv("PHX_POOL_ONLY_REGTEST_VERIFIER_PUBKEYS")) {
      std::string vs(venv);
      std::size_t idx = 0;
      std::size_t start = 0;
      while (start <= vs.size() && idx < p.verifier_pubkeys.size()) {
        auto comma = vs.find(',', start);
        std::string item = (comma == std::string::npos) ? vs.substr(start) : vs.substr(start, comma - start);
        // trim spaces
        while (!item.empty() && (item.front()==' '||item.front()=='\n'||item.front()=='\t')) item.erase(item.begin());
        while (!item.empty() && (item.back()==' '||item.back()=='\n'||item.back()=='\t')) item.pop_back();
        if (!item.empty()) {
          auto pk = parse_hex_fixed<32>(item);
          if (pk.ok()) { p.verifier_pubkeys[idx] = pk.value(); p.verifier_pubkey_set[idx] = true; ++idx; }
        }
        if (comma == std::string::npos) break;
        start = comma + 1;
      }
    }
  } else if (network == Network::kTestnet) {
    // DITUNDA (panduan regtest-only): keep disabled until owner approves testnet deploy.
    // Activation_height placeholder must be (testnet_height_at_deploy + 60480) when enabled.
    p.enabled = false;
    p.activation_height = 200000;
    if (const char* env = std::getenv("PHX_POOL_ONLY_TESTNET_ACTIVATION_HEIGHT")) {
      try {
        const auto h = static_cast<std::uint64_t>(std::stoull(std::string(env)));
        const char* en = std::getenv("PHX_POOL_ONLY_TESTNET_ENABLED");
        p.enabled = (en && std::string(en) == "1");
        p.activation_height = h;
      } catch (...) {}
    }
  } else {
    p.enabled = false;
    p.activation_height = 0; // mainnet remains disabled until owner sets activation
  }
  // 4 verifier pubkeys (Ed25519, 3-of-4) provided by owner. Keep disabled until activation.
  if (network == Network::kTestnet || network == Network::kMainnet) {
    const char* hexes[4] = {
      "d9abc07f4010d0ca18c2cd4f3e8138e3e330d47df04db97a3512c07a99389337",
      "fe97101c0f0128e4c9ad47d94c95d047ce008a76570c6db728c30b10332a34f8",
      "16a4cddfc8650cad6da3b4392d4a2f3d13a9741db4a82c4d87cb715e32888ae3",
      "1fcdc95947446182548e258597190d3f7d81223f1fd80d51e5fe4d953288ed4d",
    };
    for (std::size_t i = 0; i < 4; ++i) {
      auto pk = parse_hex_fixed<32>(std::string(hexes[i]));
      if (pk.ok()) { p.verifier_pubkeys[i] = pk.value(); p.verifier_pubkey_set[i] = true; }
    }
  }
  // Regtest fixtures inject deterministic keys via test override/env.
  if (network != Network::kRegtest) p.require_pool_allocation = p.enabled;
  return p;
}

bool pool_only_active(Network network, std::uint64_t height) {
  const auto p = pool_only_params(network);
  return p.enabled && height >= p.activation_height;
}

Result<void> validate_pool_only_params(const PoolOnlyParams& p) {
  if (!p.enabled) return Result<void>{};
  if (p.threshold == 0 || p.verifier_pubkeys.size() == 0) return MakeError(ErrorCode::kConfigError, "pool-only params invalid");
  if (p.threshold <= p.verifier_pubkeys.size() / 2) return MakeError(ErrorCode::kConfigError, "pool-only threshold must be majority (m > n/2)");
  if (p.threshold > p.verifier_pubkeys.size()) return MakeError(ErrorCode::kConfigError, "pool-only threshold exceeds verifier count");
  std::set<std::string> seen;
  std::size_t set_count = 0;
  for (std::size_t i = 0; i < p.verifier_pubkeys.size(); ++i) {
    if (!p.verifier_pubkey_set[i]) continue;
    ++set_count;
    bool all_zero = true;
    for (auto b : p.verifier_pubkeys[i]) if (b != 0) { all_zero = false; break; }
    if (all_zero) return MakeError(ErrorCode::kConfigError, "pool-only verifier pubkey is zero");
    auto hx = to_hex32(p.verifier_pubkeys[i]);
    if (!seen.insert(hx).second) return MakeError(ErrorCode::kConfigError, "duplicate verifier pubkey in chainparams");
  }
  if (set_count != p.verifier_pubkeys.size()) return MakeError(ErrorCode::kConfigError, "pool-only verifier pubkeys must be fully configured when activation enabled");
  return Result<void>{};
}

std::size_t pool_only_payout_verifier_index(std::uint64_t height, std::size_t verifier_count) {
  if (verifier_count == 0) return 0;
  return static_cast<std::size_t>(height % verifier_count);
}

Hash256Bytes merkle_root_noncoinbase(const std::vector<Hash256Bytes>& noncoinbase_txids) {
  if (noncoinbase_txids.empty()) return Hash256Bytes{}; // sentinel zero
  return merkle_root(std::vector<Hash256Bytes>(noncoinbase_txids));
}

std::vector<std::uint8_t> block_attestation_signing_message(const BlockAttestationCommitment& c, std::uint32_t bits) {
  std::vector<std::uint8_t> out;
  append_str(out, "PHXATT1");
  append_str(out, c.network_tag);
  append_str(out, "v1");
  append_str(out, "block_commitment");
  append_u32_le(out, c.height);
  append_bytes(out, c.prev_hash);
  append_bytes(out, c.merkle_noncoinbase_root);
  append_str(out, c.pool_id);
  append_str(out, c.pool_reward_address);
  append_u64_le(out, c.slot_id);
  append_u64_le(out, c.attested_weight);
  append_u64_le(out, c.epoch);
  append_str(out, c.certificate_hash_hex);
  append_str(out, c.evidence_hash_hex);
  append_str(out, c.snapshot_id_hex);
  append_bytes(out, c.worker_contribution_root);
  append_u32_le(out, bits);
  // active_miners intentionally excluded (decision #5, observability only)
  return out;
}

std::string serialize_block_attestation_commitment(const BlockAttestationCommitment& c) {
  std::ostringstream os;
  os << "PHXATT1"
     << "|" << c.network_tag
     << "|" << c.height
     << "|" << to_hex32(c.prev_hash)
     << "|" << to_hex32(c.merkle_noncoinbase_root)
     << "|" << c.pool_id
     << "|" << c.pool_reward_address
     << "|" << c.slot_id
     << "|" << c.attested_weight
     << "|" << c.active_miners
     << "|" << c.epoch
     << "|" << c.certificate_hash_hex
     << "|" << c.evidence_hash_hex
     << "|" << c.snapshot_id_hex
     << "|" << to_hex32(c.worker_contribution_root);
  os << "|" << c.signatures.size();
  for (const auto& s : c.signatures) {
    os << "|" << to_hex32(s.first) << ":" << to_hex64(s.second);
  }
  return os.str();
}

Result<BlockAttestationCommitment> parse_block_attestation_commitment(std::string_view script_sig_text) {
  const std::string s(script_sig_text);
  auto parts = split_pipe(s);
  if (parts.size() < 16) return MakeError(ErrorCode::kInvalidArgument, "bad attestation commitment");
  if (parts[0] != "PHXATT1") return MakeError(ErrorCode::kInvalidArgument, "bad attestation prefix");
  BlockAttestationCommitment c;
  c.network_tag = parts[1];
  try {
    c.height = static_cast<std::uint32_t>(std::stoul(parts[2]));
    c.slot_id = static_cast<std::uint64_t>(std::stoull(parts[7]));
    c.attested_weight = static_cast<std::uint64_t>(std::stoull(parts[8]));
    c.active_miners = static_cast<std::uint64_t>(std::stoull(parts[9]));
    c.epoch = static_cast<std::uint64_t>(std::stoull(parts[10]));
  } catch (...) {
    return MakeError(ErrorCode::kInvalidArgument, "bad attestation numeric field");
  }
  auto prev = parse_hex_fixed<32>(parts[3]); if (!prev.ok()) return prev.error();
  auto mer = parse_hex_fixed<32>(parts[4]); if (!mer.ok()) return mer.error();
  c.prev_hash = prev.value();
  c.merkle_noncoinbase_root = mer.value();
  c.pool_id = parts[5];
  c.pool_reward_address = parts[6];
  c.certificate_hash_hex = parts[11];
  c.evidence_hash_hex = parts[12];
  c.snapshot_id_hex = parts[13];
  auto wcr = parse_hex_fixed<32>(parts[14]); if (!wcr.ok()) return wcr.error();
  c.worker_contribution_root = wcr.value();
  std::size_t sig_count = 0;
  try { sig_count = static_cast<std::size_t>(std::stoull(parts[15])); } catch (...) { return MakeError(ErrorCode::kInvalidArgument, "bad sig count"); }
  if (parts.size() != 16 + sig_count) return MakeError(ErrorCode::kInvalidArgument, "bad attestation signature count");
  for (std::size_t i = 0; i < sig_count; ++i) {
    const auto& item = parts[16 + i];
    auto colon = item.find(':');
    if (colon == std::string::npos) return MakeError(ErrorCode::kInvalidArgument, "bad signature encoding");
    auto pk = parse_hex_fixed<32>(item.substr(0, colon)); if (!pk.ok()) return pk.error();
    auto sig = parse_hex_fixed<64>(item.substr(colon + 1)); if (!sig.ok()) return sig.error();
    c.signatures.push_back({pk.value(), sig.value()});
  }
  return c;
}

Result<void> verify_block_attestation(const BlockAttestationCommitment& c,
                                      const PoolOnlyParams& params,
                                      std::uint32_t bits) {
  if (c.network_tag != pool_only_network_tag(params.network)) {
    return MakeError(ErrorCode::kInvalidArgument, "attestation network tag mismatch");
  }
  if (bits != params.bits) return MakeError(ErrorCode::kInvalidArgument, "invalid block bits");
  std::set<std::string> allowed;
  for (std::size_t i = 0; i < params.verifier_pubkeys.size(); ++i) {
    if (params.verifier_pubkey_set[i]) allowed.insert(to_hex32(params.verifier_pubkeys[i]));
  }
  if (allowed.empty()) return MakeError(ErrorCode::kConfigError, "no verifier pubkeys configured");
  std::set<std::string> seen;
  const auto msg = block_attestation_signing_message(c, bits);
  std::size_t valid = 0;
  for (const auto& s : c.signatures) {
    const auto pkhex = to_hex32(s.first);
    if (!allowed.count(pkhex)) return MakeError(ErrorCode::kInvalidArgument, "attestation signer not in chainparams");
    if (!seen.insert(pkhex).second) continue; // duplicate counted once
    crypto::PublicKey pk; pk.bytes = s.first;
    crypto::Signature sig; sig.bytes = s.second;
    if (!crypto::verify(std::span<const std::uint8_t>(msg.data(), msg.size()), sig, pk)) {
      return MakeError(ErrorCode::kInvalidArgument, "invalid attestation signature");
    }
    ++valid;
  }
  if (valid < params.threshold) return MakeError(ErrorCode::kInvalidArgument, "attestation quorum not met");
  return Result<void>{};
}

Result<void> verify_block_attestation_committee(const BlockAttestationCommitment& c,
                                                const PoolRegistryState& registry,
                                                std::uint32_t bits,
                                                const std::string& rewarded_pool_id_hex) {
  auto committee = select_verifier_committee(registry, c.height, 0);
  if (!committee.ok) return MakeError(ErrorCode::kInvalidArgument, "no active verifier committee");
  std::set<std::string> allowed;
  auto add_id = [&](const std::string& id){ if (id.size() == 64) allowed.insert(id); };
  for (const auto& id : committee.seat_pool_ids) add_id(id);
  for (const auto& id : committee.backup_pool_ids) add_id(id);
  if (allowed.empty()) return MakeError(ErrorCode::kInvalidArgument, "committee has no signer ids");
  std::set<std::string> seen;
  const auto msg = block_attestation_signing_message(c, bits);
  std::size_t valid = 0;
  bool rewarded_signed = rewarded_pool_id_hex.empty();
  for (const auto& s : c.signatures) {
    const auto pkhex = to_hex32(s.first);
    if (!allowed.count(pkhex)) return MakeError(ErrorCode::kInvalidArgument, "attestation signer not in committee");
    if (!seen.insert(pkhex).second) continue;
    crypto::PublicKey pk; pk.bytes = s.first;
    crypto::Signature sig; sig.bytes = s.second;
    if (!crypto::verify(std::span<const std::uint8_t>(msg.data(), msg.size()), sig, pk)) {
      return MakeError(ErrorCode::kInvalidArgument, "invalid attestation signature");
    }
    ++valid;
    if (!rewarded_pool_id_hex.empty() && pkhex == rewarded_pool_id_hex) rewarded_signed = true;
  }
  if (valid < committee.quorum) return MakeError(ErrorCode::kInvalidArgument, "attestation quorum not met");
  if (!rewarded_signed) return MakeError(ErrorCode::kInvalidArgument, "rewarded verifier must sign attestation");
  return Result<void>{};
}

std::optional<std::uint64_t> attested_weight_from_coinbase_script(std::string_view script_sig_text) {
  auto parsed = parse_block_attestation_commitment(script_sig_text);
  if (!parsed.ok()) return std::nullopt;
  return parsed.value().attested_weight;
}

std::vector<std::array<std::uint8_t,32>> regtest_test_verifier_seeds() {
  std::vector<std::array<std::uint8_t,32>> out;
  for (std::uint8_t i = 1; i <= 4; ++i) {
    std::array<std::uint8_t, 32> s{};
    for (size_t k = 0; k < s.size(); ++k) s[k] = static_cast<std::uint8_t>(i + k);
    out.push_back(s);
  }
  return out;
}

std::string deterministic_verifier_payout_address(const PoolOnlyParams& params, std::uint64_t height, std::string_view hrp) {
  if (params.verifier_pubkeys.empty()) return {};
  const auto idx = pool_only_payout_verifier_index(height, params.verifier_pubkeys.size());
  if (idx >= params.verifier_pubkeys.size() || !params.verifier_pubkey_set[idx]) return {};
  const auto& pk = params.verifier_pubkeys[idx];
  auto enc = encode_phantomx_address(std::string(hrp), 0, std::span<const std::uint8_t>(pk.data(), pk.size()));
  if (!enc.ok()) return {};
  return enc.value();
}

static std::vector<std::size_t> deterministic_permutation(std::size_t n, std::uint64_t cycle) {
  std::vector<std::size_t> idx(n);
  for (std::size_t i = 0; i < n; ++i) idx[i] = i;
  if (n <= 1) return idx;
  // seed = sha256("PHX_VERIFIER_TURN_V1" || cycle_le64)
  std::vector<std::uint8_t> pre;
  const std::string tag = "PHX_VERIFIER_TURN_V1";
  pre.insert(pre.end(), tag.begin(), tag.end());
  for (int i = 0; i < 8; ++i) pre.push_back(static_cast<std::uint8_t>((cycle >> (8*i)) & 0xff));
  auto seed = sha256(std::span<const std::uint8_t>(pre.data(), pre.size()));
  // Fisher-Yates with deterministic byte stream (rehash when exhausted)
  std::vector<std::uint8_t> stream(seed.begin(), seed.end());
  std::size_t stream_pos = 0;
  auto next_u64 = [&]() -> std::uint64_t {
    if (stream_pos + 8 > stream.size()) {
      auto next = sha256(std::span<const std::uint8_t>(stream.data(), stream.size()));
      stream.assign(next.begin(), next.end());
      stream_pos = 0;
    }
    std::uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= (static_cast<std::uint64_t>(stream[stream_pos + i]) << (8*i));
    stream_pos += 8;
    return v;
  };
  for (std::size_t i = n - 1; i > 0; --i) {
    const std::size_t j = static_cast<std::size_t>(next_u64() % (i + 1));
    std::swap(idx[i], idx[j]);
  }
  return idx;
}

VerifierTurnSelection select_verifier_turn(const PoolRegistryState& st, std::uint64_t height) {
  VerifierTurnSelection out;
  std::vector<const PoolRegistryEntry*> active;
  for (const auto& e : st.pools) {
    if (e.role == "verifier" && e.status == "active") active.push_back(&e);
  }
  std::sort(active.begin(), active.end(), [](const auto* a, const auto* b){ return a->pool_id < b->pool_id; });
  if (active.empty()) { out.reason = "no_active_verifiers"; return out; }
  const std::size_t n = active.size();
  out.active_count = n;
  out.cycle = static_cast<std::uint64_t>(height / n);
  out.position = static_cast<std::size_t>(height % n);
  const auto perm = deterministic_permutation(n, out.cycle);
  out.index = perm[out.position];
  const auto* picked = active[out.index];
  out.ok = true;
  out.pool_id = picked->pool_id;
  out.reward_address = picked->reward_address;
  out.owner_pubkey_hash_hex = picked->owner_pubkey_hash_hex;
  return out;
}

std::string deterministic_verifier_turn_reward_address(const PoolRegistryState& st, std::uint64_t height) {
  const auto sel = select_verifier_turn(st, height);
  if (!sel.ok) return {};
  return sel.reward_address;
}

VerifierCommitteeSelection select_verifier_committee(const PoolRegistryState& st, std::uint64_t height, std::uint64_t view) {
  VerifierCommitteeSelection out;
  out.height = height;
  out.view = view;
  std::vector<const PoolRegistryEntry*> active;
  for (const auto& e : st.pools) {
    if (e.role == "verifier" && e.status == "active") active.push_back(&e);
  }
  std::sort(active.begin(), active.end(), [](const auto* a, const auto* b){ return a->pool_id < b->pool_id; });
  if (active.empty()) { out.reason = "no_active_verifiers"; return out; }
  const std::size_t n = active.size();
  out.active_count = n;
  const std::size_t committee_size = std::min<std::size_t>(kVerifierCommitteeSize, n);
  out.quorum = (n >= kVerifierCommitteeSize) ? kVerifierCommitteeQuorum
              : (committee_size > 2 ? ((committee_size * 2) / 3 + 1) : committee_size);
  const std::size_t blocks_per_cycle = (n + committee_size - 1) / committee_size; // ceil(n/committee_size)
  out.cycle = static_cast<std::uint64_t>(height / static_cast<std::uint64_t>(blocks_per_cycle));
  const std::size_t slot_in_cycle = static_cast<std::size_t>(height % static_cast<std::uint64_t>(blocks_per_cycle));
  auto perm = deterministic_permutation(n, out.cycle);
  const std::size_t start = slot_in_cycle * committee_size;
  std::vector<std::size_t> primary;
  for (std::size_t i = 0; i < committee_size && (start + i) < n; ++i) primary.push_back(perm[start + i]);
  // last slot may be shorter when n is not divisible; no repetition.
  std::vector<bool> used(n, false);
  for (auto idx : primary) if (idx < n) used[idx] = true;
  // view change rotates primary seat order (leader moves by view)
  if (!primary.empty() && view > 0) {
    const std::size_t rot = static_cast<std::size_t>(view % primary.size());
    std::rotate(primary.begin(), primary.begin() + rot, primary.end());
  }
  for (auto idx : primary) {
    out.seat_pool_ids.push_back(active[idx]->pool_id);
    out.seat_reward_addresses.push_back(active[idx]->reward_address);
  }
  for (std::size_t i = 0; i < n; ++i) {
    const auto idx = perm[i];
    if (idx < n && !used[idx]) {
      out.backup_pool_ids.push_back(active[idx]->pool_id);
      out.backup_reward_addresses.push_back(active[idx]->reward_address);
    }
  }
  if (!out.seat_pool_ids.empty()) {
    out.leader_pool_id = out.seat_pool_ids.front();
    out.leader_reward_address = out.seat_reward_addresses.front();
  }
  out.ok = !out.seat_pool_ids.empty();
  if (!out.ok) out.reason = "empty_committee";
  return out;
}

VerifierPayoutTarget resolve_verifier_payout_target(const PoolRegistryState& st, const PoolOnlyParams& params, std::uint64_t height, std::uint64_t bootstrap_end_height, std::string_view hrp) {
  VerifierPayoutTarget out;
  // Before bootstrap_end keep bootstrap/static rule.
  if (height < bootstrap_end_height) {
    out.address = deterministic_verifier_payout_address(params, height, hrp);
    // keep legacy behavior: caller enforces error when address is empty
    return out;
  }
  // At/after bootstrap_end: committee leader (view 0) -> bootstrap seat -> incentive pool.
  const auto committee = select_verifier_committee(st, height, 0);
  if (committee.ok && !committee.leader_reward_address.empty()) {
    out.address = committee.leader_reward_address;
    return out;
  }
  out.address = deterministic_verifier_payout_address(params, height, hrp);
  if (out.address.empty()) out.to_incentive_pool = true;
  return out;
}

std::string pool_registry_to_json(const PoolRegistryState& st) {
  json_t* root = json_object();
  json_t* arr = json_array();
  for (const auto& p : st.pools) {
    json_t* o = json_object();
    json_object_set_new(o, "pool_id", json_string(p.pool_id.c_str()));
    json_object_set_new(o, "reward_address", json_string(p.reward_address.c_str()));
    json_object_set_new(o, "endpoint", json_string(p.endpoint.c_str()));
    json_object_set_new(o, "name", json_string(p.name.c_str()));
    json_object_set_new(o, "bond_atoms", json_integer(static_cast<json_int_t>(p.bond_atoms)));
    json_object_set_new(o, "status", json_string(p.status.c_str()));
    json_object_set_new(o, "registered_height", json_integer(static_cast<json_int_t>(p.registered_height)));
    json_object_set_new(o, "updated_height", json_integer(static_cast<json_int_t>(p.updated_height)));
    json_object_set_new(o, "exit_height", json_integer(static_cast<json_int_t>(p.exit_height)));
    json_object_set_new(o, "bond_paid_height", json_integer(static_cast<json_int_t>(p.bond_paid_height)));
    json_object_set_new(o, "owner_pubkey_hash_hex", json_string(p.owner_pubkey_hash_hex.c_str()));
    json_object_set_new(o, "bond_txid_hex", json_string(p.bond_txid_hex.c_str()));
    json_object_set_new(o, "bond_vout", json_integer(static_cast<json_int_t>(p.bond_vout)));
    json_object_set_new(o, "role", json_string(p.role.c_str()));
    json_array_append_new(arr, o);
  }
  json_object_set_new(root, "pools", arr);
  char* dumped = json_dumps(root, JSON_COMPACT | JSON_SORT_KEYS);
  std::string out = dumped ? dumped : "{\"pools\":[]}";
  if (dumped) free(dumped);
  json_decref(root);
  return out;
}

Result<PoolRegistryState> pool_registry_from_json(std::string_view json_text) {
  json_error_t err{};
  json_t* root = json_loadb(json_text.data(), json_text.size(), 0, &err);
  if (!root) return MakeError(ErrorCode::kInvalidArgument, "pool registry json parse error");
  PoolRegistryState st;
  json_t* arr = json_object_get(root, "pools");
  if (json_is_array(arr)) {
    size_t i=0; json_t* v=nullptr;
    json_array_foreach(arr, i, v) {
      if (!json_is_object(v)) continue;
      PoolRegistryEntry e;
      auto gs=[&](const char* k){ json_t* x=json_object_get(v,k); return json_is_string(x)?std::string(json_string_value(x)):std::string(); };
      auto gi=[&](const char* k){ json_t* x=json_object_get(v,k); return json_is_integer(x)?static_cast<std::uint64_t>(json_integer_value(x)):0ull; };
      e.pool_id = gs("pool_id"); e.reward_address = gs("reward_address"); e.endpoint = gs("endpoint"); e.name = gs("name");
      e.bond_atoms = gi("bond_atoms"); e.status = gs("status"); e.registered_height = gi("registered_height");
      e.updated_height = gi("updated_height"); e.exit_height = gi("exit_height"); e.bond_paid_height = gi("bond_paid_height");
      e.owner_pubkey_hash_hex = gs("owner_pubkey_hash_hex"); e.bond_txid_hex = gs("bond_txid_hex"); e.bond_vout = static_cast<std::uint32_t>(gi("bond_vout"));
      e.role = gs("role"); if (e.role.empty()) e.role = "pool";
      if (!e.pool_id.empty()) st.pools.push_back(std::move(e));
    }
  }
  json_decref(root);
  return st;
}

std::optional<PoolRegistryEntry> pool_registry_find(const PoolRegistryState& st, const std::string& pool_id) {
  for (const auto& p : st.pools) if (p.pool_id == pool_id) return p;
  return std::nullopt;
}

std::uint64_t pool_required_bond_atoms(std::uint64_t height, std::uint64_t bootstrap_end_height, std::uint64_t pool_bond_atoms) {
  if (height < bootstrap_end_height) return 0;
  return pool_bond_atoms;
}

bool pool_is_bond_eligible(const PoolRegistryEntry& e, std::uint64_t height, std::uint64_t bootstrap_end_height, std::uint64_t pool_bond_atoms, std::uint64_t grace_blocks) {
  if (e.status != "active") return false;
  const auto required = pool_required_bond_atoms(height, bootstrap_end_height, pool_bond_atoms);
  if (required == 0) return true;
  if (e.bond_atoms >= required) return true;
  // grace for pools registered before/around activation without bond
  if (e.registered_height < bootstrap_end_height && height <= bootstrap_end_height + grace_blocks) return true;
  return false;
}

std::string encode_pool_tx_payload(const PoolTxPayload& p) {
  std::ostringstream os;
  os << "PHXPOOL1|" << p.op << "|" << p.pool_id << "|" << p.reward_address << "|" << p.endpoint << "|" << p.name << "|" << p.bond_atoms << "|" << p.nonce << "|" << p.role << "|" << p.owner_pubkey_hash_hex;
  return os.str();
}

Result<PoolTxPayload> decode_pool_tx_payload(std::string_view s) {
  auto parts = split_pipe(std::string(s));
  if (parts.size() < 8 || parts[0] != "PHXPOOL1") return MakeError(ErrorCode::kInvalidArgument, "bad pool tx payload");
  PoolTxPayload p;
  p.op = parts[1]; p.pool_id = parts[2]; p.reward_address = parts[3]; p.endpoint = parts[4]; p.name = parts[5];
  try { p.bond_atoms = std::stoull(parts[6]); p.nonce = std::stoull(parts[7]); } catch (...) { return MakeError(ErrorCode::kInvalidArgument, "bad pool tx payload numeric"); }
  if (parts.size() >= 9 && !parts[8].empty()) p.role = parts[8];
  if (parts.size() >= 10) p.owner_pubkey_hash_hex = parts[9];
  return p;
}

bool apply_pool_tx_payload(PoolRegistryState& st, const PoolTxPayload& p, std::uint64_t height, std::uint64_t bootstrap_end_height, std::uint64_t pool_bond_atoms, std::uint64_t /*grace_blocks*/, std::string* err) {
  auto seterr=[&](const char* m){ if(err) *err=m; return false; };
  if (p.pool_id.empty()) return seterr("pool_id required");
  const std::string role = (p.role == "verifier") ? "verifier" : "pool";
  if (p.op == "register") {
    if (p.reward_address.empty()) return seterr("reward_address required");
    auto existing = pool_registry_find(st, p.pool_id);
    if (existing.has_value()) {
      if (existing->status == "blacklisted") return seterr("entity blacklisted");
      // v7.4: allow verifier re-register only when inactive (bond moved) and not blacklisted
      if (!(role == "verifier" && existing->status == "inactive")) {
        return seterr("entity already registered");
      }
      // re-register inactive verifier: replace entry
      if (height < bootstrap_end_height) return seterr("verifier registration not open before bootstrap end");
      const std::uint64_t required_verifier = (bootstrap_end_height <= 1000) ? 100000000ull : 1250000000000ull; // regtest 1 PHX, mainnet/testnet 12,500 PHX
      if (p.bond_atoms != required_verifier) return seterr("verifier bond amount invalid for network");
      for (auto& ent : st.pools) {
        if (ent.pool_id == p.pool_id && ent.role == role) {
          ent.reward_address = p.reward_address; ent.endpoint=p.endpoint; ent.name=p.name; ent.bond_atoms=p.bond_atoms;
          ent.status="active"; ent.updated_height=height; ent.exit_height=0; ent.bond_paid_height=height; ent.owner_pubkey_hash_hex=p.owner_pubkey_hash_hex;
          return true;
        }
      }
      return seterr("entity not found for re-register");
    }
    if (role == "verifier") {
      if (height < bootstrap_end_height) return seterr("verifier registration not open before bootstrap end");
      const std::uint64_t required_verifier = (bootstrap_end_height <= 1000) ? 100000000ull : 1250000000000ull; // regtest 1 PHX, mainnet/testnet 12,500 PHX
      if (p.bond_atoms != required_verifier) return seterr("verifier bond amount invalid for network");
    } else {
      const std::uint64_t required_pool = (height >= bootstrap_end_height) ? pool_bond_atoms : 0ull;
      if (required_pool == 0) {
        // bootstrap: bond 0 allowed
      } else {
        // allow registration with 0 but ineligible until topup; if bond provided must be exact required
        if (p.bond_atoms != 0 && p.bond_atoms != required_pool) return seterr("pool bond must be 0 or exact required amount");
      }
    }
    PoolRegistryEntry e; e.pool_id=p.pool_id; e.reward_address=p.reward_address; e.endpoint=p.endpoint; e.name=p.name; e.bond_atoms=p.bond_atoms; e.status="active"; e.registered_height=height; e.updated_height=height; e.bond_paid_height = p.bond_atoms>0?height:0; e.role=role; e.owner_pubkey_hash_hex=p.owner_pubkey_hash_hex;
    st.pools.push_back(std::move(e));
    return true;
  }
  auto it = std::find_if(st.pools.begin(), st.pools.end(), [&](const PoolRegistryEntry& e){ return e.pool_id == p.pool_id && e.role == role; });
  if (it == st.pools.end()) return seterr("entity not found");
  if (p.op == "update") {
    if (it->status != "active") return seterr("pool not active");
    if (!p.reward_address.empty()) it->reward_address = p.reward_address;
    if (!p.endpoint.empty()) it->endpoint = p.endpoint;
    if (!p.name.empty()) it->name = p.name;
    it->updated_height = height; return true;
  }
  if (p.op == "topup") {
    if (it->status != "active") return seterr("pool not active");
    if (p.bond_atoms == 0) return seterr("bond_atoms required");
    it->bond_atoms += p.bond_atoms; it->bond_paid_height = height; it->updated_height = height; return true;
  }
  if (p.op == "exit") {
    if (it->status != "active") return seterr("pool not active");
    it->status = "exited"; it->exit_height = height; it->updated_height = height; return true;
  }
  if (p.op == "slash") {
    if (it->status == "slashed" || it->status == "blacklisted") return seterr("entity already slashed/blacklisted");
    // v7.4: if verifier bond was already moved (inactive), permanent blacklist
    if (it->role == "verifier" && it->status == "inactive") {
      it->status = "blacklisted"; it->exit_height = height; it->updated_height = height; it->bond_atoms = 0; return true;
    }
    it->status = "slashed"; it->exit_height = height; it->updated_height = height; it->bond_atoms = 0; return true;
  }
  return seterr("unknown pool op");
}


std::string encode_slash_evidence(const SlashEvidence& e) {
  std::ostringstream os;
  os << "PHXSLASH1|" << e.role << "|" << e.entity_id_hex << "|" << e.height << "|" << e.reporter_address
     << "|" << to_hex(std::span<const std::uint8_t>(e.msg_a.data(), e.msg_a.size()))
     << "|" << to_hex(std::span<const std::uint8_t>(e.sig_a.data(), e.sig_a.size()))
     << "|" << to_hex(std::span<const std::uint8_t>(e.msg_b.data(), e.msg_b.size()))
     << "|" << to_hex(std::span<const std::uint8_t>(e.sig_b.data(), e.sig_b.size()));
  return os.str();
}

Result<SlashEvidence> decode_slash_evidence(std::string_view s) {
  auto parts = split_pipe(std::string(s));
  if (parts.size() < 9 || parts[0] != "PHXSLASH1") return MakeError(ErrorCode::kInvalidArgument, "bad slash evidence");
  SlashEvidence e;
  e.role = parts[1]; e.entity_id_hex = parts[2];
  try { e.height = static_cast<std::uint32_t>(std::stoul(parts[3])); } catch (...) { return MakeError(ErrorCode::kInvalidArgument, "bad slash height"); }
  e.reporter_address = parts[4];
  std::vector<std::uint8_t> ma, mb;
  if (!from_hex(parts[5], ma) || !from_hex(parts[7], mb)) return MakeError(ErrorCode::kInvalidArgument, "bad slash msg hex");
  e.msg_a = std::move(ma); e.msg_b = std::move(mb);
  auto sa = parse_hex_fixed<64>(parts[6]); if (!sa.ok()) return sa.error();
  auto sb = parse_hex_fixed<64>(parts[8]); if (!sb.ok()) return sb.error();
  e.sig_a = sa.value(); e.sig_b = sb.value();
  return e;
}

bool verify_double_sign_evidence(const SlashEvidence& e, std::string* err) {
  auto seterr=[&](const char* m){ if(err) *err=m; return false; };
  if (e.entity_id_hex.size() != 64) return seterr("bad entity id");
  std::vector<std::uint8_t> pkb;
  if (!from_hex(e.entity_id_hex, pkb) || pkb.size()!=32) return seterr("bad entity pubkey");
  std::array<std::uint8_t,32> pk{}; std::copy(pkb.begin(), pkb.end(), pk.begin());
  if (e.msg_a.empty() || e.msg_b.empty()) return seterr("empty msg");
  if (e.msg_a == e.msg_b) return seterr("messages not different");
  // Minimal check: signatures verify over different messages under same key.
  // TODO: also enforce both signing messages decode to same height/network and different block binding.
  phantomx::crypto::PublicKey pub; pub.bytes = pk;
  phantomx::crypto::Signature sa; sa.bytes = e.sig_a;
  phantomx::crypto::Signature sb; sb.bytes = e.sig_b;
  if (!phantomx::crypto::verify(std::span<const std::uint8_t>(e.msg_a.data(), e.msg_a.size()), sa, pub)) return seterr("sig_a invalid");
  if (!phantomx::crypto::verify(std::span<const std::uint8_t>(e.msg_b.data(), e.msg_b.size()), sb, pub)) return seterr("sig_b invalid");
  // height binding check: caller/consensus should also verify both msgs correspond to same height.
  return true;
}

std::uint64_t incentive_pool_release(std::uint64_t balance_atoms, std::uint64_t rate_ppm) {
  // floor(balance * rate_ppm / 1_000_000), integer, remainder stays in pool.
  return (balance_atoms / 1000000ull) * rate_ppm + ((balance_atoms % 1000000ull) * rate_ppm) / 1000000ull;
}

}  // namespace phantomx::consensus
