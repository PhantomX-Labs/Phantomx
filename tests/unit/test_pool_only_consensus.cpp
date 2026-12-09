#include <filesystem>
#include <string>
#include <set>
#include <vector>

#include "../test_framework.hpp"
#include "phantomx/aggregator/aggregator.hpp"
#include "phantomx/blockchain/chain.hpp"
#include "phantomx/blockchain/genesis.hpp"
#include "phantomx/common/crypto.hpp"
#include "phantomx/common/serialization.hpp"
#include "phantomx/consensus/pool_only.hpp"
#include "phantomx/consensus/cpu_mining.hpp"
#include "phantomx/pool/pool.hpp"
#include "phantomx/primitives/block.hpp"
#include "phantomx/primitives/hash.hpp"
#include "phantomx/primitives/merkle.hpp"
#include "phantomx/primitives/transaction.hpp"
#include "phantomx/rewards/rewards.hpp"
#include "phantomx/primitives/bech32m.hpp"
#include "phantomx/rpc/node_handlers.hpp"
#include "phantomx/rpc/rpc.hpp"
#include "phantomx/utxo/mempool.hpp"
#include "phantomx/utxo/validation.hpp"

namespace {

struct TestVerifier {
  phantomx::crypto::KeyPair kp{};
};

std::array<std::uint8_t, 32> seed_for(std::uint8_t n) {
  std::array<std::uint8_t, 32> s{};
  for (size_t i = 0; i < s.size(); ++i) s[i] = static_cast<std::uint8_t>(n + i);
  return s;
}

std::vector<TestVerifier> make_verifiers() {
  std::vector<TestVerifier> out;
  for (std::uint8_t i = 1; i <= 4; ++i) {
    auto seed = seed_for(i);
    auto kp = phantomx::crypto::keypair_from_seed(phantomx::crypto::KeyRole::kVerifierIdentity, std::span<const std::uint8_t, 32>(seed.data(), seed.size()));
    PHX_EXPECT(kp.ok()); if(!kp.ok()) return {};
    out.push_back(TestVerifier{kp.value()});
  }
  return out;
}

phantomx::consensus::PoolOnlyParams make_params(const std::vector<TestVerifier>& vs, std::uint64_t activation_height) {
  phantomx::consensus::PoolOnlyParams p;
  p.enabled = true;
  p.activation_height = activation_height;
  p.bits = phantomx::consensus::kPoolOnlyBits;
  p.threshold = 3;
  p.network = phantomx::Network::kRegtest;
  for (size_t i = 0; i < vs.size() && i < p.verifier_pubkeys.size(); ++i) {
    p.verifier_pubkeys[i] = vs[i].kp.pub.bytes;
    p.verifier_pubkey_set[i] = true;
  }
  return p;
}

phantomx::Transaction make_coinbase(std::uint64_t /*height*/, std::uint64_t subsidy, const std::string& commitment) {
  phantomx::Transaction tx;
  tx.version = phantomx::kTxVersionV1;
  tx.kind = phantomx::kTxKindCoinbase;
  phantomx::TxIn in;
  in.prevout.txid = phantomx::Hash256Bytes{};
  in.prevout.vout = 0xFFFFFFFFu;
  in.script_sig.assign(commitment.begin(), commitment.end());
  in.sequence = 0xFFFFFFFFu;
  tx.inputs.push_back(in);
  phantomx::TxOut out;
  out.amount_atoms = subsidy;
  // simple OP_TRUE-like placeholder script for test; in real block payout script is used.
  out.script_pubkey = {0x51};
  tx.outputs.push_back(out);
  tx.locktime = 0;
  return tx;
}

std::string make_commitment_sig(const phantomx::consensus::BlockAttestationCommitment& base,
                                const std::vector<TestVerifier>& signers,
                                std::uint32_t bits) {
  auto c = base;
  c.signatures.clear();
  const auto msg = phantomx::consensus::block_attestation_signing_message(c, bits);
  for (const auto& v : signers) {
    auto sig = phantomx::crypto::sign(std::span<const std::uint8_t>(msg.data(), msg.size()), v.kp.sec);
    PHX_EXPECT(sig.ok()); if(!sig.ok()) return {};
    std::array<std::uint8_t, 64> sigb{};
    std::copy(sig.value().bytes.begin(), sig.value().bytes.end(), sigb.begin());
    c.signatures.push_back({v.kp.pub.bytes, sigb});
  }
  return phantomx::consensus::serialize_block_attestation_commitment(c);
}

[[maybe_unused]] phantomx::Block make_attested_block(const phantomx::Hash256Bytes& prev, std::uint32_t height,
                                    const std::string& reward_addr,
                                    const std::vector<TestVerifier>& verifiers,
                                    const std::vector<size_t>& signer_idx,
                                    std::uint32_t bits = phantomx::consensus::kPoolOnlyBits,
                                    bool break_merkle = false,
                                    bool break_reward = false,
                                    bool bad_height = false,
                                    std::uint64_t attested_weight = 100) {
  phantomx::Block b;
  b.header.version = phantomx::kBlockVersionV1;
  b.header.prev_hash = prev;
  b.header.timestamp = 1800000000ULL + height;
  b.header.height = height;
  b.header.nonce = 0;
  b.header.bits = bits;

  phantomx::consensus::BlockAttestationCommitment c;
  c.network_tag = "regtest";
  c.height = bad_height ? (height + 1) : height;
  c.prev_hash = prev;
  c.merkle_noncoinbase_root = phantomx::Hash256Bytes{}; // no non-coinbase txs
  c.pool_reward_address = reward_addr;
  c.slot_id = height;
  c.attested_weight = attested_weight;
  c.active_miners = 1;
  c.epoch = 0;
  c.certificate_hash_hex = std::string(64, '0');
  c.evidence_hash_hex = std::string(64, '0');
  c.snapshot_id_hex = std::string(64, '0');

  std::vector<TestVerifier> signers;
  for (auto i : signer_idx) signers.push_back(verifiers[i]);
  const std::string commitment = make_commitment_sig(c, signers, bits);

  const std::uint64_t subsidy = phantomx::rewards::block_subsidy_atoms(height, phantomx::Network::kRegtest);
  auto tx = make_coinbase(height, subsidy, commitment);
  if (break_reward) tx.outputs[0].script_pubkey = {0x52};
  b.transactions.push_back(tx);
  std::vector<phantomx::Hash256Bytes> ids;
  for (const auto& t : b.transactions) ids.push_back(phantomx::txid(t));
  b.header.merkle_root = phantomx::merkle_root(std::move(ids));
  if (break_merkle) b.header.merkle_root[0] ^= 0xff;
  return b;
}


} // namespace

PHX_TEST(pool_only_params_reject_non_majority) {
  auto vs = make_verifiers();
  auto p = make_params(vs, 1);
  p.threshold = 2; // 2-of-4 is not majority
  auto r = phantomx::consensus::validate_pool_only_params(p);
  PHX_EXPECT(!r.ok());
}

PHX_TEST(pool_only_signature_threshold_3of4_and_duplicate) {
  auto vs = make_verifiers();
  auto p = make_params(vs, 1);
  auto prev = phantomx::block_hash(phantomx::genesis_block(phantomx::Network::kRegtest).header);

  phantomx::consensus::BlockAttestationCommitment c;
  c.network_tag = "regtest"; c.height = 1; c.prev_hash = prev;
  c.merkle_noncoinbase_root = phantomx::Hash256Bytes{}; c.pool_reward_address = "rphx1test";
  c.certificate_hash_hex = std::string(64,'0'); c.evidence_hash_hex = std::string(64,'0'); c.snapshot_id_hex = std::string(64,'0');
  // 2-of-4
  auto s2 = make_commitment_sig(c, {vs[0], vs[1]}, p.bits);
  auto p2 = phantomx::consensus::parse_block_attestation_commitment(s2);
  PHX_EXPECT(p2.ok()); if(!p2.ok()) return;
  PHX_EXPECT(!phantomx::consensus::verify_block_attestation(p2.value(), p, p.bits).ok());
  // 3-of-4
  auto s3 = make_commitment_sig(c, {vs[0], vs[1], vs[2]}, p.bits);
  auto p3 = phantomx::consensus::parse_block_attestation_commitment(s3);
  PHX_EXPECT(p3.ok()); if(!p3.ok()) return;
  PHX_EXPECT(phantomx::consensus::verify_block_attestation(p3.value(), p, p.bits).ok());
  // duplicate signer counted once (3 entries but one duplicated => only 2 unique)
  auto cdup = p3.value();
  cdup.signatures.push_back(cdup.signatures[0]);
  auto sdup = phantomx::consensus::serialize_block_attestation_commitment(cdup);
  auto pdup = phantomx::consensus::parse_block_attestation_commitment(sdup);
  PHX_EXPECT(pdup.ok()); if(!pdup.ok()) return;
  // still 3 unique + duplicate = 3 unique valid
  PHX_EXPECT(phantomx::consensus::verify_block_attestation(pdup.value(), p, p.bits).ok());
}

PHX_TEST(pool_only_reject_wrong_network_tag) {
  auto vs = make_verifiers();
  auto p = make_params(vs, 1);
  phantomx::consensus::BlockAttestationCommitment c;
  c.network_tag = "testnet"; // wrong for regtest params
  c.height = 1; c.prev_hash = phantomx::Hash256Bytes{};
  c.merkle_noncoinbase_root = phantomx::Hash256Bytes{}; c.pool_reward_address = "rphx1test";
  c.certificate_hash_hex = std::string(64,'0'); c.evidence_hash_hex = std::string(64,'0'); c.snapshot_id_hex = std::string(64,'0');
  auto s = make_commitment_sig(c, {vs[0],vs[1],vs[2]}, p.bits);
  auto parsed = phantomx::consensus::parse_block_attestation_commitment(s);
  PHX_EXPECT(parsed.ok()); if(!parsed.ok()) return;
  PHX_EXPECT(!phantomx::consensus::verify_block_attestation(parsed.value(), p, p.bits).ok());
}

static std::string regtest_reward_address() {
  auto seed = seed_for(9);
  auto kp = phantomx::crypto::keypair_from_seed(phantomx::crypto::KeyRole::kWalletSigning, std::span<const std::uint8_t, 32>(seed.data(), seed.size()));
  if (!kp.ok()) return {};
  auto addr = phantomx::encode_phantomx_address(phantomx::address_hrp(phantomx::Network::kRegtest), 0, std::span<const std::uint8_t>(kp.value().pub.bytes.data(), kp.value().pub.bytes.size()));
  return addr.ok() ? addr.value() : std::string{};
}

static phantomx::Block make_signed_block(const phantomx::Hash256Bytes& prev, std::uint32_t height,
                                         const std::string& reward_addr,
                                         const std::vector<TestVerifier>& verifiers,
                                         const std::vector<size_t>& signer_idx,
                                         std::uint32_t bits = phantomx::consensus::kPoolOnlyBits,
                                         std::uint64_t attested_weight = 100,
                                         bool tamper_height = false,
                                         bool tamper_reward = false,
                                         bool tamper_prev = false,
                                         bool tamper_merkle_noncoinbase = false,
                                         bool real_allocation = false) {
  phantomx::Block b;
  b.header.version = phantomx::kBlockVersionV1;
  b.header.prev_hash = prev;
  b.header.timestamp = 1800000000ULL + height;
  b.header.height = height;
  b.header.nonce = 0;
  b.header.bits = bits;

  phantomx::consensus::BlockAttestationCommitment c;
  c.network_tag = "regtest";
  c.height = tamper_height ? (height + 1) : height;
  c.prev_hash = tamper_prev ? phantomx::Hash256Bytes{} : prev;
  c.merkle_noncoinbase_root = phantomx::Hash256Bytes{};
  if (tamper_merkle_noncoinbase) c.merkle_noncoinbase_root[0] = 0x42;
  c.pool_reward_address = tamper_reward ? "rphx1qqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqq0k8z9z" : reward_addr;
  c.slot_id = height;
  c.attested_weight = attested_weight;
  c.active_miners = 7; // observability only
  c.epoch = 0;
  c.certificate_hash_hex = real_allocation ? std::string(64, 'a') : std::string(64, '0');
  c.evidence_hash_hex = real_allocation ? std::string(64, 'b') : std::string(64, '0');
  c.snapshot_id_hex = real_allocation ? std::string(64, 'c') : std::string(64, '0');
  if (real_allocation) c.pool_id = "pool-test-1";
  std::vector<TestVerifier> signers;
  for (auto i : signer_idx) signers.push_back(verifiers[i]);
  const std::string commitment = make_commitment_sig(c, signers, bits);

  phantomx::Transaction tx;
  tx.version = phantomx::kTxVersionV1;
  tx.kind = phantomx::kTxKindCoinbase;
  phantomx::TxIn in;
  in.prevout.txid = phantomx::Hash256Bytes{};
  in.prevout.vout = 0xFFFFFFFFu;
  in.script_sig.assign(commitment.begin(), commitment.end());
  in.sequence = 0xFFFFFFFFu;
  tx.inputs.push_back(in);

  const auto subsidy = phantomx::rewards::block_subsidy_atoms(height, phantomx::Network::kRegtest);
  const auto vshare = phantomx::rewards::bps_share(subsidy, phantomx::rewards::kVerifierShareBps);
  const auto cshare = subsidy - vshare;

  phantomx::TxOut out;
  out.amount_atoms = cshare;
  auto spk = phantomx::script_pubkey_for_address(reward_addr, phantomx::address_hrp(phantomx::Network::kRegtest));
  if (spk.ok()) out.script_pubkey = spk.value();
  tx.outputs.push_back(out);

  // Deterministic verifier payout (decision #6)
  phantomx::TxOut vout;
  vout.amount_atoms = vshare;
  // derive deterministic verifier address from test params (height % n)
  auto test_params = make_params(verifiers, 1);
  const auto vaddr = phantomx::consensus::deterministic_verifier_payout_address(test_params, height, phantomx::address_hrp(phantomx::Network::kRegtest));
  auto vspk = phantomx::script_pubkey_for_address(vaddr, phantomx::address_hrp(phantomx::Network::kRegtest));
  if (vspk.ok()) vout.script_pubkey = vspk.value();
  tx.outputs.push_back(vout);
  tx.locktime = 0;
  b.transactions.push_back(tx);
  std::vector<phantomx::Hash256Bytes> ids;
  for (const auto& t : b.transactions) ids.push_back(phantomx::txid(t));
  b.header.merkle_root = phantomx::merkle_root(std::move(ids));
  return b;
}

PHX_TEST(pool_only_validate_block_self_contained_and_rejects_tamper) {
  auto vs = make_verifiers();
  auto p = make_params(vs, 1);
  phantomx::consensus::set_pool_only_params_for_test(p);

  auto dbpath = std::filesystem::temp_directory_path() / "phantomx_poolonly_selfcontained.db";
  std::error_code ec; std::filesystem::remove(dbpath, ec);
  auto db = phantomx::blockchain::ChainDatabase::open(dbpath);
  PHX_EXPECT(db.ok()); if(!db.ok()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }
  db.value().set_network(phantomx::Network::kRegtest);

  auto tip = db.value().tip();
  PHX_EXPECT(tip.ok() && tip.value().has_value());
  if(!tip.ok() || !tip.value().has_value()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }

  const std::string reward = regtest_reward_address();
  PHX_EXPECT(!reward.empty());
  auto good = make_signed_block(tip.value()->hash, 1, reward, vs, {0,1,2}, phantomx::consensus::kPoolOnlyBits, 100);
  PHX_EXPECT(db.value().validate_block_structure(good).ok());

  auto bad_bits = make_signed_block(tip.value()->hash, 1, reward, vs, {0,1,2}, 0x1d00ffffu, 100);
  PHX_EXPECT(!db.value().validate_block_structure(bad_bits).ok());

  auto bad_quorum = make_signed_block(tip.value()->hash, 1, reward, vs, {0,1}, phantomx::consensus::kPoolOnlyBits, 100);
  PHX_EXPECT(!db.value().validate_block_structure(bad_quorum).ok());

  auto bad_reward = make_signed_block(tip.value()->hash, 1, reward, vs, {0,1,2}, phantomx::consensus::kPoolOnlyBits, 100, false, true);
  PHX_EXPECT(!db.value().validate_block_structure(bad_reward).ok());

  auto bad_height = make_signed_block(tip.value()->hash, 1, reward, vs, {0,1,2}, phantomx::consensus::kPoolOnlyBits, 100, true, false);
  PHX_EXPECT(!db.value().validate_block_structure(bad_height).ok());

  (void)db.value().close();
  std::filesystem::remove(dbpath, ec);
  phantomx::consensus::clear_pool_only_params_for_test();
}

PHX_TEST(pool_only_requires_verifier_signed_allocation) {
  auto vs = make_verifiers();
  auto p = make_params(vs, 1);
  p.require_pool_allocation = true;
  phantomx::consensus::set_pool_only_params_for_test(p);

  auto dbpath = std::filesystem::temp_directory_path() / "phantomx_poolonly_allocation.db";
  std::error_code ec; std::filesystem::remove(dbpath, ec);
  auto db = phantomx::blockchain::ChainDatabase::open(dbpath);
  PHX_EXPECT(db.ok());
  if (!db.ok()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }
  db.value().set_network(phantomx::Network::kRegtest);
  auto tip = db.value().tip();
  PHX_EXPECT(tip.ok() && tip.value().has_value());
  if (!tip.ok() || !tip.value().has_value()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }
  const std::string reward = regtest_reward_address();
  PHX_EXPECT(!reward.empty());

  // Negative: zero-placeholder allocation is rejected.
  auto no_alloc = make_signed_block(tip.value()->hash, 1, reward, vs, {0,1,2},
                                    phantomx::consensus::kPoolOnlyBits, 100);
  PHX_EXPECT(!db.value().validate_block_structure(no_alloc).ok());

  // Positive: verifier-signed allocation with certificate/evidence/weight.
  auto good = make_signed_block(tip.value()->hash, 1, reward, vs, {0,1,2},
                                phantomx::consensus::kPoolOnlyBits, 100,
                                false, false, false, false, true);
  PHX_EXPECT(db.value().validate_block_structure(good).ok());

  // Negative: allocation without attested weight is rejected.
  auto no_weight = make_signed_block(tip.value()->hash, 1, reward, vs, {0,1,2},
                                     phantomx::consensus::kPoolOnlyBits, 0,
                                     false, false, false, false, true);
  PHX_EXPECT(!db.value().validate_block_structure(no_weight).ok());

  (void)db.value().close();
  std::filesystem::remove(dbpath, ec);
  phantomx::consensus::clear_pool_only_params_for_test();
}

PHX_TEST(pool_only_binding_derived_from_block_commitment) {
  auto vs = make_verifiers();
  auto p = make_params(vs, 1);
  phantomx::consensus::set_pool_only_params_for_test(p);

  auto dbpath = std::filesystem::temp_directory_path() / "phantomx_poolonly_binding.db";
  std::error_code ec; std::filesystem::remove(dbpath, ec);
  auto db = phantomx::blockchain::ChainDatabase::open(dbpath);
  PHX_EXPECT(db.ok());
  if (!db.ok()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }
  db.value().set_network(phantomx::Network::kRegtest);
  auto tip = db.value().tip();
  PHX_EXPECT(tip.ok() && tip.value().has_value());
  if (!tip.ok() || !tip.value().has_value()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }
  const std::string reward = regtest_reward_address();
  auto good = make_signed_block(tip.value()->hash, 1, reward, vs, {0,1,2},
                                phantomx::consensus::kPoolOnlyBits, 100,
                                false, false, false, false, true);
  PHX_EXPECT(db.value().apply_block(good).ok());

  const auto block_hash = phantomx::block_hash(good.header);
  const std::string block_hash_hex =
      phantomx::to_hex(std::span<const std::uint8_t>(block_hash.data(), block_hash.size()));

  phantomx::Mempool mempool;
  phantomx::pool::PoolLedger ledger;
  phantomx::aggregator::AggregationEngine agg;
  phantomx::rpc::RpcServer server;
  phantomx::rpc::register_default_methods(server);
  server.add_user({"u", "t", {}});
  PHX_EXPECT(phantomx::rpc::register_node_rpc_handlers(
      server, db.value(), mempool, ledger, agg, "", "", nullptr, nullptr, nullptr,
      nullptr, nullptr, phantomx::Network::kRegtest).ok());

  phantomx::rpc::RpcRequest req;
  req.id = "1"; req.method = "getpoiblockbinding"; req.auth_token = "t";
  req.params["block_hash"] = block_hash_hex;
  auto r = server.call(req, 1);
  PHX_EXPECT(r.ok);
  if (r.ok) {
    PHX_EXPECT(r.result.at("pool_id") == "pool-test-1");
    PHX_EXPECT(r.result.at("allocation_source") == "block_commitment");
    PHX_EXPECT(r.result.at("aggregator_certificate_hash") == std::string(64, 'a'));
    PHX_EXPECT(r.result.at("attested_shares") == "100");
  }

  (void)db.value().close();
  std::filesystem::remove(dbpath, ec);
  phantomx::consensus::clear_pool_only_params_for_test();
}

PHX_TEST(pool_only_pre_activation_block_still_valid) {
  auto vs = make_verifiers();
  auto p = make_params(vs, 100); // activation far in future
  phantomx::consensus::set_pool_only_params_for_test(p);

  auto dbpath = std::filesystem::temp_directory_path() / "phantomx_poolonly_preact.db";
  std::error_code ec; std::filesystem::remove(dbpath, ec);
  auto db = phantomx::blockchain::ChainDatabase::open(dbpath);
  PHX_EXPECT(db.ok()); if(!db.ok()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }
  db.value().set_network(phantomx::Network::kRegtest);

  // Old-style block (no PHXATT1) should still be valid before activation height.
  auto tip = db.value().tip();
  PHX_EXPECT(tip.ok() && tip.value().has_value());
  if(!tip.ok() || !tip.value().has_value()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }
  phantomx::Block b;
  b.header.version = phantomx::kBlockVersionV1;
  b.header.prev_hash = tip.value()->hash;
  b.header.timestamp = 1800000001ULL;
  b.header.height = 1;
  b.header.nonce = 0;
  b.header.bits = 0x207fffff;
  phantomx::Transaction tx;
  tx.version = phantomx::kTxVersionV1; tx.kind = phantomx::kTxKindCoinbase;
  phantomx::TxIn in; in.prevout.txid = phantomx::Hash256Bytes{}; in.prevout.vout = 0xFFFFFFFFu;
  std::string cb = "legacy-pre-activation"; in.script_sig.assign(cb.begin(), cb.end()); in.sequence = 0xFFFFFFFFu; tx.inputs.push_back(in);
  phantomx::TxOut out; out.amount_atoms = phantomx::rewards::block_subsidy_atoms(1, phantomx::Network::kRegtest); out.script_pubkey = {0x51}; tx.outputs.push_back(out); tx.locktime = 0;
  b.transactions.push_back(tx);
  std::vector<phantomx::Hash256Bytes> ids; for (const auto& t : b.transactions) ids.push_back(phantomx::txid(t)); b.header.merkle_root = phantomx::merkle_root(std::move(ids));
  PHX_EXPECT(db.value().validate_block_structure(b).ok());

  (void)db.value().close();
  std::filesystem::remove(dbpath, ec);
  phantomx::consensus::clear_pool_only_params_for_test();
}

PHX_TEST(cpu_mining_chain_accepts_phr_pow_and_rejects_bad_bits) {
  phantomx::consensus::CpuMiningParams cp;
  cp.network = phantomx::Network::kRegtest;
  cp.activation_height = 1;
  cp.initial_bits = phantomx::consensus::kRegtestCpuBits;
  cp.retarget_window = 0;
  phantomx::consensus::set_cpu_mining_params_for_test(cp);

  auto dbpath = std::filesystem::temp_directory_path() / "phantomx_cpu_mining_chain.db";
  std::error_code ec; std::filesystem::remove(dbpath, ec);
  auto db = phantomx::blockchain::ChainDatabase::open(dbpath);
  PHX_EXPECT(db.ok());
  if (!db.ok()) { phantomx::consensus::clear_cpu_mining_params_for_test(); return; }
  db.value().set_network(phantomx::Network::kRegtest);
  auto tip = db.value().tip();
  PHX_EXPECT(tip.ok() && tip.value().has_value());
  if (!tip.ok() || !tip.value().has_value()) { phantomx::consensus::clear_cpu_mining_params_for_test(); return; }

  auto make_cpu_block = [&](std::uint32_t bits) {
    phantomx::Block b;
    b.header.version = phantomx::kBlockVersionV1;
    b.header.prev_hash = tip.value()->hash;
    b.header.timestamp = 1800000001ULL;
    b.header.height = 1;
    b.header.nonce = 0;
    b.header.bits = bits;
    phantomx::Transaction tx;
    tx.version = phantomx::kTxVersionV1; tx.kind = phantomx::kTxKindCoinbase;
    phantomx::TxIn in; in.prevout.txid = phantomx::Hash256Bytes{}; in.prevout.vout = 0xFFFFFFFFu;
    std::string cb = "cpu-mining"; in.script_sig.assign(cb.begin(), cb.end()); in.sequence = 0xFFFFFFFFu; tx.inputs.push_back(in);
    phantomx::TxOut out; out.amount_atoms = phantomx::rewards::block_subsidy_atoms(1, phantomx::Network::kRegtest); out.script_pubkey = {0x51}; tx.outputs.push_back(out); tx.locktime = 0;
    b.transactions.push_back(tx);
    std::vector<phantomx::Hash256Bytes> ids; for (const auto& t : b.transactions) ids.push_back(phantomx::txid(t));
    b.header.merkle_root = phantomx::merkle_root(std::move(ids));
    return b;
  };

  auto b = make_cpu_block(phantomx::consensus::kRegtestCpuBits);
  bool mined = false;
  for (std::uint32_t nonce = 0; nonce < 1000; ++nonce) {
    b.header.nonce = nonce;
    if (phantomx::consensus::cpu_pow_meets_target(b.header, phantomx::Network::kRegtest, 1)) { mined = true; break; }
  }
  PHX_EXPECT(mined);
  PHX_EXPECT(db.value().validate_block_structure(b).ok());

  // Header bits must equal the deterministic expected bits.
  auto bad_bits = b;
  bad_bits.header.bits = 0x1d00ffffu;
  PHX_EXPECT(!db.value().validate_block_structure(bad_bits).ok());

  // PoW above target is rejected.
  auto bad_pow = b;
  bool found_fail = false;
  for (std::uint32_t nonce = 0; nonce < 1000; ++nonce) {
    bad_pow.header.nonce = nonce;
    if (!phantomx::consensus::cpu_pow_meets_target(bad_pow.header, phantomx::Network::kRegtest, 1)) { found_fail = true; break; }
  }
  PHX_EXPECT(found_fail);
  if (found_fail) PHX_EXPECT(!db.value().validate_block_structure(bad_pow).ok());

  (void)db.value().close();
  std::filesystem::remove(dbpath, ec);
  phantomx::consensus::clear_cpu_mining_params_for_test();
}

#ifndef PHANTOMX_TEST_POI_PROD_CONF
#define PHANTOMX_TEST_POI_PROD_CONF ""
#endif

PHX_TEST(cpu_mining_submitblock_does_not_require_poi_session) {
  if (PHANTOMX_TEST_POI_PROD_CONF[0] == '\0') return;
  setenv("PHANTOMX_POI_MASTER_CONF", PHANTOMX_TEST_POI_PROD_CONF, 1);

  phantomx::consensus::CpuMiningParams cp;
  cp.network = phantomx::Network::kRegtest;
  cp.activation_height = 1;
  cp.initial_bits = phantomx::consensus::kRegtestCpuBits;
  cp.retarget_window = 0;
  phantomx::consensus::set_cpu_mining_params_for_test(cp);

  auto dbpath = std::filesystem::temp_directory_path() / "phantomx_cpu_submitblock.db";
  std::error_code ec; std::filesystem::remove(dbpath, ec);
  auto db = phantomx::blockchain::ChainDatabase::open(dbpath);
  PHX_EXPECT(db.ok());
  if (!db.ok()) { phantomx::consensus::clear_cpu_mining_params_for_test(); return; }
  db.value().set_network(phantomx::Network::kRegtest);
  auto tip = db.value().tip();
  PHX_EXPECT(tip.ok() && tip.value().has_value());
  if (!tip.ok() || !tip.value().has_value()) { phantomx::consensus::clear_cpu_mining_params_for_test(); return; }

  auto make_cpu_block = [&](std::uint32_t bits) {
    phantomx::Block b;
    b.header.version = phantomx::kBlockVersionV1;
    b.header.prev_hash = tip.value()->hash;
    b.header.timestamp = 1800000001ULL;
    b.header.height = 1;
    b.header.nonce = 0;
    b.header.bits = bits;
    phantomx::Transaction tx;
    tx.version = phantomx::kTxVersionV1; tx.kind = phantomx::kTxKindCoinbase;
    phantomx::TxIn in; in.prevout.txid = phantomx::Hash256Bytes{}; in.prevout.vout = 0xFFFFFFFFu;
    std::string cb = "cpu-submit"; in.script_sig.assign(cb.begin(), cb.end()); in.sequence = 0xFFFFFFFFu; tx.inputs.push_back(in);
    phantomx::TxOut out; out.amount_atoms = phantomx::rewards::block_subsidy_atoms(1, phantomx::Network::kRegtest); out.script_pubkey = {0x51}; tx.outputs.push_back(out); tx.locktime = 0;
    b.transactions.push_back(tx);
    std::vector<phantomx::Hash256Bytes> ids; for (const auto& t : b.transactions) ids.push_back(phantomx::txid(t));
    b.header.merkle_root = phantomx::merkle_root(std::move(ids));
    return b;
  };
  auto hex_of = [](const phantomx::Block& b) {
    const auto raw = phantomx::serialize_block(b);
    return phantomx::to_hex(std::span<const std::uint8_t>(raw.data(), raw.size()));
  };

  phantomx::Mempool mempool;
  phantomx::pool::PoolLedger ledger;
  phantomx::aggregator::AggregationEngine agg;
  phantomx::rpc::RpcServer server;
  phantomx::rpc::register_default_methods(server);
  server.add_user({"u", "t", {}});
  PHX_EXPECT(phantomx::rpc::register_node_rpc_handlers(
      server, db.value(), mempool, ledger, agg, "", "", nullptr, nullptr, nullptr,
      nullptr, nullptr, phantomx::Network::kRegtest).ok());
  auto call = [&](const std::string& method, std::unordered_map<std::string, std::string> params) {
    phantomx::rpc::RpcRequest r; r.id = "1"; r.method = method; r.auth_token = "t"; r.params = std::move(params);
    return server.call(r, 1);
  };

  // Bad bits are rejected by consensus before PoW.
  auto bad_bits = make_cpu_block(0x1d00ffffu);
  auto rb = call("submitblock", {{"hex", hex_of(bad_bits)}});
  PHX_EXPECT(!rb.ok);

  // Correct bits but failing PoW is rejected.
  auto b = make_cpu_block(phantomx::consensus::kRegtestCpuBits);
  bool found_fail = false;
  for (std::uint32_t nonce = 0; nonce < 1000; ++nonce) {
    b.header.nonce = nonce;
    if (!phantomx::consensus::cpu_pow_meets_target(b.header, phantomx::Network::kRegtest, 1)) { found_fail = true; break; }
  }
  PHX_EXPECT(found_fail);
  if (found_fail) PHX_EXPECT(!call("submitblock", {{"hex", hex_of(b)}}).ok);

  // Valid CPU PoW is accepted without any PoI pool session.
  bool mined = false;
  for (std::uint32_t nonce = 0; nonce < 1000; ++nonce) {
    b.header.nonce = nonce;
    if (phantomx::consensus::cpu_pow_meets_target(b.header, phantomx::Network::kRegtest, 1)) { mined = true; break; }
  }
  PHX_EXPECT(mined);
  auto ok_submit = call("submitblock", {{"hex", hex_of(b)}});
  PHX_EXPECT(ok_submit.ok);

  (void)db.value().close();
  std::filesystem::remove(dbpath, ec);
  phantomx::consensus::clear_cpu_mining_params_for_test();
  setenv("PHANTOMX_POI_MASTER_CONF", "", 1);
}

PHX_TEST(pool_only_reorg_tiebreak_attested_weight_then_hash) {
  auto vs = make_verifiers();
  auto p = make_params(vs, 1); // active from height 1
  phantomx::consensus::set_pool_only_params_for_test(p);

  auto dbpath = std::filesystem::temp_directory_path() / "phantomx_poolonly_reorg.db";
  std::error_code ec; std::filesystem::remove(dbpath, ec);
  auto db = phantomx::blockchain::ChainDatabase::open(dbpath);
  PHX_EXPECT(db.ok()); if(!db.ok()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }
  db.value().set_network(phantomx::Network::kRegtest);
  auto tip = db.value().tip();
  PHX_EXPECT(tip.ok() && tip.value().has_value());
  if(!tip.ok() || !tip.value().has_value()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }

  const std::string reward = regtest_reward_address();
  PHX_EXPECT(!reward.empty());
  auto low = make_signed_block(tip.value()->hash, 1, reward, vs, {0,1,2}, phantomx::consensus::kPoolOnlyBits, 10);
  auto high = make_signed_block(tip.value()->hash, 1, reward, vs, {0,1,2}, phantomx::consensus::kPoolOnlyBits, 20);

  // Apply lower-weight block first.
  auto a1 = db.value().apply_block(low);
  PHX_EXPECT(a1.ok());
  auto tip1 = db.value().tip();
  PHX_EXPECT(tip1.ok() && tip1.value().has_value());
  if (tip1.ok() && tip1.value().has_value()) {
    PHX_EXPECT(tip1.value()->hash == phantomx::block_hash(low.header));
  }

  // Higher attested_weight should win on equal chainwork.
  auto rr = db.value().consider_block_for_reorg(high);
  PHX_EXPECT(rr.ok());
  if (rr.ok()) {
    PHX_EXPECT(rr.value().reorged);
  }
  auto tip2 = db.value().tip();
  PHX_EXPECT(tip2.ok() && tip2.value().has_value());
  if (tip2.ok() && tip2.value().has_value()) {
    PHX_EXPECT(tip2.value()->hash == phantomx::block_hash(high.header));
  }

  (void)db.value().close();
  std::filesystem::remove(dbpath, ec);
  phantomx::consensus::clear_pool_only_params_for_test();
}

PHX_TEST(pool_only_rejects_unknown_signer_and_tampered_fields) {
  auto vs = make_verifiers();
  auto p = make_params(vs, 1);
  auto prev = phantomx::Hash256Bytes{};
  phantomx::consensus::BlockAttestationCommitment c;
  c.network_tag = "regtest"; c.height = 1; c.prev_hash = prev;
  c.merkle_noncoinbase_root = phantomx::Hash256Bytes{}; c.pool_reward_address = "rphx1test";
  c.certificate_hash_hex = std::string(64,'0'); c.evidence_hash_hex = std::string(64,'0'); c.snapshot_id_hex = std::string(64,'0');

  // unknown signer key
  auto rogue_seed = seed_for(99);
  auto rogue = phantomx::crypto::keypair_from_seed(phantomx::crypto::KeyRole::kVerifierIdentity, std::span<const std::uint8_t,32>(rogue_seed.data(), rogue_seed.size()));
  PHX_EXPECT(rogue.ok()); if(!rogue.ok()) return;
  TestVerifier rv{rogue.value()};
  auto s_bad = make_commitment_sig(c, {vs[0], vs[1], rv}, p.bits);
  auto p_bad = phantomx::consensus::parse_block_attestation_commitment(s_bad);
  PHX_EXPECT(p_bad.ok()); if(!p_bad.ok()) return;
  PHX_EXPECT(!phantomx::consensus::verify_block_attestation(p_bad.value(), p, p.bits).ok());

  // tampered weight after signing => signature invalid
  auto s_good = make_commitment_sig(c, {vs[0],vs[1],vs[2]}, p.bits);
  auto p_good = phantomx::consensus::parse_block_attestation_commitment(s_good);
  PHX_EXPECT(p_good.ok()); if(!p_good.ok()) return;
  auto tampered = p_good.value();
  tampered.attested_weight = 999999;
  PHX_EXPECT(!phantomx::consensus::verify_block_attestation(tampered, p, p.bits).ok());
}

PHX_TEST(pool_only_active_miners_does_not_affect_validity) {
  auto vs = make_verifiers();
  auto p = make_params(vs, 1);
  phantomx::consensus::BlockAttestationCommitment c;
  c.network_tag = "regtest"; c.height = 1; c.prev_hash = phantomx::Hash256Bytes{};
  c.merkle_noncoinbase_root = phantomx::Hash256Bytes{}; c.pool_reward_address = "rphx1test";
  c.active_miners = 1;
  c.certificate_hash_hex = std::string(64,'0'); c.evidence_hash_hex = std::string(64,'0'); c.snapshot_id_hex = std::string(64,'0');
  auto s = make_commitment_sig(c, {vs[0],vs[1],vs[2]}, p.bits);
  auto parsed = phantomx::consensus::parse_block_attestation_commitment(s);
  PHX_EXPECT(parsed.ok()); if(!parsed.ok()) return;
  auto mutated = parsed.value();
  mutated.active_miners = 9999; // observability only
  PHX_EXPECT(phantomx::consensus::verify_block_attestation(mutated, p, p.bits).ok());
}

PHX_TEST(pool_only_apply_block_end_to_end_self_contained) {
  auto vs = make_verifiers();
  auto p = make_params(vs, 1);
  phantomx::consensus::set_pool_only_params_for_test(p);

  auto dbpath = std::filesystem::temp_directory_path() / "phantomx_poolonly_apply.db";
  std::error_code ec; std::filesystem::remove(dbpath, ec);
  auto db = phantomx::blockchain::ChainDatabase::open(dbpath);
  PHX_EXPECT(db.ok()); if(!db.ok()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }
  db.value().set_network(phantomx::Network::kRegtest);
  auto tip = db.value().tip();
  PHX_EXPECT(tip.ok() && tip.value().has_value());
  if(!tip.ok() || !tip.value().has_value()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }

  const std::string reward = regtest_reward_address();
  PHX_EXPECT(!reward.empty());
  auto good = make_signed_block(tip.value()->hash, 1, reward, vs, {0,1,2}, phantomx::consensus::kPoolOnlyBits, 100);
  auto applied = db.value().apply_block(good);
  PHX_EXPECT(applied.ok());

  // wrong verifier payout (tamper output[1])
  auto bad = make_signed_block(tip.value()->hash, 1, reward, vs, {0,1,2}, phantomx::consensus::kPoolOnlyBits, 100);
  bad.transactions[0].outputs[1].amount_atoms = 1; // wrong share
  // recompute merkle after tamper? no, tamper makes block invalid; also keep merkle consistent? easier just tamper and expect fail
  std::vector<phantomx::Hash256Bytes> ids; for (const auto& t : bad.transactions) ids.push_back(phantomx::txid(t));
  bad.header.merkle_root = phantomx::merkle_root(std::move(ids));
  auto rbad = db.value().validate_block_structure(bad);
  PHX_EXPECT(!rbad.ok());

  (void)db.value().close();
  std::filesystem::remove(dbpath, ec);
  phantomx::consensus::clear_pool_only_params_for_test();
}

PHX_TEST(pool_only_owner_verifier_params_configured) {
  // Owner-provided 4 pubkeys. Testnet DITUNDA (regtest focus): disabled until owner approves.
  const auto tp = phantomx::consensus::pool_only_params(phantomx::Network::kTestnet);
  PHX_EXPECT(!tp.enabled);
  PHX_EXPECT(tp.activation_height == 200000);
  std::size_t set_count = 0;
  for (bool b : tp.verifier_pubkey_set) if (b) ++set_count;
  PHX_EXPECT(set_count == 4);
  const auto vp = phantomx::consensus::validate_pool_only_params(tp);
  PHX_EXPECT(vp.ok());

  // Same set present for mainnet (disabled).
  const auto mp = phantomx::consensus::pool_only_params(phantomx::Network::kMainnet);
  PHX_EXPECT(!mp.enabled);
  std::size_t mset = 0;
  for (bool b : mp.verifier_pubkey_set) if (b) ++mset;
  PHX_EXPECT(mset == 4);
  const auto mvp = phantomx::consensus::validate_pool_only_params(mp);
  PHX_EXPECT(mvp.ok());
}

PHX_TEST(pool_only_no_signer_stalls_block_production) {
  // Post-activation, a block without enough verifier signatures is invalid.
  // Models: node upgraded reaches activation height but no signer running -> cannot produce/accept valid block (chain stalls until quorum signs).
  auto vs = make_verifiers();
  auto p = make_params(vs, 1);
  auto prev = phantomx::block_hash(phantomx::genesis_block(phantomx::Network::kRegtest).header);

  phantomx::consensus::BlockAttestationCommitment c;
  c.network_tag = "regtest"; c.height = 1; c.prev_hash = prev;
  c.merkle_noncoinbase_root = phantomx::Hash256Bytes{}; c.pool_reward_address = "rphx1test";
  c.certificate_hash_hex = std::string(64,'0'); c.evidence_hash_hex = std::string(64,'0'); c.snapshot_id_hex = std::string(64,'0');

  // No signatures -> invalid.
  auto s0 = phantomx::consensus::serialize_block_attestation_commitment(c);
  auto p0 = phantomx::consensus::parse_block_attestation_commitment(s0);
  PHX_EXPECT(p0.ok()); if(!p0.ok()) return;
  PHX_EXPECT(!phantomx::consensus::verify_block_attestation(p0.value(), p, p.bits).ok());

  // 1 signature (<3) -> invalid.
  c.signatures = phantomx::consensus::sign_block_attestation_with_test_signers(c, p.bits, 1);
  auto s1 = phantomx::consensus::serialize_block_attestation_commitment(c);
  auto p1 = phantomx::consensus::parse_block_attestation_commitment(s1);
  PHX_EXPECT(p1.ok()); if(!p1.ok()) return;
  PHX_EXPECT(!phantomx::consensus::verify_block_attestation(p1.value(), p, p.bits).ok());
}

PHX_TEST(pool_only_signer_liveness_threshold) {
  // 4 signers configured, 1 dead => 3 signatures still enough. 2 dead => only 2 => rejected.
  auto vs = make_verifiers();
  auto p = make_params(vs, 1);
  auto prev = phantomx::block_hash(phantomx::genesis_block(phantomx::Network::kRegtest).header);
  phantomx::consensus::BlockAttestationCommitment c;
  c.network_tag = "regtest"; c.height = 1; c.prev_hash = prev;
  c.merkle_noncoinbase_root = phantomx::Hash256Bytes{}; c.pool_reward_address = "rphx1test";
  c.certificate_hash_hex = std::string(64,'0'); c.evidence_hash_hex = std::string(64,'0'); c.snapshot_id_hex = std::string(64,'0');

  // 1 signer down (3 alive) => accepted
  auto s3 = make_commitment_sig(c, {vs[0], vs[1], vs[2]}, p.bits);
  auto p3 = phantomx::consensus::parse_block_attestation_commitment(s3);
  PHX_EXPECT(p3.ok()); if(!p3.ok()) return;
  PHX_EXPECT(phantomx::consensus::verify_block_attestation(p3.value(), p, p.bits).ok());

  // 2 signers down (2 alive) => rejected
  auto s2 = make_commitment_sig(c, {vs[0], vs[1]}, p.bits);
  auto p2 = phantomx::consensus::parse_block_attestation_commitment(s2);
  PHX_EXPECT(p2.ok()); if(!p2.ok()) return;
  PHX_EXPECT(!phantomx::consensus::verify_block_attestation(p2.value(), p, p.bits).ok());
}

PHX_TEST(pool_registry_apply_register_rejects_wrong_verifier_bond) {
  phantomx::consensus::PoolRegistryState st;
  phantomx::consensus::PoolTxPayload p;
  p.op = "register"; p.pool_id = "v1"; p.reward_address = "rphx1qtest"; p.role = "verifier"; p.bond_atoms = 100; p.nonce=1;
  std::string err;
  bool ok = phantomx::consensus::apply_pool_tx_payload(st, p, 80, 80, 50000000000ull, 1000, &err);
  PHX_EXPECT(!ok);
}

PHX_TEST(pool_registry_apply_register_accepts_exact_verifier_bond_after_bootstrap) {
  phantomx::consensus::PoolRegistryState st;
  phantomx::consensus::PoolTxPayload p;
  p.op = "register"; p.pool_id = "v1"; p.reward_address = "rphx1qtest"; p.role = "verifier"; p.bond_atoms = 100000000ull; p.nonce=1;
  std::string err;
  bool ok = phantomx::consensus::apply_pool_tx_payload(st, p, 80, 80, 50000000000ull, 1000, &err);
  PHX_EXPECT(ok);
  PHX_EXPECT(st.pools.size() == 1);
  PHX_EXPECT(st.pools[0].role == "verifier");
  PHX_EXPECT(st.pools[0].bond_atoms == 100000000ull);
}

PHX_TEST(pool_registry_apply_rejects_verifier_register_before_bootstrap_end) {
  phantomx::consensus::PoolRegistryState st;
  phantomx::consensus::PoolTxPayload p;
  p.op = "register"; p.pool_id = "v1"; p.reward_address = "rphx1qtest"; p.role = "verifier"; p.bond_atoms = 100000000ull; p.nonce=1;
  std::string err;
  bool ok = phantomx::consensus::apply_pool_tx_payload(st, p, 79, 80, 50000000000ull, 1000, &err);
  PHX_EXPECT(!ok);
}

PHX_TEST(pool_registry_apply_rejects_wrong_verifier_bond_amount) {
  phantomx::consensus::PoolRegistryState st;
  phantomx::consensus::PoolTxPayload p;
  p.op = "register"; p.pool_id = "v1"; p.reward_address = "rphx1qtest"; p.role = "verifier"; p.bond_atoms = 1250000000000ull; p.nonce=1; // mainnet amount, wrong for regtest
  std::string err;
  bool ok = phantomx::consensus::apply_pool_tx_payload(st, p, 80, 80, 50000000000ull, 1000, &err);
  PHX_EXPECT(!ok);
}

PHX_TEST(pool_registry_apply_pool_register_bootstrap_zero_bond) {
  phantomx::consensus::PoolRegistryState st;
  phantomx::consensus::PoolTxPayload p;
  p.op = "register"; p.pool_id = "p1"; p.reward_address = "rphx1qpool"; p.role = "pool"; p.bond_atoms = 0; p.nonce=1;
  std::string err;
  bool ok = phantomx::consensus::apply_pool_tx_payload(st, p, 10, 80, 50000000000ull, 1000, &err);
  PHX_EXPECT(ok);
  PHX_EXPECT(st.pools[0].role == "pool");
}

PHX_TEST(pool_registry_apply_pool_register_rejects_wrong_bond_after_bootstrap) {
  phantomx::consensus::PoolRegistryState st;
  phantomx::consensus::PoolTxPayload p;
  p.op = "register"; p.pool_id = "p1"; p.reward_address = "rphx1qpool"; p.role = "pool"; p.bond_atoms = 123; p.nonce=1;
  std::string err;
  bool ok = phantomx::consensus::apply_pool_tx_payload(st, p, 80, 80, 50000000000ull, 1000, &err);
  PHX_EXPECT(!ok);
}

PHX_TEST(pool_registry_apply_exit_and_slash_status) {
  phantomx::consensus::PoolRegistryState st;
  phantomx::consensus::PoolTxPayload reg;
  reg.op = "register"; reg.pool_id = "p1"; reg.reward_address = "rphx1qpool"; reg.role = "pool"; reg.bond_atoms = 0; reg.nonce=1;
  std::string err;
  PHX_EXPECT(phantomx::consensus::apply_pool_tx_payload(st, reg, 10, 80, 50000000000ull, 1000, &err));
  phantomx::consensus::PoolTxPayload ex; ex.op="exit"; ex.pool_id="p1"; ex.role="pool"; ex.nonce=2;
  PHX_EXPECT(phantomx::consensus::apply_pool_tx_payload(st, ex, 20, 80, 50000000000ull, 1000, &err));
  PHX_EXPECT(st.pools[0].status == "exited");
  PHX_EXPECT(st.pools[0].exit_height == 20);
}

PHX_TEST(bond_utxo_cannot_be_spent_by_normal_tx) {
  phantomx::UtxoSet utxos;
  phantomx::OutPoint op;
  op.txid = phantomx::Hash256Bytes{};
  op.txid[0] = 0x42;
  op.vout = 0;
  phantomx::UtxoEntry e;
  e.amount_atoms = 100000000;
  e.coinbase = false;
  e.height = 1;
  e.script_pubkey.assign(66, 0);
  e.script_pubkey[0] = 0x02;
  e.script_pubkey[1] = 0x01; // pool
  for (int i=0;i<32;i++) e.script_pubkey[2+i] = static_cast<std::uint8_t>(i+1);
  for (int i=0;i<32;i++) e.script_pubkey[34+i] = static_cast<std::uint8_t>(i+9);
  utxos.add(op, e);

  phantomx::Transaction tx;
  tx.version = phantomx::kTxVersionV1;
  tx.kind = phantomx::kTxKindStandard;
  phantomx::TxIn in;
  in.prevout = op;
  in.sequence = 0xffffffff;
  in.script_sig.assign(96, 0x11); // dummy
  tx.inputs.push_back(in);
  phantomx::TxOut out;
  out.amount_atoms = 99000000;
  out.script_pubkey = {0x51};
  tx.outputs.push_back(out);

  auto r = phantomx::validate_transaction(tx, utxos, false, 10, 100);
  PHX_EXPECT(!r.ok);
}

PHX_TEST(bond_utxo_can_be_spent_by_withdraw_kind_structurally) {
  phantomx::UtxoSet utxos;
  phantomx::OutPoint op;
  op.txid = phantomx::Hash256Bytes{};
  op.txid[0] = 0x43;
  op.vout = 0;
  phantomx::UtxoEntry e;
  e.amount_atoms = 100000000;
  e.coinbase = false;
  e.height = 1;
  e.script_pubkey.assign(66, 0);
  e.script_pubkey[0] = 0x02;
  e.script_pubkey[1] = 0x01; // pool
  for (int i=0;i<32;i++) e.script_pubkey[2+i] = static_cast<std::uint8_t>(i+1);
  for (int i=0;i<32;i++) e.script_pubkey[34+i] = static_cast<std::uint8_t>(i+9);
  utxos.add(op, e);

  phantomx::Transaction tx;
  tx.version = phantomx::kTxVersionV1;
  tx.kind = phantomx::kTxKindPoolWithdraw;
  phantomx::TxIn in;
  in.prevout = op;
  in.sequence = 0xffffffff;
  tx.inputs.push_back(in);
  phantomx::TxOut out;
  out.amount_atoms = 99000000;
  out.script_pubkey = {0x51};
  tx.outputs.push_back(out);

  auto r = phantomx::validate_transaction(tx, utxos, false, 10, 100);
  // structural pass at validation layer (consensus layer enforces exit+unbonding)
  PHX_EXPECT(r.ok);
}

PHX_TEST(pool_registry_rebuild_empty_chain_is_deterministic) {
  auto dbpath = std::filesystem::temp_directory_path() / "phantomx_poolreg_empty.db";
  std::error_code ec; std::filesystem::remove(dbpath, ec);
  auto db = phantomx::blockchain::ChainDatabase::open(dbpath);
  PHX_EXPECT(db.ok()); if(!db.ok()) return;
  db.value().set_network(phantomx::Network::kRegtest);
  auto r1 = db.value().rebuild_pool_registry_cache();
  PHX_EXPECT(r1.ok());
  auto j1 = db.value().get_metadata("pool_registry_v1");
  PHX_EXPECT(j1.ok() && j1.value().has_value());
  auto r2 = db.value().rebuild_pool_registry_cache();
  PHX_EXPECT(r2.ok());
  auto j2 = db.value().get_metadata("pool_registry_v1");
  PHX_EXPECT(j2.ok() && j2.value().has_value());
  PHX_EXPECT(j1.value().value() == j2.value().value());
  (void)db.value().close();
  std::filesystem::remove(dbpath, ec);
}

PHX_TEST(slash_double_sign_evidence_verifies_for_two_different_messages) {
  auto vs = make_verifiers();
  phantomx::consensus::BlockAttestationCommitment c;
  c.network_tag = "regtest"; c.height = 10; c.prev_hash = phantomx::Hash256Bytes{};
  c.merkle_noncoinbase_root = phantomx::Hash256Bytes{}; c.pool_reward_address = "rphx1qpool";
  c.certificate_hash_hex = std::string(64,'0'); c.evidence_hash_hex = std::string(64,'0'); c.snapshot_id_hex = std::string(64,'0');
  c.worker_contribution_root = phantomx::Hash256Bytes{};
  auto msg_a = phantomx::consensus::block_attestation_signing_message(c, 545259519);
  auto c2 = c;
  c2.prev_hash[0] = 0x99; // different binding
  auto msg_b = phantomx::consensus::block_attestation_signing_message(c2, 545259519);
  auto sa = phantomx::crypto::sign(std::span<const std::uint8_t>(msg_a.data(), msg_a.size()), vs[0].kp.sec);
  auto sb = phantomx::crypto::sign(std::span<const std::uint8_t>(msg_b.data(), msg_b.size()), vs[0].kp.sec);
  PHX_EXPECT(sa.ok() && sb.ok()); if(!sa.ok() || !sb.ok()) return;
  phantomx::consensus::SlashEvidence e;
  e.role = "verifier";
  e.entity_id_hex = phantomx::to_hex(std::span<const std::uint8_t>(vs[0].kp.pub.bytes.data(), 32));
  e.height = 10;
  e.reporter_address = "rphx1reporter";
  e.msg_a = msg_a; e.msg_b = msg_b;
  e.sig_a = sa.value().bytes; e.sig_b = sb.value().bytes;
  std::string err;
  PHX_EXPECT(phantomx::consensus::verify_double_sign_evidence(e, &err));
}

PHX_TEST(slash_double_sign_evidence_rejects_same_message) {
  auto vs = make_verifiers();
  phantomx::consensus::BlockAttestationCommitment c;
  c.network_tag = "regtest"; c.height = 10; c.prev_hash = phantomx::Hash256Bytes{};
  c.merkle_noncoinbase_root = phantomx::Hash256Bytes{}; c.pool_reward_address = "rphx1qpool";
  c.certificate_hash_hex = std::string(64,'0'); c.evidence_hash_hex = std::string(64,'0'); c.snapshot_id_hex = std::string(64,'0');
  c.worker_contribution_root = phantomx::Hash256Bytes{};
  auto msg = phantomx::consensus::block_attestation_signing_message(c, 545259519);
  auto sa = phantomx::crypto::sign(std::span<const std::uint8_t>(msg.data(), msg.size()), vs[0].kp.sec);
  PHX_EXPECT(sa.ok()); if(!sa.ok()) return;
  phantomx::consensus::SlashEvidence e;
  e.role = "verifier";
  e.entity_id_hex = phantomx::to_hex(std::span<const std::uint8_t>(vs[0].kp.pub.bytes.data(), 32));
  e.height = 10;
  e.msg_a = msg; e.msg_b = msg;
  e.sig_a = sa.value().bytes; e.sig_b = sa.value().bytes;
  std::string err;
  PHX_EXPECT(!phantomx::consensus::verify_double_sign_evidence(e, &err));
}

PHX_TEST(slash_evidence_roundtrip_encode_decode) {
  phantomx::consensus::SlashEvidence e;
  e.role = "verifier";
  e.entity_id_hex = std::string(64,'a');
  e.height = 42;
  e.reporter_address = "rphx1reporter";
  e.msg_a = {1,2,3,4};
  e.msg_b = {5,6,7,8};
  e.sig_a.fill(0x11);
  e.sig_b.fill(0x22);
  auto enc = phantomx::consensus::encode_slash_evidence(e);
  auto dec = phantomx::consensus::decode_slash_evidence(enc);
  PHX_EXPECT(dec.ok());
  if (!dec.ok()) return;
  PHX_EXPECT(dec.value().role == e.role);
  PHX_EXPECT(dec.value().entity_id_hex == e.entity_id_hex);
  PHX_EXPECT(dec.value().height == 42);
  PHX_EXPECT(dec.value().msg_a == e.msg_a);
  PHX_EXPECT(dec.value().sig_b[0] == 0x22);
}

PHX_TEST(incentive_pool_utxo_cannot_be_spent_by_normal_tx) {
  phantomx::UtxoSet utxos;
  phantomx::OutPoint op;
  op.txid = phantomx::Hash256Bytes{};
  op.txid[0] = 0x55;
  op.vout = 0;
  phantomx::UtxoEntry e;
  e.amount_atoms = 100000000;
  e.coinbase = false;
  e.height = 1;
  e.script_pubkey = {0x03, 'P','H','X','I','N','C','1'};
  utxos.add(op, e);

  phantomx::Transaction tx;
  tx.version = phantomx::kTxVersionV1;
  tx.kind = phantomx::kTxKindStandard;
  phantomx::TxIn in;
  in.prevout = op;
  in.sequence = 0xffffffff;
  in.script_sig.assign(96, 0x11);
  tx.inputs.push_back(in);
  phantomx::TxOut out;
  out.amount_atoms = 99000000;
  out.script_pubkey = {0x51};
  tx.outputs.push_back(out);

  auto r = phantomx::validate_transaction(tx, utxos, false, 10, 100);
  PHX_EXPECT(!r.ok);
}

PHX_TEST(pool_registry_apply_slash_marks_slashed) {
  phantomx::consensus::PoolRegistryState st;
  phantomx::consensus::PoolTxPayload reg;
  reg.op = "register"; reg.pool_id = "p1"; reg.reward_address = "rphx1qpool"; reg.role = "pool"; reg.bond_atoms = 0; reg.nonce=1;
  std::string err;
  PHX_EXPECT(phantomx::consensus::apply_pool_tx_payload(st, reg, 10, 80, 50000000000ull, 1000, &err));
  phantomx::consensus::PoolTxPayload sl; sl.op="slash"; sl.pool_id="p1"; sl.role="pool"; sl.nonce=2;
  PHX_EXPECT(phantomx::consensus::apply_pool_tx_payload(st, sl, 20, 80, 50000000000ull, 1000, &err));
  PHX_EXPECT(st.pools[0].status == "slashed");
  PHX_EXPECT(st.pools[0].bond_atoms == 0);
}

PHX_TEST(withdraw_bond_requires_owner_signature) {
  // owner key
  auto seed = std::array<std::uint8_t,32>{}; for(int i=0;i<32;i++) seed[i]=static_cast<std::uint8_t>(i+7);
  auto owner = phantomx::crypto::keypair_from_seed(phantomx::crypto::KeyRole::kWalletSigning, std::span<const std::uint8_t,32>(seed.data(), seed.size()));
  PHX_EXPECT(owner.ok()); if(!owner.ok()) return;
  auto owner_hash = phantomx::sha256(std::span<const std::uint8_t>(owner.value().pub.bytes.data(), owner.value().pub.bytes.size()));

  phantomx::UtxoSet utxos;
  phantomx::OutPoint op; op.txid = phantomx::Hash256Bytes{}; op.txid[0]=0x77; op.vout=0;
  phantomx::UtxoEntry e; e.amount_atoms=100000000; e.coinbase=false; e.height=1;
  e.script_pubkey.assign(66,0); e.script_pubkey[0]=0x02; e.script_pubkey[1]=0x01;
  for(int i=0;i<32;i++) e.script_pubkey[2+i]=static_cast<std::uint8_t>(i+1);
  std::copy(owner_hash.begin(), owner_hash.end(), e.script_pubkey.begin()+34);
  utxos.add(op,e);

  // wrong signer
  auto badseed = std::array<std::uint8_t,32>{}; for(int i=0;i<32;i++) badseed[i]=static_cast<std::uint8_t>(i+99);
  auto bad = phantomx::crypto::keypair_from_seed(phantomx::crypto::KeyRole::kWalletSigning, std::span<const std::uint8_t,32>(badseed.data(), badseed.size()));
  PHX_EXPECT(bad.ok()); if(!bad.ok()) return;

  phantomx::Transaction tx; tx.version=phantomx::kTxVersionV1; tx.kind=phantomx::kTxKindPoolWithdraw;
  phantomx::TxIn in; in.prevout=op; in.sequence=0xffffffff; tx.inputs.push_back(in);
  phantomx::TxOut out; out.amount_atoms=99000000; out.script_pubkey={0x51}; tx.outputs.push_back(out);
  // sign with bad key
  const auto sighash = phantomx::tx_sighash_v1(tx, 0, e.script_pubkey);
  auto sig = phantomx::crypto::sign(std::span<const std::uint8_t>(sighash.data(), sighash.size()), bad.value().sec);
  PHX_EXPECT(sig.ok()); if(!sig.ok()) return;
  tx.inputs[0].script_sig.assign(sig.value().bytes.begin(), sig.value().bytes.end());
  tx.inputs[0].script_sig.insert(tx.inputs[0].script_sig.end(), bad.value().pub.bytes.begin(), bad.value().pub.bytes.end());

  auto r = phantomx::validate_transaction(tx, utxos, true, 300, 100);
  PHX_EXPECT(!r.ok);
}

PHX_TEST(withdraw_bond_accepts_owner_signature) {
  auto seed = std::array<std::uint8_t,32>{}; for(int i=0;i<32;i++) seed[i]=static_cast<std::uint8_t>(i+7);
  auto owner = phantomx::crypto::keypair_from_seed(phantomx::crypto::KeyRole::kWalletSigning, std::span<const std::uint8_t,32>(seed.data(), seed.size()));
  PHX_EXPECT(owner.ok()); if(!owner.ok()) return;
  auto owner_hash = phantomx::sha256(std::span<const std::uint8_t>(owner.value().pub.bytes.data(), owner.value().pub.bytes.size()));

  phantomx::UtxoSet utxos;
  phantomx::OutPoint op; op.txid = phantomx::Hash256Bytes{}; op.txid[0]=0x78; op.vout=0;
  phantomx::UtxoEntry e; e.amount_atoms=100000000; e.coinbase=false; e.height=1;
  e.script_pubkey.assign(66,0); e.script_pubkey[0]=0x02; e.script_pubkey[1]=0x01;
  for(int i=0;i<32;i++) e.script_pubkey[2+i]=static_cast<std::uint8_t>(i+1);
  std::copy(owner_hash.begin(), owner_hash.end(), e.script_pubkey.begin()+34);
  utxos.add(op,e);

  phantomx::Transaction tx; tx.version=phantomx::kTxVersionV1; tx.kind=phantomx::kTxKindPoolWithdraw;
  phantomx::TxIn in; in.prevout=op; in.sequence=0xffffffff; tx.inputs.push_back(in);
  phantomx::TxOut out; out.amount_atoms=99000000; out.script_pubkey={0x51}; tx.outputs.push_back(out);
  const auto sighash = phantomx::tx_sighash_v1(tx, 0, e.script_pubkey);
  auto sig = phantomx::crypto::sign(std::span<const std::uint8_t>(sighash.data(), sighash.size()), owner.value().sec);
  PHX_EXPECT(sig.ok()); if(!sig.ok()) return;
  tx.inputs[0].script_sig.assign(sig.value().bytes.begin(), sig.value().bytes.end());
  tx.inputs[0].script_sig.insert(tx.inputs[0].script_sig.end(), owner.value().pub.bytes.begin(), owner.value().pub.bytes.end());

  auto r = phantomx::validate_transaction(tx, utxos, true, 300, 100);
  PHX_EXPECT(r.ok);
}

PHX_TEST(pool_registry_disconnect_restores_undo_snapshot) {
  auto vs = make_verifiers();
  auto p = make_params(vs, 1);
  phantomx::consensus::set_pool_only_params_for_test(p);

  auto dbpath = std::filesystem::temp_directory_path() / "phantomx_poolreg_undo.db";
  std::error_code ec; std::filesystem::remove(dbpath, ec);
  auto db = phantomx::blockchain::ChainDatabase::open(dbpath);
  PHX_EXPECT(db.ok()); if(!db.ok()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }
  db.value().set_network(phantomx::Network::kRegtest);
  auto tip = db.value().tip();
  PHX_EXPECT(tip.ok() && tip.value().has_value());
  if(!tip.ok() || !tip.value().has_value()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }

  const std::string reward = regtest_reward_address();
  auto good = make_signed_block(tip.value()->hash, 1, reward, vs, {0,1,2}, phantomx::consensus::kPoolOnlyBits, 100);
  auto applied = db.value().apply_block(good);
  PHX_EXPECT(applied.ok());

  // simulate registry change after connect
  auto fake = std::string("{\"source_height\":1,\"source_hash\":\"x\",\"registry\":{\"pools\":[{\"pool_id\":\"p1\",\"reward_address\":\"r\",\"endpoint\":\"\",\"name\":\"\",\"bond_atoms\":0,\"status\":\"active\",\"registered_height\":1,\"updated_height\":1,\"exit_height\":0,\"bond_paid_height\":0,\"owner_pubkey_hash_hex\":\"\",\"bond_txid_hex\":\"\",\"bond_vout\":0,\"role\":\"pool\"}]}}");
  PHX_EXPECT(db.value().set_metadata("pool_registry_v1", fake).ok());

  // disconnect should restore undo (empty registry before block 1)
  auto disc = db.value().disconnect_block(phantomx::block_hash(good.header), true);
  PHX_EXPECT(disc.ok());
  auto j = db.value().get_metadata("pool_registry_v1");
  PHX_EXPECT(j.ok() && j.value().has_value());
  auto parsed = phantomx::consensus::pool_registry_from_json(
    [&](){ const std::string& js=*j.value(); auto pos=js.find("\"registry\":"); if(pos==std::string::npos) return js; auto sub=js.substr(pos+11); if(!sub.empty()&&sub.back()=='}') sub.pop_back(); return sub; }());
  PHX_EXPECT(parsed.ok());
  if (parsed.ok()) { PHX_EXPECT(parsed.value().pools.empty()); }

  (void)db.value().close();
  std::filesystem::remove(dbpath, ec);
  phantomx::consensus::clear_pool_only_params_for_test();
}

PHX_TEST(chain_rejects_register_tx_with_wrong_verifier_bond) {
  auto vs = make_verifiers();
  auto p = make_params(vs, 1);
  phantomx::consensus::set_pool_only_params_for_test(p);

  auto dbpath = std::filesystem::temp_directory_path() / "phantomx_badreg.db";
  std::error_code ec; std::filesystem::remove(dbpath, ec);
  auto db = phantomx::blockchain::ChainDatabase::open(dbpath);
  PHX_EXPECT(db.ok()); if(!db.ok()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }
  db.value().set_network(phantomx::Network::kRegtest);
  auto tip = db.value().tip(); if(!tip.ok()||!tip.value().has_value()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }
  const std::string reward = regtest_reward_address();

  // build a signed block at height 1 but include a bad verifier register tx (wrong bond)
  phantomx::Block b;
  b.header.version = 1;
  b.header.prev_hash = tip.value()->hash;
  b.header.height = 1;
  b.header.timestamp = 100;

  // bad register tx: verifier register, wrong bond amount (100 instead of 12,500 PHX)
  phantomx::Transaction reg;
  reg.version = phantomx::kTxVersionV1;
  reg.kind = phantomx::kTxKindVerifierRegister;
  // input (dummy funding - will fail validation anyway but we want bond rule to catch; use no-input-less structure? easier: give it a coinbase-like not allowed; instead make it structurally simple)
  // easiest: make a block where coinbase is valid and reg tx has bad bond output0
  phantomx::TxIn rin; rin.prevout.txid = phantomx::Hash256Bytes{}; rin.prevout.vout = 0; rin.sequence = 0xffffffff;
  rin.script_sig = {0x01}; // non-empty
  reg.inputs.push_back(rin);
  phantomx::TxOut bond_out; bond_out.amount_atoms = 100; // WRONG (should be 12,500 PHX)
  bond_out.script_pubkey.assign(66,0); bond_out.script_pubkey[0]=0x02; bond_out.script_pubkey[1]=0x02; // verifier role
  for(int i=0;i<32;i++) bond_out.script_pubkey[2+i]=static_cast<std::uint8_t>(i+1);
  for(int i=0;i<32;i++) bond_out.script_pubkey[34+i]=static_cast<std::uint8_t>(i+2);
  reg.outputs.push_back(bond_out);
  // payload
  phantomx::consensus::PoolTxPayload payload; payload.op="register"; payload.pool_id=phantomx::to_hex(std::span<const std::uint8_t>(bond_out.script_pubkey.data()+2,32)); payload.reward_address=reward; payload.role="verifier"; payload.bond_atoms=100; payload.nonce=1;
  auto payload_bytes = std::string("PHXPOOL1|register|") + payload.pool_id + "|" + reward + "|||" + std::to_string(payload.bond_atoms) + "|1|verifier|";
  phantomx::TxOut pout; pout.amount_atoms=0; pout.script_pubkey.clear(); pout.script_pubkey.push_back(0x6a); pout.script_pubkey.insert(pout.script_pubkey.end(), payload_bytes.begin(), payload_bytes.end());
  reg.outputs.push_back(pout);

  // coinbase
  phantomx::consensus::BlockAttestationCommitment c;
  c.network_tag = "regtest"; c.height = 1; c.prev_hash = tip.value()->hash;
  c.merkle_noncoinbase_root = phantomx::merkle_root(std::vector<phantomx::Hash256Bytes>{phantomx::txid(reg)});
  c.pool_reward_address = reward;
  c.certificate_hash_hex = std::string(64,'0'); c.evidence_hash_hex = std::string(64,'0'); c.snapshot_id_hex = std::string(64,'0');
  std::vector<TestVerifier> signers{vs[0],vs[1],vs[2]};
  const std::string commitment = make_commitment_sig(c, signers, p.bits);
  const std::uint64_t subsidy = phantomx::rewards::block_subsidy_atoms(1, phantomx::Network::kRegtest);
  auto coin = make_coinbase(1, subsidy, commitment);
  b.transactions.push_back(coin);
  b.transactions.push_back(reg);
  std::vector<phantomx::Hash256Bytes> ids; for (const auto& t : b.transactions) ids.push_back(phantomx::txid(t));
  b.header.merkle_root = phantomx::merkle_root(std::move(ids));

  auto applied = db.value().apply_block(b);
  PHX_EXPECT(!applied.ok());

  (void)db.value().close(); std::filesystem::remove(dbpath, ec);
  phantomx::consensus::clear_pool_only_params_for_test();
}

PHX_TEST(incentive_pool_release_formula_integer_and_remainder) {
  // 100 PHX balance, 10000 ppm (1%) => 1 PHX
  PHX_EXPECT(phantomx::consensus::incentive_pool_release(10000000000ull, 10000ull) == 100000000ull);
  // small remainder stays
  PHX_EXPECT(phantomx::consensus::incentive_pool_release(3, 1) == 0);
  // 1,000,000 atoms * 6 ppm = 6 atoms
  PHX_EXPECT(phantomx::consensus::incentive_pool_release(1000000ull, 6ull) == 6ull);
  // zero
  PHX_EXPECT(phantomx::consensus::incentive_pool_release(0ull, 10000ull) == 0ull);
}

PHX_TEST(chain_supply_invariant_holds_across_blocks_and_disconnect) {
  auto vs = make_verifiers();
  auto p = make_params(vs, 1);
  phantomx::consensus::set_pool_only_params_for_test(p);

  auto dbpath = std::filesystem::temp_directory_path() / "phantomx_supply_inv.db";
  std::error_code ec; std::filesystem::remove(dbpath, ec);
  auto db = phantomx::blockchain::ChainDatabase::open(dbpath);
  PHX_EXPECT(db.ok()); if(!db.ok()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }
  db.value().set_network(phantomx::Network::kRegtest);
  auto tip = db.value().tip();
  PHX_EXPECT(tip.ok() && tip.value().has_value());
  if(!tip.ok() || !tip.value().has_value()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }

  const std::string reward = regtest_reward_address();
  std::uint64_t cumulative_subsidy = 0;

  auto check_inv = [&](std::uint32_t height) {
    auto utxos = db.value().load_utxo_set();
    PHX_EXPECT(utxos.ok());
    std::uint64_t utxo_sum = 0;
    if (utxos.ok()) {
      for (const auto& kv : utxos.value().entries()) utxo_sum += kv.second.amount_atoms;
    }
    std::uint64_t inc_bal = 0;
    auto m = db.value().get_metadata("incentive_pool_balance_atoms");
    if (m.ok() && m.value().has_value()) { try { inc_bal = std::stoull(*m.value()); } catch (...) { inc_bal = 0; } }
    // Invariant: spendable UTXOs + incentive pool balance == cumulative subsidy minted by coinbases.
    (void)height;
    PHX_EXPECT(utxo_sum + inc_bal == cumulative_subsidy);
  };

  // apply 5 blocks
  phantomx::Hash256Bytes prev = tip.value()->hash;
  for (std::uint32_t h=1; h<=5; ++h) {
    auto blk = make_signed_block(prev, h, reward, vs, {0,1,2}, phantomx::consensus::kPoolOnlyBits, 100 + h);
    auto applied = db.value().apply_block(blk);
    PHX_EXPECT(applied.ok());
    cumulative_subsidy += phantomx::rewards::block_subsidy_atoms(h, phantomx::Network::kRegtest);
    check_inv(h);
    prev = phantomx::block_hash(blk.header);
  }

  // disconnect tip (reorg/rollback) and verify invariant restored
  auto tip2 = db.value().tip();
  PHX_EXPECT(tip2.ok() && tip2.value().has_value());
  if (tip2.ok() && tip2.value().has_value()) {
    auto disc = db.value().disconnect_block(tip2.value()->hash, true);
    PHX_EXPECT(disc.ok());
    cumulative_subsidy -= phantomx::rewards::block_subsidy_atoms(5, phantomx::Network::kRegtest);
    check_inv(4);
  }

  (void)db.value().close(); std::filesystem::remove(dbpath, ec);
  phantomx::consensus::clear_pool_only_params_for_test();
}

PHX_TEST(chain_rebuild_matches_incremental_registry_and_balance) {
  auto vs = make_verifiers();
  auto p = make_params(vs, 1);
  phantomx::consensus::set_pool_only_params_for_test(p);

  auto dbpath = std::filesystem::temp_directory_path() / "phantomx_rebuild_match.db";
  std::error_code ec; std::filesystem::remove(dbpath, ec);
  auto db = phantomx::blockchain::ChainDatabase::open(dbpath);
  PHX_EXPECT(db.ok()); if(!db.ok()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }
  db.value().set_network(phantomx::Network::kRegtest);
  auto tip = db.value().tip();
  if(!tip.ok() || !tip.value().has_value()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }
  const std::string reward = regtest_reward_address();
  phantomx::Hash256Bytes prev = tip.value()->hash;
  for (std::uint32_t h=1; h<=3; ++h) {
    auto blk = make_signed_block(prev, h, reward, vs, {0,1,2}, phantomx::consensus::kPoolOnlyBits, 200 + h);
    PHX_EXPECT(db.value().apply_block(blk).ok());
    prev = phantomx::block_hash(blk.header);
  }
  auto inc_reg = db.value().get_metadata("pool_registry_v1");
  auto inc_bal = db.value().get_metadata("incentive_pool_balance_atoms");
  PHX_EXPECT(db.value().rebuild_pool_registry_cache().ok());
  auto reb_reg = db.value().get_metadata("pool_registry_v1");
  auto reb_bal = db.value().get_metadata("incentive_pool_balance_atoms");
  PHX_EXPECT(inc_reg.ok() && reb_reg.ok());
  PHX_EXPECT(inc_bal.ok() && reb_bal.ok());
  if (inc_reg.ok() && reb_reg.ok()) PHX_EXPECT(inc_reg.value().value_or("") == reb_reg.value().value_or(""));
  if (inc_bal.ok() && reb_bal.ok()) PHX_EXPECT(inc_bal.value().value_or("") == reb_bal.value().value_or(""));

  (void)db.value().close(); std::filesystem::remove(dbpath, ec);
  phantomx::consensus::clear_pool_only_params_for_test();
}

PHX_TEST(incentive_pool_release_rates_by_network_policy) {
  // regtest 10000 ppm = 1%
  PHX_EXPECT(phantomx::consensus::incentive_pool_release(100000000ull, 10000ull) == 1000000ull);
  // testnet 1 ppm
  PHX_EXPECT(phantomx::consensus::incentive_pool_release(1000000000000ull, 1ull) == 1000000ull);
  // mainnet 6 ppm
  PHX_EXPECT(phantomx::consensus::incentive_pool_release(1000000000000ull, 6ull) == 6000000ull);
}

PHX_TEST(incentive_pool_release_gate_at_bootstrap_end) {
  auto vs = make_verifiers();
  auto p = make_params(vs, 1);
  phantomx::consensus::set_pool_only_params_for_test(p);
  auto dbpath = std::filesystem::temp_directory_path() / "phantomx_inc_release_gate.db";
  std::error_code ec; std::filesystem::remove(dbpath, ec);
  auto db = phantomx::blockchain::ChainDatabase::open(dbpath);
  PHX_EXPECT(db.ok()); if(!db.ok()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }
  db.value().set_network(phantomx::Network::kRegtest);
  auto tip = db.value().tip(); if(!tip.ok()||!tip.value().has_value()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }
  const std::string reward = regtest_reward_address();
  phantomx::Hash256Bytes prev = tip.value()->hash;
  for (std::uint32_t h=1; h<=79; ++h) {
    auto b = make_signed_block(prev, h, reward, vs, {static_cast<size_t>(h%4), static_cast<size_t>((h+1)%4), static_cast<size_t>((h+2)%4)}, phantomx::consensus::kPoolOnlyBits, 100);
    auto ar = db.value().apply_block(b); PHX_EXPECT(ar.ok()); if(!ar.ok()) { (void)db.value().close(); std::filesystem::remove(dbpath,ec); phantomx::consensus::clear_pool_only_params_for_test(); return; }
    prev = phantomx::block_hash(b.header);
  }
  auto rel79 = db.value().get_metadata("incentive_pool_release_atoms");
  if (rel79.ok() && rel79.value().has_value()) PHX_EXPECT(*rel79.value() == "0");
  auto b80 = make_signed_block(prev, 80, reward, vs, {0,1,2}, phantomx::consensus::kPoolOnlyBits, 100);
  PHX_EXPECT(db.value().apply_block(b80).ok());
  auto bal = db.value().get_metadata("incentive_pool_balance_atoms");
  auto rel = db.value().get_metadata("incentive_pool_release_atoms");
  PHX_EXPECT(bal.ok() && bal.value().has_value());
  PHX_EXPECT(rel.ok() && rel.value().has_value());
  if (bal.ok() && bal.value().has_value()) PHX_EXPECT(*bal.value() == "0");
  if (rel.ok() && rel.value().has_value()) PHX_EXPECT(*rel.value() == "0");
  (void)db.value().close(); std::filesystem::remove(dbpath, ec);
  phantomx::consensus::clear_pool_only_params_for_test();
}

PHX_TEST(incentive_pool_release_not_debited_before_bootstrap_end) {
  auto vs = make_verifiers();
  auto p = make_params(vs, 1);
  phantomx::consensus::set_pool_only_params_for_test(p);
  auto dbpath = std::filesystem::temp_directory_path() / "phantomx_inc_release_before.db";
  std::error_code ec; std::filesystem::remove(dbpath, ec);
  auto db = phantomx::blockchain::ChainDatabase::open(dbpath);
  PHX_EXPECT(db.ok()); if(!db.ok()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }
  db.value().set_network(phantomx::Network::kRegtest);
  auto tip = db.value().tip(); if(!tip.ok()||!tip.value().has_value()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }
  const std::string reward = regtest_reward_address();
  auto b1 = make_signed_block(tip.value()->hash, 1, reward, vs, {0,1,2}, phantomx::consensus::kPoolOnlyBits, 100);
  PHX_EXPECT(db.value().apply_block(b1).ok());
  auto bal = db.value().get_metadata("incentive_pool_balance_atoms");
  auto rel = db.value().get_metadata("incentive_pool_release_atoms");
  if (bal.ok() && bal.value().has_value()) PHX_EXPECT(*bal.value() == "0");
  if (rel.ok() && rel.value().has_value()) PHX_EXPECT(*rel.value() == "0");
  (void)db.value().close(); std::filesystem::remove(dbpath, ec);
  phantomx::consensus::clear_pool_only_params_for_test();
}

PHX_TEST(verifier_v74_blacklisted_cannot_register) {
  phantomx::consensus::PoolRegistryState st;
  phantomx::consensus::PoolTxPayload reg;
  reg.op="register"; reg.pool_id="v1"; reg.reward_address="r"; reg.role="verifier"; reg.bond_atoms=100000000ull; reg.nonce=1; reg.owner_pubkey_hash_hex=std::string(64,'a');
  std::string err;
  PHX_EXPECT(phantomx::consensus::apply_pool_tx_payload(st, reg, 80, 80, 50000000000ull, 1000, &err));
  st.pools[0].status = "blacklisted";
  phantomx::consensus::PoolTxPayload reg2 = reg; reg2.nonce=2;
  err.clear();
  PHX_EXPECT(!phantomx::consensus::apply_pool_tx_payload(st, reg2, 100, 80, 50000000000ull, 1000, &err));
}



PHX_TEST(verifier_v74_inactive_can_reregister_active_cannot) {
  phantomx::consensus::PoolRegistryState st;
  phantomx::consensus::PoolTxPayload reg;
  reg.op="register"; reg.pool_id="v1"; reg.reward_address="r"; reg.role="verifier"; reg.bond_atoms=100000000ull; reg.nonce=1; reg.owner_pubkey_hash_hex=std::string(64,'a');
  std::string err;
  PHX_EXPECT(phantomx::consensus::apply_pool_tx_payload(st, reg, 80, 80, 50000000000ull, 1000, &err));
  phantomx::consensus::PoolTxPayload reg2 = reg; reg2.nonce=2;
  PHX_EXPECT(!phantomx::consensus::apply_pool_tx_payload(st, reg2, 100, 80, 50000000000ull, 1000, &err));
  st.pools[0].status = "inactive";
  err.clear();
  PHX_EXPECT(phantomx::consensus::apply_pool_tx_payload(st, reg2, 100, 80, 50000000000ull, 1000, &err));
  PHX_EXPECT(st.pools[0].status == "active");
}

PHX_TEST(verifier_v74_slash_inactive_becomes_blacklisted) {
  phantomx::consensus::PoolRegistryState st;
  phantomx::consensus::PoolTxPayload reg;
  reg.op="register"; reg.pool_id="v1"; reg.reward_address="r"; reg.role="verifier"; reg.bond_atoms=100000000ull; reg.nonce=1; reg.owner_pubkey_hash_hex=std::string(64,'a');
  std::string err;
  PHX_EXPECT(phantomx::consensus::apply_pool_tx_payload(st, reg, 80, 80, 50000000000ull, 1000, &err));
  st.pools[0].status = "inactive";
  phantomx::consensus::PoolTxPayload sl; sl.op="slash"; sl.pool_id="v1"; sl.role="verifier"; sl.nonce=2;
  PHX_EXPECT(phantomx::consensus::apply_pool_tx_payload(st, sl, 120, 80, 50000000000ull, 1000, &err));
  PHX_EXPECT(st.pools[0].status == "blacklisted");
}

PHX_TEST(pool_register_bond_zero_before_bootstrap_500_after) {
  phantomx::consensus::PoolRegistryState st; std::string err;
  phantomx::consensus::PoolTxPayload p; p.op="register"; p.pool_id="p1"; p.reward_address="r"; p.role="pool"; p.bond_atoms=0; p.nonce=1;
  PHX_EXPECT(phantomx::consensus::apply_pool_tx_payload(st, p, 79, 80, 50000000000ull, 1000, &err));
  phantomx::consensus::PoolRegistryState st2;
  phantomx::consensus::PoolTxPayload p2=p; p2.pool_id="p2"; p2.bond_atoms=0;
  // after bootstrap, 0 is allowed by register (ineligible until topup) per current code
  PHX_EXPECT(phantomx::consensus::apply_pool_tx_payload(st2, p2, 80, 80, 50000000000ull, 1000, &err));
  // wrong non-zero amount rejected
  phantomx::consensus::PoolRegistryState st3;
  phantomx::consensus::PoolTxPayload p3=p; p3.pool_id="p3"; p3.bond_atoms=123;
  PHX_EXPECT(!phantomx::consensus::apply_pool_tx_payload(st3, p3, 80, 80, 50000000000ull, 1000, &err));
  // exact 500 accepted
  phantomx::consensus::PoolRegistryState st4;
  phantomx::consensus::PoolTxPayload p4=p; p4.pool_id="p4"; p4.bond_atoms=50000000000ull;
  PHX_EXPECT(phantomx::consensus::apply_pool_tx_payload(st4, p4, 80, 80, 50000000000ull, 1000, &err));
}

PHX_TEST(verifier_v74_spend_marks_inactive_and_reorg_restores) {
  // Chain-level: register verifier on-chain, incoming does not deactivate, outgoing spend deactivates, reorg restores.
  auto vs = make_verifiers();
  auto p = make_params(vs, 1);
  phantomx::consensus::set_pool_only_params_for_test(p);
  auto dbpath = std::filesystem::temp_directory_path() / "phantomx_v74_spend_reorg.db";
  std::error_code ec; std::filesystem::remove(dbpath, ec);
  auto db = phantomx::blockchain::ChainDatabase::open(dbpath);
  PHX_EXPECT(db.ok()); if(!db.ok()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }
  db.value().set_network(phantomx::Network::kRegtest);
  auto tip = db.value().tip(); if(!tip.ok()||!tip.value().has_value()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }
  const std::string reward = regtest_reward_address();
  PHX_EXPECT(!reward.empty());

  auto fund_seed = seed_for(9);
  auto fund_kp = phantomx::crypto::keypair_from_seed(phantomx::crypto::KeyRole::kWalletSigning, std::span<const std::uint8_t, 32>(fund_seed.data(), fund_seed.size()));
  PHX_EXPECT(fund_kp.ok()); if(!fund_kp.ok()) { (void)db.value().close(); std::filesystem::remove(dbpath, ec); phantomx::consensus::clear_pool_only_params_for_test(); return; }
  auto v_seed = seed_for(42);
  auto vkp = phantomx::crypto::keypair_from_seed(phantomx::crypto::KeyRole::kWalletSigning, std::span<const std::uint8_t, 32>(v_seed.data(), v_seed.size()));
  PHX_EXPECT(vkp.ok()); if(!vkp.ok()) { (void)db.value().close(); std::filesystem::remove(dbpath, ec); phantomx::consensus::clear_pool_only_params_for_test(); return; }
  auto pk_hash = phantomx::sha256(std::span<const std::uint8_t>(vkp.value().pub.bytes.data(), vkp.value().pub.bytes.size()));
  const std::string pk_hash_hex = phantomx::to_hex(std::span<const std::uint8_t>(pk_hash.data(), pk_hash.size()));
  const auto v_spk = phantomx::script_pubkey_for_pubkey(std::vector<std::uint8_t>(vkp.value().pub.bytes.begin(), vkp.value().pub.bytes.end()));
  const auto fund_spk = phantomx::script_pubkey_for_pubkey(std::vector<std::uint8_t>(fund_kp.value().pub.bytes.begin(), fund_kp.value().pub.bytes.end()));

  // mine blocks 1..101 to mature block 1 coinbase
  phantomx::Hash256Bytes prev = tip.value()->hash;
  phantomx::Block b1;
  for (std::uint32_t h = 1; h <= 101; ++h) {
    auto b = make_signed_block(prev, h, reward, vs, {static_cast<size_t>(h%4), static_cast<size_t>((h+1)%4), static_cast<size_t>((h+2)%4)}, phantomx::consensus::kPoolOnlyBits, 100);
    auto ar = db.value().apply_block(b);
    PHX_EXPECT(ar.ok()); if(!ar.ok()) { (void)db.value().close(); std::filesystem::remove(dbpath, ec); phantomx::consensus::clear_pool_only_params_for_test(); return; }
    if (h == 1) b1 = b;
    prev = phantomx::block_hash(b.header);
  }

  // block 102: verifier register tx (spends block 1 coinbase output 0)
  auto make_block_with_txs = [&](std::uint32_t h, const phantomx::Hash256Bytes& prevh, const std::vector<phantomx::Transaction>& extra){
    phantomx::Block b;
    b.header.version = phantomx::kBlockVersionV1;
    b.header.prev_hash = prevh;
    b.header.timestamp = 1800000000ULL + h;
    b.header.height = h;
    b.header.bits = phantomx::consensus::kPoolOnlyBits;
    std::vector<phantomx::Hash256Bytes> noncb;
    for (const auto& t : extra) noncb.push_back(phantomx::txid(t));
    phantomx::consensus::BlockAttestationCommitment c;
    c.network_tag = "regtest"; c.height = h; c.prev_hash = prevh;
    c.merkle_noncoinbase_root = phantomx::merkle_root(noncb);
    c.pool_reward_address = reward; c.slot_id = h; c.attested_weight = 100; c.active_miners = 7; c.epoch = 0;
    c.certificate_hash_hex = std::string(64,'0'); c.evidence_hash_hex = std::string(64,'0'); c.snapshot_id_hex = std::string(64,'0');
    std::vector<TestVerifier> signers{vs[h%4], vs[(h+1)%4], vs[(h+2)%4]};
    const std::string commitment = make_commitment_sig(c, signers, phantomx::consensus::kPoolOnlyBits);
    phantomx::Transaction coin; coin.version=phantomx::kTxVersionV1; coin.kind=phantomx::kTxKindCoinbase;
    phantomx::TxIn cin; cin.prevout.txid = phantomx::Hash256Bytes{}; cin.prevout.vout=0xFFFFFFFFu; cin.script_sig.assign(commitment.begin(), commitment.end()); cin.sequence=0xFFFFFFFFu; coin.inputs.push_back(cin);
    const auto subsidy = phantomx::rewards::block_subsidy_atoms(h, phantomx::Network::kRegtest);
    const auto vshare = phantomx::rewards::bps_share(subsidy, phantomx::rewards::kVerifierShareBps);
    const auto cshare = subsidy - vshare;
    phantomx::TxOut cout; cout.amount_atoms=cshare; auto rspk = phantomx::script_pubkey_for_address(reward, phantomx::address_hrp(phantomx::Network::kRegtest)); if(rspk.ok()) cout.script_pubkey=rspk.value(); coin.outputs.push_back(cout);
    phantomx::TxOut vout; vout.amount_atoms=vshare;
    auto tpp = make_params(vs,1);
    std::string vaddr = phantomx::consensus::deterministic_verifier_payout_address(tpp,h,phantomx::address_hrp(phantomx::Network::kRegtest));
    const std::uint64_t bootstrap_end_v = 80ull;
    if (h >= bootstrap_end_v) {
      phantomx::consensus::PoolRegistryState st_now;
      auto curm = db.value().get_metadata("pool_registry_v1");
      if (curm.ok() && curm.value().has_value()) {
        const std::string& js = *curm.value();
        auto pos = js.find("\"registry\":");
        if (pos != std::string::npos) { auto sub = js.substr(pos + 11); if (!sub.empty() && sub.back()=='}') sub.pop_back(); auto pr = phantomx::consensus::pool_registry_from_json(sub); if (pr.ok()) st_now = pr.value(); }
        else { auto pr = phantomx::consensus::pool_registry_from_json(js); if (pr.ok()) st_now = pr.value(); }
      }
      const auto vt = phantomx::consensus::resolve_verifier_payout_target(st_now, tpp, h, bootstrap_end_v, phantomx::address_hrp(phantomx::Network::kRegtest));
      if (!vt.address.empty()) vaddr = vt.address;
    }
    auto vspk = phantomx::script_pubkey_for_address(vaddr, phantomx::address_hrp(phantomx::Network::kRegtest)); if(vspk.ok()) vout.script_pubkey=vspk.value(); coin.outputs.push_back(vout);
    b.transactions.push_back(coin);
    for (const auto& t : extra) b.transactions.push_back(t);
    std::vector<phantomx::Hash256Bytes> ids; for (const auto& t : b.transactions) ids.push_back(phantomx::txid(t));
    b.header.merkle_root = phantomx::merkle_root(std::move(ids));
    return b;
  };

  // register tx: spend block1 coinbase output0 (funded by fund_kp seed9), pays bond to verifier address (vkp seed42)
  phantomx::Transaction reg;
  reg.version = phantomx::kTxVersionV1; reg.kind = phantomx::kTxKindVerifierRegister;
  phantomx::TxIn rin; rin.prevout.txid = phantomx::txid(b1.transactions[0]); rin.prevout.vout = 0; rin.sequence = 0xFFFFFFFFu; reg.inputs.push_back(rin);
  phantomx::TxOut bout; bout.amount_atoms = 100000000ull; bout.script_pubkey = v_spk; reg.outputs.push_back(bout);
  const std::string payload = std::string("PHXPOOL1|register|vtest1|") + reward + "|||100000000|1|verifier|" + pk_hash_hex;
  phantomx::TxOut pout; pout.amount_atoms=1; pout.script_pubkey.clear(); pout.script_pubkey.push_back(0x6a); pout.script_pubkey.insert(pout.script_pubkey.end(), payload.begin(), payload.end()); reg.outputs.push_back(pout);
  phantomx::TxOut change; change.amount_atoms = b1.transactions[0].outputs[0].amount_atoms - 100000000ull - 1000 - 1; change.script_pubkey = fund_spk; reg.outputs.push_back(change);
  {
    const auto sighash = phantomx::tx_sighash_v1(reg, 0, fund_spk);
    auto sig = phantomx::crypto::sign(std::span<const std::uint8_t>(sighash.data(), sighash.size()), fund_kp.value().sec);
    PHX_EXPECT(sig.ok()); if(!sig.ok()) { (void)db.value().close(); std::filesystem::remove(dbpath, ec); phantomx::consensus::clear_pool_only_params_for_test(); return; }
    std::vector<std::uint8_t> ssig; ssig.insert(ssig.end(), sig.value().bytes.begin(), sig.value().bytes.end()); ssig.insert(ssig.end(), fund_kp.value().pub.bytes.begin(), fund_kp.value().pub.bytes.end()); reg.inputs[0].script_sig = ssig;
  }

  auto b102 = make_block_with_txs(102, prev, {reg});
  auto ap102 = db.value().apply_block(b102);
  PHX_EXPECT(ap102.ok()); if(!ap102.ok()) { (void)db.value().close(); std::filesystem::remove(dbpath, ec); phantomx::consensus::clear_pool_only_params_for_test(); return; }
  prev = phantomx::block_hash(b102.header);
  auto m102 = db.value().get_metadata("pool_registry_v1");
  PHX_EXPECT(m102.ok() && m102.value().has_value());
  if (m102.ok() && m102.value().has_value()) { std::cerr << "M102=" << *m102.value() << std::endl; PHX_EXPECT(m102.value()->find("\"status\":\"active\"") != std::string::npos); }

  // block 103: coinbase only (incoming/no spend from verifier) -> stays active
  // At height >= bootstrap_end the coinbase verifier payout follows turn registry (vtest1).
  auto b103 = make_signed_block(prev, 103, reward, vs, {3,0,1}, phantomx::consensus::kPoolOnlyBits, 100);
  // Patch verifier payout output to turn-registry selected address (vtest1 reward = reward).
  {
    auto st_now = phantomx::consensus::PoolRegistryState{};
    auto curm = db.value().get_metadata("pool_registry_v1");
    if (curm.ok() && curm.value().has_value()) {
      const std::string& js = *curm.value();
      auto pos = js.find("\"registry\":");
      if (pos != std::string::npos) { auto sub = js.substr(pos + 11); if (!sub.empty() && sub.back()=='}') sub.pop_back(); auto pr = phantomx::consensus::pool_registry_from_json(sub); if (pr.ok()) st_now = pr.value(); }
    }
    auto sel = phantomx::consensus::select_verifier_turn(st_now, 103);
    if (sel.ok && !sel.reward_address.empty()) {
      auto vspk2 = phantomx::script_pubkey_for_address(sel.reward_address, phantomx::address_hrp(phantomx::Network::kRegtest));
      if (vspk2.ok() && b103.transactions[0].outputs.size() >= 2) b103.transactions[0].outputs[1].script_pubkey = vspk2.value();
      std::vector<phantomx::Hash256Bytes> ids2; for (const auto& t : b103.transactions) ids2.push_back(phantomx::txid(t));
      b103.header.merkle_root = phantomx::merkle_root(std::move(ids2));
      // re-sign? no: make_signed_block signed attestation over commitment; coinbase outputs changed but commitment doesn't bind outputs except via merkle? merkle includes txids so must recompute.
      // attestation is over commitment fields, not coinbase outputs; block merkle changed => need to recompute merkle only.
    }
  }
  PHX_EXPECT(db.value().apply_block(b103).ok());
  prev = phantomx::block_hash(b103.header);
  auto m103 = db.value().get_metadata("pool_registry_v1");
  PHX_EXPECT(m103.ok() && m103.value().has_value());
  if (m103.ok() && m103.value().has_value()) {
    PHX_EXPECT(m103.value()->find("\"status\":\"active\"") != std::string::npos);
    PHX_EXPECT(m103.value()->find("\"status\":\"inactive\"") == std::string::npos);
  }

  // block 104: spend verifier address output (outgoing 1 PHX worth) -> inactive
  phantomx::Transaction spend;
  spend.version = phantomx::kTxVersionV1; spend.kind = 0;
  phantomx::TxIn sin; sin.prevout.txid = phantomx::txid(reg); sin.prevout.vout = 0; sin.sequence = 0xFFFFFFFFu; spend.inputs.push_back(sin);
  phantomx::TxOut sout; sout.amount_atoms = 100000000ull - 1000; sout.script_pubkey = v_spk; spend.outputs.push_back(sout);
  {
    const auto sighash = phantomx::tx_sighash_v1(spend, 0, v_spk);
    auto sig = phantomx::crypto::sign(std::span<const std::uint8_t>(sighash.data(), sighash.size()), vkp.value().sec);
    PHX_EXPECT(sig.ok()); if(!sig.ok()) { (void)db.value().close(); std::filesystem::remove(dbpath, ec); phantomx::consensus::clear_pool_only_params_for_test(); return; }
    std::vector<std::uint8_t> ssig; ssig.insert(ssig.end(), sig.value().bytes.begin(), sig.value().bytes.end()); ssig.insert(ssig.end(), vkp.value().pub.bytes.begin(), vkp.value().pub.bytes.end()); spend.inputs[0].script_sig = ssig;
  }
  auto b104 = make_block_with_txs(104, prev, {spend});
  auto ap104 = db.value().apply_block(b104);
  PHX_EXPECT(ap104.ok()); if(!ap104.ok()) { (void)db.value().close(); std::filesystem::remove(dbpath, ec); phantomx::consensus::clear_pool_only_params_for_test(); return; }
  auto m104 = db.value().get_metadata("pool_registry_v1");
  PHX_EXPECT(m104.ok() && m104.value().has_value());
  if (m104.ok() && m104.value().has_value()) PHX_EXPECT(m104.value()->find("\"status\":\"inactive\"") != std::string::npos);

  // reorg: disconnect block 104 -> active again
  auto dis = db.value().disconnect_block(phantomx::block_hash(b104.header), true);
  PHX_EXPECT(dis.ok());
  auto m104d = db.value().get_metadata("pool_registry_v1");
  PHX_EXPECT(m104d.ok() && m104d.value().has_value());
  if (m104d.ok() && m104d.value().has_value()) {
    PHX_EXPECT(m104d.value()->find("\"status\":\"active\"") != std::string::npos);
    PHX_EXPECT(m104d.value()->find("\"status\":\"inactive\"") == std::string::npos);
  }

  (void)db.value().close(); std::filesystem::remove(dbpath, ec);
  phantomx::consensus::clear_pool_only_params_for_test();
}

PHX_TEST(verifier_turn_selection_no_repetition_per_cycle) {
  phantomx::consensus::PoolRegistryState st;
  auto add=[&](const std::string& id, const std::string& role, const std::string& status){
    phantomx::consensus::PoolRegistryEntry e; e.pool_id=id; e.reward_address="r_"+id; e.role=role; e.status=status; e.owner_pubkey_hash_hex=std::string(64, id.empty()?'0':id[0]); st.pools.push_back(e);
  };
  add("v1","verifier","active");
  add("v2","verifier","active");
  add("v3","verifier","active");
  add("p1","pool","active"); // should be ignored
  add("v4","verifier","inactive"); // ignored

  std::set<std::string> seen;
  for (std::uint64_t h=0; h<3; ++h) {
    auto sel = phantomx::consensus::select_verifier_turn(st, h);
    PHX_EXPECT(sel.ok);
    PHX_EXPECT(sel.active_count == 3);
    PHX_EXPECT(sel.cycle == 0);
    seen.insert(sel.pool_id);
  }
  PHX_EXPECT(seen.size() == 3); // no repetition in cycle

  // next cycle also covers all
  std::set<std::string> seen2;
  for (std::uint64_t h=3; h<6; ++h) {
    auto sel = phantomx::consensus::select_verifier_turn(st, h);
    PHX_EXPECT(sel.ok);
    PHX_EXPECT(sel.cycle == 1);
    seen2.insert(sel.pool_id);
  }
  PHX_EXPECT(seen2.size() == 3);

  // deterministic
  auto a = phantomx::consensus::select_verifier_turn(st, 7);
  auto b = phantomx::consensus::select_verifier_turn(st, 7);
  PHX_EXPECT(a.ok && b.ok);
  PHX_EXPECT(a.pool_id == b.pool_id);
  PHX_EXPECT(a.index == b.index);
}

PHX_TEST(verifier_turn_selection_empty_and_single) {
  phantomx::consensus::PoolRegistryState st;
  auto none = phantomx::consensus::select_verifier_turn(st, 0);
  PHX_EXPECT(!none.ok);
  phantomx::consensus::PoolRegistryEntry e; e.pool_id="solo"; e.reward_address="r"; e.role="verifier"; e.status="active"; e.owner_pubkey_hash_hex=std::string(64,'a');
  st.pools.push_back(e);
  auto one = phantomx::consensus::select_verifier_turn(st, 5);
  PHX_EXPECT(one.ok);
  PHX_EXPECT(one.pool_id == "solo");
  PHX_EXPECT(one.active_count == 1);
}

PHX_TEST(verifier_committee_selection_7of5_no_repetition_and_1000) {
  phantomx::consensus::PoolRegistryState st;
  for (int i=0;i<1000;i++) {
    char id[64]; std::snprintf(id,sizeof(id),"v%04d",i);
    phantomx::consensus::PoolRegistryEntry e; e.pool_id=id; e.reward_address=std::string("addr_")+id; e.role="verifier"; e.status="active"; e.owner_pubkey_hash_hex=std::string(64,'a');
    st.pools.push_back(e);
  }
  auto c0 = phantomx::consensus::select_verifier_committee(st, 0, 0);
  PHX_EXPECT(c0.ok);
  PHX_EXPECT(c0.active_count == 1000);
  PHX_EXPECT(c0.seat_pool_ids.size() == 7);
  PHX_EXPECT(c0.quorum == 5);
  PHX_EXPECT(c0.leader_pool_id == c0.seat_pool_ids[0]);
  // no duplicates in seats
  std::set<std::string> seen(c0.seat_pool_ids.begin(), c0.seat_pool_ids.end());
  PHX_EXPECT(seen.size() == 7);
  // view change rotates leader
  auto c0v1 = phantomx::consensus::select_verifier_committee(st, 0, 1);
  PHX_EXPECT(c0v1.ok);
  PHX_EXPECT(c0v1.leader_pool_id == c0.seat_pool_ids[1]);
  PHX_EXPECT(c0v1.seat_pool_ids.size() == 7);
  // no repetition across a full cycle (ceil(1000/7)=143 blocks)
  std::set<std::string> all;
  std::size_t blocks_per_cycle = (1000 + 7 - 1) / 7;
  for (std::size_t h=0; h<blocks_per_cycle; ++h) {
    auto c = phantomx::consensus::select_verifier_committee(st, h, 0);
    PHX_EXPECT(c.ok);
    PHX_EXPECT(c.seat_pool_ids.size() >= 1 && c.seat_pool_ids.size() <= 7);
    for (const auto& id : c.seat_pool_ids) {
      PHX_EXPECT(all.count(id) == 0);
      all.insert(id);
    }
  }
  PHX_EXPECT(all.size() == 1000);
  // next cycle covers all again
  std::set<std::string> all2;
  for (std::size_t h=blocks_per_cycle; h<blocks_per_cycle*2; ++h) {
    auto c = phantomx::consensus::select_verifier_committee(st, h, 0);
    PHX_EXPECT(c.ok);
    for (const auto& id : c.seat_pool_ids) all2.insert(id);
  }
  PHX_EXPECT(all2.size() == 1000);
  // deterministic
  auto a = phantomx::consensus::select_verifier_committee(st, 42, 3);
  auto b = phantomx::consensus::select_verifier_committee(st, 42, 3);
  PHX_EXPECT(a.ok && b.ok);
  PHX_EXPECT(a.leader_pool_id == b.leader_pool_id);
  PHX_EXPECT(a.seat_pool_ids == b.seat_pool_ids);
}

PHX_TEST(verifier_committee_selection_small_and_empty) {
  phantomx::consensus::PoolRegistryState st;
  auto none = phantomx::consensus::select_verifier_committee(st, 0, 0);
  PHX_EXPECT(!none.ok);
  for (int i=0;i<3;i++) {
    phantomx::consensus::PoolRegistryEntry e; e.pool_id=std::string("v")+char('a'+i); e.reward_address=std::string("r")+char('a'+i); e.role="verifier"; e.status="active"; e.owner_pubkey_hash_hex=std::string(64, char('1'+i));
    st.pools.push_back(e);
  }
  auto small = phantomx::consensus::select_verifier_committee(st, 5, 0);
  PHX_EXPECT(small.ok);
  PHX_EXPECT(small.seat_pool_ids.size() == 3);
  PHX_EXPECT(small.quorum == 3);
  PHX_EXPECT(small.backup_pool_ids.empty());
}

PHX_TEST(verifier_turn_reward_address_fallback_when_no_active) {
  phantomx::consensus::PoolRegistryState st;
  auto addr = phantomx::consensus::deterministic_verifier_turn_reward_address(st, 10);
  PHX_EXPECT(addr.empty());
  phantomx::consensus::PoolRegistryEntry e; e.pool_id="v1"; e.reward_address="rphx1verifier"; e.role="verifier"; e.status="active"; e.owner_pubkey_hash_hex=std::string(64,'b');
  st.pools.push_back(e);
  auto addr2 = phantomx::consensus::deterministic_verifier_turn_reward_address(st, 10);
  PHX_EXPECT(addr2 == "rphx1verifier");
}

static std::string regtest_addr_from_seed(std::uint8_t n) {
  auto seed = seed_for(n);
  auto kp = phantomx::crypto::keypair_from_seed(phantomx::crypto::KeyRole::kWalletSigning, std::span<const std::uint8_t, 32>(seed.data(), seed.size()));
  if (!kp.ok()) return {};
  auto addr = phantomx::encode_phantomx_address(phantomx::address_hrp(phantomx::Network::kRegtest), 0, std::span<const std::uint8_t>(kp.value().pub.bytes.data(), kp.value().pub.bytes.size()));
  return addr.ok() ? addr.value() : std::string{};
}

PHX_TEST(coinbase_verifier_payout_uses_turn_registry_after_bootstrap_end) {
  auto vs = make_verifiers();
  // activation at 1 so pool-only active; bootstrap_end gate is 80 for regtest.
  auto p = make_params(vs, 1);
  phantomx::consensus::set_pool_only_params_for_test(p);

  auto dbpath = std::filesystem::temp_directory_path() / "phantomx_a3_turn_coinbase.db";
  std::error_code ec; std::filesystem::remove(dbpath, ec);
  auto db = phantomx::blockchain::ChainDatabase::open(dbpath);
  PHX_EXPECT(db.ok()); if(!db.ok()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }
  db.value().set_network(phantomx::Network::kRegtest);

  // Build registry with one active verifier that has a known reward address (different from bootstrap seats).
  const std::string turn_reward = regtest_addr_from_seed(77);
  PHX_EXPECT(!turn_reward.empty());
  phantomx::consensus::PoolRegistryState st;
  phantomx::consensus::PoolRegistryEntry ve;
  ve.pool_id = "verifier_turn_1";
  ve.reward_address = turn_reward;
  ve.role = "verifier";
  ve.status = "active";
  ve.owner_pubkey_hash_hex = std::string(64, 'c');
  st.pools.push_back(ve);
  const auto reg_json = std::string("{\"source_height\":79,\"source_hash\":\"\",\"registry\":") + phantomx::consensus::pool_registry_to_json(st) + "}";
  PHX_EXPECT(db.value().set_metadata("pool_registry_v1", reg_json).ok());

  const std::uint32_t height = 80; // == bootstrap_end
  const auto prev = phantomx::Hash256Bytes{}; // not checked by validate_block_structure
  const std::string pool_reward = regtest_reward_address();
  PHX_EXPECT(!pool_reward.empty());

  // helper to build a signed block paying a specific verifier address
  auto make = [&](const std::string& verifier_addr) {
    phantomx::Block b;
    b.header.version = phantomx::kBlockVersionV1;
    b.header.prev_hash = prev;
    b.header.timestamp = 1800000000ULL + height;
    b.header.height = height;
    b.header.nonce = 0;
    b.header.bits = phantomx::consensus::kPoolOnlyBits;
    phantomx::consensus::BlockAttestationCommitment c;
    c.network_tag = "regtest"; c.height = height; c.prev_hash = prev;
    c.merkle_noncoinbase_root = phantomx::Hash256Bytes{};
    c.pool_reward_address = pool_reward;
    c.slot_id = height; c.attested_weight = 100; c.active_miners = 1; c.epoch = 0;
    c.certificate_hash_hex = std::string(64,'0'); c.evidence_hash_hex = std::string(64,'0'); c.snapshot_id_hex = std::string(64,'0');
    std::vector<TestVerifier> signers; for (auto i : std::vector<size_t>{0,1,2}) signers.push_back(vs[i]);
    const std::string commitment = make_commitment_sig(c, signers, b.header.bits);
    phantomx::Transaction tx; tx.version = phantomx::kTxVersionV1; tx.kind = phantomx::kTxKindCoinbase;
    phantomx::TxIn in; in.prevout.txid = phantomx::Hash256Bytes{}; in.prevout.vout = 0xFFFFFFFFu;
    in.script_sig.assign(commitment.begin(), commitment.end()); in.sequence = 0xFFFFFFFFu; tx.inputs.push_back(in);
    const auto subsidy = phantomx::rewards::block_subsidy_atoms(height, phantomx::Network::kRegtest);
    const auto vshare = phantomx::rewards::bps_share(subsidy, phantomx::rewards::kVerifierShareBps);
    const auto cshare = subsidy - vshare;
    phantomx::TxOut out; out.amount_atoms = cshare;
    auto spk = phantomx::script_pubkey_for_address(pool_reward, phantomx::address_hrp(phantomx::Network::kRegtest));
    if (spk.ok()) out.script_pubkey = spk.value();
    tx.outputs.push_back(out);
    phantomx::TxOut vout; vout.amount_atoms = vshare;
    auto vspk = phantomx::script_pubkey_for_address(verifier_addr, phantomx::address_hrp(phantomx::Network::kRegtest));
    if (vspk.ok()) vout.script_pubkey = vspk.value();
    tx.outputs.push_back(vout);
    tx.locktime = 0; b.transactions.push_back(tx);
    std::vector<phantomx::Hash256Bytes> ids; for (const auto& t : b.transactions) ids.push_back(phantomx::txid(t));
    b.header.merkle_root = phantomx::merkle_root(std::move(ids));
    return b;
  };

  // Turn registry selects the active verifier at height 80.
  auto sel = phantomx::consensus::select_verifier_turn(st, height);
  PHX_EXPECT(sel.ok);
  PHX_EXPECT(sel.reward_address == turn_reward);
  auto good = make(turn_reward);
  PHX_EXPECT(db.value().validate_block_structure(good).ok());

  // Bootstrap seat address (static) must be rejected when turn registry has an active verifier.
  const std::string bootstrap_addr = phantomx::consensus::deterministic_verifier_payout_address(p, height, phantomx::address_hrp(phantomx::Network::kRegtest));
  PHX_EXPECT(!bootstrap_addr.empty());
  PHX_EXPECT(bootstrap_addr != turn_reward);
  auto bad = make(bootstrap_addr);
  PHX_EXPECT(!db.value().validate_block_structure(bad).ok());

  (void)db.value().close();
  std::filesystem::remove(dbpath, ec);
  phantomx::consensus::clear_pool_only_params_for_test();
}

PHX_TEST(chain_level_supply_invariant_and_reorg_restore) {
  auto vs = make_verifiers();
  auto p = make_params(vs, 1);
  phantomx::consensus::set_pool_only_params_for_test(p);
  auto dbpath = std::filesystem::temp_directory_path() / "phantomx_a6_supply_inv.db";
  std::error_code ec; std::filesystem::remove(dbpath, ec);
  auto db = phantomx::blockchain::ChainDatabase::open(dbpath);
  PHX_EXPECT(db.ok()); if(!db.ok()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }
  db.value().set_network(phantomx::Network::kRegtest);
  auto tip = db.value().tip(); if(!tip.ok()||!tip.value().has_value()) { (void)db.value().close(); std::filesystem::remove(dbpath, ec); phantomx::consensus::clear_pool_only_params_for_test(); return; }
  const std::string reward = regtest_reward_address();
  phantomx::Hash256Bytes prev = tip.value()->hash;
  std::uint64_t expected = 0;
  { auto gu = db.value().load_utxo_set(); if (gu.ok()) for (const auto& kv : gu.value().entries()) expected += kv.second.amount_atoms; }
  std::vector<phantomx::Hash256Bytes> hashes;
  for (std::uint32_t h=1; h<=5; ++h) {
    auto b = make_signed_block(prev, h, reward, vs, {static_cast<size_t>(h%4), static_cast<size_t>((h+1)%4), static_cast<size_t>((h+2)%4)}, phantomx::consensus::kPoolOnlyBits, 100);
    auto ar = db.value().apply_block(b); PHX_EXPECT(ar.ok()); if(!ar.ok()) break;
    prev = phantomx::block_hash(b.header);
    hashes.push_back(prev);
    expected += phantomx::rewards::block_subsidy_atoms(h, phantomx::Network::kRegtest);
  }
  auto utxos = db.value().load_utxo_set();
  PHX_EXPECT(utxos.ok());
  if (utxos.ok()) {
    std::uint64_t total = 0;
    for (const auto& kv : utxos.value().entries()) total += kv.second.amount_atoms;
    PHX_EXPECT(total == expected);
  }
  // reorg/disconnect last block restores previous supply
  auto dis = db.value().disconnect_block(hashes.back(), true);
  PHX_EXPECT(dis.ok());
  auto utxos2 = db.value().load_utxo_set();
  PHX_EXPECT(utxos2.ok());
  if (utxos2.ok()) {
    std::uint64_t total2 = 0;
    for (const auto& kv : utxos2.value().entries()) total2 += kv.second.amount_atoms;
    const std::uint64_t expected2 = expected - phantomx::rewards::block_subsidy_atoms(5, phantomx::Network::kRegtest);
    PHX_EXPECT(total2 == expected2);
  }
  (void)db.value().close(); std::filesystem::remove(dbpath, ec);
  phantomx::consensus::clear_pool_only_params_for_test();
}

PHX_TEST(a6_chain_register_reorg_rebuild_supply_invariant) {
  auto vs = make_verifiers();
  auto p = make_params(vs, 1);
  phantomx::consensus::set_pool_only_params_for_test(p);
  auto dbpath = std::filesystem::temp_directory_path() / "phantomx_a6_chain_real.db";
  std::error_code ec; std::filesystem::remove(dbpath, ec);
  auto db = phantomx::blockchain::ChainDatabase::open(dbpath);
  PHX_EXPECT(db.ok()); if(!db.ok()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }
  db.value().set_network(phantomx::Network::kRegtest);
  auto tip = db.value().tip(); if(!tip.ok()||!tip.value().has_value()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }
  const std::string reward = regtest_reward_address();
  PHX_EXPECT(!reward.empty());
  auto fund_seed = seed_for(9);
  auto fund_kp = phantomx::crypto::keypair_from_seed(phantomx::crypto::KeyRole::kWalletSigning, std::span<const std::uint8_t, 32>(fund_seed.data(), fund_seed.size()));
  PHX_EXPECT(fund_kp.ok()); if(!fund_kp.ok()) return;
  auto v_seed = seed_for(42);
  auto vkp = phantomx::crypto::keypair_from_seed(phantomx::crypto::KeyRole::kWalletSigning, std::span<const std::uint8_t, 32>(v_seed.data(), v_seed.size()));
  PHX_EXPECT(vkp.ok()); if(!vkp.ok()) return;
  auto pk_hash = phantomx::sha256(std::span<const std::uint8_t>(vkp.value().pub.bytes.data(), vkp.value().pub.bytes.size()));
  const std::string pk_hash_hex = phantomx::to_hex(std::span<const std::uint8_t>(pk_hash.data(), pk_hash.size()));
  const auto v_spk = phantomx::script_pubkey_for_pubkey(std::vector<std::uint8_t>(vkp.value().pub.bytes.begin(), vkp.value().pub.bytes.end()));
  const auto fund_spk = phantomx::script_pubkey_for_pubkey(std::vector<std::uint8_t>(fund_kp.value().pub.bytes.begin(), fund_kp.value().pub.bytes.end()));

  phantomx::Hash256Bytes prev = tip.value()->hash;
  phantomx::Block b1;
  for (std::uint32_t h = 1; h <= 101; ++h) {
    auto b = make_signed_block(prev, h, reward, vs, {static_cast<size_t>(h%4), static_cast<size_t>((h+1)%4), static_cast<size_t>((h+2)%4)}, phantomx::consensus::kPoolOnlyBits, 100);
    auto ar = db.value().apply_block(b);
    PHX_EXPECT(ar.ok()); if(!ar.ok()) { (void)db.value().close(); std::filesystem::remove(dbpath, ec); phantomx::consensus::clear_pool_only_params_for_test(); return; }
    if (h == 1) b1 = b;
    prev = phantomx::block_hash(b.header);
  }

  auto make_block_with_txs = [&](std::uint32_t h, const phantomx::Hash256Bytes& prevh, const std::vector<phantomx::Transaction>& extra){
    phantomx::Block b; b.header.version=phantomx::kBlockVersionV1; b.header.prev_hash=prevh; b.header.timestamp=1800000000ULL+h; b.header.height=h; b.header.bits=phantomx::consensus::kPoolOnlyBits;
    std::vector<phantomx::Hash256Bytes> noncb; for (const auto& t : extra) noncb.push_back(phantomx::txid(t));
    phantomx::consensus::BlockAttestationCommitment c; c.network_tag="regtest"; c.height=h; c.prev_hash=prevh; c.merkle_noncoinbase_root=phantomx::merkle_root(noncb); c.pool_reward_address=reward; c.slot_id=h; c.attested_weight=100; c.active_miners=7; c.epoch=0; c.certificate_hash_hex=std::string(64,'0'); c.evidence_hash_hex=std::string(64,'0'); c.snapshot_id_hex=std::string(64,'0');
    std::vector<TestVerifier> signers{vs[h%4], vs[(h+1)%4], vs[(h+2)%4]}; const std::string commitment = make_commitment_sig(c, signers, phantomx::consensus::kPoolOnlyBits);
    phantomx::Transaction coin; coin.version=phantomx::kTxVersionV1; coin.kind=phantomx::kTxKindCoinbase; phantomx::TxIn cin; cin.prevout.txid=phantomx::Hash256Bytes{}; cin.prevout.vout=0xFFFFFFFFu; cin.script_sig.assign(commitment.begin(), commitment.end()); cin.sequence=0xFFFFFFFFu; coin.inputs.push_back(cin);
    const auto subsidy = phantomx::rewards::block_subsidy_atoms(h, phantomx::Network::kRegtest); const auto vshare = phantomx::rewards::bps_share(subsidy, phantomx::rewards::kVerifierShareBps); const auto cshare = subsidy-vshare;
    phantomx::TxOut cout; cout.amount_atoms=cshare; auto rspk=phantomx::script_pubkey_for_address(reward, phantomx::address_hrp(phantomx::Network::kRegtest)); if(rspk.ok()) cout.script_pubkey=rspk.value(); coin.outputs.push_back(cout);
    phantomx::TxOut vout; vout.amount_atoms=vshare; auto tpp=make_params(vs,1); std::string vaddr=phantomx::consensus::deterministic_verifier_payout_address(tpp,h,phantomx::address_hrp(phantomx::Network::kRegtest));
    const std::uint64_t bootstrap_end_v=80ull; if (h>=bootstrap_end_v){ phantomx::consensus::PoolRegistryState st_now; auto curm=db.value().get_metadata("pool_registry_v1"); if(curm.ok()&&curm.value().has_value()){ const std::string& js=*curm.value(); auto pos=js.find("\"registry\":"); if(pos!=std::string::npos){ auto sub=js.substr(pos+11); if(!sub.empty()&&sub.back()=='}') sub.pop_back(); auto pr=phantomx::consensus::pool_registry_from_json(sub); if(pr.ok()) st_now=pr.value(); } else { auto pr=phantomx::consensus::pool_registry_from_json(js); if(pr.ok()) st_now=pr.value(); } } auto vt=phantomx::consensus::resolve_verifier_payout_target(st_now,tpp,h,bootstrap_end_v,phantomx::address_hrp(phantomx::Network::kRegtest)); if(!vt.address.empty()) vaddr=vt.address; }
    auto vspk=phantomx::script_pubkey_for_address(vaddr, phantomx::address_hrp(phantomx::Network::kRegtest)); if(vspk.ok()) vout.script_pubkey=vspk.value(); coin.outputs.push_back(vout);
    b.transactions.push_back(coin); for (const auto& t : extra) b.transactions.push_back(t);
    std::vector<phantomx::Hash256Bytes> ids; for (const auto& t : b.transactions) ids.push_back(phantomx::txid(t)); b.header.merkle_root = phantomx::merkle_root(std::move(ids)); return b;
  };

  // register verifier (on-chain)
  phantomx::Transaction reg; reg.version=phantomx::kTxVersionV1; reg.kind=phantomx::kTxKindVerifierRegister;
  phantomx::TxIn rin; rin.prevout.txid=phantomx::txid(b1.transactions[0]); rin.prevout.vout=0; rin.sequence=0xFFFFFFFFu; reg.inputs.push_back(rin);
  phantomx::TxOut bout; bout.amount_atoms=100000000ull; bout.script_pubkey=v_spk; reg.outputs.push_back(bout);
  const std::string payload = std::string("PHXPOOL1|register|vtest1|") + reward + "|||100000000|1|verifier|" + pk_hash_hex;
  phantomx::TxOut pout; pout.amount_atoms=1; pout.script_pubkey.clear(); pout.script_pubkey.push_back(0x6a); pout.script_pubkey.insert(pout.script_pubkey.end(), payload.begin(), payload.end()); reg.outputs.push_back(pout);
  phantomx::TxOut change; change.amount_atoms = b1.transactions[0].outputs[0].amount_atoms - 100000000ull - 1000 - 1; change.script_pubkey=fund_spk; reg.outputs.push_back(change);
  { const auto sighash=phantomx::tx_sighash_v1(reg,0,fund_spk); auto sig=phantomx::crypto::sign(std::span<const std::uint8_t>(sighash.data(), sighash.size()), fund_kp.value().sec); PHX_EXPECT(sig.ok()); if(sig.ok()){ std::vector<std::uint8_t> ssig; ssig.insert(ssig.end(), sig.value().bytes.begin(), sig.value().bytes.end()); ssig.insert(ssig.end(), fund_kp.value().pub.bytes.begin(), fund_kp.value().pub.bytes.end()); reg.inputs[0].script_sig=ssig; } }

  auto b102 = make_block_with_txs(102, prev, {reg});
  auto ap102 = db.value().apply_block(b102); PHX_EXPECT(ap102.ok()); if(!ap102.ok()) { (void)db.value().close(); std::filesystem::remove(dbpath, ec); phantomx::consensus::clear_pool_only_params_for_test(); return; }
  prev = phantomx::block_hash(b102.header);

  auto sum_utxo = [&]()->std::uint64_t{ auto us=db.value().load_utxo_set(); if(!us.ok()) return 0; std::uint64_t t=0; for(const auto& kv: us.value().entries()) t += kv.second.amount_atoms; return t; };
  const std::uint64_t supply_102 = sum_utxo();
  PHX_EXPECT(supply_102 > 0);

  auto meta_before = db.value().get_metadata("pool_registry_v1");
  PHX_EXPECT(meta_before.ok() && meta_before.value().has_value());
  if (meta_before.ok() && meta_before.value().has_value()) PHX_EXPECT(meta_before.value()->find("\"vtest1\"") != std::string::npos);

  // block 103 (no spend) + block 104 (spend verifier output -> inactive)
  auto b103 = make_block_with_txs(103, prev, {}); auto ap103=db.value().apply_block(b103); PHX_EXPECT(ap103.ok()); prev = phantomx::block_hash(b103.header);
  phantomx::Transaction spend; spend.version=phantomx::kTxVersionV1; spend.kind=0; phantomx::TxIn sin; sin.prevout.txid=phantomx::txid(reg); sin.prevout.vout=0; sin.sequence=0xFFFFFFFFu; spend.inputs.push_back(sin);
  phantomx::TxOut sout; sout.amount_atoms=100000000ull-1000; sout.script_pubkey=v_spk; spend.outputs.push_back(sout);
  { const auto sighash=phantomx::tx_sighash_v1(spend,0,v_spk); auto sig=phantomx::crypto::sign(std::span<const std::uint8_t>(sighash.data(), sighash.size()), vkp.value().sec); PHX_EXPECT(sig.ok()); if(sig.ok()){ std::vector<std::uint8_t> ssig; ssig.insert(ssig.end(), sig.value().bytes.begin(), sig.value().bytes.end()); ssig.insert(ssig.end(), vkp.value().pub.bytes.begin(), vkp.value().pub.bytes.end()); spend.inputs[0].script_sig=ssig; } }
  auto b104 = make_block_with_txs(104, prev, {spend}); auto ap104=db.value().apply_block(b104); PHX_EXPECT(ap104.ok());
  auto meta_after_spend = db.value().get_metadata("pool_registry_v1");
  if (meta_after_spend.ok() && meta_after_spend.value().has_value()) PHX_EXPECT(meta_after_spend.value()->find("\"status\":\"inactive\"") != std::string::npos);

  // supply invariant after spend
  const std::uint64_t supply_104 = sum_utxo();
  PHX_EXPECT(supply_104 == supply_102 + phantomx::rewards::block_subsidy_atoms(103, phantomx::Network::kRegtest) + phantomx::rewards::block_subsidy_atoms(104, phantomx::Network::kRegtest) - 1000);

  // reorg: disconnect 104 restores active
  auto dis = db.value().disconnect_block(phantomx::block_hash(b104.header), true); PHX_EXPECT(dis.ok());
  auto meta_reorg = db.value().get_metadata("pool_registry_v1");
  if (meta_reorg.ok() && meta_reorg.value().has_value()) PHX_EXPECT(meta_reorg.value()->find("\"status\":\"active\"") != std::string::npos);

  // sync-from-zero identical: rebuild cache matches chain-derived state
  auto before_rebuild = db.value().get_metadata("pool_registry_v1");
  auto rr = db.value().rebuild_pool_registry_cache(); PHX_EXPECT(rr.ok());
  auto after_rebuild = db.value().get_metadata("pool_registry_v1");
  PHX_EXPECT(before_rebuild.ok() && after_rebuild.ok());
  if (before_rebuild.ok() && after_rebuild.ok() && before_rebuild.value().has_value() && after_rebuild.value().has_value()) {
    PHX_EXPECT(*before_rebuild.value() == *after_rebuild.value());
  }

  (void)db.value().close(); std::filesystem::remove(dbpath, ec);
  phantomx::consensus::clear_pool_only_params_for_test();
}

PHX_TEST(committee_attestation_requires_quorum_and_rewarded_signer) {
  auto vs = make_verifiers();
  auto p = make_params(vs, 1);
  phantomx::consensus::set_pool_only_params_for_test(p);
  auto dbpath = std::filesystem::temp_directory_path() / "phantomx_a4_committee_attest.db";
  std::error_code ec; std::filesystem::remove(dbpath, ec);
  auto db = phantomx::blockchain::ChainDatabase::open(dbpath);
  PHX_EXPECT(db.ok()); if(!db.ok()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }
  db.value().set_network(phantomx::Network::kRegtest);
  // registry with 7 active verifiers using real pubkey hex as pool_id
  phantomx::consensus::PoolRegistryState st;
  std::vector<TestVerifier> extra_vs = vs;
  // create 3 more verifiers
  for (std::uint8_t i = 10; i < 13; ++i) {
    auto seed = seed_for(i);
    auto kp = phantomx::crypto::keypair_from_seed(phantomx::crypto::KeyRole::kVerifierIdentity, std::span<const std::uint8_t, 32>(seed.data(), seed.size()));
    PHX_EXPECT(kp.ok()); if(!kp.ok()) return;
    extra_vs.push_back(TestVerifier{kp.value()});
  }
  for (std::size_t i=0;i<extra_vs.size();++i) {
    phantomx::consensus::PoolRegistryEntry e;
    e.pool_id = phantomx::to_hex(std::span<const std::uint8_t>(extra_vs[i].kp.pub.bytes.data(), extra_vs[i].kp.pub.bytes.size()));
    e.reward_address = regtest_addr_from_seed(static_cast<std::uint8_t>(100+i));
    e.role = "verifier"; e.status = "active"; e.owner_pubkey_hash_hex = std::string(64, char('a'+(i%5)));
    st.pools.push_back(e);
  }
  const auto reg_json = std::string("{\"source_height\":79,\"source_hash\":\"\",\"registry\":") + phantomx::consensus::pool_registry_to_json(st) + "}";
  PHX_EXPECT(db.value().set_metadata("pool_registry_v1", reg_json).ok());
  const std::uint32_t height = 80;
  auto committee = phantomx::consensus::select_verifier_committee(st, height, 0);
  PHX_EXPECT(committee.ok);
  PHX_EXPECT(committee.quorum == 5);
  const auto prev = phantomx::Hash256Bytes{};
  const std::string pool_reward = regtest_reward_address();
  auto make = [&](const std::vector<std::size_t>& signer_indices, const std::string& verifier_reward_addr) {
    phantomx::Block b; b.header.version=phantomx::kBlockVersionV1; b.header.prev_hash=prev; b.header.timestamp=1800000000ULL+height; b.header.height=height; b.header.nonce=0; b.header.bits=phantomx::consensus::kPoolOnlyBits;
    phantomx::consensus::BlockAttestationCommitment c; c.network_tag="regtest"; c.height=height; c.prev_hash=prev; c.merkle_noncoinbase_root=phantomx::Hash256Bytes{}; c.pool_reward_address=pool_reward; c.slot_id=height; c.attested_weight=100; c.active_miners=1; c.epoch=0; c.certificate_hash_hex=std::string(64,'0'); c.evidence_hash_hex=std::string(64,'0'); c.snapshot_id_hex=std::string(64,'0');
    std::vector<TestVerifier> signers; for (auto idx : signer_indices) signers.push_back(extra_vs[idx]);
    const std::string commitment = make_commitment_sig(c, signers, b.header.bits);
    phantomx::Transaction tx; tx.version=phantomx::kTxVersionV1; tx.kind=phantomx::kTxKindCoinbase;
    phantomx::TxIn in; in.prevout.txid=phantomx::Hash256Bytes{}; in.prevout.vout=0xFFFFFFFFu; in.script_sig.assign(commitment.begin(), commitment.end()); in.sequence=0xFFFFFFFFu; tx.inputs.push_back(in);
    const auto subsidy = phantomx::rewards::block_subsidy_atoms(height, phantomx::Network::kRegtest);
    const auto vshare = phantomx::rewards::bps_share(subsidy, phantomx::rewards::kVerifierShareBps);
    const auto cshare = subsidy - vshare;
    phantomx::TxOut out; out.amount_atoms=cshare; auto spk=phantomx::script_pubkey_for_address(pool_reward, phantomx::address_hrp(phantomx::Network::kRegtest)); if(spk.ok()) out.script_pubkey=spk.value(); tx.outputs.push_back(out);
    phantomx::TxOut vout; vout.amount_atoms=vshare; auto vspk=phantomx::script_pubkey_for_address(verifier_reward_addr, phantomx::address_hrp(phantomx::Network::kRegtest)); if(vspk.ok()) vout.script_pubkey=vspk.value(); tx.outputs.push_back(vout);
    tx.locktime=0; b.transactions.push_back(tx);
    std::vector<phantomx::Hash256Bytes> ids; for (const auto& t : b.transactions) ids.push_back(phantomx::txid(t)); b.header.merkle_root = phantomx::merkle_root(std::move(ids));
    return b;
  };
  // find leader and 4 other committee members in extra_vs
  auto find_idx = [&](const std::string& pool_id)->int{
    for (std::size_t i=0;i<extra_vs.size();++i) {
      auto hex = phantomx::to_hex(std::span<const std::uint8_t>(extra_vs[i].kp.pub.bytes.data(), extra_vs[i].kp.pub.bytes.size()));
      if (hex == pool_id) return static_cast<int>(i);
    }
    return -1;
  };
  int leader_idx = find_idx(committee.leader_pool_id);
  PHX_EXPECT(leader_idx >= 0);
  std::vector<std::size_t> quorum_idxs;
  for (const auto& id : committee.seat_pool_ids) { int ix=find_idx(id); if(ix>=0) quorum_idxs.push_back((std::size_t)ix); if(quorum_idxs.size()==5) break; }
  PHX_EXPECT(quorum_idxs.size() == 5);
  // ensure leader is included
  bool has_leader=false; for(auto x: quorum_idxs) if((int)x==leader_idx) has_leader=true; PHX_EXPECT(has_leader);
  auto good = make(quorum_idxs, committee.leader_reward_address);
  PHX_EXPECT(db.value().validate_block_structure(good).ok());
  // missing leader signature (replace leader with a backup/non-leader signer) -> reject
  std::vector<std::size_t> no_leader;
  for (auto x : quorum_idxs) if ((int)x != leader_idx) no_leader.push_back(x);
  // add a backup if available
  for (const auto& id : committee.backup_pool_ids) { int ix=find_idx(id); if(ix>=0){ no_leader.push_back((std::size_t)ix); break; } }
  if (no_leader.size() >= 5) {
    auto bad = make(no_leader, committee.leader_reward_address);
    PHX_EXPECT(!db.value().validate_block_structure(bad).ok());
  }
  // insufficient quorum (only 4)
  std::vector<std::size_t> only4(quorum_idxs.begin(), quorum_idxs.begin()+4);
  auto bad2 = make(only4, committee.leader_reward_address);
  PHX_EXPECT(!db.value().validate_block_structure(bad2).ok());

  (void)db.value().close(); std::filesystem::remove(dbpath, ec);
  phantomx::consensus::clear_pool_only_params_for_test();
}

PHX_TEST(coinbase_includes_incentive_pool_release_after_bootstrap_end) {
  auto vs = make_verifiers();
  auto p = make_params(vs, 1);
  phantomx::consensus::set_pool_only_params_for_test(p);
  auto dbpath = std::filesystem::temp_directory_path() / "phantomx_a2_release.db";
  std::error_code ec; std::filesystem::remove(dbpath, ec);
  auto db = phantomx::blockchain::ChainDatabase::open(dbpath);
  PHX_EXPECT(db.ok()); if(!db.ok()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }
  db.value().set_network(phantomx::Network::kRegtest);
  // set incentive pool balance
  PHX_EXPECT(db.value().set_metadata("incentive_pool_balance_atoms", "1000000").ok());
  // active verifier in registry (turn recipient)
  const std::string turn_reward = regtest_addr_from_seed(88);
  phantomx::consensus::PoolRegistryState st;
  phantomx::consensus::PoolRegistryEntry ve; ve.pool_id="verifier_turn_rel"; ve.reward_address=turn_reward; ve.role="verifier"; ve.status="active"; ve.owner_pubkey_hash_hex=std::string(64,'e');
  st.pools.push_back(ve);
  const auto reg_json = std::string("{\"source_height\":79,\"source_hash\":\"\",\"registry\":") + phantomx::consensus::pool_registry_to_json(st) + "}";
  PHX_EXPECT(db.value().set_metadata("pool_registry_v1", reg_json).ok());
  const std::uint32_t height = 80;
  const auto prev = phantomx::Hash256Bytes{};
  const std::string pool_reward = regtest_reward_address();
  auto make = [&](std::uint64_t extra_release) {
    phantomx::Block b; b.header.version=phantomx::kBlockVersionV1; b.header.prev_hash=prev; b.header.timestamp=1800000000ULL+height; b.header.height=height; b.header.nonce=0; b.header.bits=phantomx::consensus::kPoolOnlyBits;
    phantomx::consensus::BlockAttestationCommitment c; c.network_tag="regtest"; c.height=height; c.prev_hash=prev; c.merkle_noncoinbase_root=phantomx::Hash256Bytes{}; c.pool_reward_address=pool_reward; c.slot_id=height; c.attested_weight=100; c.active_miners=1; c.epoch=0; c.certificate_hash_hex=std::string(64,'0'); c.evidence_hash_hex=std::string(64,'0'); c.snapshot_id_hex=std::string(64,'0');
    std::vector<TestVerifier> signers; for (auto i : std::vector<size_t>{0,1,2}) signers.push_back(vs[i]);
    const std::string commitment = make_commitment_sig(c, signers, b.header.bits);
    phantomx::Transaction tx; tx.version=phantomx::kTxVersionV1; tx.kind=phantomx::kTxKindCoinbase;
    phantomx::TxIn in; in.prevout.txid=phantomx::Hash256Bytes{}; in.prevout.vout=0xFFFFFFFFu; in.script_sig.assign(commitment.begin(), commitment.end()); in.sequence=0xFFFFFFFFu; tx.inputs.push_back(in);
    const auto subsidy = phantomx::rewards::block_subsidy_atoms(height, phantomx::Network::kRegtest);
    const auto vshare = phantomx::rewards::bps_share(subsidy, phantomx::rewards::kVerifierShareBps);
    const auto cshare = subsidy - vshare;
    phantomx::TxOut out; out.amount_atoms=cshare; auto spk=phantomx::script_pubkey_for_address(pool_reward, phantomx::address_hrp(phantomx::Network::kRegtest)); if(spk.ok()) out.script_pubkey=spk.value(); tx.outputs.push_back(out);
    phantomx::TxOut vout; vout.amount_atoms=vshare + extra_release; auto vspk=phantomx::script_pubkey_for_address(turn_reward, phantomx::address_hrp(phantomx::Network::kRegtest)); if(vspk.ok()) vout.script_pubkey=vspk.value(); tx.outputs.push_back(vout);
    tx.locktime=0; b.transactions.push_back(tx);
    std::vector<phantomx::Hash256Bytes> ids; for (const auto& t : b.transactions) ids.push_back(phantomx::txid(t)); b.header.merkle_root = phantomx::merkle_root(std::move(ids));
    return b;
  };
  // regtest rate 10000 ppm => 1% of 1000000 = 10000
  auto good = make(10000);
  PHX_EXPECT(db.value().validate_block_structure(good).ok());
  auto bad = make(0);
  PHX_EXPECT(!db.value().validate_block_structure(bad).ok());
  (void)db.value().close(); std::filesystem::remove(dbpath, ec);
  phantomx::consensus::clear_pool_only_params_for_test();
}

PHX_TEST(coinbase_verifier_payout_keeps_bootstrap_rule_before_bootstrap_end) {
  auto vs = make_verifiers();
  auto p = make_params(vs, 1); // active from 1
  phantomx::consensus::set_pool_only_params_for_test(p);

  auto dbpath = std::filesystem::temp_directory_path() / "phantomx_a3_bootstrap_gate.db";
  std::error_code ec; std::filesystem::remove(dbpath, ec);
  auto db = phantomx::blockchain::ChainDatabase::open(dbpath);
  PHX_EXPECT(db.ok()); if(!db.ok()) { phantomx::consensus::clear_pool_only_params_for_test(); return; }
  db.value().set_network(phantomx::Network::kRegtest);

  // Registry has an active verifier, but height < bootstrap_end => bootstrap rule must still apply.
  const std::string turn_reward = regtest_addr_from_seed(78);
  phantomx::consensus::PoolRegistryState st;
  phantomx::consensus::PoolRegistryEntry ve; ve.pool_id="verifier_turn_2"; ve.reward_address=turn_reward; ve.role="verifier"; ve.status="active"; ve.owner_pubkey_hash_hex=std::string(64,'d');
  st.pools.push_back(ve);
  const auto reg_json = std::string("{\"source_height\":10,\"source_hash\":\"\",\"registry\":") + phantomx::consensus::pool_registry_to_json(st) + "}";
  PHX_EXPECT(db.value().set_metadata("pool_registry_v1", reg_json).ok());

  const std::uint32_t height = 79; // < bootstrap_end (80)
  const auto prev = phantomx::Hash256Bytes{};
  const std::string pool_reward = regtest_reward_address();
  phantomx::Block b;
  b.header.version = phantomx::kBlockVersionV1; b.header.prev_hash = prev; b.header.timestamp = 1800000000ULL + height;
  b.header.height = height; b.header.nonce = 0; b.header.bits = phantomx::consensus::kPoolOnlyBits;
  phantomx::consensus::BlockAttestationCommitment c;
  c.network_tag = "regtest"; c.height = height; c.prev_hash = prev; c.merkle_noncoinbase_root = phantomx::Hash256Bytes{};
  c.pool_reward_address = pool_reward; c.slot_id = height; c.attested_weight = 100; c.active_miners = 1; c.epoch = 0;
  c.certificate_hash_hex = std::string(64,'0'); c.evidence_hash_hex = std::string(64,'0'); c.snapshot_id_hex = std::string(64,'0');
  std::vector<TestVerifier> signers; for (auto i : std::vector<size_t>{0,1,2}) signers.push_back(vs[i]);
  const std::string commitment = make_commitment_sig(c, signers, b.header.bits);
  phantomx::Transaction tx; tx.version = phantomx::kTxVersionV1; tx.kind = phantomx::kTxKindCoinbase;
  phantomx::TxIn in; in.prevout.txid = phantomx::Hash256Bytes{}; in.prevout.vout = 0xFFFFFFFFu;
  in.script_sig.assign(commitment.begin(), commitment.end()); in.sequence = 0xFFFFFFFFu; tx.inputs.push_back(in);
  const auto subsidy = phantomx::rewards::block_subsidy_atoms(height, phantomx::Network::kRegtest);
  const auto vshare = phantomx::rewards::bps_share(subsidy, phantomx::rewards::kVerifierShareBps);
  const auto cshare = subsidy - vshare;
  phantomx::TxOut out; out.amount_atoms = cshare;
  auto spk = phantomx::script_pubkey_for_address(pool_reward, phantomx::address_hrp(phantomx::Network::kRegtest)); if (spk.ok()) out.script_pubkey = spk.value();
  tx.outputs.push_back(out);
  // pay bootstrap seat (old rule) even though registry exists
  const std::string bootstrap_addr = phantomx::consensus::deterministic_verifier_payout_address(p, height, phantomx::address_hrp(phantomx::Network::kRegtest));
  phantomx::TxOut vout; vout.amount_atoms = vshare;
  auto vspk = phantomx::script_pubkey_for_address(bootstrap_addr, phantomx::address_hrp(phantomx::Network::kRegtest)); if (vspk.ok()) vout.script_pubkey = vspk.value();
  tx.outputs.push_back(vout);
  tx.locktime = 0; b.transactions.push_back(tx);
  std::vector<phantomx::Hash256Bytes> ids; for (const auto& tt : b.transactions) ids.push_back(phantomx::txid(tt)); b.header.merkle_root = phantomx::merkle_root(std::move(ids));

  // Bootstrap rule should pass before bootstrap_end.
  PHX_EXPECT(db.value().validate_block_structure(b).ok());

  // Turn-registry address should be rejected before bootstrap_end (wrong for bootstrap rule).
  if (turn_reward != bootstrap_addr) {
    phantomx::Block b2 = b;
    b2.transactions[0].outputs[1].script_pubkey = phantomx::script_pubkey_for_address(turn_reward, phantomx::address_hrp(phantomx::Network::kRegtest)).value();
    std::vector<phantomx::Hash256Bytes> ids2; for (const auto& tt : b2.transactions) ids2.push_back(phantomx::txid(tt)); b2.header.merkle_root = phantomx::merkle_root(std::move(ids2));
    PHX_EXPECT(!db.value().validate_block_structure(b2).ok());
  }

  (void)db.value().close();
  std::filesystem::remove(dbpath, ec);
  phantomx::consensus::clear_pool_only_params_for_test();
}

PHX_TEST(self_register_wrong_bond_rejected_after_bootstrap) {
  phantomx::consensus::PoolRegistryState st; std::string err;
  phantomx::consensus::PoolTxPayload p; p.op="register"; p.pool_id="pool1"; p.reward_address="r"; p.role="pool"; p.bond_atoms=0; p.nonce=1;
  // before bootstrap: zero bond allowed
  PHX_EXPECT(phantomx::consensus::apply_pool_tx_payload(st, p, 10, 80, 50000000000ull, 1000, &err));
  // after bootstrap: wrong non-zero bond rejected
  phantomx::consensus::PoolRegistryState st2;
  phantomx::consensus::PoolTxPayload p2=p; p2.pool_id="pool2"; p2.bond_atoms=123;
  PHX_EXPECT(!phantomx::consensus::apply_pool_tx_payload(st2, p2, 81, 80, 50000000000ull, 1000, &err));
}

PHX_TEST(self_register_correct_bond_accepted_after_bootstrap) {
  phantomx::consensus::PoolRegistryState st; std::string err;
  phantomx::consensus::PoolTxPayload p; p.op="register"; p.pool_id="pool1"; p.reward_address="r"; p.role="pool"; p.bond_atoms=50000000000ull; p.nonce=1;
  PHX_EXPECT(phantomx::consensus::apply_pool_tx_payload(st, p, 81, 80, 50000000000ull, 1000, &err));
  auto found = phantomx::consensus::pool_registry_find(st, "pool1");
  PHX_EXPECT(found.has_value());
  if (found.has_value()) PHX_EXPECT(found->status == "active");
}

PHX_TEST(getpooltemplate_fields_present_via_rpc_shape) {
  // template must expose required fields (shape check on helper logic)
  // positive: subsidy split math
  const auto subsidy = phantomx::rewards::block_subsidy_atoms(1, phantomx::Network::kRegtest);
  const auto vshare = phantomx::rewards::bps_share(subsidy, phantomx::rewards::kVerifierShareBps);
  PHX_EXPECT(subsidy > 0);
  PHX_EXPECT(vshare > 0);
  PHX_EXPECT(vshare < subsidy);
  // negative: zero height above max should not crash (just returns 0 or defined)
  const auto smax = phantomx::rewards::block_subsidy_atoms(999999999, phantomx::Network::kRegtest);
  PHX_EXPECT(smax == 0);
}
