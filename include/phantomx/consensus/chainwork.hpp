#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include "phantomx/common/error.hpp"

namespace phantomx::consensus {

struct ChainWork {
  std::array<std::uint8_t, 32> bytes{}; // big-endian 256-bit

  static ChainWork zero() { return {}; }
  [[nodiscard]] bool is_zero() const;
  [[nodiscard]] std::string hex() const;
  [[nodiscard]] static Result<ChainWork> from_hex(std::string_view hex);
  [[nodiscard]] static Result<ChainWork> from_compact_bits(std::uint32_t compact_bits);
  [[nodiscard]] int compare(const ChainWork& other) const;
  bool operator==(const ChainWork& o) const { return bytes == o.bytes; }
  bool operator!=(const ChainWork& o) const { return !(*this == o); }
  bool operator<(const ChainWork& o) const { return compare(o) < 0; }
  bool operator<=(const ChainWork& o) const { return compare(o) <= 0; }
  bool operator>(const ChainWork& o) const { return compare(o) > 0; }
  bool operator>=(const ChainWork& o) const { return compare(o) >= 0; }
};

[[nodiscard]] Result<ChainWork> chainwork_add(const ChainWork& a, const ChainWork& b);
[[nodiscard]] Result<ChainWork> work_from_compact_bits(std::uint32_t compact_bits);

} // namespace phantomx::consensus
