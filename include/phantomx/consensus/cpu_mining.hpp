#pragma once

#include <cstdint>

#include "phantomx/blockchain/genesis.hpp"
#include "phantomx/common/error.hpp"
#include "phantomx/primitives/block.hpp"
#include "phantomx/primitives/hash.hpp"

namespace phantomx::consensus {

// CPU mining activation. Regtest activates early for tests; public networks at
// 1,000,000. After activation PoW is PHR-256-YP over the serialized header while
// block identity (and prev_hash) remains SHA-256d.
inline constexpr std::uint64_t kRegtestCpuMiningActivationHeight = 500;
inline constexpr std::uint64_t kPublicCpuMiningActivationHeight = 1000000;
inline constexpr std::uint32_t kRegtestCpuBits = 0x207fffff; // easy regtest target
inline constexpr std::uint32_t kPublicCpuInitialBits = 0x1f00ffff; // owner-calibrated before activation
inline constexpr std::uint64_t kCpuRetargetWindow = 2016;
inline constexpr std::uint32_t kCpuMaxAdjustFactor = 4;

struct CpuMiningParams {
  bool enabled = true;
  std::uint64_t activation_height = kRegtestCpuMiningActivationHeight;
  std::uint32_t initial_bits = kRegtestCpuBits;
  std::uint64_t retarget_window = 0; // 0 = fixed bits (regtest)
  std::uint32_t max_adjust_factor = kCpuMaxAdjustFactor;
  Network network = Network::kRegtest;
};

[[nodiscard]] CpuMiningParams cpu_mining_params(Network network);
// Test-only overrides (regtest). Not used by production paths.
void set_cpu_mining_params_for_test(const CpuMiningParams& p);
void clear_cpu_mining_params_for_test();

[[nodiscard]] std::uint64_t cpu_mining_activation_height(Network network);
[[nodiscard]] bool cpu_mining_active(Network network, std::uint64_t height);

// PoW hash for this header/height: SHA-256d before activation, PHR-256-YP after.
[[nodiscard]] Hash256Bytes pow_hash(const BlockHeader& header, Network network, std::uint64_t height);
[[nodiscard]] bool cpu_pow_meets_target(const BlockHeader& header, Network network, std::uint64_t height);

// Pure retarget: returns the next compact bits from the parent target and the
// observed/expected timespan. Clamped to max_adjust_factor in both directions
// (difficulty goes up when blocks are fast, down when slow).
[[nodiscard]] Result<std::uint32_t> retarget_bits(std::uint32_t parent_bits,
                                                 std::uint64_t actual_timespan,
                                                 std::uint64_t expected_timespan,
                                                 std::uint32_t max_adjust_factor = kCpuMaxAdjustFactor);

} // namespace phantomx::consensus
