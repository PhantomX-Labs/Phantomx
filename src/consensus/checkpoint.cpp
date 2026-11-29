#include "phantomx/consensus/checkpoint.hpp"

#include <jansson.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <optional>
#include <set>
#include <sstream>
#include <string>

namespace phantomx::consensus {
namespace {

std::optional<std::uint64_t> json_u64(const json_t* value) {
  if (value == nullptr) return std::nullopt;
  if (json_is_integer(value)) {
    const auto n = json_integer_value(value);
    return n < 0 ? std::optional<std::uint64_t>{} : static_cast<std::uint64_t>(n);
  }
  if (json_is_real(value)) {
    const double n = json_real_value(value);
    if (n < 0) return std::nullopt;
    return static_cast<std::uint64_t>(n);
  }
  if (json_is_string(value)) {
    const std::string text = json_string_value(value);
    try {
      std::size_t used = 0;
      const auto n = std::stoull(text, &used);
      if (used != text.size()) return std::nullopt;
      return n;
    } catch (...) {
      return std::nullopt;
    }
  }
  return std::nullopt;
}

std::optional<double> json_double(const json_t* value) {
  if (value == nullptr) return std::nullopt;
  if (json_is_real(value)) return json_real_value(value);
  if (json_is_integer(value)) return static_cast<double>(json_integer_value(value));
  if (json_is_string(value)) {
    const std::string text = json_string_value(value);
    try {
      std::size_t used = 0;
      const double n = std::stod(text, &used);
      if (used != text.size()) return std::nullopt;
      return n;
    } catch (...) {
      return std::nullopt;
    }
  }
  return std::nullopt;
}

json_t* u64_json(std::uint64_t value) {
  if (value > static_cast<std::uint64_t>(std::numeric_limits<json_int_t>::max())) {
    return json_string(std::to_string(value).c_str());
  }
  return json_integer(static_cast<json_int_t>(value));
}

const char* str_or_empty(const json_t* object, const char* key) {
  const json_t* value = json_object_get(object, key);
  return json_is_string(value) ? json_string_value(value) : "";
}

bool is_hash_hex(const std::string& text) {
  if (text.size() != 64) return false;
  return std::all_of(text.begin(), text.end(), [](unsigned char c) { return std::isxdigit(c) != 0; });
}

}  // namespace

Result<CheckpointDescriptor> parse_checkpoint_descriptor(std::string_view json_text) {
  json_error_t error{};
  json_t* root = json_loadb(json_text.data(), json_text.size(), 0, &error);
  if (root == nullptr) return MakeError(ErrorCode::kParseError, "checkpoint descriptor JSON: " + std::string(error.text));
  if (!json_is_object(root)) {
    json_decref(root);
    return MakeError(ErrorCode::kParseError, "checkpoint descriptor root must be an object");
  }

  CheckpointDescriptor descriptor;
  descriptor.network = str_or_empty(root, "network");
  if (descriptor.network.empty()) {
    json_decref(root);
    return MakeError(ErrorCode::kConfigError, "checkpoint descriptor missing network");
  }

  json_t* checkpoints = json_object_get(root, "checkpoints");
  if (!json_is_array(checkpoints)) {
    json_decref(root);
    return MakeError(ErrorCode::kConfigError, "checkpoint descriptor missing checkpoints array");
  }
  std::size_t index = 0;
  json_t* item = nullptr;
  std::set<std::uint32_t> checkpoint_heights;
  json_array_foreach(checkpoints, index, item) {
    if (!json_is_object(item)) {
      json_decref(root);
      return MakeError(ErrorCode::kConfigError, "checkpoint entry must be an object");
    }
    CheckpointEntry entry;
    const auto height = json_u64(json_object_get(item, "height"));
    const auto tx_count = json_u64(json_object_get(item, "m_chain_tx_count"));
    if (!height || !tx_count || *height > std::numeric_limits<std::uint32_t>::max()) {
      json_decref(root);
      return MakeError(ErrorCode::kConfigError, "checkpoint entry has invalid height or m_chain_tx_count");
    }
    entry.height = static_cast<std::uint32_t>(*height);
    entry.m_chain_tx_count = *tx_count;
    entry.hash_serialized = str_or_empty(item, "hash_serialized");
    entry.blockhash = str_or_empty(item, "blockhash");
    if (!is_hash_hex(entry.hash_serialized) || !is_hash_hex(entry.blockhash)) {
      json_decref(root);
      return MakeError(ErrorCode::kConfigError,
                       "checkpoint entry hash_serialized/blockhash must be 64 hex characters");
    }
    if (!checkpoint_heights.insert(entry.height).second) {
      json_decref(root);
      return MakeError(ErrorCode::kConfigError,
                       "checkpoint descriptor has duplicate height " + std::to_string(entry.height));
    }
    descriptor.checkpoints.push_back(std::move(entry));
  }
  if (descriptor.checkpoints.empty()) {
    json_decref(root);
    return MakeError(ErrorCode::kConfigError, "checkpoint descriptor has no checkpoints");
  }

  json_t* chain_tx_data = json_object_get(root, "chainTxData");
  if (!json_is_array(chain_tx_data)) {
    json_decref(root);
    return MakeError(ErrorCode::kConfigError, "checkpoint descriptor missing chainTxData array");
  }
  std::set<std::uint32_t> tx_data_heights;
  json_array_foreach(chain_tx_data, index, item) {
    if (!json_is_object(item)) {
      json_decref(root);
      return MakeError(ErrorCode::kConfigError, "chainTxData entry must be an object");
    }
    ChainTxDataRow row;
    const auto height = json_u64(json_object_get(item, "height"));
    const auto timestamp = json_u64(json_object_get(item, "timestamp"));
    const auto tx_count = json_u64(json_object_get(item, "tx_count"));
    const auto tx_rate = json_double(json_object_get(item, "tx_rate"));
    if (!height || !timestamp || !tx_count || *height > std::numeric_limits<std::uint32_t>::max()) {
      json_decref(root);
      return MakeError(ErrorCode::kConfigError, "chainTxData entry has invalid height/timestamp/tx_count");
    }
    row.height = static_cast<std::uint32_t>(*height);
    row.timestamp = *timestamp;
    row.tx_count = *tx_count;
    row.tx_rate = tx_rate.value_or(0.0);
    if (!tx_data_heights.insert(row.height).second) {
      json_decref(root);
      return MakeError(ErrorCode::kConfigError,
                       "chainTxData has duplicate height " + std::to_string(row.height));
    }
    descriptor.chain_tx_data.push_back(row);
  }

  std::sort(descriptor.checkpoints.begin(), descriptor.checkpoints.end(),
            [](const CheckpointEntry& a, const CheckpointEntry& b) { return a.height < b.height; });
  std::sort(descriptor.chain_tx_data.begin(), descriptor.chain_tx_data.end(),
            [](const ChainTxDataRow& a, const ChainTxDataRow& b) { return a.height < b.height; });
  json_decref(root);
  return descriptor;
}

Result<CheckpointDescriptor> load_checkpoint_descriptor(const std::filesystem::path& path) {
  std::ifstream in(path);
  if (!in.is_open()) return MakeError(ErrorCode::kIoError, "unable to open checkpoint file: " + path.string());
  std::ostringstream buffer;
  buffer << in.rdbuf();
  return parse_checkpoint_descriptor(buffer.str());
}

Result<std::string> checkpoint_descriptor_to_json(const CheckpointDescriptor& descriptor) {
  json_t* root = json_object();
  if (root == nullptr) return MakeError(ErrorCode::kInternalError, "checkpoint json allocation failed");
  json_object_set_new(root, "network", json_string(descriptor.network.c_str()));

  json_t* checkpoints = json_array();
  for (const auto& entry : descriptor.checkpoints) {
    json_t* item = json_object();
    json_object_set_new(item, "height", u64_json(entry.height));
    json_object_set_new(item, "hash_serialized", json_string(entry.hash_serialized.c_str()));
    json_object_set_new(item, "m_chain_tx_count", u64_json(entry.m_chain_tx_count));
    json_object_set_new(item, "blockhash", json_string(entry.blockhash.c_str()));
    json_array_append_new(checkpoints, item);
  }
  json_object_set_new(root, "checkpoints", checkpoints);

  json_t* chain_tx_data = json_array();
  for (const auto& row : descriptor.chain_tx_data) {
    json_t* item = json_object();
    json_object_set_new(item, "height", u64_json(row.height));
    json_object_set_new(item, "timestamp", u64_json(row.timestamp));
    json_object_set_new(item, "tx_count", u64_json(row.tx_count));
    json_object_set_new(item, "tx_rate", json_real(row.tx_rate));
    json_array_append_new(chain_tx_data, item);
  }
  json_object_set_new(root, "chainTxData", chain_tx_data);

  char* dumped = json_dumps(root, JSON_COMPACT);
  json_decref(root);
  if (dumped == nullptr) return MakeError(ErrorCode::kInternalError, "checkpoint json dump failed");
  std::string out(dumped);
  free(dumped);
  return out;
}

Result<std::string> checkpoint_verification_to_json(const CheckpointVerification& verification) {
  json_t* root = json_object();
  if (root == nullptr) return MakeError(ErrorCode::kInternalError, "checkpoint status json allocation failed");
  json_object_set_new(root, "ok", verification.ok ? json_true() : json_false());
  json_object_set_new(root, "state", json_string(verification.state.c_str()));
  json_object_set_new(root, "reason", json_string(verification.reason.c_str()));
  json_t* observed = json_array();
  for (const auto& sample : verification.observed) {
    json_t* item = json_object();
    json_object_set_new(item, "height", u64_json(sample.height));
    json_object_set_new(item, "timestamp", u64_json(sample.timestamp));
    json_object_set_new(item, "tx_count", u64_json(sample.tx_count));
    json_object_set_new(item, "hash_serialized", json_string(sample.hash_serialized.c_str()));
    json_object_set_new(item, "blockhash", json_string(sample.blockhash.c_str()));
    json_array_append_new(observed, item);
  }
  json_object_set_new(root, "observed", observed);
  char* dumped = json_dumps(root, JSON_COMPACT);
  json_decref(root);
  if (dumped == nullptr) return MakeError(ErrorCode::kInternalError, "checkpoint status json dump failed");
  std::string out(dumped);
  free(dumped);
  return out;
}

Result<CheckpointVerification> parse_checkpoint_verification(std::string_view json_text) {
  CheckpointVerification verification;
  json_error_t error{};
  json_t* root = json_loadb(json_text.data(), json_text.size(), 0, &error);
  if (root == nullptr || !json_is_object(root)) {
    if (root != nullptr) json_decref(root);
    return MakeError(ErrorCode::kParseError, "checkpoint status JSON: " + std::string(error.text));
  }
  const json_t* ok = json_object_get(root, "ok");
  verification.ok = json_is_true(ok);
  verification.state = str_or_empty(root, "state");
  verification.reason = str_or_empty(root, "reason");
  json_t* observed = json_object_get(root, "observed");
  if (json_is_array(observed)) {
    std::size_t index = 0;
    json_t* item = nullptr;
    json_array_foreach(observed, index, item) {
      if (!json_is_object(item)) continue;
      CheckpointSample sample;
      const auto height = json_u64(json_object_get(item, "height"));
      const auto timestamp = json_u64(json_object_get(item, "timestamp"));
      const auto tx_count = json_u64(json_object_get(item, "tx_count"));
      if (height && *height <= std::numeric_limits<std::uint32_t>::max()) sample.height = static_cast<std::uint32_t>(*height);
      if (timestamp) sample.timestamp = *timestamp;
      if (tx_count) sample.tx_count = *tx_count;
      sample.hash_serialized = str_or_empty(item, "hash_serialized");
      sample.blockhash = str_or_empty(item, "blockhash");
      verification.observed.push_back(std::move(sample));
    }
  }
  json_decref(root);
  return verification;
}

}  // namespace phantomx::consensus
