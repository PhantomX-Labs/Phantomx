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
  // B8 pool authorization: the verifier-signed commitment must reference a
  // real pool allocation (certificate + evidence + weight), not zero
  // placeholders. Enabled together with real pool-only activation.
  bool require_pool_allocation = false;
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
  std::string pool_id; // registered pool identity (pubkey hex / pool id)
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

// --- Pool registry (v7, chain-state backed) ---
struct PoolRegistryEntry {
  std::string pool_id;          // entity id (pubkey hex Ed25519)
  std::string reward_address;
  std::string endpoint;
  std::string name;
  std::uint64_t bond_atoms = 0;
  std::string status = "active"; // active|exited|slashed|suspended
  std::uint64_t registered_height = 0;
  std::uint64_t updated_height = 0;
  std::uint64_t exit_height = 0;
  std::uint64_t bond_paid_height = 0;
  std::string owner_pubkey_hash_hex; // v7.2 bond owner
  std::string bond_txid_hex;         // txid of bond output
  std::uint32_t bond_vout = 0;
  std::string role = "pool";         // pool|verifier
};

struct PoolRegistryState {
  std::vector<PoolRegistryEntry> pools;
};

[[nodiscard]] std::string pool_registry_to_json(const PoolRegistryState& st);
[[nodiscard]] Result<PoolRegistryState> pool_registry_from_json(std::string_view json_text);
[[nodiscard]] std::optional<PoolRegistryEntry> pool_registry_find(const PoolRegistryState& st, const std::string& pool_id);
[[nodiscard]] std::uint64_t pool_required_bond_atoms(std::uint64_t height, std::uint64_t bootstrap_end_height, std::uint64_t pool_bond_atoms);
[[nodiscard]] bool pool_is_bond_eligible(const PoolRegistryEntry& e, std::uint64_t height, std::uint64_t bootstrap_end_height, std::uint64_t pool_bond_atoms, std::uint64_t grace_blocks);

struct VerifierTurnSelection {
  bool ok = false;
  std::string pool_id;
  std::string reward_address;
  std::string owner_pubkey_hash_hex;
  std::size_t index = 0;      // index in active-verifier list
  std::uint64_t cycle = 0;
  std::size_t position = 0;   // position in cycle
  std::size_t active_count = 0;
  std::string reason;
};

// Deterministic verifier turn selection from active verifier registry entries.
// No repetition within a cycle: for N active verifiers, each cycle of N heights
// is a deterministic permutation (seeded by cycle number) and each verifier appears once.
[[nodiscard]] VerifierTurnSelection select_verifier_turn(const PoolRegistryState& st, std::uint64_t height);

// Returns reward address for the verifier turn, or empty when no active verifier exists (bootstrap/incentive-pool fallback).
[[nodiscard]] std::string deterministic_verifier_turn_reward_address(const PoolRegistryState& st, std::uint64_t height);

struct VerifierPayoutTarget {
  std::string address;          // non-empty => pay this script address
  bool to_incentive_pool = false; // true when no address resolved (credit incentive pool on connect)
};

// Resolve 10% verifier payout recipient for coinbase.
// Before bootstrap_end: bootstrap seat (static chainparams) only.
// At/after bootstrap_end: verifier turn registry -> bootstrap seat -> incentive pool.
[[nodiscard]] VerifierPayoutTarget resolve_verifier_payout_target(const PoolRegistryState& st, const PoolOnlyParams& params, std::uint64_t height, std::uint64_t bootstrap_end_height, std::string_view hrp);

inline constexpr std::size_t kVerifierCommitteeSize = 7;
inline constexpr std::size_t kVerifierCommitteeQuorum = 5;

struct VerifierCommitteeSelection {
  bool ok = false;
  std::vector<std::string> seat_pool_ids;    // primary seats (up to 7)
  std::vector<std::string> backup_pool_ids;  // replacement seats (remaining active)
  std::vector<std::string> seat_reward_addresses;
  std::vector<std::string> backup_reward_addresses;
  std::uint64_t height = 0;
  std::uint64_t view = 0;
  std::uint64_t cycle = 0;
  std::size_t active_count = 0;
  std::size_t quorum = 0;
  std::string leader_pool_id;
  std::string leader_reward_address;
  std::string reason;
};

// Deterministic committee selection for a block height+view.
// - Selects up to 7 primary seats from active verifiers.
// - No repetition within a cycle: permutation is shuffled per cycle and consumed in order.
// - View change rotates leader/seat order deterministically for the same height.
// - Backup seats are the remaining active verifiers in deterministic order.
[[nodiscard]] VerifierCommitteeSelection select_verifier_committee(const PoolRegistryState& st, std::uint64_t height, std::uint64_t view = 0);
// Committee-based attestation verification (post-bootstrap): signatures must be from
// committee primary/backup seats (registry), quorum required, and rewarded verifier must sign.
[[nodiscard]] Result<void> verify_block_attestation_committee(const BlockAttestationCommitment& c,
                                                              const PoolRegistryState& registry,
                                                              std::uint32_t bits,
                                                              const std::string& rewarded_pool_id_hex = "");


// Pool tx payload (carried in OP_RETURN data). Format: "PHXPOOL1|op|pool_id|reward_address|endpoint|name|bond_atoms|nonce"
struct PoolTxPayload {
  std::string op; // register|update|exit|topup|slash
  std::string pool_id;
  std::string reward_address;
  std::string endpoint;
  std::string name;
  std::uint64_t bond_atoms = 0;
  std::uint64_t nonce = 0;
  std::string role = "pool"; // pool|verifier
  std::string owner_pubkey_hash_hex;
};

[[nodiscard]] std::string encode_pool_tx_payload(const PoolTxPayload& p);
[[nodiscard]] Result<PoolTxPayload> decode_pool_tx_payload(std::string_view s);
[[nodiscard]] bool apply_pool_tx_payload(PoolRegistryState& st, const PoolTxPayload& p, std::uint64_t height, std::uint64_t bootstrap_end_height, std::uint64_t pool_bond_atoms, std::uint64_t grace_blocks, std::string* err = nullptr);

struct SlashEvidence {
  std::string role; // verifier|pool
  std::string entity_id_hex; // pubkey hex
  std::uint32_t height = 0;
  std::string reporter_address;
  std::vector<std::uint8_t> msg_a;
  std::array<std::uint8_t,64> sig_a{};
  std::vector<std::uint8_t> msg_b;
  std::array<std::uint8_t,64> sig_b{};
};
[[nodiscard]] std::string encode_slash_evidence(const SlashEvidence& e);
[[nodiscard]] Result<SlashEvidence> decode_slash_evidence(std::string_view s);
[[nodiscard]] bool verify_double_sign_evidence(const SlashEvidence& e, std::string* err = nullptr);

[[nodiscard]] std::uint64_t incentive_pool_release(std::uint64_t balance_atoms, std::uint64_t rate_ppm);

}  // namespace phantomx::consensus
