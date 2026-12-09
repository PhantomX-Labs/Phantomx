#include "phantomx/consensus/mining.hpp"

#include "phantomx/consensus/cpu_mining.hpp"

namespace phantomx::consensus {

Result<std::uint32_t> find_cpu_nonce(BlockHeader header, Network network, std::uint32_t max_nonce) {
  if (!cpu_mining_active(network, header.height)) {
    return MakeError(ErrorCode::kInvalidArgument, "CPU mining is not active at this height");
  }
  for (std::uint32_t nonce = 0;; ++nonce) {
    header.nonce = nonce;
    if (cpu_pow_meets_target(header, network, header.height)) return nonce;
    if (nonce >= max_nonce) break;
  }
  return MakeError(ErrorCode::kInternalError, "CPU nonce exhausted for this header");
}

} // namespace phantomx::consensus
