#include "phantomx/consensus/cpu_mining.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <optional>
#include <vector>

#include "phr_yp.h"
#include "phantomx/consensus/pow.hpp"

namespace phantomx::consensus {
namespace {

std::optional<CpuMiningParams> g_test_override;
constexpr std::uint64_t kRatioScale = 1000000ULL; // ppm

using Limbs = std::array<std::uint32_t, 8>; // big-endian 32-bit words

Limbs to_limbs(const std::array<std::uint8_t, 32>& be) {
  Limbs l{};
  for (std::size_t i = 0; i < 8; ++i) {
    l[i] = (static_cast<std::uint32_t>(be[i * 4]) << 24) |
           (static_cast<std::uint32_t>(be[i * 4 + 1]) << 16) |
           (static_cast<std::uint32_t>(be[i * 4 + 2]) << 8) |
           static_cast<std::uint32_t>(be[i * 4 + 3]);
  }
  return l;
}

std::array<std::uint8_t, 32> from_limbs(const Limbs& l) {
  std::array<std::uint8_t, 32> be{};
  for (std::size_t i = 0; i < 8; ++i) {
    be[i * 4] = static_cast<std::uint8_t>((l[i] >> 24) & 0xff);
    be[i * 4 + 1] = static_cast<std::uint8_t>((l[i] >> 16) & 0xff);
    be[i * 4 + 2] = static_cast<std::uint8_t>((l[i] >> 8) & 0xff);
    be[i * 4 + 3] = static_cast<std::uint8_t>(l[i] & 0xff);
  }
  return be;
}

// 256-bit * 32-bit -> 288-bit (nine 32-bit words, big-endian).
std::array<std::uint32_t, 9> mul_small(const Limbs& a, std::uint32_t m) {
  std::array<std::uint32_t, 9> out{};
  std::uint64_t carry = 0;
  for (int i = 7; i >= 0; --i) {
    const std::uint64_t cur = static_cast<std::uint64_t>(a[static_cast<std::size_t>(i)]) * m + carry;
    out[static_cast<std::size_t>(i) + 1] = static_cast<std::uint32_t>(cur & 0xffffffffULL);
    carry = cur >> 32;
  }
  out[0] = static_cast<std::uint32_t>(carry);
  return out;
}

// 288-bit / 32-bit -> 256-bit. Sets overflow when the quotient needs >256 bits.
Limbs div_small(const std::array<std::uint32_t, 9>& a, std::uint32_t d, bool& overflow) {
  overflow = false;
  Limbs q{};
  std::uint64_t rem = 0;
  for (std::size_t i = 0; i < a.size(); ++i) {
    const std::uint64_t cur = (rem << 32) | a[i];
    const std::uint64_t qq = cur / d;
    rem = cur % d;
    if (i == 0) {
      if (qq != 0) overflow = true;
    } else {
      q[i - 1] = static_cast<std::uint32_t>(qq);
    }
  }
  return q;
}

} // namespace

CpuMiningParams cpu_mining_params(Network network) {
  if (g_test_override.has_value() && g_test_override->network == network) return *g_test_override;
  CpuMiningParams p;
  p.network = network;
  if (network == Network::kRegtest) {
    p.activation_height = kRegtestCpuMiningActivationHeight;
    p.initial_bits = kRegtestCpuBits;
    p.retarget_window = 0; // fixed and easy for regtest E2E
  } else {
    p.activation_height = kPublicCpuMiningActivationHeight;
    p.initial_bits = kPublicCpuInitialBits;
    p.retarget_window = kCpuRetargetWindow;
  }
  return p;
}

void set_cpu_mining_params_for_test(const CpuMiningParams& p) { g_test_override = p; }
void clear_cpu_mining_params_for_test() { g_test_override.reset(); }

std::uint64_t cpu_mining_activation_height(Network network) {
  return cpu_mining_params(network).activation_height;
}

bool cpu_mining_active(Network network, std::uint64_t height) {
  const auto p = cpu_mining_params(network);
  return p.enabled && height >= p.activation_height;
}

Hash256Bytes pow_hash(const BlockHeader& header, Network network, std::uint64_t height) {
  if (!cpu_mining_active(network, height)) return block_hash(header);
  const auto bytes = serialize_block_header(header);
  const auto digest = phr::yp::HashHeader(bytes.data(), bytes.size(), "PHR");
  Hash256Bytes out{};
  std::copy(digest.begin(), digest.end(), out.begin());
  return out;
}

bool cpu_pow_meets_target(const BlockHeader& header, Network network, std::uint64_t height) {
  if (!cpu_mining_active(network, height)) return false;
  return hash_meets_target(pow_hash(header, network, height), header.bits);
}

Result<std::uint32_t> retarget_bits(std::uint32_t parent_bits,
                                   std::uint64_t actual_timespan,
                                   std::uint64_t expected_timespan,
                                   std::uint32_t max_adjust_factor) {
  if (expected_timespan == 0) {
    return MakeError(ErrorCode::kInvalidArgument, "retarget expected timespan is zero");
  }
  if (max_adjust_factor == 0) max_adjust_factor = 1;
  const std::uint64_t min_span = std::max<std::uint64_t>(1, expected_timespan / max_adjust_factor);
  const std::uint64_t max_span = (expected_timespan > std::numeric_limits<std::uint64_t>::max() / max_adjust_factor)
                                     ? std::numeric_limits<std::uint64_t>::max()
                                     : expected_timespan * max_adjust_factor;
  actual_timespan = std::clamp(actual_timespan, min_span, max_span);

  // Ratio in ppm, guarded against 64-bit overflow. Clamped to the same factor.
  std::uint64_t ratio_ppm = 0;
  if (actual_timespan > std::numeric_limits<std::uint64_t>::max() / kRatioScale) {
    ratio_ppm = kRatioScale * max_adjust_factor;
  } else {
    ratio_ppm = actual_timespan * kRatioScale / expected_timespan;
  }
  const std::uint64_t min_ppm = std::max<std::uint64_t>(1, kRatioScale / max_adjust_factor);
  const std::uint64_t max_ppm = kRatioScale * max_adjust_factor;
  ratio_ppm = std::clamp(ratio_ppm, min_ppm, max_ppm);

  const auto target = compact_to_target(parent_bits);
  const bool all_zero = std::all_of(target.begin(), target.end(), [](std::uint8_t b) { return b == 0; });
  if (all_zero) return MakeError(ErrorCode::kInvalidArgument, "retarget parent target is zero");

  const auto wide = mul_small(to_limbs(target), static_cast<std::uint32_t>(ratio_ppm));
  bool overflow = false;
  const auto scaled = div_small(wide, static_cast<std::uint32_t>(kRatioScale), overflow);
  if (overflow) {
    // Never wrap around into an easier-than-maximum target.
    return MakeError(ErrorCode::kInvalidArgument, "retarget target overflow");
  }
  const auto next = target_to_compact(from_limbs(scaled));
  if (next == 0) return MakeError(ErrorCode::kInternalError, "retarget produced zero target");
  return next;
}

} // namespace phantomx::consensus
