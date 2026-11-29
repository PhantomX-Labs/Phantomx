#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

#include "phantomx/common/types.hpp"
#include "phantomx/primitives/block.hpp"

namespace phantomx {

enum class Network { kMainnet, kTestnet, kRegtest };

// Regtest genesis was regenerated at owner request with the current epoch
// time. Mainnet/testnet genesis identity is intentionally unchanged.
inline constexpr std::uint64_t kRegtestGenesisTimestamp = 1795965844ULL;

[[nodiscard]] inline std::uint64_t halving_interval_blocks(Network network) noexcept {
  return network == Network::kRegtest ? 40ULL : kHalvingIntervalBlocks;
}

[[nodiscard]] inline std::uint64_t theoretical_max_supply_atoms(Network network) noexcept {
  // 25 PHX * 40 blocks * 2 = 2,000 PHX for the accelerated regtest schedule.
  return network == Network::kRegtest ? 200000000000ULL : kTheoreticalMaxSupplyAtoms;
}

[[nodiscard]] inline std::uint64_t target_block_time_seconds(Network network) noexcept {
  if (network == Network::kRegtest) return 2ULL;
  if (network == Network::kTestnet) return 10ULL;
  return kTargetBlockTimeSeconds;
}

[[nodiscard]] std::string_view network_name(Network network);
[[nodiscard]] std::uint32_t network_magic(Network network);
[[nodiscard]] std::string_view address_hrp(Network network);
[[nodiscard]] Block genesis_block(Network network);

// D18/I6: the single pre-activation verifier is fixed by genesis identity.
// Only public identity is published here; no seed, secret, or premined PHX.
[[nodiscard]] std::array<std::uint8_t, 32> bootstrap_verifier_node_pubkey();
[[nodiscard]] std::string bootstrap_verifier_address(Network network);

}  // namespace phantomx
