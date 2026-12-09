#include <array>
#include <string>

#include "../test_framework.hpp"
#include "phantomx/blockchain/genesis.hpp"
#include "phantomx/consensus/cpu_mining.hpp"
#include "phantomx/consensus/mining.hpp"
#include "phantomx/consensus/pow.hpp"
#include "phantomx/primitives/block.hpp"
#include "phantomx/primitives/hash.hpp"

namespace {

phantomx::BlockHeader make_header(std::uint32_t height, std::uint32_t bits, std::uint32_t nonce = 0) {
  phantomx::BlockHeader h;
  h.version = phantomx::kBlockVersionV1;
  h.prev_hash[0] = 0x11;
  h.merkle_root[0] = 0x22;
  h.timestamp = 1800000000ULL + height;
  h.height = height;
  h.nonce = nonce;
  h.bits = bits;
  return h;
}

bool target_less(const std::array<std::uint8_t, 32>& a, const std::array<std::uint8_t, 32>& b) {
  for (std::size_t i = 0; i < 32; ++i) {
    if (a[i] < b[i]) return true;
    if (a[i] > b[i]) return false;
  }
  return false;
}

} // namespace

PHX_TEST(cpu_mining_activation_boundaries) {
  using phantomx::Network;
  PHX_EXPECT(!phantomx::consensus::cpu_mining_active(Network::kRegtest, 499));
  PHX_EXPECT(phantomx::consensus::cpu_mining_active(Network::kRegtest, 500));
  PHX_EXPECT(phantomx::consensus::cpu_mining_active(Network::kRegtest, 501));
  PHX_EXPECT(!phantomx::consensus::cpu_mining_active(Network::kTestnet, 999999));
  PHX_EXPECT(phantomx::consensus::cpu_mining_active(Network::kTestnet, 1000000));
  PHX_EXPECT(phantomx::consensus::cpu_mining_active(Network::kTestnet, 1000001));
  PHX_EXPECT(!phantomx::consensus::cpu_mining_active(Network::kMainnet, 999999));
  PHX_EXPECT(phantomx::consensus::cpu_mining_active(Network::kMainnet, 1000000));
}

PHX_TEST(cpu_mining_pow_hash_switches_by_height) {
  using phantomx::Network;
  const auto header = make_header(1, phantomx::consensus::kRegtestCpuBits);
  // Before activation the PoW hash is the SHA-256d block hash.
  PHX_EXPECT(phantomx::consensus::pow_hash(header, Network::kRegtest, 499) ==
             phantomx::block_hash(header));
  // After activation it is deterministic PHR-256-YP and differs from SHA-256d.
  const auto a = phantomx::consensus::pow_hash(header, Network::kRegtest, 500);
  const auto b = phantomx::consensus::pow_hash(header, Network::kRegtest, 500);
  PHX_EXPECT(a == b);
  PHX_EXPECT(!(a == phantomx::block_hash(header)));
}

PHX_TEST(cpu_mining_accepts_valid_pow_and_rejects_hard_target) {
  using phantomx::Network;
  phantomx::consensus::CpuMiningParams p;
  p.network = Network::kRegtest;
  p.activation_height = 1;
  p.initial_bits = phantomx::consensus::kRegtestCpuBits;
  p.retarget_window = 0;
  phantomx::consensus::set_cpu_mining_params_for_test(p);

  auto header = make_header(1, phantomx::consensus::kRegtestCpuBits);
  bool found = false;
  for (std::uint32_t nonce = 0; nonce < 1000; ++nonce) {
    header.nonce = nonce;
    if (phantomx::consensus::cpu_pow_meets_target(header, Network::kRegtest, 1)) { found = true; break; }
  }
  PHX_EXPECT(found);

  // A much harder target must reject the same header.
  auto hard = header;
  hard.bits = 0x03000000u;
  PHX_EXPECT(!phantomx::consensus::cpu_pow_meets_target(hard, Network::kRegtest, 1));
  // Before activation the CPU rule does not apply.
  PHX_EXPECT(!phantomx::consensus::cpu_pow_meets_target(header, Network::kRegtest, 0));

  phantomx::consensus::clear_cpu_mining_params_for_test();
}

PHX_TEST(cpu_mining_retarget_moves_both_directions) {
  using phantomx::consensus::compact_to_target;
  using phantomx::consensus::retarget_bits;
  const std::uint32_t parent = 0x1d00ffffu;
  const std::uint64_t expected = 2016 * 10;

  // Fast blocks -> target shrinks -> difficulty up.
  auto faster = retarget_bits(parent, expected / 2, expected, 4);
  PHX_EXPECT(faster.ok());
  if (faster.ok()) {
    PHX_EXPECT(target_less(compact_to_target(faster.value()), compact_to_target(parent)));
  }
  // Slow blocks -> target grows -> difficulty down.
  auto slower = retarget_bits(parent, expected * 2, expected, 4);
  PHX_EXPECT(slower.ok());
  if (slower.ok()) {
    PHX_EXPECT(target_less(compact_to_target(parent), compact_to_target(slower.value())));
  }
  // Clamp: extreme values equal the 4x limit.
  auto extreme_fast = retarget_bits(parent, expected / 100, expected, 4);
  auto clamped_fast = retarget_bits(parent, expected / 4, expected, 4);
  PHX_EXPECT(extreme_fast.ok() && clamped_fast.ok());
  if (extreme_fast.ok() && clamped_fast.ok()) PHX_EXPECT(extreme_fast.value() == clamped_fast.value());
  // Sequence up then down: difficulty falls again (not monotonic).
  auto up = retarget_bits(parent, expected / 2, expected, 4);
  PHX_EXPECT(up.ok());
  if (up.ok()) {
    auto down = retarget_bits(up.value(), expected * 2, expected, 4);
    PHX_EXPECT(down.ok());
    if (down.ok()) {
      PHX_EXPECT(target_less(compact_to_target(up.value()), compact_to_target(down.value())));
    }
  }
  // Determinism and error path.
  auto again = retarget_bits(parent, expected / 2, expected, 4);
  PHX_EXPECT(faster.ok() && again.ok() && faster.value() == again.value());
  PHX_EXPECT(!retarget_bits(parent, expected, 0, 4).ok());
}

PHX_TEST(cpu_mining_nonce_search) {
  using phantomx::Network;
  phantomx::consensus::CpuMiningParams p;
  p.network = Network::kRegtest;
  p.activation_height = 1;
  p.initial_bits = phantomx::consensus::kRegtestCpuBits;
  p.retarget_window = 0;
  phantomx::consensus::set_cpu_mining_params_for_test(p);

  auto header = make_header(1, phantomx::consensus::kRegtestCpuBits);
  auto nonce = phantomx::consensus::find_cpu_nonce(header, Network::kRegtest, 1000);
  PHX_EXPECT(nonce.ok());
  if (nonce.ok()) {
    header.nonce = nonce.value();
    PHX_EXPECT(phantomx::consensus::cpu_pow_meets_target(header, Network::kRegtest, 1));
  }
  // Impossible target within a tiny search budget fails deterministically.
  auto hard = make_header(1, 0x03000000u);
  PHX_EXPECT(!phantomx::consensus::find_cpu_nonce(hard, Network::kRegtest, 8).ok());
  // Not active at this height: the helper refuses.
  PHX_EXPECT(!phantomx::consensus::find_cpu_nonce(make_header(0, phantomx::consensus::kRegtestCpuBits), Network::kRegtest, 0).ok());
  phantomx::consensus::clear_cpu_mining_params_for_test();
}
