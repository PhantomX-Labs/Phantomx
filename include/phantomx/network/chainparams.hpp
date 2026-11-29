#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "phantomx/blockchain/genesis.hpp"
#include "phantomx/common/error.hpp"
#include "phantomx/consensus/checkpoint.hpp"
#include "phantomx/network/protocol.hpp"

namespace phantomx::network {

// Built-in chain-parameter seeds. These are trusted local defaults compiled
// into the binary; peers never supply or override them over P2P.
//
// The operator-provided public endpoints are DNS hosts, not HTTP endpoints.
// Any URL scheme/path is stripped before dialing the canonical P2P port.
[[nodiscard]] std::vector<NetAddress> default_seed_peers(Network network);

// Parses a comma-separated seed list. Each entry may be a bare host, a URL,
// or host:port. Entries without a port use the network's canonical P2P port.
[[nodiscard]] Result<std::vector<NetAddress>> parse_seed_peers(std::string_view csv,
                                                              Network network);

// Normalizes "https://host/path" / "[ipv6]:port" style operator input into a
// bare host suitable for getaddrinfo(). Ports are handled separately.
[[nodiscard]] std::string normalize_seed_host(std::string_view value);

// Built-in AssumeUTXO-style checkpoint descriptor. It is compiled into the
// daemon, so a source update automatically reaches every rebuilt node. Peers
// cannot supply or override it. Networks without a trusted descriptor return
// an empty descriptor with the correct network name, which disables checking
// for that network.
[[nodiscard]] consensus::CheckpointDescriptor default_checkpoints(Network network);

}  // namespace phantomx::network
