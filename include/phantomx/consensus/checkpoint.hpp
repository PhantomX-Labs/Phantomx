#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "phantomx/common/error.hpp"
#include "phantomx/utxo/utxo.hpp"

namespace phantomx::consensus {

// Bitcoin Core `m_assumeutxo_data`-shaped checkpoint sample. All values that
// cross RPC/config boundaries are strings or integers; the commitment and
// block hash are lowercase SHA-256d hex in normal byte order.
struct ChainTxDataRow {
  std::uint32_t height = 0;
  std::uint64_t timestamp = 0;
  std::uint64_t tx_count = 0;   // cumulative transactions through height
  double tx_rate = 0.0;         // informational average transactions/hour
};

struct CheckpointEntry {
  std::uint32_t height = 0;
  std::string hash_serialized;  // canonical UTXO-set commitment at height
  std::uint64_t m_chain_tx_count = 0;
  std::string blockhash;
};

struct CheckpointDescriptor {
  std::string network;
  std::vector<CheckpointEntry> checkpoints;
  std::vector<ChainTxDataRow> chain_tx_data;
};

struct CheckpointSample {
  std::uint32_t height = 0;
  std::uint64_t timestamp = 0;
  std::uint64_t tx_count = 0;
  std::string hash_serialized;
  std::string blockhash;
};

struct CheckpointReplayResult {
  std::vector<CheckpointSample> samples;
  UtxoSet utxos;
  std::uint64_t tx_count = 0;
};

struct CheckpointVerification {
  bool ok = false;
  std::string state = "disabled";
  std::string reason;
  std::vector<CheckpointSample> observed;
};

struct CheckpointStatus {
  bool enabled = false;
  bool resync_required = false;
  std::string state = "disabled";
  std::string reason;
  CheckpointDescriptor descriptor;
  CheckpointVerification last_verification;
};

[[nodiscard]] Result<CheckpointDescriptor> parse_checkpoint_descriptor(std::string_view json);
[[nodiscard]] Result<CheckpointDescriptor> load_checkpoint_descriptor(const std::filesystem::path& path);
[[nodiscard]] Result<std::string> checkpoint_descriptor_to_json(const CheckpointDescriptor& descriptor);
[[nodiscard]] Result<std::string> checkpoint_verification_to_json(const CheckpointVerification& verification);
[[nodiscard]] Result<CheckpointVerification> parse_checkpoint_verification(std::string_view json);

}  // namespace phantomx::consensus
