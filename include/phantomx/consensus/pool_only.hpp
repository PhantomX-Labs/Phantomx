#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "phantomx/blockchain/genesis.hpp"
#include "phantomx/common/error.hpp"
#include "phantomx/primitives/hash.hpp"

namespace phantomx::consensus {

inline constexpr std::uint32_t kPoolOnlyBits = 0x207fffff; // R0: fixed for all networks post-activation
inline constexpr std::size_t kPoolOnlyVerifierCount = 4;
inline constexpr std::size_t kPoolOnlyThreshold = 3;

struct PoolOnlyParams {
  bool enabled = false;
  std::uint64_t activation_height = 0;
  std::uint32_t bits = kPoolOnlyBits;
  std::size_t threshold = kPoolOnlyThreshold;
  std::array<std::array<std::uint8_t, 32>, kPoolOnlyVerifierCount> verifier_pubkeys{};
  std::array<bool, kPoolOnlyVerifierCount> verifier_pubkey_set{};
  Network network = Network::kRegtest;
};

[[nodiscard]] PoolOnlyParams pool_only_params(Network network);
[[nodiscard]] bool pool_only_active(Network network, std::uint64_t height);
[[nodiscard]] Result<void> validate_pool_only_params(const PoolOnlyParams& p);
// Test-only overrides (regtest). Not used by production paths.
void set_pool_only_params_for_test(const PoolOnlyParams& p);
void clear_pool_only_params_for_test();
// Test-only: set deterministic regtest verifier secret keys for block signing helpers.
void set_pool_only_test_signers(const std::vector<std::array<std::uint8_t, 32>>& seeds);
void clear_pool_only_test_signers();

// Returns deterministic verifier index for payout: height % n.
[[nodiscard]] std::size_t pool_only_payout_verifier_index(std::uint64_t height, std::size_t verifier_count);

struct BlockAttestationCommitment {
  std::string network_tag;
  std::uint32_t height = 0;
  Hash256Bytes prev_hash{};
  Hash256Bytes merkle_noncoinbase_root{}; // sentinel zero if no non-coinbase txs
  std::string pool_reward_address;
  std::uint64_t slot_id = 0;
  std::uint64_t attested_weight = 0;
  std::uint64_t active_miners = 0; // observability only, NOT signed/validated
  std::uint64_t epoch = 0;
  std::string certificate_hash_hex;
  std::string evidence_hash_hex;
  std::string snapshot_id_hex;
  Hash256Bytes worker_contribution_root{}; // merkle root of (worker_id,reward_address,P_live) snapshot
  std::vector<std::pair<std::array<std::uint8_t, 32>, std::array<std::uint8_t, 64>>> signatures; // pubkey,sig
};

[[nodiscard]] std::vector<std::pair<std::array<std::uint8_t, 32>, std::array<std::uint8_t, 64>>>
sign_block_attestation_with_test_signers(const BlockAttestationCommitment& c, std::uint32_t bits, std::size_t count);

[[nodiscard]] std::string pool_only_network_tag(Network network);
[[nodiscard]] std::vector<std::uint8_t> block_attestation_signing_message(const BlockAttestationCommitment& c, std::uint32_t bits);
[[nodiscard]] std::string serialize_block_attestation_commitment(const BlockAttestationCommitment& c);
[[nodiscard]] Result<BlockAttestationCommitment> parse_block_attestation_commitment(std::string_view script_sig_text);
[[nodiscard]] Hash256Bytes merkle_root_noncoinbase(const std::vector<Hash256Bytes>& noncoinbase_txids);
[[nodiscard]] Result<void> verify_block_attestation(const BlockAttestationCommitment& c,
                                                    const PoolOnlyParams& params,
                                                    std::uint32_t bits);
[[nodiscard]] std::optional<std::uint64_t> attested_weight_from_coinbase_script(std::string_view script_sig_text);
[[nodiscard]] std::string deterministic_verifier_payout_address(const PoolOnlyParams& params, std::uint64_t height, std::string_view hrp);
[[nodiscard]] std::vector<std::array<std::uint8_t,32>> regtest_test_verifier_seeds();

}  // namespace phantomx::consensus
