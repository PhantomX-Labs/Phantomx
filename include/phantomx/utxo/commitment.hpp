#pragma once

#include <string>
#include <string_view>

#include "phantomx/primitives/hash.hpp"
#include "phantomx/utxo/utxo.hpp"

namespace phantomx::utxo {

// Domain-separated SHA-256d commitment over the canonical sorted UTXO set.
// Used by the AssumeUTXO-style checkpoint sample so `hash_serialized` always
// describes the UTXO set at a replayed height, never the current tip.
inline constexpr std::string_view kUtxoCommitmentDomain = "PHX/assumeutxo/utxo-set/v1";

[[nodiscard]] Hash256Bytes utxo_set_commitment(const UtxoSet& set);
[[nodiscard]] std::string utxo_set_commitment_hex(const UtxoSet& set);

}  // namespace phantomx::utxo
