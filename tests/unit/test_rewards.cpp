#include <array>
#include <vector>

#include "../test_framework.hpp"
#include "phantomx/blockchain/genesis.hpp"
#include "phantomx/common/types.hpp"
#include "phantomx/rewards/rewards.hpp"

namespace {
std::array<std::uint8_t, 32> id(std::uint8_t b) {
  std::array<std::uint8_t, 32> out{};
  out[0] = b;
  return out;
}
}  // namespace

PHX_TEST(rewards_halving_schedule) {
  PHX_EXPECT(phantomx::rewards::block_subsidy_atoms(0) == 2500000000ULL);
  PHX_EXPECT(phantomx::rewards::block_subsidy_atoms(2099999) == 2500000000ULL); // before halving
  PHX_EXPECT(phantomx::rewards::block_subsidy_atoms(2100000) == 1250000000ULL); // exact halving
  PHX_EXPECT(phantomx::rewards::block_subsidy_atoms(2100001) == 1250000000ULL); // after halving
  PHX_EXPECT(phantomx::rewards::block_subsidy_atoms(4200000) == 625000000ULL);  // second halving
  PHX_EXPECT(phantomx::rewards::block_subsidy_atoms(6300000) == 312500000ULL);  // third halving
}

PHX_TEST(rewards_repeated_halving_to_zero) {
  // after enough halvings, subsidy becomes 0
  std::uint64_t h = 0;
  std::uint64_t subsidy = phantomx::rewards::block_subsidy_atoms(0);
  for (int i = 0; i < 64 && subsidy > 0; ++i) {
    h += phantomx::kHalvingIntervalBlocks;
    subsidy = phantomx::rewards::block_subsidy_atoms(h);
  }
  PHX_EXPECT(subsidy == 0);
  PHX_EXPECT(phantomx::rewards::block_subsidy_atoms(h + phantomx::kHalvingIntervalBlocks) == 0);
}

PHX_TEST(rewards_max_supply_cap) {
  // total minted should not exceed theoretical max supply; integer halving truncation means
  // actual mintable is slightly below the nominal 105,000,000 PHX.
  auto total = phantomx::rewards::total_minted_atoms_through_height(100000000ULL);
  PHX_EXPECT(total <= phantomx::kTheoreticalMaxSupplyAtoms);
  PHX_EXPECT(total == 10499999976900000ULL);
}

PHX_TEST(network_parameter_schedule_regtest_testnet_mainnet) {
  using phantomx::Network;
  PHX_EXPECT(phantomx::target_block_time_seconds(Network::kMainnet) == 60ULL);
  PHX_EXPECT(phantomx::target_block_time_seconds(Network::kTestnet) == 10ULL);
  PHX_EXPECT(phantomx::target_block_time_seconds(Network::kRegtest) == 2ULL);

  PHX_EXPECT(phantomx::halving_interval_blocks(Network::kMainnet) == 2100000ULL);
  PHX_EXPECT(phantomx::halving_interval_blocks(Network::kTestnet) == 2100000ULL);
  PHX_EXPECT(phantomx::halving_interval_blocks(Network::kRegtest) == 40ULL);
  PHX_EXPECT(phantomx::theoretical_max_supply_atoms(Network::kMainnet) == 10500000000000000ULL);
  PHX_EXPECT(phantomx::theoretical_max_supply_atoms(Network::kTestnet) == 10500000000000000ULL);
  PHX_EXPECT(phantomx::theoretical_max_supply_atoms(Network::kRegtest) == 200000000000ULL);

  PHX_EXPECT(phantomx::rewards::block_subsidy_atoms(39, Network::kRegtest) == 2500000000ULL);
  PHX_EXPECT(phantomx::rewards::block_subsidy_atoms(40, Network::kRegtest) == 1250000000ULL);
  PHX_EXPECT(phantomx::rewards::block_subsidy_atoms(2100000, Network::kTestnet) == 1250000000ULL);
  PHX_EXPECT(phantomx::rewards::total_minted_atoms_through_height(159, Network::kRegtest) == 187500000000ULL);
  PHX_EXPECT(phantomx::rewards::total_minted_atoms_through_height(199, Network::kRegtest) == 193750000000ULL);
  PHX_EXPECT(phantomx::rewards::total_minted_atoms_through_height(10000, Network::kRegtest) <=
             phantomx::theoretical_max_supply_atoms(Network::kRegtest));
}

PHX_TEST(rewards_distribution_90_10_no_pool) {
  phantomx::rewards::EpochSnapshot snap;
  snap.epoch = 1;
  snap.total_subsidy_atoms = 2500000000ULL;
  snap.poi_contributors.push_back({id(1), 1});
  snap.poi_contributors.push_back({id(2), 1});
  snap.verifier_operators.push_back({id(3), 1});
  auto entries = phantomx::rewards::calculate_epoch_rewards(snap);
  std::uint64_t poi = 0, ver = 0, pool = 0, total = 0;
  for (const auto& e : entries) {
    total += e.amount_atoms;
    if (e.category == "poi") poi += e.amount_atoms;
    if (e.category == "verifier") ver += e.amount_atoms;
    if (e.category == "pool") pool += e.amount_atoms;
  }
  PHX_EXPECT(total == snap.total_subsidy_atoms);
  PHX_EXPECT(poi == 2250000000ULL);  // 90%
  PHX_EXPECT(ver == 250000000ULL);   // 10%
  PHX_EXPECT(pool == 0ULL);          // no pool category in master plan

  PHX_EXPECT(phantomx::rewards::kPoiShareBps == 90000);
  PHX_EXPECT(phantomx::rewards::kVerifierShareBps == 10000);
  PHX_EXPECT(phantomx::rewards::kPoiShareBps + phantomx::rewards::kVerifierShareBps ==
             phantomx::rewards::kBpsDenom);
}

PHX_TEST(rewards_rolling_verifier_index_is_one_based) {
  // Four online verifiers: block 1 -> v1, 4 -> v4, 5 -> v1 again.
  PHX_EXPECT(phantomx::rewards::rolling_verifier_index(1, 4) == 0);
  PHX_EXPECT(phantomx::rewards::rolling_verifier_index(2, 4) == 1);
  PHX_EXPECT(phantomx::rewards::rolling_verifier_index(3, 4) == 2);
  PHX_EXPECT(phantomx::rewards::rolling_verifier_index(4, 4) == 3);
  PHX_EXPECT(phantomx::rewards::rolling_verifier_index(5, 4) == 0);
  // Offline verifiers are removed before the call, so the same height can
  // select a different online verifier without skipping the reward.
  PHX_EXPECT(phantomx::rewards::rolling_verifier_index(2, 3) == 1);
  PHX_EXPECT(phantomx::rewards::rolling_verifier_index(1, 0) == 0);
}

PHX_TEST(rewards_configured_verifier_fails_closed_when_none_online) {
  // Configured verifiers must not have their 10% share silently paid to the
  // contributor pool. With no configured addresses there is no owner to verify.
  PHX_EXPECT(phantomx::rewards::verifier_share_fail_closed(2, false));
  PHX_EXPECT(!phantomx::rewards::verifier_share_fail_closed(2, true));
  PHX_EXPECT(!phantomx::rewards::verifier_share_fail_closed(0, false));
}

PHX_TEST(rewards_large_epoch_no_u64_overflow) {
  // Regression: (total * bps) overflows uint64 above ~9.22e14 atoms.
  constexpr std::uint64_t kLarge = 1'000'000'000'000'000ULL;  // 1e15 atoms
  PHX_EXPECT(phantomx::rewards::bps_share(kLarge, 10000) == 100'000'000'000'000ULL);
  PHX_EXPECT(phantomx::rewards::bps_share(kLarge, 90000) == 900'000'000'000'000ULL);

  phantomx::rewards::EpochSnapshot snap;
  snap.epoch = 7;
  snap.total_subsidy_atoms = kLarge;
  snap.poi_contributors.push_back({id(1), 1});
  snap.verifier_operators.push_back({id(2), 1});
  auto entries = phantomx::rewards::calculate_epoch_rewards(snap);
  std::uint64_t poi = 0, ver = 0, total = 0;
  for (const auto& e : entries) {
    total += e.amount_atoms;
    if (e.category == "poi") poi += e.amount_atoms;
    if (e.category == "verifier") ver += e.amount_atoms;
    PHX_EXPECT(e.category != "pool");
  }
  PHX_EXPECT(total == kLarge);
  PHX_EXPECT(poi == 900'000'000'000'000ULL);   // remainder after 10% verifier
  PHX_EXPECT(ver == 100'000'000'000'000ULL);
}

PHX_TEST(rewards_rounding_no_atom_loss) {
  phantomx::rewards::EpochSnapshot snap;
  snap.epoch = 2;
  snap.total_subsidy_atoms = 10; // tiny amount to force rounding
  snap.poi_contributors.push_back({id(1), 1});
  snap.poi_contributors.push_back({id(2), 1});
  snap.poi_contributors.push_back({id(3), 1});
  snap.verifier_operators.push_back({id(4), 1});
  auto entries = phantomx::rewards::calculate_epoch_rewards(snap);
  std::uint64_t total = 0;
  for (const auto& e : entries) {
    total += e.amount_atoms;
    PHX_EXPECT(e.category != "pool");
  }
  PHX_EXPECT(total == 10ULL);
}

PHX_TEST(rewards_claim_commitment_and_double_claim) {
  phantomx::rewards::EpochSnapshot snap;
  snap.epoch = 3;
  snap.total_subsidy_atoms = 2500000000ULL;
  snap.poi_contributors.push_back({id(1), 100});
  snap.verifier_operators.push_back({id(2), 100});
  auto commitment = phantomx::rewards::build_reward_commitment(snap);
  PHX_EXPECT(!commitment.entries.empty());
  PHX_EXPECT(commitment.total_reward_atoms == snap.total_subsidy_atoms);

  // find first entry and build proof
  std::vector<phantomx::Hash256Bytes> leaves;
  for (const auto& e : commitment.entries) leaves.push_back(phantomx::rewards::reward_leaf_hash(e));
  std::size_t idx = 0;
  for (std::size_t i = 0; i < commitment.entries.size(); ++i) {
    if (commitment.entries[i].category == "poi") { idx = i; break; }
  }
  phantomx::rewards::RewardClaim claim;
  claim.epoch = commitment.epoch;
  claim.recipient_id = commitment.entries[idx].recipient_id;
  claim.amount_atoms = commitment.entries[idx].amount_atoms;
  claim.category = commitment.entries[idx].category;
  claim.merkle_proof = phantomx::rewards::build_reward_merkle_proof(leaves, idx);
  PHX_EXPECT(phantomx::rewards::verify_claim(commitment, claim));

  phantomx::rewards::ClaimRegistry reg;
  PHX_EXPECT(reg.mark_claimed(claim.epoch, claim.recipient_id, claim.category).ok());
  PHX_EXPECT(!reg.mark_claimed(claim.epoch, claim.recipient_id, claim.category).ok()); // double claim

  // invalid claim - tampered amount
  auto bad = claim;
  bad.amount_atoms += 1;
  PHX_EXPECT(!phantomx::rewards::verify_claim(commitment, bad));
}

PHX_TEST(rewards_zero_subsidy_epoch) {
  phantomx::rewards::EpochSnapshot snap;
  snap.epoch = 9;
  snap.total_subsidy_atoms = 0;
  snap.poi_contributors.push_back({id(1), 100});
  auto entries = phantomx::rewards::calculate_epoch_rewards(snap);
  PHX_EXPECT(entries.empty());
}

