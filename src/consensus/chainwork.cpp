#include "phantomx/consensus/chainwork.hpp"
#include "phantomx/consensus/pow.hpp"
#include "phantomx/primitives/hash.hpp"
#include <algorithm>

namespace phantomx::consensus {

bool ChainWork::is_zero() const {
  for (auto b : bytes) if (b) return false;
  return true;
}

std::string ChainWork::hex() const {
  return to_hex(std::span<const std::uint8_t>(bytes.data(), bytes.size()));
}

Result<ChainWork> ChainWork::from_hex(std::string_view hex) {
  std::vector<std::uint8_t> v;
  if (!phantomx::from_hex(std::string(hex), v) || v.size() != 32) {
    return MakeError(ErrorCode::kInvalidArgument, "invalid chainwork hex");
  }
  ChainWork w;
  std::copy(v.begin(), v.end(), w.bytes.begin());
  return w;
}

int ChainWork::compare(const ChainWork& other) const {
  for (size_t i = 0; i < 32; ++i) {
    if (bytes[i] < other.bytes[i]) return -1;
    if (bytes[i] > other.bytes[i]) return 1;
  }
  return 0;
}

Result<ChainWork> chainwork_add(const ChainWork& a, const ChainWork& b) {
  ChainWork out;
  unsigned carry = 0;
  for (int i = 31; i >= 0; --i) {
    unsigned sum = static_cast<unsigned>(a.bytes[i]) + static_cast<unsigned>(b.bytes[i]) + carry;
    out.bytes[i] = static_cast<std::uint8_t>(sum & 0xffu);
    carry = sum >> 8;
  }
  if (carry) return MakeError(ErrorCode::kInvalidArgument, "chainwork overflow");
  return out;
}

// work = floor(2^256 / (target + 1)) for target in [1,2^256-1]
// Implemented with 257-bit division over 32-byte big-endian values.
static std::array<std::uint8_t, 32> target_from_compact_checked(std::uint32_t compact_bits, bool& ok) {
  ok = compact_bits != 0;
  auto t = compact_to_target(compact_bits);
  if (!ok) return t;
  bool z = true;
  for (auto b : t) if (b) { z = false; break; }
  if (z) ok = false;
  return t;
}

Result<ChainWork> work_from_compact_bits(std::uint32_t compact_bits) {
  bool ok = false;
  auto target = target_from_compact_checked(compact_bits, ok);
  if (!ok) return MakeError(ErrorCode::kInvalidArgument, "invalid compact bits for work");

  // divisor = target + 1 as 33-byte big-endian (index 0 = MSB)
  std::array<std::uint8_t, 33> divisor{};
  std::copy(target.begin(), target.end(), divisor.begin() + 1);
  unsigned carry = 1;
  for (int i = 32; i >= 1; --i) {
    unsigned sum = static_cast<unsigned>(divisor[i]) + carry;
    divisor[i] = static_cast<std::uint8_t>(sum & 0xffu);
    carry = sum >> 8;
    if (!carry) break;
  }
  if (carry) {
    // target+1 == 2^256, work = 1
    ChainWork w; w.bytes[31] = 1; return w;
  }

  // dividend = 2^256: bit 256 set, bits 255..0 zero. Quotient is 256 bits.
  std::array<std::uint8_t, 33> rem{}; // zero
  ChainWork q;
  for (int bit = 256; bit >= 0; --bit) {
    // rem = rem*2 + dividend_bit
    unsigned c = (bit == 256) ? 1u : 0u; // bring in dividend bit
    for (int i = 32; i >= 0; --i) {
      unsigned v = (static_cast<unsigned>(rem[i]) << 1) | c;
      rem[i] = static_cast<std::uint8_t>(v & 0xffu);
      c = (v >> 8) & 1u;
    }
    // if rem >= divisor: rem -= divisor; if bit < 256 set quotient bit
    bool ge = true;
    for (int i = 0; i <= 32; ++i) {
      if (rem[i] > divisor[i]) { ge = true; break; }
      if (rem[i] < divisor[i]) { ge = false; break; }
      if (i == 32) ge = true;
    }
    if (ge) {
      unsigned borrow = 0;
      for (int i = 32; i >= 0; --i) {
        int d = static_cast<int>(rem[i]) - static_cast<int>(divisor[i]) - static_cast<int>(borrow);
        if (d < 0) { d += 256; borrow = 1; } else borrow = 0;
        rem[i] = static_cast<std::uint8_t>(d);
      }
      if (bit < 256) {
        int byteIdx = 31 - (bit / 8);
        int bitInByte = bit % 8; // LSB at bit 0 within byte? big-endian 256-bit: bytes[31] is least significant
        q.bytes[byteIdx] |= static_cast<std::uint8_t>(1u << bitInByte);
      }
    }
  }
  // q must fit in 256 bits; bit 256 would mean >=2^256 impossible given divisor>=2
  return q;
}

Result<ChainWork> ChainWork::from_compact_bits(std::uint32_t compact_bits) {
  return work_from_compact_bits(compact_bits);
}

} // namespace phantomx::consensus
