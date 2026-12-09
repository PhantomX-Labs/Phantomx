#pragma once

#include <cstdint>

#include "phantomx/blockchain/genesis.hpp"
#include "phantomx/common/error.hpp"
#include "phantomx/primitives/block.hpp"

namespace phantomx::consensus {

// Searches a nonce for a CPU-mined block header (PHR-256-YP after activation).
// The caller supplies a fully-formed header except for `nonce`. Returns the
// first nonce whose PoW meets the header target.
[[nodiscard]] Result<std::uint32_t> find_cpu_nonce(BlockHeader header, Network network,
                                                  std::uint32_t max_nonce = 0xFFFFFFFFu);

} // namespace phantomx::consensus
