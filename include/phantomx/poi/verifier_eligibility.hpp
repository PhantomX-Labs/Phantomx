#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "phantomx/blockchain/chain.hpp"
#include "phantomx/blockchain/genesis.hpp"
#include "phantomx/utxo/mempool.hpp"
#include "phantomx/utxo/utxo.hpp"

namespace phantomx::poi {

// I6: consensus-visible verifier parameters. No PHX is spent, transferred,
// burned, or paid to obtain or keep eligibility; these are UTXO checks only.
inline constexpr std::uint64_t kVerifierEligibilityThresholdAtoms = 1250000000000ULL;
inline constexpr std::uint64_t kVerifierEligibilityActivationHeight = 8000ULL;
inline constexpr std::uint64_t kRegtestVerifierEligibilityThresholdAtoms = 2000000000ULL; // 20 PHX
inline constexpr std::uint64_t kRegtestVerifierEligibilityActivationHeight = 8ULL;
inline constexpr std::uint64_t kVerifierHeartbeatMaxAgeMs = 180000ULL;

[[nodiscard]] inline std::uint64_t verifier_eligibility_threshold_atoms(Network network) noexcept {
  return network == Network::kRegtest ? kRegtestVerifierEligibilityThresholdAtoms
                                      : kVerifierEligibilityThresholdAtoms;
}
[[nodiscard]] inline std::uint64_t verifier_eligibility_activation_height(Network network) noexcept {
  return network == Network::kRegtest ? kRegtestVerifierEligibilityActivationHeight
                                      : kVerifierEligibilityActivationHeight;
}
inline constexpr std::uint64_t kVerifierExitCooldownBlocks = 2016ULL;
inline constexpr std::uint64_t kVerifierExitPenaltyPercent = 10ULL;
inline constexpr bool kBootstrapOutgoingPhxAllowed = false;

struct VerifierEligibility {
  bool eligible = false;
  bool bootstrap = false;
  bool outgoing_phx_detected = false;
  bool eligibility_utxo_verified = false;
  std::uint64_t height = 0;
  std::uint64_t balance_atoms = 0;
  std::uint64_t required_quorum = 1;
  std::string address;
  std::string reason;
};

// Bootstrap-only quorum before the network activation height (8000 mainnet /
// testnet, 8 regtest); two distinct eligible verifiers from activation.
[[nodiscard]] std::uint64_t verifier_quorum_at_height(std::uint64_t height,
                                                     Network network = Network::kMainnet);

// Pure policy check; usable by unit tests without inventing chain state.
[[nodiscard]] VerifierEligibility evaluate_verifier_eligibility(
    std::uint64_t height,
    const std::string& address,
    const std::array<std::uint8_t, 32>& node_pubkey,
    const std::string& bootstrap_address,
    const std::array<std::uint8_t, 32>& bootstrap_node_pubkey,
    std::uint64_t balance_atoms,
    bool outgoing_phx_detected,
    bool eligibility_utxo_verified,
    const std::string& eligibility_utxo,
    Network network = Network::kMainnet);

// Real chain-backed check: current UTXO balance, dedicated eligibility UTXO,
// and any outgoing spend from the verifier address anywhere in active blocks
// or the mempool.
[[nodiscard]] VerifierEligibility evaluate_verifier_eligibility_from_chain(
    const blockchain::ChainDatabase& chain,
    const Mempool& mempool,
    Network network,
    const std::string& address,
    const std::array<std::uint8_t, 32>& node_pubkey,
    const std::string& bootstrap_address,
    const std::array<std::uint8_t, 32>& bootstrap_node_pubkey,
    const std::string& eligibility_utxo,
    std::optional<std::uint64_t> height_override = std::nullopt);

[[nodiscard]] bool parse_eligibility_utxo(const std::string& text,
                                          std::string& txid_hex,
                                          std::uint32_t& vout);

}  // namespace phantomx::poi
