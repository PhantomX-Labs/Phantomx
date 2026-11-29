#include "phantomx/poi/verifier_eligibility.hpp"

#include <algorithm>
#include <cctype>
#include <unordered_map>

#include "phantomx/primitives/hash.hpp"
#include "phantomx/primitives/transaction.hpp"
#include "phantomx/utxo/validation.hpp"

namespace phantomx::poi {
namespace {

bool zero_pubkey(const std::array<std::uint8_t, 32>& key) {
  return std::all_of(key.begin(), key.end(), [](std::uint8_t b) { return b == 0; });
}

std::string output_key(const Hash256Bytes& txid, std::uint32_t vout) {
  return to_hex(std::span<const std::uint8_t>(txid.data(), txid.size())) + ":" +
         std::to_string(vout);
}

}  // namespace

std::uint64_t verifier_quorum_at_height(std::uint64_t height, Network network) {
  return height < verifier_eligibility_activation_height(network) ? 1ULL : 2ULL;
}

bool parse_eligibility_utxo(const std::string& text, std::string& txid_hex,
                            std::uint32_t& vout) {
  const auto colon = text.find(':');
  if (colon == std::string::npos || colon == 0 || colon + 1 >= text.size()) return false;
  txid_hex = text.substr(0, colon);
  if (txid_hex.size() != 64) return false;
  if (!std::all_of(txid_hex.begin(), txid_hex.end(),
                   [](unsigned char c) { return std::isxdigit(c); })) {
    return false;
  }
  try {
    const auto value = std::stoull(text.substr(colon + 1));
    if (value > UINT32_MAX) return false;
    vout = static_cast<std::uint32_t>(value);
  } catch (...) {
    return false;
  }
  return true;
}

VerifierEligibility evaluate_verifier_eligibility(
    std::uint64_t height,
    const std::string& address,
    const std::array<std::uint8_t, 32>& node_pubkey,
    const std::string& bootstrap_address,
    const std::array<std::uint8_t, 32>& bootstrap_node_pubkey,
    std::uint64_t balance_atoms,
    bool outgoing_phx_detected,
    bool eligibility_utxo_verified,
    const std::string& eligibility_utxo,
    Network network) {
  VerifierEligibility out;
  out.height = height;
  out.address = address;
  out.balance_atoms = balance_atoms;
  out.outgoing_phx_detected = outgoing_phx_detected;
  out.eligibility_utxo_verified = eligibility_utxo_verified;
  out.required_quorum = verifier_quorum_at_height(height, network);

  if (address.empty()) {
    out.reason = "missing verifier address";
    return out;
  }
  if (zero_pubkey(node_pubkey)) {
    out.reason = "missing verifier node pubkey";
    return out;
  }
  // D19: any outgoing PHX from this address, including a 1 PHX spend, revokes
  // eligibility permanently. Bootstrapping is not an exception.
  if (outgoing_phx_detected) {
    out.reason = "verifier address has outgoing PHX; eligibility revoked permanently";
    return out;
  }

  const auto activation = verifier_eligibility_activation_height(network);
  const auto threshold = verifier_eligibility_threshold_atoms(network);
  if (height < activation) {
    if (address != bootstrap_address || node_pubkey != bootstrap_node_pubkey) {
      out.reason = "only the bootstrap verifier is eligible before height " + std::to_string(activation);
      return out;
    }
    out.eligible = true;
    out.bootstrap = true;
    out.reason = "bootstrap verifier eligible before activation";
    return out;
  }

  if (eligibility_utxo.empty() || !eligibility_utxo_verified) {
    out.reason = "dedicated eligibility UTXO is required from height " + std::to_string(activation);
    return out;
  }
  if (balance_atoms < threshold) {
    out.reason = "verifier balance below " + std::to_string(threshold) + " atoms";
    return out;
  }
  out.eligible = true;
  out.reason = "verifier threshold verified from dedicated eligibility UTXO";
  return out;
}

VerifierEligibility evaluate_verifier_eligibility_from_chain(
    const blockchain::ChainDatabase& chain,
    const Mempool& mempool,
    Network network,
    const std::string& address,
    const std::array<std::uint8_t, 32>& node_pubkey,
    const std::string& bootstrap_address,
    const std::array<std::uint8_t, 32>& bootstrap_node_pubkey,
    const std::string& eligibility_utxo,
    std::optional<std::uint64_t> height_override) {
  VerifierEligibility out;
  out.address = address;

  const auto tip = chain.tip();
  out.height = height_override.value_or(
      (tip.ok() && tip.value().has_value()) ? tip.value()->height : 0ULL);
  out.required_quorum = verifier_quorum_at_height(out.height, network);

  auto target_script = script_pubkey_for_address(address, address_hrp(network));
  if (!target_script.ok()) {
    out.reason = "invalid verifier address: " + target_script.error().to_string();
    return out;
  }

  const auto utxos_r = chain.load_utxo_set();
  if (!utxos_r.ok()) {
    out.reason = "failed to load UTXO set";
    return out;
  }
  const auto& utxos = utxos_r.value();
  for (const auto& [_, entry] : utxos.entries()) {
    if (entry.script_pubkey == target_script.value()) out.balance_atoms += entry.amount_atoms;
  }

  bool eligibility_utxo_verified = false;
  std::string txid_hex;
  std::uint32_t vout = 0;
  if (!eligibility_utxo.empty() && parse_eligibility_utxo(eligibility_utxo, txid_hex, vout)) {
    std::vector<std::uint8_t> txid_bytes;
    if (from_hex(txid_hex, txid_bytes) && txid_bytes.size() == 32) {
      OutPoint point{};
      std::copy(txid_bytes.begin(), txid_bytes.end(), point.txid.begin());
      point.vout = vout;
      const auto entry = utxos.get(point);
      if (entry.has_value() && entry->script_pubkey == target_script.value() &&
          entry->amount_atoms >= verifier_eligibility_threshold_atoms(network)) {
        eligibility_utxo_verified = true;
      }
    }
  }

  // D19: revocation is based on spend evidence, not on a current balance.
  // Mempool spends revoke immediately; applied spends revoke permanently
  // because undo data records every output consumed by an active block.
  bool outgoing = false;
  for (const auto& [_, e] : mempool.entries()) {
    for (const auto& in : e.tx.inputs) {
      const auto spent = utxos.get(in.prevout);
      if (spent.has_value() && spent->script_pubkey == target_script.value()) {
        outgoing = true;
        break;
      }
    }
    if (outgoing) break;
  }
  if (!outgoing) {
    const auto spent_scripts = chain.spent_output_scripts();
    if (!spent_scripts.ok()) {
      out.reason = "failed to verify historical spend evidence: " + spent_scripts.error().to_string();
      return out;
    }
    for (const auto& script : spent_scripts.value()) {
      if (script == target_script.value()) {
        outgoing = true;
        break;
      }
    }
  }
  if (!outgoing) {
    // Historical blocks cover chains whose undo data is unavailable.
    std::unordered_map<std::string, std::vector<std::uint8_t>> output_scripts;
    std::vector<Transaction> transactions;
    for (std::uint64_t h = 0; h <= out.height; ++h) {
      auto hash = chain.get_hash_by_height(static_cast<std::uint32_t>(h));
      if (!hash.ok()) {
        out.reason = "failed to verify block history: " + hash.error().to_string();
        return out;
      }
      if (!hash.value().has_value()) continue;
      auto block = chain.read_block(hash.value().value());
      if (!block.ok()) {
        out.reason = "failed to verify block history: " + block.error().to_string();
        return out;
      }
      for (const auto& tx : block.value().transactions) transactions.push_back(tx);
    }
    for (const auto& tx : transactions) {
      const auto id = txid(tx);
      for (std::uint32_t i = 0; i < tx.outputs.size(); ++i) {
        output_scripts[output_key(id, i)] = tx.outputs[i].script_pubkey;
      }
    }
    for (const auto& tx : transactions) {
      if (tx.inputs.empty()) continue;
      for (const auto& in : tx.inputs) {
        const auto it = output_scripts.find(output_key(in.prevout.txid, in.prevout.vout));
        if (it != output_scripts.end() && it->second == target_script.value()) {
          outgoing = true;
          break;
        }
      }
      if (outgoing) break;
    }
  }

  auto policy = evaluate_verifier_eligibility(
      out.height, address, node_pubkey, bootstrap_address, bootstrap_node_pubkey,
      out.balance_atoms, outgoing, eligibility_utxo_verified, eligibility_utxo, network);
  policy.balance_atoms = out.balance_atoms;
  return policy;
}

}  // namespace phantomx::poi
