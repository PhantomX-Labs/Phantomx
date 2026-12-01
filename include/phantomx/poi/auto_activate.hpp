#pragma once

#include "phantomx/blockchain/genesis.hpp"

namespace phantomx::poi {

struct AutoActivateResolution {
  bool enabled = false;
  bool blocked_by_mainnet = false;
};

// Auto-activation is always opt-in. On mainnet it stays off unless an operator
// explicitly supplies the controlled-environment override. This is a pure
// policy helper so both the daemon and unit tests exercise the exact guard.
[[nodiscard]] inline AutoActivateResolution resolve_auto_activate(Network network,
                                                                  bool requested,
                                                                  bool allow_mainnet) {
  AutoActivateResolution resolution;
  resolution.enabled = requested;
  if (requested && network == Network::kMainnet && !allow_mainnet) {
    resolution.enabled = false;
    resolution.blocked_by_mainnet = true;
  }
  return resolution;
}

}  // namespace phantomx::poi
