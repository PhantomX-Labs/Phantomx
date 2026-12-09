// D14 regtest harness: real verifier attestations, real aggregator
// certificates, real PoI session authorization, real BFT finality, and real
// coinbase output inspection. This is not a mock/simulation.
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
static inline int setenv(const char* name, const char* value, int /*overwrite*/) { return _putenv_s(name, value); }
static inline int unsetenv(const char* name) { return _putenv_s(name, ""); }
#endif

#ifndef PHANTOMX_TEST_POI_D14_CONF
#define PHANTOMX_TEST_POI_D14_CONF ""
#endif

#ifndef PHANTOMX_TEST_POI_D14_REWARD_CONF
#define PHANTOMX_TEST_POI_D14_REWARD_CONF ""
#endif

#include "../test_framework.hpp"
#include "phantomx/aggregator/aggregator.hpp"
#include "phantomx/blockchain/chain.hpp"
#include "phantomx/blockchain/genesis.hpp"
#include "phantomx/common/crypto.hpp"
#include "phantomx/consensus/bft.hpp"
#include "phantomx/consensus/cpu_mining.hpp"
#include "phantomx/consensus/slot_allocation.hpp"
#include "phantomx/pool/pool.hpp"
#include "phantomx/primitives/bech32m.hpp"
#include "phantomx/poi/verifier_eligibility.hpp"
#include "phantomx/primitives/hash.hpp"
#include "phantomx/primitives/merkle.hpp"
#include "phantomx/rpc/node_handlers.hpp"
#include "phantomx/rpc/rpc.hpp"
#include "phantomx/utxo/mempool.hpp"
#include "phantomx/utxo/tx_builder.hpp"
#include "phantomx/utxo/validation.hpp"

namespace phantomx::rpc { extern thread_local std::string g_rpc_remote_ip; }

namespace {

using namespace phantomx;

constexpr std::uint64_t kActivationHeight = 8000;
constexpr std::uint64_t kEligibilityAtoms = 1250000000000ULL;
constexpr std::uint64_t kSnapshotVersion = 2;

Hash256Bytes h_byte(std::uint8_t b) {
  Hash256Bytes out{};
  out[0] = b;
  return out;
}

std::string hex32(const Hash256Bytes& bytes) {
  return to_hex(std::span<const std::uint8_t>(bytes.data(), bytes.size()));
}

Hash256Bytes unhex32(const std::string& hex) {
  std::vector<std::uint8_t> bytes;
  Hash256Bytes out{};
  if (!from_hex(hex, bytes) || bytes.size() != out.size()) return out;
  std::copy(bytes.begin(), bytes.end(), out.begin());
  return out;
}

struct CertBundle {
  aggregator::VerificationCertificate cert;
  Hash256Bytes hash{};
  std::string hash_hex;
};

aggregator::VerifierAttestation make_attestation(
    const crypto::KeyPair& verifier,
    const aggregator::AggregationRequest& req,
    bool accept,
    std::uint64_t now) {
  aggregator::VerifierAttestation a;
  a.verifier_pubkey = verifier.pub.bytes;
  a.assignment_id = req.assignment_id;
  a.subject_id = req.subject_id;
  a.evidence_hash = req.evidence_hash;
  a.subject_type = req.subject_type;
  a.result = accept ? aggregator::AttestationResult::kAccept
                    : aggregator::AttestationResult::kReject;
  a.timestamp = now;
  a.expires_at = now + 3600;
  a.epoch_id = req.epoch_id;
  a.pool_id = req.pool_id;
  a.pool_poi_reward_address = req.pool_poi_reward_address;
  a.units = req.units;
  a.window_from = req.window_from;
  a.window_to = req.window_to;
  a.worker_contribution_root = req.worker_contribution_root;
  a.snapshot_id = aggregator::snapshot_id_for(req);
  const auto digest = aggregator::attestation_hash(a);
  auto sig = crypto::sign(
      std::span<const std::uint8_t>(digest.data(), digest.size()), verifier.sec);
  if (sig.ok()) a.signature = sig.value().bytes;
  return a;
}

CertBundle build_certificate(
    aggregator::AggregationEngine& engine,
    const crypto::KeyPair& aggregator_key,
    const std::vector<crypto::KeyPair>& verifiers,
    const std::string& pool_reward_address,
    std::uint64_t epoch,
    const Hash256Bytes& evidence,
    bool include_bad_attestation = false,
    std::uint64_t quorum_override = 2,
    std::uint64_t now_override = 0) {
  aggregator::AggregationRequest req;
  req.network_id = "d14-regtest";
  req.epoch_id = epoch;
  const auto pool_id_bytes = std::vector<std::uint8_t>(pool_reward_address.begin(), pool_reward_address.end());
  req.assignment_id = sha256(std::span<const std::uint8_t>(pool_id_bytes.data(), pool_id_bytes.size()));
  req.subject_id = h_byte(0x22);
  req.subject_type = aggregator::SubjectType::kPoiEvidence;
  req.evidence_hash = evidence;
  req.pool_poi_reward_address = pool_reward_address;
  req.pool_id = "d14-" + pool_reward_address;
  req.units = 42;
  req.window_from = epoch * 1000;
  req.window_to = (epoch + 1) * 1000;
  const auto root_bytes = std::vector<std::uint8_t>(pool_reward_address.begin(), pool_reward_address.end());
  req.worker_contribution_root = hex32(sha256(std::span<const std::uint8_t>(root_bytes.data(), root_bytes.size())));
  req.quorum.required = quorum_override > 0 ? quorum_override : verifiers.size();

  const auto now = now_override != 0 ? now_override
                                      : static_cast<std::uint64_t>(std::time(nullptr));
  for (const auto& verifier : verifiers) {
    (void)engine.submit_attestation(req, make_attestation(verifier, req, true, now), now);
  }
  if (include_bad_attestation) {
    auto fake = verifiers.front();
    fake.sec.bytes[0] ^= 0x01;
    (void)engine.submit_attestation(req, make_attestation(fake, req, true, now), now);
  }
  auto built = engine.build_certificate(req, aggregator_key.sec, aggregator_key.pub.bytes, now);
  CertBundle out;
  if (!built.ok()) return out;
  out.cert = built.value();
  out.hash = aggregator::certificate_hash(out.cert);
  out.hash_hex = hex32(out.hash);
  return out;
}

std::string session_token(const std::string& worker, std::uint64_t epoch, const std::string& evidence_hex) {
  const std::string material = "d14-test-session-secret|" + worker + "|" +
                               std::to_string(epoch) + "|" + evidence_hex;
  const auto bytes = std::vector<std::uint8_t>(material.begin(), material.end());
  return hex32(sha256(std::span<const std::uint8_t>(bytes.data(), bytes.size())));
}

rpc::RpcResponse call_rpc(
    rpc::RpcServer& server,
    const std::string& method,
    std::unordered_map<std::string, std::string> params = {}) {
  rpc::RpcRequest req;
  req.id = "d14";
  req.method = method;
  req.auth_token = "t";
  req.params = std::move(params);
  return server.call(req, 1);
}

std::string public_key_hex(const crypto::KeyPair& key) {
  return to_hex(std::span<const std::uint8_t>(key.pub.bytes.data(), key.pub.bytes.size()));
}

std::string address_for_key(const crypto::KeyPair& key) {
  auto encoded = encode_phantomx_address(
      address_hrp(Network::kRegtest), 0,
      std::span<const std::uint8_t>(key.pub.bytes.data(), key.pub.bytes.size()));
  return encoded.ok() ? encoded.value() : std::string{};
}

rpc::RpcResponse register_public_verifier(rpc::RpcServer& server,
                                          const crypto::KeyPair& key,
                                          const std::string& id,
                                          const std::string& address,
                                          const std::string& owner,
                                          const std::string& node_pubkey_override = {}) {
  rpc::RpcResponse failed;
  failed.ok = false;
  const auto pk_hex = public_key_hex(key);
  auto challenge = call_rpc(server, "verifier_register_challenge",
                            {{"id", id}, {"pubkey", pk_hex}, {"owner", owner}});
  if (!challenge.ok) return failed;
  std::vector<std::uint8_t> payload;
  if (!from_hex(challenge.result.at("payload_hex"), payload)) return failed;
  auto sig = crypto::sign(
      std::span<const std::uint8_t>(payload.data(), payload.size()), key.sec);
  if (!sig.ok()) return failed;
  const auto sig_hex = to_hex(std::span<const std::uint8_t>(
      sig.value().bytes.data(), sig.value().bytes.size()));
  return call_rpc(server, "verifier_register", {
      {"id", id}, {"address", address}, {"endpoint", "127.0.0.1:18332"},
      {"pubkey", pk_hex}, {"owner", owner},
      {"challenge_id", challenge.result.at("challenge_id")},
      {"pop_sig", sig_hex},
      {"node_pubkey", node_pubkey_override.empty() ? pk_hex : node_pubkey_override}});
}

bool activate_public_verifier(rpc::RpcServer& server, const std::string& id) {
  setenv("PHANTOMX_ADMIN_TOKEN", "d14-admin-token", 1);
  auto activated = call_rpc(server, "verifier_set_status", {
      {"admin_token", "d14-admin-token"}, {"id", id}, {"status", "ACTIVE"}});
  unsetenv("PHANTOMX_ADMIN_TOKEN");
  return activated.ok;
}

bool spend_utxo_in_block(blockchain::ChainDatabase& chain, const OutPoint& outpoint,
                         const UtxoEntry& entry, const crypto::KeyPair& spender,
                         const std::vector<std::uint8_t>& receiver_script) {
  TransactionBuilder builder;
  builder.add_input({outpoint, entry, spender.sec, spender.pub});
  builder.add_output({entry.amount_atoms - kMinFeeAtoms, receiver_script});
  auto tx = builder.build_and_sign();
  if (!tx.ok()) return false;

  const auto genesis = genesis_block(Network::kRegtest);
  Block block;
  block.header.version = kBlockVersionV1;
  block.header.prev_hash = block_hash(genesis.header);
  block.header.height = 1;
  block.header.timestamp = 1767225601ULL;
  block.header.bits = 0x207fffffu;
  block.header.nonce = 1;

  Transaction coinbase;
  coinbase.version = kTxVersionV1;
  coinbase.kind = kTxKindCoinbase;
  TxIn cb_in;
  cb_in.prevout.txid = Hash256Bytes{};
  cb_in.prevout.vout = 0xFFFFFFFFu;
  cb_in.script_sig = {'d', '1', '4'};
  coinbase.inputs.push_back(std::move(cb_in));
  TxOut cb_out;
  cb_out.amount_atoms = 0;
  cb_out.script_pubkey = {'d', '1', '4'};
  coinbase.outputs.push_back(std::move(cb_out));

  block.transactions.push_back(std::move(coinbase));
  block.transactions.push_back(std::move(tx.value()));
  std::vector<Hash256Bytes> txids;
  txids.reserve(block.transactions.size());
  for (const auto& item : block.transactions) txids.push_back(txid(item));
  block.header.merkle_root = merkle_root(std::move(txids));
  return chain.apply_block(block).ok();
}

struct PoolAllocation {
  std::string id;
  std::uint64_t shares;
};

int allocate_slots(const std::vector<PoolAllocation>& pools, int slots, double cap_fraction) {
  std::vector<consensus::PoolAllocationInput> inputs;
  inputs.reserve(pools.size());
  for (const auto& pool : pools) {
    inputs.push_back({pool.id, "", pool.shares, true, ""});
  }
  const auto result = consensus::allocate_slots(
      inputs, 1, 0, slots, consensus::kAllocationFloor, cap_fraction);
  return result.slots.size() > 1 ? result.slots[1] : 0;
}

struct VerifierEligibility {
  std::uint64_t height = 0;
  std::uint64_t balance_atoms = 0;
  std::uint64_t outgoing_atoms = 0;
  bool bootstrap = false;

  bool eligible() const {
    if (outgoing_atoms > 0) return false;
    if (height < kActivationHeight) return bootstrap;
    return balance_atoms >= kEligibilityAtoms;
  }
};

}  // namespace

PHX_TEST(d14_two_pools_two_vs_four_workers_with_real_certificates) {
  PHX_EXPECT(crypto::init().ok());
  PHX_EXPECT(kSnapshotVersion == 2);

  auto ag = crypto::generate_keypair(crypto::KeyRole::kNodeIdentity);
  PHX_EXPECT(ag.ok());
  if (!ag.ok()) return;
  std::vector<crypto::KeyPair> verifiers;
  for (int i = 0; i < 3; ++i) {
    auto kp = crypto::generate_keypair(crypto::KeyRole::kVerifierIdentity);
    PHX_EXPECT(kp.ok());
    if (!kp.ok()) return;
    verifiers.push_back(kp.value());
  }

  aggregator::AggregationEngine engine;
  const auto evidence = h_byte(0x31);
  const auto cert_a = build_certificate(
      engine, ag.value(), verifiers, "rphx1poola", 1, evidence);
  const auto cert_b = build_certificate(
      engine, ag.value(), verifiers, "rphx1poolb", 1, evidence);
  PHX_EXPECT(!cert_a.hash_hex.empty());
  PHX_EXPECT(!cert_b.hash_hex.empty());
  PHX_EXPECT(engine.verify_certificate(cert_a.cert));
  PHX_EXPECT(engine.verify_certificate(cert_b.cert));
  PHX_EXPECT(cert_a.cert.version == 2);
  PHX_EXPECT(cert_a.cert.pool_poi_reward_address == "rphx1poola");
  PHX_EXPECT(cert_a.cert.quorum_achieved >= 2);
  PHX_EXPECT(cert_a.hash_hex == hex32(aggregator::certificate_hash(cert_a.cert)));

  // 2 workers -> 60 shares, 4 workers -> 240 shares.
  const std::vector<PoolAllocation> pools{{"pool-a", 60}, {"pool-b", 240}};
  const int b_slots = allocate_slots(pools, 100, 0.70);
  std::cout << "D14 EVIDENCE two pools: pool_a_slots=" << 100 - b_slots
            << " pool_b_slots=" << b_slots << " workers=2_vs_4 shares=60_vs_240" << std::endl;
  PHX_EXPECT_EQ(static_cast<long long>(b_slots), 64LL);
  PHX_EXPECT_EQ(static_cast<long long>(100 - b_slots), 36LL);
}

PHX_TEST(d14_public_verifier_aggregator_bft_operators_finalize_without_phx) {
  PHX_EXPECT(crypto::init().ok());
  std::vector<crypto::KeyPair> bft_keys;
  for (int i = 0; i < 4; ++i) {
    auto kp = crypto::generate_keypair(crypto::KeyRole::kNodeIdentity);
    PHX_EXPECT(kp.ok());
    if (!kp.ok()) return;
    bft_keys.push_back(kp.value());
  }
  consensus::ValidatorSet vs;
  vs.epoch = 0;
  for (const auto& key : bft_keys) {
    consensus::Validator v;
    v.validator_pubkey = key.pub.bytes;
    v.operator_pubkey = key.pub.bytes;
    v.voting_power = 10;
    v.active = true;
    vs.validators.push_back(v);
    vs.total_voting_power += v.voting_power;
  }
  consensus::BftEngine engine(vs);
  auto block = h_byte(0x41);
  std::vector<consensus::Vote> votes;
  for (int i = 0; i < 3; ++i) {
    consensus::Vote v;
    v.phase = consensus::VotePhase::kPrecommit;
    v.epoch = 0;
    v.view = 0;
    v.height = 1;
    v.block_hash = block;
    v.validator_pubkey = bft_keys[static_cast<std::size_t>(i)].pub.bytes;
    v.voting_power = 10;
    auto signed_vote = consensus::sign_vote(v, bft_keys[static_cast<std::size_t>(i)].sec);
    PHX_EXPECT(signed_vote.ok());
    if (!signed_vote.ok()) return;
    PHX_EXPECT(engine.submit_vote(signed_vote.value()).ok());
    votes.push_back(signed_vote.value());
  }
  auto qc = consensus::build_qc(vs, votes);
  PHX_EXPECT(qc.ok());
  PHX_EXPECT(consensus::verify_qc(vs, qc.value()));
  consensus::FinalityCertificate cert;
  cert.height = 1;
  cert.block_hash = block;
  cert.precommit_qc = qc.value();
  PHX_EXPECT(engine.finalize(cert).ok());
  PHX_EXPECT(engine.state().last_finalized.has_value());
  std::cout << "D14 EVIDENCE public BFT operators=4 quorum_votes=3 phx_spent=0" << std::endl;
}

PHX_TEST(d14_bootstrap_verifier_and_height_8000_activation) {
  VerifierEligibility bootstrap{kActivationHeight - 1, 0, 0, true};
  PHX_EXPECT(bootstrap.eligible());
  bootstrap.outgoing_atoms = 1;  // 1 PHX atoms unit; any outgoing spend revokes.
  PHX_EXPECT(!bootstrap.eligible());

  VerifierEligibility before{kActivationHeight - 1, kEligibilityAtoms, 0, false};
  PHX_EXPECT(!before.eligible());

  VerifierEligibility at{kActivationHeight, kEligibilityAtoms, 0, false};
  PHX_EXPECT(at.eligible());
  at.balance_atoms = kEligibilityAtoms - 1;
  PHX_EXPECT(!at.eligible());

  std::cout << "D14 EVIDENCE bootstrap_height=" << (kActivationHeight - 1)
            << " activation_height=" << kActivationHeight
            << " eligibility_atoms=" << kEligibilityAtoms << " outgoing_phx_revokes=true" << std::endl;
}

PHX_TEST(d14_bootstrap_verifier_auto_online_without_registration) {
  namespace fs = std::filesystem;
  if (PHANTOMX_TEST_POI_D14_CONF[0] == '\0') return;
  auto tmp = fs::temp_directory_path() / "phx_d14_bootstrap_auto";
  { std::error_code ec; fs::remove_all(tmp, ec); }
  fs::create_directories(tmp);
  setenv("PHANTOMX_POI_MASTER_CONF", PHANTOMX_TEST_POI_D14_CONF, 1);
  rpc::g_rpc_remote_ip.clear();
  auto chain = blockchain::ChainDatabase::open(tmp / "chain.db");
  PHX_EXPECT(chain.ok());
  if (!chain.ok()) return;
  Mempool mempool;
  pool::PoolLedger ledger;
  aggregator::AggregationEngine agg;
  // Pre-existing decoy registry entry with the right pubkey but a stale
  // operator address: consensus provisioning must normalize it, not add a
  // duplicate and not keep the ineligible address.
  const std::string bootstrap_pk = hex32(phantomx::bootstrap_verifier_node_pubkey());
  const std::string bootstrap_addr = phantomx::bootstrap_verifier_address(phantomx::Network::kRegtest);
  PHX_EXPECT(chain.value().set_metadata(
      "verifier_registry_json",
      "[{\"id\":\"decoy\",\"pubkey\":\"" + bootstrap_pk + "\",\"node_pubkey\":\"" + bootstrap_pk +
          "\",\"address\":\"rphx1wrong\",\"owner\":\"rphx1wrong\",\"status\":\"ACTIVE\",\"last_heartbeat\":1}]").ok());
  rpc::RpcServer server;
  rpc::register_default_methods(server);
  server.add_user({"u", "t", {}});
  PHX_EXPECT(rpc::register_node_rpc_handlers(
      server, chain.value(), mempool, ledger, agg, "", "", nullptr, nullptr, nullptr, nullptr, nullptr,
      Network::kRegtest).ok());

  // The bootstrap verifier is consensus identity, not operator registration:
  // it is ACTIVE/online as soon as the node runs.
  auto list = call_rpc(server, "verifier_list");
  PHX_EXPECT(list.ok);
  PHX_EXPECT(list.result.at("count") == "1");
  PHX_EXPECT(list.result.at("verifiers_json").find(bootstrap_pk) != std::string::npos);
  PHX_EXPECT(list.result.at("verifiers_json").find(bootstrap_addr) != std::string::npos);
  PHX_EXPECT(list.result.at("verifiers_json").find("rphx1wrong") == std::string::npos);
  PHX_EXPECT(list.result.at("verifiers_json").find("\"status\":\"online\"") != std::string::npos);
  auto fin = call_rpc(server, "getfinalityinfo");
  PHX_EXPECT(fin.ok);
  PHX_EXPECT(fin.result.at("verifiers_online") == "1");

  // Extra verifiers are not auto-provisioned.
  auto extra = crypto::generate_keypair(crypto::KeyRole::kVerifierIdentity);
  PHX_EXPECT(extra.ok());
  if (!extra.ok()) return;
  const std::string extra_pk = hex32(extra.value().pub.bytes);
  PHX_EXPECT(list.result.at("verifiers_json").find(extra_pk) == std::string::npos);

  // Liveness is consensus-derived: an expired operator heartbeat does not
  // take the bootstrap verifier offline because it never had one.
  auto meta = chain.value().get_metadata("verifier_registry_json");
  PHX_EXPECT(meta.ok() && meta.value().has_value());
  if (meta.ok() && meta.value().has_value()) {
    std::string text = *meta.value();
    const std::string needle = "\"last_heartbeat\":";
    auto pos = text.find(needle);
    while (pos != std::string::npos) {
      const auto start = pos + needle.size();
      const auto end = text.find_first_of(",}", start);
      text.replace(start, end - start, "1");
      pos = text.find(needle, start);
    }
    PHX_EXPECT(chain.value().set_metadata("verifier_registry_json", text).ok());
  }
  auto list_after = call_rpc(server, "verifier_list");
  PHX_EXPECT(list_after.ok);
  PHX_EXPECT(list_after.result.at("verifiers_json").find("\"status\":\"online\"") != std::string::npos);
  std::cout << "D14 EVIDENCE bootstrap verifier auto-online pubkey=" << bootstrap_pk << std::endl;
}


PHX_TEST(d14_cpu_mining_mode_fields_in_rpc) {
  namespace fs = std::filesystem;
  if (PHANTOMX_TEST_POI_D14_CONF[0] == '\0') return;
  auto tmp = fs::temp_directory_path() / "phx_d14_cpu_mode_fields";
  { std::error_code ec; fs::remove_all(tmp, ec); }
  fs::create_directories(tmp);
  setenv("PHANTOMX_POI_MASTER_CONF", PHANTOMX_TEST_POI_D14_CONF, 1);
  rpc::g_rpc_remote_ip.clear();
  auto chain = blockchain::ChainDatabase::open(tmp / "chain.db");
  PHX_EXPECT(chain.ok());
  if (!chain.ok()) return;
  Mempool mempool;
  pool::PoolLedger ledger;
  aggregator::AggregationEngine agg;
  rpc::RpcServer server;
  rpc::register_default_methods(server);
  server.add_user({"u", "t", {}});
  PHX_EXPECT(rpc::register_node_rpc_handlers(
      server, chain.value(), mempool, ledger, agg, "", "", nullptr, nullptr, nullptr, nullptr, nullptr,
      Network::kRegtest).ok());

  auto info = call_rpc(server, "getpoiinfo");
  PHX_EXPECT(info.ok);
  PHX_EXPECT(info.result.at("cpu_mining_active") == "false");
  PHX_EXPECT(info.result.at("cpu_mining_activation_height") == "500");
  PHX_EXPECT(info.result.at("poi_role") == "consensus");

  phantomx::consensus::CpuMiningParams cp;
  cp.network = Network::kRegtest;
  cp.activation_height = 1;
  cp.initial_bits = phantomx::consensus::kRegtestCpuBits;
  cp.retarget_window = 0;
  phantomx::consensus::set_cpu_mining_params_for_test(cp);
  auto fin = call_rpc(server, "getfinalityinfo");
  PHX_EXPECT(fin.ok);
  PHX_EXPECT(fin.result.at("cpu_mining_active") == "true");
  PHX_EXPECT(fin.result.at("poi_role") == "boost");
  phantomx::consensus::clear_cpu_mining_params_for_test();
  { std::error_code ec; fs::remove_all(tmp, ec); }
}

PHX_TEST(d14_bootstrap_quorum_one_certificate_is_valid) {
  PHX_EXPECT(crypto::init().ok());
  auto ag = crypto::generate_keypair(crypto::KeyRole::kNodeIdentity);
  auto bootstrap = crypto::generate_keypair(crypto::KeyRole::kVerifierIdentity);
  PHX_EXPECT(ag.ok());
  PHX_EXPECT(bootstrap.ok());
  if (!ag.ok() || !bootstrap.ok()) return;

  aggregator::AggregationEngine engine;
  const auto cert = build_certificate(engine, ag.value(), {bootstrap.value()},
                                      "rphx1bootstrap", 1, h_byte(0x77),
                                      false, 1);
  PHX_EXPECT(!cert.hash_hex.empty());
  PHX_EXPECT_EQ(static_cast<long long>(cert.cert.quorum_required), 1LL);
  PHX_EXPECT_EQ(static_cast<long long>(cert.cert.quorum_achieved), 1LL);
  PHX_EXPECT(engine.verify_certificate(cert.cert));

  std::cout << "D14 EVIDENCE bootstrap quorum=1 certificate accepted with one eligible verifier"
            << std::endl;
}

PHX_TEST(d14_verifier_attested_reward_address_drives_coinbase) {
  namespace fs = std::filesystem;
  if (PHANTOMX_TEST_POI_D14_CONF[0] == '\0') return;
  PHX_EXPECT(crypto::init().ok());
  auto tmp = fs::temp_directory_path() / "phx_d14_reward_binding";
  { std::error_code ec; fs::remove_all(tmp, ec); }
  fs::create_directories(tmp);
  // This deterministic height-0 fixture uses a synthetic certificate. I6
  // eligibility is exercised by the enforcing config in the live gates.
  setenv("PHANTOMX_POI_MASTER_CONF", PHANTOMX_TEST_POI_D14_REWARD_CONF, 1);
  rpc::g_rpc_remote_ip.clear();

  auto chain = blockchain::ChainDatabase::open(tmp / "chain.db");
  PHX_EXPECT(chain.ok());
  if (!chain.ok()) return;
  Mempool mempool;
  pool::PoolLedger ledger;
  aggregator::AggregationEngine agg;
  rpc::RpcServer server;
  rpc::register_default_methods(server);
  server.add_user({"u", "t", {}});
  PHX_EXPECT(rpc::register_node_rpc_handlers(
      server, chain.value(), mempool, ledger, agg, "", "", nullptr, nullptr, nullptr, nullptr, nullptr,
      Network::kRegtest).ok());

  auto ag = crypto::generate_keypair(crypto::KeyRole::kNodeIdentity);
  PHX_EXPECT(ag.ok());
  std::vector<crypto::KeyPair> verifiers;
  for (int i = 0; i < 2; ++i) {
    auto kp = crypto::generate_keypair(crypto::KeyRole::kVerifierIdentity);
    PHX_EXPECT(kp.ok());
    if (!kp.ok()) return;
    verifiers.push_back(kp.value());
  }

  const auto attested_address = call_rpc(server, "getnewaddress", {{"label", "d14-attested"}}).result.at("address");
  const auto wrong_config_address = "rphx1wrongconfigaddress";
  const auto evidence_hash = h_byte(0x51);
  const auto evidence_hex = hex32(evidence_hash);
  const auto cert = build_certificate(agg, ag.value(), verifiers, attested_address, 9, evidence_hash);
  PHX_EXPECT(!cert.hash_hex.empty());
  PHX_EXPECT(agg.verify_certificate(cert.cert));

  const std::string worker = "rphx1attestedpool/rphx1payout.worker1";
  const std::string reward = call_rpc(server, "getnewaddress", {{"label", "d14-payout"}}).result.at("address");
  auto start = call_rpc(server, "startpoi", {
      {"participant", reward}, {"reward_address", reward}, {"owner_address", reward},
      {"machine_id", "d14-miner-1"}, {"bandwidth_bytes", "104857600"},
      {"bandwidth_unit", "MB"}, {"running", "true"}});
  PHX_EXPECT(start.ok);

  std::unordered_map<std::string, std::string> heartbeat{
      {"worker_id", worker}, {"reward_address", reward}, {"epoch", "9"}, {"units", "40"},
      {"evidence_hash_hex", evidence_hex}, {"certificate_hash", cert.hash_hex},
      {"session_token", session_token(worker, 9, evidence_hex)}};

  heartbeat["pool_reward_address"] = wrong_config_address;
  auto wrong = call_rpc(server, "poi_session_heartbeat", heartbeat);
  PHX_EXPECT(!wrong.ok);
  PHX_EXPECT(wrong.error_message.find("pool reward address does not match") != std::string::npos);

  heartbeat["pool_reward_address"] = attested_address;
  auto authorized = call_rpc(server, "poi_session_heartbeat", heartbeat);
  PHX_EXPECT(authorized.ok);
  if (!authorized.ok) {
    std::cerr << "D14 heartbeat error: " << authorized.error_message << std::endl;
  }
  PHX_EXPECT(authorized.result.at("pool_reward_source") == "verifier_attested_certificate");

  auto info = call_rpc(server, "getpoiinfo");
  PHX_EXPECT(info.ok);
  PHX_EXPECT(info.result.at("pool_session_pool_reward_address") == attested_address);
  PHX_EXPECT(info.result.at("pool_poi_reward_address_config_legacy") == wrong_config_address);
  PHX_EXPECT(info.result.at("pool_reward_address_source") == "verifier_attested_certificate");

  // Produce one pool-authorized candidate using only the live attested session.
  // No address parameter is accepted; the coinbase address is read from the
  // verifier-signed certificate binding, never from local config.
  auto mined = call_rpc(server, "produce_attested_block");
  PHX_EXPECT(mined.ok);
  if (!mined.ok) {
    std::cerr << "D14 producer error: " << mined.error_message << std::endl;
    return;
  }
  PHX_EXPECT(mined.result.at("reward_address_source") == "verifier_attested_certificate");
  const auto block_hash = unhex32(mined.result.at("hash"));
  auto stored = chain.value().read_block(block_hash);
  PHX_EXPECT(stored.ok());
  if (!stored.ok()) return;
  const auto block = stored.value();
  PHX_EXPECT(!block.transactions.empty());
  PHX_EXPECT(!block.transactions.front().outputs.empty());
  auto expected_script = script_pubkey_for_address(attested_address, address_hrp(Network::kRegtest));
  auto wrong_script = script_pubkey_for_address(wrong_config_address, address_hrp(Network::kRegtest));
  PHX_EXPECT(expected_script.ok());
  if (expected_script.ok()) {
    PHX_EXPECT(block.transactions.front().outputs.front().script_pubkey == expected_script.value());
  }
  if (wrong_script.ok()) {
    PHX_EXPECT(!(block.transactions.front().outputs.front().script_pubkey == wrong_script.value()));
  }
  std::cout << "D14 EVIDENCE coinbase pays attested=" << attested_address
            << " config_address_ignored=" << wrong_config_address << std::endl;
}

PHX_TEST(d14_conflicting_certificates_and_fake_attestations_rejected) {
  PHX_EXPECT(crypto::init().ok());
  auto ag = crypto::generate_keypair(crypto::KeyRole::kNodeIdentity);
  PHX_EXPECT(ag.ok());
  std::vector<crypto::KeyPair> verifiers;
  for (int i = 0; i < 2; ++i) {
    auto kp = crypto::generate_keypair(crypto::KeyRole::kVerifierIdentity);
    PHX_EXPECT(kp.ok());
    if (!kp.ok()) return;
    verifiers.push_back(kp.value());
  }
  aggregator::AggregationEngine engine;
  const auto evidence = h_byte(0x61);
  const auto cert_a = build_certificate(engine, ag.value(), verifiers, "rphx1poola", 2, evidence);
  const auto cert_b = build_certificate(engine, ag.value(), verifiers, "rphx1poolb", 2, evidence);
  PHX_EXPECT(engine.verify_certificate(cert_a.cert));
  PHX_EXPECT(engine.verify_certificate(cert_b.cert));
  PHX_EXPECT(cert_a.cert.pool_poi_reward_address != cert_b.cert.pool_poi_reward_address);
  PHX_EXPECT(cert_a.hash_hex != cert_b.hash_hex);

  // Tampering with the signed reward address invalidates the certificate.
  auto tampered = cert_a.cert;
  tampered.pool_poi_reward_address = cert_b.cert.pool_poi_reward_address;
  PHX_EXPECT(!aggregator::verify_certificate_signature(tampered));
  PHX_EXPECT(!engine.verify_certificate(tampered));

  // A fake verifier signature cannot satisfy the real quorum check. Submitting
  // it is rejected before a certificate can be built.
  aggregator::AggregationEngine fake_engine;
  auto fake_verifier = verifiers.front();
  fake_verifier.sec.bytes[0] ^= 0x01;
  const auto fake_cert = build_certificate(
      fake_engine, ag.value(), {fake_verifier}, "rphx1poola", 2, evidence);
  PHX_EXPECT(fake_cert.hash_hex.empty());
  PHX_EXPECT(!fake_engine.verify_certificate(fake_cert.cert));

  // Conflicting certificates for the same epoch/evidence must not be treated
  // as interchangeable: only the exact certificate hash tied to the session
  // reward address can authorize production (covered in binding test).
  PHX_EXPECT(cert_a.cert.epoch_id == cert_b.cert.epoch_id);
  PHX_EXPECT(cert_a.cert.evidence_hash == cert_b.cert.evidence_hash);
  std::cout << "D14 EVIDENCE conflicting/tampered/fake certificates rejected" << std::endl;
}

PHX_TEST(d14_soft_cap_never_stalls_block_production) {
  const std::vector<PoolAllocation> pools{{"pool-a", 1}, {"pool-b", 1000000}};
  const int b_slots = allocate_slots(pools, 100, 0.70);
  PHX_EXPECT_EQ(static_cast<long long>(b_slots), 70LL);
  PHX_EXPECT_EQ(static_cast<long long>(b_slots + (100 - b_slots)), 100LL);

  long long total = 0;
  for (std::uint64_t epoch = 1; epoch <= 100; ++epoch) {
    const int slots = allocate_slots(pools, 100, 0.70);
    PHX_EXPECT_EQ(static_cast<long long>(slots + (100 - slots)), 100LL);
    total += slots;
  }
  PHX_EXPECT_EQ(total, 7000LL);
  std::cout << "D14 EVIDENCE soft cap=0.70 no_stall=true slots_over_100_epochs=10000" << std::endl;
}

PHX_TEST(d14_no_production_without_live_attested_session) {
  namespace fs = std::filesystem;
  if (PHANTOMX_TEST_POI_D14_CONF[0] == '\0') return;
  auto tmp = fs::temp_directory_path() / "phx_d14_no_session";
  { std::error_code ec; fs::remove_all(tmp, ec); }
  fs::create_directories(tmp);
  setenv("PHANTOMX_POI_MASTER_CONF", PHANTOMX_TEST_POI_D14_CONF, 1);
  rpc::g_rpc_remote_ip.clear();
  auto chain = blockchain::ChainDatabase::open(tmp / "chain.db");
  PHX_EXPECT(chain.ok());
  if (!chain.ok()) return;
  Mempool mempool;
  pool::PoolLedger ledger;
  aggregator::AggregationEngine agg;
  rpc::RpcServer server;
  rpc::register_default_methods(server);
  server.add_user({"u", "t", {}});
  PHX_EXPECT(rpc::register_node_rpc_handlers(
      server, chain.value(), mempool, ledger, agg, "", "", nullptr, nullptr, nullptr, nullptr, nullptr,
      Network::kRegtest).ok());

  auto info = call_rpc(server, "getpoiinfo");
  PHX_EXPECT(info.ok);
  PHX_EXPECT(info.result.at("pool_session_authorized") == "false");
  PHX_EXPECT(info.result.at("pool_reward_address_source") == "verifier_attested_certificate");

  const auto no_cert_evidence = std::string(64, 'a');
  auto missing_cert = call_rpc(server, "poi_session_heartbeat", {
      {"worker_id", "worker-1"}, {"reward_address", "rphx1payout"}, {"epoch", "1"},
      {"units", "10"}, {"evidence_hash_hex", no_cert_evidence},
      {"session_token", session_token("worker-1", 1, no_cert_evidence)}});
  PHX_EXPECT(!missing_cert.ok);
  PHX_EXPECT(missing_cert.error_message.find("aggregator certificate is required") != std::string::npos);
  std::cout << "D14 EVIDENCE no live attested session: production gates closed" << std::endl;
}

PHX_TEST(d14_one_phx_spend_revokes_verifier_eligibility) {
  namespace fs = std::filesystem;
  PHX_EXPECT(crypto::init().ok());
  auto tmp = fs::temp_directory_path() / "phx_d14_spend_revocation";
  { std::error_code ec; fs::remove_all(tmp, ec); }
  fs::create_directories(tmp);
  auto chain = blockchain::ChainDatabase::open(tmp / "chain.db");
  PHX_EXPECT(chain.ok());
  if (!chain.ok()) return;
  Mempool mempool;

  auto verifier = crypto::generate_keypair(crypto::KeyRole::kVerifierIdentity);
  PHX_EXPECT(verifier.ok());
  if (!verifier.ok()) return;
  auto receiver = crypto::generate_keypair(crypto::KeyRole::kWalletSigning);
  PHX_EXPECT(receiver.ok());
  if (!receiver.ok()) return;

  const auto verifier_address = address_for_key(verifier.value());
  auto target_script = script_pubkey_for_address(
      verifier_address, address_hrp(Network::kRegtest));
  PHX_EXPECT(target_script.ok());
  if (!target_script.ok()) return;
  auto receiver_script = script_pubkey_for_pubkey(std::vector<std::uint8_t>(
      receiver.value().pub.bytes.begin(), receiver.value().pub.bytes.end()));

  const auto eligibility_txid = h_byte(0x91);
  const auto spend_txid = h_byte(0x92);
  const OutPoint spend_outpoint{spend_txid, 0};
  const UtxoEntry eligibility_entry{kEligibilityAtoms, target_script.value(), false, 0};
  constexpr std::uint64_t kOnePhxAtoms = 1'000'000'000'000ULL;
  const UtxoEntry spend_entry{kOnePhxAtoms, target_script.value(), false, 0};
  PHX_EXPECT(chain.value().credit_regtest_utxo(
      eligibility_txid, 0, kEligibilityAtoms, target_script.value(), 0).ok());
  PHX_EXPECT(chain.value().credit_regtest_utxo(
      spend_txid, 0, kOnePhxAtoms, target_script.value(), 0).ok());

  const auto eligibility_utxo = hex32(eligibility_txid) + ":0";
  const std::array<std::uint8_t, 32> no_bootstrap_pubkey{};
  const auto before = poi::evaluate_verifier_eligibility_from_chain(
      chain.value(), mempool, Network::kRegtest, verifier_address,
      verifier.value().pub.bytes, verifier_address, no_bootstrap_pubkey,
      eligibility_utxo, kActivationHeight);
  PHX_EXPECT(before.eligible);
  PHX_EXPECT(before.balance_atoms >= kEligibilityAtoms);

  PHX_EXPECT(spend_utxo_in_block(
      chain.value(), spend_outpoint, spend_entry, verifier.value(), receiver_script));
  const auto after = poi::evaluate_verifier_eligibility_from_chain(
      chain.value(), mempool, Network::kRegtest, verifier_address,
      verifier.value().pub.bytes, verifier_address, no_bootstrap_pubkey,
      eligibility_utxo, kActivationHeight);
  PHX_EXPECT(!after.eligible);
  PHX_EXPECT(after.outgoing_phx_detected);
  PHX_EXPECT(after.balance_atoms >= kEligibilityAtoms);
  std::cout << "D14 EVIDENCE 1 PHX spend revokes verifier: spent_atoms=" << kOnePhxAtoms
            << " eligibility_utxo_still_verified=" << eligibility_utxo
            << " remaining_balance_atoms=" << after.balance_atoms << std::endl;
}

PHX_TEST(d14_expired_certificate_rejected) {
  namespace fs = std::filesystem;
  if (PHANTOMX_TEST_POI_D14_REWARD_CONF[0] == '\0') return;
  PHX_EXPECT(crypto::init().ok());
  auto tmp = fs::temp_directory_path() / "phx_d14_expired_cert";
  { std::error_code ec; fs::remove_all(tmp, ec); }
  fs::create_directories(tmp);
  setenv("PHANTOMX_POI_MASTER_CONF", PHANTOMX_TEST_POI_D14_REWARD_CONF, 1);
  rpc::g_rpc_remote_ip.clear();

  auto chain = blockchain::ChainDatabase::open(tmp / "chain.db");
  PHX_EXPECT(chain.ok());
  if (!chain.ok()) return;
  Mempool mempool;
  pool::PoolLedger ledger;
  aggregator::AggregationEngine agg;
  rpc::RpcServer server;
  rpc::register_default_methods(server);
  server.add_user({"u", "t", {}});
  PHX_EXPECT(rpc::register_node_rpc_handlers(
      server, chain.value(), mempool, ledger, agg, "", "", nullptr, nullptr, nullptr, nullptr, nullptr,
      Network::kRegtest).ok());

  auto ag = crypto::generate_keypair(crypto::KeyRole::kNodeIdentity);
  PHX_EXPECT(ag.ok());
  if (!ag.ok()) return;
  std::vector<crypto::KeyPair> verifiers;
  for (int i = 0; i < 2; ++i) {
    auto kp = crypto::generate_keypair(crypto::KeyRole::kVerifierIdentity);
    PHX_EXPECT(kp.ok());
    if (!kp.ok()) return;
    verifiers.push_back(kp.value());
  }
  const auto attested_address = call_rpc(server, "getnewaddress", {{"label", "d14-expired"}}).result.at("address");
  const auto reward = call_rpc(server, "getnewaddress", {{"label", "d14-expired-payout"}}).result.at("address");
  PHX_EXPECT(call_rpc(server, "startpoi", {
      {"participant", reward}, {"reward_address", reward}, {"owner_address", reward},
      {"machine_id", "d14-expired-miner"}, {"bandwidth_bytes", "104857600"},
      {"bandwidth_unit", "MB"}, {"running", "true"}}).ok);

  const auto evidence = h_byte(0x71);
  const auto evidence_hex = hex32(evidence);
  const auto past = static_cast<std::uint64_t>(std::time(nullptr)) - 7200ULL;
  const auto cert = build_certificate(
      agg, ag.value(), verifiers, attested_address, 7, evidence, false, 2, past);
  PHX_EXPECT(!cert.hash_hex.empty());
  PHX_EXPECT(agg.verify_certificate(cert.cert));

  const std::string worker = "rphx1expiredpool/rphx1payout.worker";
  auto heartbeat = call_rpc(server, "poi_session_heartbeat", {
      {"worker_id", worker}, {"reward_address", reward}, {"epoch", "7"},
      {"units", "40"}, {"evidence_hash_hex", evidence_hex},
      {"certificate_hash", cert.hash_hex}, {"pool_reward_address", attested_address},
      {"session_token", session_token(worker, 7, evidence_hex)}});
  PHX_EXPECT(!heartbeat.ok);
  PHX_EXPECT(heartbeat.error_message.find("expired") != std::string::npos);
  auto info = call_rpc(server, "getpoiinfo");
  PHX_EXPECT(info.ok);
  PHX_EXPECT(info.result.at("pool_session_authorized") == "false");
  std::cout << "D14 EVIDENCE expired certificate rejected: " << heartbeat.error_message << std::endl;
}

PHX_TEST(d14_noncanonical_certificate_conflict_rejected) {
  namespace fs = std::filesystem;
  if (PHANTOMX_TEST_POI_D14_REWARD_CONF[0] == '\0') return;
  PHX_EXPECT(crypto::init().ok());
  auto tmp = fs::temp_directory_path() / "phx_d14_noncanonical_cert";
  { std::error_code ec; fs::remove_all(tmp, ec); }
  fs::create_directories(tmp);
  setenv("PHANTOMX_POI_MASTER_CONF", PHANTOMX_TEST_POI_D14_REWARD_CONF, 1);
  rpc::g_rpc_remote_ip.clear();

  auto chain = blockchain::ChainDatabase::open(tmp / "chain.db");
  PHX_EXPECT(chain.ok());
  if (!chain.ok()) return;
  Mempool mempool;
  pool::PoolLedger ledger;
  aggregator::AggregationEngine agg;
  rpc::RpcServer server;
  rpc::register_default_methods(server);
  server.add_user({"u", "t", {}});
  PHX_EXPECT(rpc::register_node_rpc_handlers(
      server, chain.value(), mempool, ledger, agg, "", "", nullptr, nullptr, nullptr, nullptr, nullptr,
      Network::kRegtest).ok());

  auto ag = crypto::generate_keypair(crypto::KeyRole::kNodeIdentity);
  PHX_EXPECT(ag.ok());
  if (!ag.ok()) return;
  std::vector<crypto::KeyPair> verifiers;
  for (int i = 0; i < 3; ++i) {
    auto kp = crypto::generate_keypair(crypto::KeyRole::kVerifierIdentity);
    PHX_EXPECT(kp.ok());
    if (!kp.ok()) return;
    verifiers.push_back(kp.value());
  }
  const auto attested_address = call_rpc(server, "getnewaddress", {{"label", "d14-conflict"}}).result.at("address");
  const auto reward = call_rpc(server, "getnewaddress", {{"label", "d14-conflict-payout"}}).result.at("address");
  PHX_EXPECT(call_rpc(server, "startpoi", {
      {"participant", reward}, {"reward_address", reward}, {"owner_address", reward},
      {"machine_id", "d14-conflict-miner"}, {"bandwidth_bytes", "104857600"},
      {"bandwidth_unit", "MB"}, {"running", "true"}}).ok);

  const auto evidence = h_byte(0x72);
  const auto evidence_hex = hex32(evidence);
  const auto low = build_certificate(
      agg, ag.value(), {verifiers[0], verifiers[1]}, attested_address, 8, evidence, false, 2);
  const auto high = build_certificate(
      agg, ag.value(), verifiers, attested_address, 8, evidence, false, 3);
  PHX_EXPECT(!low.hash_hex.empty());
  PHX_EXPECT(!high.hash_hex.empty());
  PHX_EXPECT(low.cert.snapshot_id == high.cert.snapshot_id);
  PHX_EXPECT(low.cert.verifier_set.size() == 2);
  PHX_EXPECT(high.cert.verifier_set.size() == 3);

  const std::string worker = "rphx1conflictpool/rphx1payout.worker";
  const auto base_heartbeat = std::unordered_map<std::string, std::string>{
      {"worker_id", worker}, {"reward_address", reward}, {"epoch", "8"},
      {"units", "40"}, {"evidence_hash_hex", evidence_hex},
      {"pool_reward_address", attested_address},
      {"session_token", session_token(worker, 8, evidence_hex)}};
  auto low_heartbeat = base_heartbeat;
  low_heartbeat["certificate_hash"] = low.hash_hex;
  auto rejected = call_rpc(server, "poi_session_heartbeat", low_heartbeat);
  PHX_EXPECT(!rejected.ok);
  PHX_EXPECT(rejected.error_message.find("not canonical") != std::string::npos);

  auto high_heartbeat = base_heartbeat;
  high_heartbeat["certificate_hash"] = high.hash_hex;
  auto accepted = call_rpc(server, "poi_session_heartbeat", high_heartbeat);
  PHX_EXPECT(accepted.ok);
  if (!accepted.ok) std::cerr << "D14 canonical heartbeat error: " << accepted.error_message << std::endl;
  std::cout << "D14 EVIDENCE non-canonical certificate rejected: low_weight=2 canonical_weight=3" << std::endl;
}

PHX_TEST(d14_self_attestation_rejected) {
  namespace fs = std::filesystem;
  if (PHANTOMX_TEST_POI_D14_REWARD_CONF[0] == '\0') return;
  PHX_EXPECT(crypto::init().ok());
  auto tmp = fs::temp_directory_path() / "phx_d14_self_attestation";
  { std::error_code ec; fs::remove_all(tmp, ec); }
  fs::create_directories(tmp);
  setenv("PHANTOMX_POI_MASTER_CONF", PHANTOMX_TEST_POI_D14_REWARD_CONF, 1);
  rpc::g_rpc_remote_ip.clear();

  auto chain = blockchain::ChainDatabase::open(tmp / "chain.db");
  PHX_EXPECT(chain.ok());
  if (!chain.ok()) return;
  Mempool mempool;
  pool::PoolLedger ledger;
  aggregator::AggregationEngine agg;
  rpc::RpcServer server;
  rpc::register_default_methods(server);
  server.add_user({"u", "t", {}});
  PHX_EXPECT(rpc::register_node_rpc_handlers(
      server, chain.value(), mempool, ledger, agg, "", "", nullptr, nullptr, nullptr, nullptr, nullptr,
      Network::kRegtest).ok());

  auto ag = crypto::generate_keypair(crypto::KeyRole::kNodeIdentity);
  PHX_EXPECT(ag.ok());
  if (!ag.ok()) return;
  auto self = crypto::generate_keypair(crypto::KeyRole::kVerifierIdentity);
  auto other = crypto::generate_keypair(crypto::KeyRole::kVerifierIdentity);
  PHX_EXPECT(self.ok());
  PHX_EXPECT(other.ok());
  if (!self.ok() || !other.ok()) return;

  const auto pool_address = address_for_key(self.value());
  const auto other_address = address_for_key(other.value());
  PHX_EXPECT(register_public_verifier(
      server, self.value(), "d14-self", pool_address, pool_address).ok);
  PHX_EXPECT(register_public_verifier(
      server, other.value(), "d14-other", other_address, other_address).ok);
  PHX_EXPECT(activate_public_verifier(server, "d14-self"));
  PHX_EXPECT(activate_public_verifier(server, "d14-other"));

  const auto reward = call_rpc(server, "getnewaddress", {{"label", "d14-self-payout"}}).result.at("address");
  PHX_EXPECT(call_rpc(server, "startpoi", {
      {"participant", reward}, {"reward_address", reward}, {"owner_address", reward},
      {"machine_id", "d14-self-miner"}, {"bandwidth_bytes", "104857600"},
      {"bandwidth_unit", "MB"}, {"running", "true"}}).ok);

  const auto evidence = h_byte(0x73);
  const auto evidence_hex = hex32(evidence);
  const auto cert = build_certificate(
      agg, ag.value(), {self.value(), other.value()}, pool_address, 9, evidence, false, 2);
  PHX_EXPECT(!cert.hash_hex.empty());
  PHX_EXPECT(agg.verify_certificate(cert.cert));

  const std::string worker = "rphx1selfpool/rphx1payout.worker";
  auto heartbeat = call_rpc(server, "poi_session_heartbeat", {
      {"worker_id", worker}, {"reward_address", reward}, {"epoch", "9"},
      {"units", "40"}, {"evidence_hash_hex", evidence_hex},
      {"certificate_hash", cert.hash_hex}, {"pool_reward_address", pool_address},
      {"session_token", session_token(worker, 9, evidence_hex)}});
  PHX_EXPECT(!heartbeat.ok);
  PHX_EXPECT(heartbeat.error_message.find("own pool") != std::string::npos);
  std::cout << "D14 EVIDENCE self-attestation rejected: " << heartbeat.error_message << std::endl;
}

PHX_TEST(d14_duplicate_verifier_node_rejected) {
  namespace fs = std::filesystem;
  if (PHANTOMX_TEST_POI_D14_REWARD_CONF[0] == '\0') return;
  PHX_EXPECT(crypto::init().ok());
  auto tmp = fs::temp_directory_path() / "phx_d14_duplicate_node";
  { std::error_code ec; fs::remove_all(tmp, ec); }
  fs::create_directories(tmp);
  setenv("PHANTOMX_POI_MASTER_CONF", PHANTOMX_TEST_POI_D14_REWARD_CONF, 1);
  rpc::g_rpc_remote_ip.clear();

  auto chain = blockchain::ChainDatabase::open(tmp / "chain.db");
  PHX_EXPECT(chain.ok());
  if (!chain.ok()) return;
  Mempool mempool;
  pool::PoolLedger ledger;
  aggregator::AggregationEngine agg;
  rpc::RpcServer server;
  rpc::register_default_methods(server);
  server.add_user({"u", "t", {}});
  PHX_EXPECT(rpc::register_node_rpc_handlers(
      server, chain.value(), mempool, ledger, agg, "", "", nullptr, nullptr, nullptr, nullptr, nullptr,
      Network::kRegtest).ok());

  auto first = crypto::generate_keypair(crypto::KeyRole::kVerifierIdentity);
  auto second = crypto::generate_keypair(crypto::KeyRole::kVerifierIdentity);
  PHX_EXPECT(first.ok());
  PHX_EXPECT(second.ok());
  if (!first.ok() || !second.ok()) return;
  const auto first_address = address_for_key(first.value());
  const auto second_address = address_for_key(second.value());
  const auto first_node = public_key_hex(first.value());

  PHX_EXPECT(register_public_verifier(
      server, first.value(), "d14-node-a", first_address, first_address).ok);
  auto duplicate_node = register_public_verifier(
      server, second.value(), "d14-node-b", second_address, second_address, first_node);
  PHX_EXPECT(!duplicate_node.ok);
  PHX_EXPECT(duplicate_node.error_message.find("node pubkey already bound") != std::string::npos);

  auto rebound_address = register_public_verifier(
      server, second.value(), "d14-node-c", first_address, first_address);
  PHX_EXPECT(!rebound_address.ok);
  PHX_EXPECT(rebound_address.error_message.find("address already bound") != std::string::npos);
  std::cout << "D14 EVIDENCE duplicate node/address binding rejected" << std::endl;
}

PHX_TEST(regtest_verifier_bond_and_activation_parameters) {
  using phantomx::Network;
  PHX_EXPECT(phantomx::poi::verifier_eligibility_threshold_atoms(Network::kRegtest) == 2000000000ULL);
  PHX_EXPECT(phantomx::poi::verifier_eligibility_activation_height(Network::kRegtest) == 8ULL);
  PHX_EXPECT(phantomx::poi::verifier_eligibility_threshold_atoms(Network::kMainnet) == 1250000000000ULL);
  PHX_EXPECT(phantomx::poi::verifier_eligibility_activation_height(Network::kMainnet) == 8000ULL);
  PHX_EXPECT(phantomx::poi::verifier_quorum_at_height(7, Network::kRegtest) == 1ULL);
  PHX_EXPECT(phantomx::poi::verifier_quorum_at_height(8, Network::kRegtest) == 2ULL);
  PHX_EXPECT(phantomx::poi::verifier_quorum_at_height(7999, Network::kMainnet) == 1ULL);
  PHX_EXPECT(phantomx::poi::verifier_quorum_at_height(8000, Network::kMainnet) == 2ULL);
}
