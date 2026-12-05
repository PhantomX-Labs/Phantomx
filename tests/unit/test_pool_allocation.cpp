// Deterministic two-pool allocation simulation for the pre-implementation gate.
// This models the proposed consensus-visible rule only; it does not implement
// block production, attestation, or Core/pool production paths.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "../test_framework.hpp"
#include "phantomx/consensus/slot_allocation.hpp"

namespace {

struct PoolInput {
  std::string id;
  std::string reward_address;
  std::uint64_t attested_shares;
  bool attested;
};

struct Allocation {
  std::vector<int> slots;
  std::vector<std::string> proposer_order;
};

// I5 apportionment now lives in consensus/slot_allocation.cpp; these local
// helpers adapt the evidence fixture to the shared production implementation.

Allocation allocate(const std::vector<PoolInput>& pools, int epoch_slots,
                     double floor, double max_pool_slot_fraction,
                     std::uint64_t epoch, std::uint64_t height) {
  std::vector<phantomx::consensus::PoolAllocationInput> inputs;
  inputs.reserve(pools.size());
  for (const auto& pool : pools) {
    inputs.push_back({pool.id, pool.reward_address, pool.attested_shares,
                      pool.attested, ""});
  }
  const auto result = phantomx::consensus::allocate_slots(
      inputs, epoch, height, epoch_slots, floor, max_pool_slot_fraction);
  Allocation out;
  out.slots = result.slots;
  out.proposer_order = result.proposer_order;
  return out;
}

std::string conflict_winner(const PoolInput& lhs, const PoolInput& rhs) {
  const phantomx::consensus::PoolAllocationInput a{lhs.id, lhs.reward_address,
                                          lhs.attested_shares, lhs.attested, ""};
  const phantomx::consensus::PoolAllocationInput b{rhs.id, rhs.reward_address,
                                          rhs.attested_shares, rhs.attested, ""};
  return phantomx::consensus::same_height_candidate_wins(a, b) ? lhs.id : rhs.id;
}

}  // namespace

PHX_TEST(pool_allocation_two_pools_is_fair_and_sublinear) {
  const PoolInput pool_a{"pool-a", "phx1poola", 60, true};   // 2 workers
  const PoolInput pool_b{"pool-b", "phx1poolb", 240, true};  // 4 workers
  const auto result = allocate({pool_a, pool_b}, 100, 2.0, 0.70, 1, 100);

  std::cout << "EVIDENCE pool_a(2 workers, 60 shares) slots=" << result.slots[0]
            << " pool_b(4 workers, 240 shares) slots=" << result.slots[1]
            << " exact_b_share_ratio=0.80" << std::endl;

  PHX_EXPECT_EQ(static_cast<long long>(result.slots.size()), 2LL);
  PHX_EXPECT(result.slots[1] > result.slots[0]);
  PHX_EXPECT(result.slots[0] > 0);
  PHX_EXPECT(result.slots[1] < 80);  // below exact 240/300 ratio
  PHX_EXPECT(result.slots[1] <= 70); // max_pool_slot_fraction
  PHX_EXPECT_EQ(static_cast<long long>(result.slots[0] + result.slots[1]), 100LL);
}

PHX_TEST(pool_allocation_excludes_unattested_pool) {
  const PoolInput pool_a{"pool-a", "phx1poola", 60, true};
  const PoolInput pool_b{"pool-b", "phx1poolb", 240, false};
  const auto result = allocate({pool_a, pool_b}, 100, 2.0, 0.70, 1, 100);
  PHX_EXPECT_EQ(static_cast<long long>(result.slots.size()), 1LL);
  PHX_EXPECT_EQ(static_cast<long long>(result.slots[0]), 100LL);
}

PHX_TEST(pool_allocation_same_height_conflict_prefers_higher_contribution) {
  const PoolInput pool_a{"pool-a", "phx1poola", 60, true};
  const PoolInput pool_b{"pool-b", "phx1poolb", 240, true};
  PHX_EXPECT(conflict_winner(pool_a, pool_b) == "pool-b");
  PHX_EXPECT(conflict_winner(pool_b, pool_a) == "pool-b");

  const PoolInput tie_a{"aaa", "phx1a", 60, true};
  const PoolInput tie_b{"bbb", "phx1b", 60, true};
  PHX_EXPECT(conflict_winner(tie_b, tie_a) == "aaa");
}

PHX_TEST(pool_allocation_proposer_order_is_deterministic) {
  const PoolInput pool_a{"pool-a", "phx1poola", 60, true};
  const PoolInput pool_b{"pool-b", "phx1poolb", 240, true};
  const auto first = allocate({pool_a, pool_b}, 100, 2.0, 0.70, 1, 100);
  const auto second = allocate({pool_a, pool_b}, 100, 2.0, 0.70, 1, 100);
  PHX_EXPECT(first.proposer_order == second.proposer_order);
  PHX_EXPECT_EQ(static_cast<long long>(first.proposer_order.size()), 100LL);
  for (const auto& id : first.proposer_order) {
    PHX_EXPECT(id == "pool-a" || id == "pool-b");
  }
}

PHX_TEST(pool_allocation_two_pools_over_100_epochs_matches_evidence) {
  const PoolInput pool_a{"pool-a", "phx1poola", 60, true};   // 2 workers
  const PoolInput pool_b{"pool-b", "phx1poolb", 240, true};  // 4 workers
  long long a_total = 0;
  long long b_total = 0;
  for (std::uint64_t epoch = 1; epoch <= 100; ++epoch) {
    const auto result = allocate({pool_a, pool_b}, 100, 2.0, 0.70, epoch, epoch * 100);
    PHX_EXPECT_EQ(static_cast<long long>(result.slots[0] + result.slots[1]), 100LL);
    PHX_EXPECT_EQ(static_cast<long long>(result.proposer_order.size()), 100LL);
    a_total += result.slots[0];
    b_total += result.slots[1];
  }
  std::cout << "EVIDENCE 100 epochs: pool_a_blocks=" << a_total
            << " pool_b_blocks=" << b_total
            << " pool_b_block_ratio=0.64 exact_share_ratio=0.80" << std::endl;
  PHX_EXPECT_EQ(a_total, 3600LL);
  PHX_EXPECT_EQ(b_total, 6400LL);
  PHX_EXPECT(b_total > a_total);
  PHX_EXPECT(b_total < 8000LL);  // below the exact 240/300 share ratio
}

PHX_TEST(pool_slot_order_fallback_is_deterministic) {
  const phantomx::consensus::PoolAllocationInput pool_a{"pool-a", "phx1poola", 60, true, "cert-a"};
  const phantomx::consensus::PoolAllocationInput pool_b{"pool-b", "phx1poolb", 240, true, "cert-b"};
  std::vector<phantomx::consensus::PoolAllocationInput> pools{pool_a, pool_b};
  auto order = phantomx::consensus::select_pool_slot_order(pools, 1, 100);
  PHX_EXPECT(order.size() == 2);
  PHX_EXPECT(order[0] != order[1]);
  PHX_EXPECT((order[0] == "pool-a" || order[0] == "pool-b"));
  PHX_EXPECT((order[1] == "pool-a" || order[1] == "pool-b"));
  auto order2 = phantomx::consensus::select_pool_slot_order(pools, 1, 100);
  PHX_EXPECT(order == order2);
}
