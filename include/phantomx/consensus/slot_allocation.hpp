#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace phantomx::consensus {

// I5 consensus-visible pool slot allocation. The soft cap is a fairness
// target: every epoch slot is always assigned, so it can never stall blocks.
inline constexpr std::uint32_t kSlotAllocationVersion = 1;
inline constexpr int kEpochSlots = 100;
inline constexpr std::uint64_t kMinVerifiedShares = 1;
inline constexpr double kAllocationFloor = 2.0;
inline constexpr double kMaxPoolSlotFraction = 0.70;

struct PoolAllocationInput {
  std::string pool_id;
  std::string reward_address;
  std::uint64_t attested_shares = 0;
  bool attested = false;
  // Canonical certificate id from the verifier-signed certificate. Used as
  // the final deterministic tie-break for proposer order and same-height
  // candidate selection.
  std::string certificate_id;
};

struct PoolAllocationResult {
  // Aligned to the canonical (pool_id, certificate_id) sorted eligible inputs.
  std::vector<int> slots;
  // Exactly epoch_slots entries when at least one pool is eligible.
  std::vector<std::string> proposer_order;
  std::vector<std::string> eligible_pool_ids;
};

[[nodiscard]] PoolAllocationResult allocate_slots(
    const std::vector<PoolAllocationInput>& pools,
    std::uint64_t epoch,
    std::uint64_t height,
    int epoch_slots = kEpochSlots,
    double floor = kAllocationFloor,
    double cap_fraction = kMaxPoolSlotFraction);

// Same-height unfinalized fork choice: higher attested shares win, then the
// lexicographically lower pool_id, then the lower certificate_id. Returns
// true when lhs wins over rhs.
[[nodiscard]] bool same_height_candidate_wins(const PoolAllocationInput& lhs,
                                              const PoolAllocationInput& rhs);

// Deterministic pool order for a height: primary from allocation proposer_order,
// then remaining eligible pools as deterministic fallback (winner-first by same_height_candidate_wins).
[[nodiscard]] std::vector<std::string> select_pool_slot_order(const std::vector<PoolAllocationInput>& pools,
                                                              std::uint64_t epoch,
                                                              std::uint64_t height);

}  // namespace phantomx::consensus
