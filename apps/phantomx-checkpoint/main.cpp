#include <charconv>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include "phantomx/blockchain/chain.hpp"
#include "phantomx/blockchain/genesis.hpp"
#include "phantomx/consensus/checkpoint.hpp"
#include "phantomx/network/chainparams.hpp"

namespace {

phantomx::Network parse_network(const std::string& text) {
  if (text == "mainnet") return phantomx::Network::kMainnet;
  if (text == "testnet") return phantomx::Network::kTestnet;
  return phantomx::Network::kRegtest;
}

int verify_status(const std::filesystem::path& db_path,
                  const phantomx::consensus::CheckpointDescriptor& descriptor) {
  auto db = phantomx::blockchain::ChainDatabase::open(db_path);
  if (!db.ok()) {
    std::cerr << db.error().to_string() << "\n";
    return 1;
  }
  auto configured = db.value().configure_checkpoints(descriptor, true);
  if (!configured.ok()) {
    std::cerr << configured.error().to_string() << "\n";
    return 1;
  }
  auto status = db.value().checkpoint_status();
  if (!status.ok()) {
    std::cerr << status.error().to_string() << "\n";
    return 1;
  }
  auto encoded = phantomx::consensus::checkpoint_verification_to_json(status.value().last_verification);
  std::cout << "enabled=" << (status.value().enabled ? "true" : "false") << " "
            << "state=" << status.value().state << " "
            << "resync_required=" << (status.value().resync_required ? "true" : "false") << "\n";
  if (encoded.ok()) std::cout << encoded.value() << "\n";
  return status.value().resync_required || status.value().state != "validated" ? 1 : 0;
}

int verify_descriptor(const std::filesystem::path& db_path,
                       const std::filesystem::path& descriptor_path) {
  auto descriptor = phantomx::consensus::load_checkpoint_descriptor(descriptor_path);
  if (!descriptor.ok()) {
    std::cerr << descriptor.error().to_string() << "\n";
    return 1;
  }
  return verify_status(db_path, descriptor.value());
}

int verify_builtin(const std::filesystem::path& db_path,
                   const std::string& network_name) {
  const auto network = parse_network(network_name);
  const auto descriptor = phantomx::network::default_checkpoints(network);
  if (descriptor.checkpoints.empty()) {
    std::cerr << "no built-in checkpoint descriptor for network: " << network_name << "\n";
    return 1;
  }
  return verify_status(db_path, descriptor);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc >= 2 && std::string(argv[1]) == "--verify") {
    if (argc != 4) {
      std::cerr << "usage: phantomx-checkpoint --verify <chain.db> <descriptor.json>\n";
      return 2;
    }
    return verify_descriptor(argv[2], argv[3]);
  }
  if (argc >= 2 && std::string(argv[1]) == "--verify-builtin") {
    if (argc != 3 && argc != 4) {
      std::cerr << "usage: phantomx-checkpoint --verify-builtin <chain.db> [network]\n";
      return 2;
    }
    return verify_builtin(argv[2], argc == 4 ? argv[3] : "regtest");
  }
  if (argc < 4) {
    std::cerr << "usage: phantomx-checkpoint <chain.db> <network> <height> [height...]\n"
                 "       phantomx-checkpoint --verify-builtin <chain.db> [network]\n"
                 "       phantomx-checkpoint --verify <chain.db> <descriptor.json>\n";
    return 2;
  }
  const std::filesystem::path db_path = argv[1];
  const std::string network = argv[2];
  std::vector<std::uint32_t> heights;
  for (int i = 3; i < argc; ++i) {
    const std::string_view text = argv[i];
    std::uint32_t height = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), height);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) {
      std::cerr << "invalid height: " << text << "\n";
      return 2;
    }
    heights.push_back(height);
  }

  auto db = phantomx::blockchain::ChainDatabase::open(db_path);
  if (!db.ok()) {
    std::cerr << db.error().to_string() << "\n";
    return 1;
  }
  auto replay = db.value().replay_checkpoint_samples(heights);
  if (!replay.ok()) {
    std::cerr << replay.error().to_string() << "\n";
    return 1;
  }

  const auto genesis_timestamp = phantomx::genesis_block(parse_network(network)).header.timestamp;
  phantomx::consensus::CheckpointDescriptor descriptor;
  descriptor.network = network;
  for (const auto& sample : replay.value().samples) {
    phantomx::consensus::CheckpointEntry entry;
    entry.height = sample.height;
    entry.hash_serialized = sample.hash_serialized;
    entry.m_chain_tx_count = sample.tx_count;
    entry.blockhash = sample.blockhash;
    descriptor.checkpoints.push_back(std::move(entry));

    phantomx::consensus::ChainTxDataRow row;
    row.height = sample.height;
    row.timestamp = sample.timestamp;
    row.tx_count = sample.tx_count;
    const double elapsed_seconds = sample.timestamp > genesis_timestamp
                                       ? static_cast<double>(sample.timestamp - genesis_timestamp)
                                       : 1.0;
    row.tx_rate = static_cast<double>(sample.tx_count) / (elapsed_seconds / 3600.0);
    descriptor.chain_tx_data.push_back(std::move(row));
  }
  auto encoded = phantomx::consensus::checkpoint_descriptor_to_json(descriptor);
  if (!encoded.ok()) {
    std::cerr << encoded.error().to_string() << "\n";
    return 1;
  }
  std::cout << encoded.value() << "\n";
  return 0;
}
