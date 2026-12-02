#include <chrono>
#include <filesystem>
#include <string>

#include "../test_framework.hpp"
#include "phantomx/blockchain/chain.hpp"
#include "phantomx/blockchain/genesis.hpp"
#include "phantomx/consensus/checkpoint.hpp"
#include "phantomx/network/chainparams.hpp"
#include "phantomx/primitives/merkle.hpp"
#include "phantomx/utxo/commitment.hpp"

namespace {

std::filesystem::path checkpoint_tmp_db(const std::string& name) {
  auto p = std::filesystem::temp_directory_path() /
           ("phantomx-checkpoint-" + name + "-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".db");
  std::error_code ec;
  std::filesystem::remove(p, ec);
  std::filesystem::remove(p.string() + "-wal", ec);
  std::filesystem::remove(p.string() + "-shm", ec);
  return p;
}

phantomx::Block make_coinbase_block(std::uint32_t height, const phantomx::Hash256Bytes& prev) {
  phantomx::Block block;
  block.header.prev_hash = prev;
  block.header.timestamp = 1795965844ULL + height * 2ULL;
  block.header.height = height;
  block.header.nonce = height;
  block.header.bits = 0x207fffffu;

  phantomx::Transaction coinbase;
  coinbase.kind = phantomx::kTxKindCoinbase;
  phantomx::TxIn input;
  input.prevout.vout = 0xFFFFFFFFu;
  input.script_sig.push_back(static_cast<std::uint8_t>('c'));
  input.script_sig.push_back(static_cast<std::uint8_t>('b'));
  coinbase.inputs.push_back(input);
  phantomx::TxOut output;
  output.amount_atoms = static_cast<std::uint64_t>(height + 1) * 1000ULL;
  output.script_pubkey.push_back(static_cast<std::uint8_t>('o'));
  coinbase.outputs.push_back(output);
  block.transactions.push_back(coinbase);

  std::vector<phantomx::Hash256Bytes> txids;
  txids.push_back(phantomx::txid(coinbase));
  block.header.merkle_root = phantomx::merkle_root(std::move(txids));
  return block;
}

phantomx::consensus::CheckpointDescriptor descriptor_from_samples(
    const phantomx::consensus::CheckpointReplayResult& replay) {
  phantomx::consensus::CheckpointDescriptor descriptor;
  descriptor.network = "regtest";
  for (const auto& sample : replay.samples) {
    phantomx::consensus::CheckpointEntry entry;
    entry.height = sample.height;
    entry.hash_serialized = sample.hash_serialized;
    entry.m_chain_tx_count = sample.tx_count;
    entry.blockhash = sample.blockhash;
    descriptor.checkpoints.push_back(entry);

    phantomx::consensus::ChainTxDataRow row;
    row.height = sample.height;
    row.timestamp = sample.timestamp;
    row.tx_count = sample.tx_count;
    row.tx_rate = 0.0;
    descriptor.chain_tx_data.push_back(row);
  }
  return descriptor;
}

}  // namespace

PHX_TEST(checkpoint_valid_descriptor_validates) {
  auto path = checkpoint_tmp_db("valid");
  auto db = phantomx::blockchain::ChainDatabase::open(path);
  PHX_EXPECT(db.ok());
  auto genesis = phantomx::genesis_block(phantomx::Network::kRegtest);
  auto b1 = make_coinbase_block(1, phantomx::block_hash(genesis.header));
  PHX_EXPECT(db.value().apply_block(b1).ok());

  auto replay = db.value().replay_checkpoint_samples({1});
  PHX_EXPECT(replay.ok());
  if (!replay.ok() || replay.value().samples.empty()) { std::error_code ec; std::filesystem::remove(path, ec); return; }
  PHX_EXPECT_EQ(static_cast<long long>(replay.value().samples.size()), 1LL);
  auto descriptor = descriptor_from_samples(replay.value());

  auto configured = db.value().configure_checkpoints(descriptor, true);
  PHX_EXPECT(configured.ok());
  auto status = db.value().checkpoint_status();
  PHX_EXPECT(status.ok());
  PHX_EXPECT(status.value().enabled);
  PHX_EXPECT(!status.value().resync_required);
  PHX_EXPECT(status.value().state == "validated");
  PHX_EXPECT_EQ(static_cast<long long>(status.value().last_verification.observed.size()), 1LL);
  std::error_code ec; std::filesystem::remove(path, ec);
}

PHX_TEST(checkpoint_tampered_blockhash_forces_full_resync) {
  auto path = checkpoint_tmp_db("bad-blockhash");
  auto db = phantomx::blockchain::ChainDatabase::open(path);
  PHX_EXPECT(db.ok());
  auto genesis = phantomx::genesis_block(phantomx::Network::kRegtest);
  auto b1 = make_coinbase_block(1, phantomx::block_hash(genesis.header));
  PHX_EXPECT(db.value().apply_block(b1).ok());

  auto replay = db.value().replay_checkpoint_samples({1});
  PHX_EXPECT(replay.ok());
  if (!replay.ok() || replay.value().samples.empty()) { std::error_code ec; std::filesystem::remove(path, ec); return; }
  auto descriptor = descriptor_from_samples(replay.value());
  descriptor.checkpoints[0].blockhash = std::string(64, '0');

  auto configured = db.value().configure_checkpoints(descriptor, true);
  PHX_EXPECT(!configured.ok());
  auto status = db.value().checkpoint_status();
  PHX_EXPECT(status.ok());
  PHX_EXPECT(status.value().resync_required);
  PHX_EXPECT(status.value().state == "resync_required");
  auto tip = db.value().tip();
  PHX_EXPECT(tip.ok() && tip.value().has_value());
  PHX_EXPECT_EQ(static_cast<long long>(tip.value()->height), 0LL);
  PHX_EXPECT(!db.value().apply_block(b1).ok());

  PHX_EXPECT(db.value().close().ok());
  auto reopened = phantomx::blockchain::ChainDatabase::open(path);
  PHX_EXPECT(reopened.ok());
  auto persisted = reopened.value().resync_required();
  PHX_EXPECT(persisted.ok() && persisted.value());
  std::error_code ec; std::filesystem::remove(path, ec);
}

PHX_TEST(checkpoint_wrong_utxo_commitment_forces_full_resync) {
  auto path = checkpoint_tmp_db("bad-utxo");
  auto db = phantomx::blockchain::ChainDatabase::open(path);
  PHX_EXPECT(db.ok());
  auto genesis = phantomx::genesis_block(phantomx::Network::kRegtest);
  auto b1 = make_coinbase_block(1, phantomx::block_hash(genesis.header));
  PHX_EXPECT(db.value().apply_block(b1).ok());
  auto replay = db.value().replay_checkpoint_samples({1});
  PHX_EXPECT(replay.ok());
  auto descriptor = descriptor_from_samples(replay.value());
  descriptor.checkpoints[0].hash_serialized = std::string(64, 'f');
  PHX_EXPECT(!db.value().configure_checkpoints(descriptor, true).ok());
  auto status = db.value().checkpoint_status();
  PHX_EXPECT(status.ok() && status.value().resync_required);
  PHX_EXPECT(status.value().reason.find("hash_serialized") != std::string::npos);
  std::error_code ec; std::filesystem::remove(path, ec);
}

PHX_TEST(checkpoint_wrong_tx_count_forces_full_resync) {
  auto path = checkpoint_tmp_db("bad-txcount");
  auto db = phantomx::blockchain::ChainDatabase::open(path);
  PHX_EXPECT(db.ok());
  auto genesis = phantomx::genesis_block(phantomx::Network::kRegtest);
  auto b1 = make_coinbase_block(1, phantomx::block_hash(genesis.header));
  PHX_EXPECT(db.value().apply_block(b1).ok());
  auto replay = db.value().replay_checkpoint_samples({1});
  PHX_EXPECT(replay.ok());
  auto descriptor = descriptor_from_samples(replay.value());
  descriptor.checkpoints[0].m_chain_tx_count += 1;
  descriptor.chain_tx_data[0].tx_count += 1;
  PHX_EXPECT(!db.value().configure_checkpoints(descriptor, true).ok());
  auto status = db.value().checkpoint_status();
  PHX_EXPECT(status.ok() && status.value().resync_required);
  PHX_EXPECT(status.value().reason.find("m_chain_tx_count") != std::string::npos);
  std::error_code ec; std::filesystem::remove(path, ec);
}

PHX_TEST(checkpoint_pending_until_target_height) {
  auto path = checkpoint_tmp_db("pending");
  auto db = phantomx::blockchain::ChainDatabase::open(path);
  PHX_EXPECT(db.ok());
  auto genesis = phantomx::genesis_block(phantomx::Network::kRegtest);
  auto b1 = make_coinbase_block(1, phantomx::block_hash(genesis.header));
  auto b2 = make_coinbase_block(2, phantomx::block_hash(b1.header));
  PHX_EXPECT(db.value().apply_block(b1).ok());
  PHX_EXPECT(db.value().apply_block(b2).ok());

  auto replay = db.value().replay_checkpoint_samples({2});
  PHX_EXPECT(replay.ok());
  auto descriptor = descriptor_from_samples(replay.value());
  PHX_EXPECT(db.value().disconnect_block(phantomx::block_hash(b2.header)).ok());

  auto configured = db.value().configure_checkpoints(descriptor, true);
  PHX_EXPECT(configured.ok());
  auto status = db.value().checkpoint_status();
  PHX_EXPECT(status.ok());
  PHX_EXPECT(status.value().state == "pending");
  PHX_EXPECT(!status.value().resync_required);

  PHX_EXPECT(db.value().apply_block(b2).ok());
  status = db.value().checkpoint_status();
  PHX_EXPECT(status.ok());
  PHX_EXPECT(status.value().state == "validated");
  std::error_code ec; std::filesystem::remove(path, ec);
}

PHX_TEST(checkpoint_full_resync_clears_flag_after_revalidation) {
  auto path = checkpoint_tmp_db("full-resync");
  auto db = phantomx::blockchain::ChainDatabase::open(path);
  PHX_EXPECT(db.ok());
  auto genesis = phantomx::genesis_block(phantomx::Network::kRegtest);
  auto b1 = make_coinbase_block(1, phantomx::block_hash(genesis.header));
  auto b2 = make_coinbase_block(2, phantomx::block_hash(b1.header));
  PHX_EXPECT(db.value().apply_block(b1).ok());
  PHX_EXPECT(db.value().apply_block(b2).ok());

  auto replay = db.value().replay_checkpoint_samples({2});
  PHX_EXPECT(replay.ok());
  auto descriptor = descriptor_from_samples(replay.value());
  auto tampered = descriptor;
  tampered.checkpoints[0].blockhash = std::string(64, '0');
  PHX_EXPECT(!db.value().configure_checkpoints(tampered, true).ok());

  auto status = db.value().checkpoint_status();
  PHX_EXPECT(status.ok() && status.value().resync_required);
  auto tip = db.value().tip();
  PHX_EXPECT(tip.ok() && tip.value().has_value());
  PHX_EXPECT_EQ(static_cast<long long>(tip.value()->height), 0LL);
  auto stale = db.value().resync_allows_block(b2);
  PHX_EXPECT(stale.ok() && !stale.value());
  auto next = db.value().resync_allows_block(b1);
  PHX_EXPECT(next.ok() && next.value());

  // Correcting the trusted descriptor is allowed while the flag is pending;
  // the flag is cleared only after replay from genesis passes the checkpoint.
  PHX_EXPECT(db.value().configure_checkpoints(descriptor, true).ok());
  status = db.value().checkpoint_status();
  PHX_EXPECT(status.ok() && status.value().resync_required);
  PHX_EXPECT(status.value().state == "resync_required");

  PHX_EXPECT(db.value().apply_block(b1).ok());
  status = db.value().checkpoint_status();
  PHX_EXPECT(status.ok() && status.value().resync_required);

  PHX_EXPECT(db.value().apply_block(b2).ok());
  status = db.value().checkpoint_status();
  PHX_EXPECT(status.ok());
  PHX_EXPECT(!status.value().resync_required);
  PHX_EXPECT(status.value().state == "validated");
  std::error_code ec; std::filesystem::remove(path, ec);
}

PHX_TEST(checkpoint_chainparams_regtest_descriptor_is_built_in) {
  const auto regtest = phantomx::network::default_checkpoints(phantomx::Network::kRegtest);
  PHX_EXPECT(regtest.network == "regtest");
  PHX_EXPECT(regtest.checkpoints.size() == 3);
  PHX_EXPECT(regtest.checkpoints[0].height == 110);
  PHX_EXPECT(regtest.checkpoints[1].height == 200);
  PHX_EXPECT(regtest.checkpoints[2].height == 2000);
  PHX_EXPECT(regtest.checkpoints[2].blockhash ==
             "3034928805eb1dbd3c3bac3ab875e395e3da7b10e679acccb8c29a71e36234f8");
  PHX_EXPECT(regtest.checkpoints[2].hash_serialized ==
             "552293a78b7e90f35458a739b6d14df446317ea34ca58760a0af20f70bf8d33a");
  PHX_EXPECT(regtest.checkpoints[2].m_chain_tx_count == 2001);
  PHX_EXPECT(regtest.chain_tx_data.size() == 3);
  PHX_EXPECT(regtest.chain_tx_data[2].tx_count == 2001);
  PHX_EXPECT(regtest.chain_tx_data[2].timestamp == 1795975896ULL);

  const auto mainnet = phantomx::network::default_checkpoints(phantomx::Network::kMainnet);
  PHX_EXPECT(mainnet.network == "mainnet");
  PHX_EXPECT(mainnet.checkpoints.empty());
  const auto testnet = phantomx::network::default_checkpoints(phantomx::Network::kTestnet);
  PHX_EXPECT(testnet.network == "testnet");
  PHX_EXPECT(testnet.checkpoints.empty());
}

PHX_TEST(checkpoint_explicitly_disabled_descriptor_stays_disabled) {
  auto path = checkpoint_tmp_db("disabled");
  auto db = phantomx::blockchain::ChainDatabase::open(path);
  PHX_EXPECT(db.ok());
  auto genesis = phantomx::genesis_block(phantomx::Network::kRegtest);
  auto b1 = make_coinbase_block(1, phantomx::block_hash(genesis.header));
  PHX_EXPECT(db.value().apply_block(b1).ok());
  auto replay = db.value().replay_checkpoint_samples({1});
  PHX_EXPECT(replay.ok());
  auto descriptor = descriptor_from_samples(replay.value());
  descriptor.checkpoints[0].blockhash = std::string(64, '0');

  PHX_EXPECT(db.value().configure_checkpoints(descriptor, false).ok());
  auto status = db.value().checkpoint_status();
  PHX_EXPECT(status.ok());
  PHX_EXPECT(!status.value().enabled);
  PHX_EXPECT(!status.value().resync_required);
  PHX_EXPECT(status.value().state == "disabled");
  std::error_code ec; std::filesystem::remove(path, ec);
}

PHX_TEST(checkpoint_network_mismatch_is_config_error) {
  auto path = checkpoint_tmp_db("network");
  auto db = phantomx::blockchain::ChainDatabase::open(path);
  PHX_EXPECT(db.ok());
  auto replay = db.value().replay_checkpoint_samples({0});
  PHX_EXPECT(replay.ok());
  auto descriptor = descriptor_from_samples(replay.value());
  descriptor.network = "mainnet";
  auto configured = db.value().configure_checkpoints(descriptor, true);
  PHX_EXPECT(!configured.ok());
  auto required = db.value().resync_required();
  PHX_EXPECT(required.ok() && !required.value());
  std::error_code ec; std::filesystem::remove(path, ec);
}
