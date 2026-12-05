#include "phantomx/consensus/slot_allocation.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>

namespace phantomx::consensus {
namespace {

std::uint64_t fnv1a(const std::string& value) {
  std::uint64_t hash = 1469598103934665603ULL;
  for (const char ch : value) {
    const auto c = static_cast<unsigned char>(ch);
    hash ^= static_cast<std::uint64_t>(c);
    hash *= 1099511628211ULL;
  }
  return hash;
}

}  // namespace

PoolAllocationResult allocate_slots(const std::vector<PoolAllocationInput>& pools,
                                    std::uint64_t epoch,
                                    std::uint64_t height,
                                    int epoch_slots,
                                    double floor,
                                    double cap_fraction) {
  PoolAllocationResult out;
  if (epoch_slots <= 0) return out;

  std::vector<PoolAllocationInput> eligible;
  for (const auto& pool : pools) {
    if (pool.attested && pool.attested_shares >= kMinVerifiedShares) {
      eligible.push_back(pool);
    }
  }
  if (eligible.empty()) return out;
  std::sort(eligible.begin(), eligible.end(), [](const auto& lhs, const auto& rhs) {
    if (lhs.pool_id != rhs.pool_id) return lhs.pool_id < rhs.pool_id;
    return lhs.certificate_id < rhs.certificate_id;
  });
  for (const auto& pool : eligible) out.eligible_pool_ids.push_back(pool.pool_id);

  std::vector<double> weight;
  weight.reserve(eligible.size());
  double total_weight = 0.0;
  for (const auto& pool : eligible) {
    const double w = std::sqrt(static_cast<double>(pool.attested_shares)) + floor;
    weight.push_back(w);
    total_weight += w;
  }

  const double cap = cap_fraction * static_cast<double>(epoch_slots);
  std::vector<double> remainder(eligible.size(), 0.0);
  int assigned = 0;
  for (std::size_t i = 0; i < eligible.size(); ++i) {
    const double exact = static_cast<double>(epoch_slots) * weight[i] / total_weight;
    int slots = static_cast<int>(std::floor(exact));
    if (slots > static_cast<int>(cap)) slots = static_cast<int>(cap);
    out.slots.push_back(slots);
    remainder[i] = exact - static_cast<double>(slots);
    assigned += slots;
  }

  std::vector<bool> capped(eligible.size(), false);
  for (std::size_t i = 0; i < eligible.size(); ++i) {
    capped[i] = out.slots[i] >= static_cast<int>(cap);
  }
  while (assigned < epoch_slots) {
    std::size_t best = eligible.size();
    for (std::size_t i = 0; i < eligible.size(); ++i) {
      if (capped[i]) continue;
      if (best == eligible.size() || remainder[i] > remainder[best]) best = i;
    }
    if (best == eligible.size()) break;
    ++out.slots[best];
    remainder[best] = -1.0;
    ++assigned;
    if (out.slots[best] >= static_cast<int>(cap)) capped[best] = true;
  }
  // The cap is never a stop condition. If all pools are capped, assign the
  // remaining slots by weight so every epoch slot is always allocated.
  while (assigned < epoch_slots) {
    std::size_t best = 0;
    for (std::size_t i = 1; i < eligible.size(); ++i) {
      if (weight[i] > weight[best]) best = i;
    }
    ++out.slots[best];
    ++assigned;
  }

  std::vector<std::pair<std::uint64_t, std::pair<std::string, std::string>>> order;
  for (std::size_t i = 0; i < eligible.size(); ++i) {
    for (int slot = 0; slot < out.slots[i]; ++slot) {
      const std::string key = std::to_string(epoch) + "|" + std::to_string(height) +
                              "|" + eligible[i].pool_id + "|" + std::to_string(slot);
      order.emplace_back(fnv1a(key),
                         std::make_pair(eligible[i].pool_id, eligible[i].certificate_id));
    }
  }
  std::sort(order.begin(), order.end(), [](const auto& lhs, const auto& rhs) {
    if (lhs.first != rhs.first) return lhs.first < rhs.first;
    if (lhs.second.first != rhs.second.first) return lhs.second.first < rhs.second.first;
    return lhs.second.second < rhs.second.second;
  });
  for (const auto& entry : order) out.proposer_order.push_back(entry.second.first);
  return out;
}

bool same_height_candidate_wins(const PoolAllocationInput& lhs,
                                const PoolAllocationInput& rhs) {
  if (lhs.attested != rhs.attested) return lhs.attested;
  if (lhs.attested_shares != rhs.attested_shares) {
    return lhs.attested_shares > rhs.attested_shares;
  }
  if (lhs.pool_id != rhs.pool_id) return lhs.pool_id < rhs.pool_id;
  return lhs.certificate_id < rhs.certificate_id;
}

std::vector<std::string> select_pool_slot_order(const std::vector<PoolAllocationInput>& pools,
                                                std::uint64_t epoch,
                                                std::uint64_t height) {
  auto res = allocate_slots(pools, epoch, height);
  std::vector<std::string> out;
  if (!res.proposer_order.empty()) {
    // primary is the slot for this height (height % epoch_slots)
    const std::size_t idx = static_cast<std::size_t>(height % static_cast<std::uint64_t>(res.proposer_order.size()));
    out.push_back(res.proposer_order[idx]);
  }
  // fallback: remaining eligible pools ordered by same_height_candidate_wins
  std::vector<PoolAllocationInput> eligible;
  for (const auto& p : pools) if (p.attested && p.attested_shares >= kMinVerifiedShares) eligible.push_back(p);
  std::sort(eligible.begin(), eligible.end(), [](const auto& a, const auto& b){
    if (same_height_candidate_wins(a,b)) return true;
    if (same_height_candidate_wins(b,a)) return false;
    return false;
  });
  for (const auto& p : eligible) {
    bool exists = false;
    for (const auto& x : out) if (x == p.pool_id) { exists = true; break; }
    if (!exists) out.push_back(p.pool_id);
  }
  return out;
}

}  // namespace phantomx::consensus
