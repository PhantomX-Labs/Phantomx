#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

#include "phantomx/blockchain/genesis.hpp"
#include "phantomx/common/error.hpp"
#include "phantomx/common/types.hpp"
#include "phantomx/primitives/hash.hpp"

namespace phantomx::rewards {

// Master plan: PoI contributors 90%, verifier operators 10%, no pool category.
inline constexpr std::uint64_t kPoiShareBps = 90000;       // 90%
inline constexpr std::uint64_t kVerifierShareBps = 10000;  // 10%
inline constexpr std::uint64_t kBpsDenom = 100000;
static_assert(kPoiShareBps + kVerifierShareBps == kBpsDenom, "reward shares must sum to 100%");

// 1-based rolling verifier selection: height 1 -> 0, 4 -> 3, 5 -> 0 for four
// eligible verifiers. Offline verifiers are removed before this index is used.
[[nodiscard]] inline std::size_t rolling_verifier_index(std::uint64_t height, std::size_t eligible_count) noexcept {
  if (eligible_count == 0) return 0;
  const std::uint64_t one_based = height == 0 ? 0 : height - 1;
  return static_cast<std::size_t>(one_based % static_cast<std::uint64_t>(eligible_count));
}

// If the owner configured specific verifier reward addresses, every produced
// block must have an online eligible verifier. Failing closed prevents the 10%
// verifier share from being silently absorbed by the contributor pool.
[[nodiscard]] inline bool verifier_share_fail_closed(std::size_t configured_verifier_count,
                                                    bool eligible_verifier_selected) noexcept {
  return configured_verifier_count > 0 && !eligible_verifier_selected;
}

struct EpochParticipant {
  std::array<std::uint8_t, 32> id{}; // PoI contributor / verifier identity pubkey
  std::uint64_t work_units = 0;      // fixed-point or integer units, deterministic
};

struct EpochSnapshot {
  std::uint64_t epoch = 0;
  std::uint64_t start_height = 0;
  std::uint64_t end_height = 0;
  std::vector<EpochParticipant> poi_contributors;
  std::vector<EpochParticipant> verifier_operators;
  std::uint64_t total_subsidy_atoms = 0;
};

struct RewardEntry {
  std::array<std::uint8_t, 32> recipient_id{};
  std::uint64_t amount_atoms = 0;
  std::string category; // "poi" or "verifier"
};

struct RewardCommitment {
  std::uint64_t epoch = 0;
  std::uint64_t total_reward_atoms = 0;
  Hash256Bytes merkle_root{};
  std::vector<RewardEntry> entries; // canonical sorted; production may store only root + proofs
};

struct ClaimProofStep {
  Hash256Bytes hash{};
  bool is_left = false;
};

struct RewardClaim {
  std::uint64_t epoch = 0;
  std::array<std::uint8_t, 32> recipient_id{};
  std::uint64_t amount_atoms = 0;
  std::string category;
  std::vector<ClaimProofStep> merkle_proof;
};

// Overflow-safe (a * b) / c for consensus-critical integer arithmetic.
[[nodiscard]] std::uint64_t mul_div_u64(std::uint64_t a, std::uint64_t b, std::uint64_t c);
// Floor of `total_atoms` * `bps` / 100000, without 64-bit overflow.
[[nodiscard]] std::uint64_t bps_share(std::uint64_t total_atoms, std::uint64_t bps);

// Overflow-safe (a * b) / c for consensus-critical integer arithmetic.
[[nodiscard]] std::uint64_t mul_div_u64(std::uint64_t a, std::uint64_t b, std::uint64_t c);
// Floor of `total_atoms` * `bps` / 100000, without 64-bit overflow.
[[nodiscard]] std::uint64_t bps_share(std::uint64_t total_atoms, std::uint64_t bps);

// Mainnet-compatible defaults. Regtest uses the accelerated 40-block halving
// schedule and its 2,000 PHX cap; testnet keeps the mainnet emission curve.
[[nodiscard]] std::uint64_t block_subsidy_atoms(std::uint64_t height);
[[nodiscard]] std::uint64_t block_subsidy_atoms(std::uint64_t height, Network network);
[[nodiscard]] std::uint64_t total_minted_atoms_through_height(std::uint64_t height);
[[nodiscard]] std::uint64_t total_minted_atoms_through_height(std::uint64_t height, Network network);

[[nodiscard]] std::vector<RewardEntry> calculate_epoch_rewards(const EpochSnapshot& snapshot);
[[nodiscard]] RewardCommitment build_reward_commitment(const EpochSnapshot& snapshot);

[[nodiscard]] Hash256Bytes reward_leaf_hash(const RewardEntry& e);
[[nodiscard]] std::vector<ClaimProofStep> build_reward_merkle_proof(const std::vector<Hash256Bytes>& leaves, std::size_t index);
[[nodiscard]] bool verify_reward_merkle_proof(const Hash256Bytes& leaf, const std::vector<ClaimProofStep>& proof, const Hash256Bytes& root);

[[nodiscard]] bool verify_claim(const RewardCommitment& commitment, const RewardClaim& claim);

class ClaimRegistry {
 public:
  [[nodiscard]] bool has_claimed(std::uint64_t epoch, const std::array<std::uint8_t, 32>& recipient_id, const std::string& category) const;
  [[nodiscard]] Result<void> mark_claimed(std::uint64_t epoch, const std::array<std::uint8_t, 32>& recipient_id, const std::string& category);
  [[nodiscard]] std::uint64_t claimed_count() const noexcept { return claimed_.size(); }

 private:
  static std::string key(std::uint64_t epoch, const std::array<std::uint8_t, 32>& recipient_id, const std::string& category);
  std::unordered_set<std::string> claimed_;
};

}  // namespace phantomx::rewards
