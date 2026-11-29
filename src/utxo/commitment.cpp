#include "phantomx/utxo/commitment.hpp"

#include <algorithm>
#include <span>
#include <vector>

#include "phantomx/common/serialization.hpp"

namespace phantomx::utxo {
namespace {

struct OrderedUtxo {
  const OutPoint* outpoint;
  const UtxoEntry* entry;
};

bool operator<(const OrderedUtxo& a, const OrderedUtxo& b) {
  if (a.outpoint->txid != b.outpoint->txid) return a.outpoint->txid < b.outpoint->txid;
  return a.outpoint->vout < b.outpoint->vout;
}

}  // namespace

Hash256Bytes utxo_set_commitment(const UtxoSet& set) {
  std::vector<OrderedUtxo> ordered;
  ordered.reserve(set.entries().size());
  for (const auto& [outpoint, entry] : set.entries()) {
    ordered.push_back({&outpoint, &entry});
  }
  std::sort(ordered.begin(), ordered.end());

  BinaryWriter writer;
  writer.write_string(kUtxoCommitmentDomain);
  writer.write_u64(static_cast<std::uint64_t>(ordered.size()));
  for (const auto& item : ordered) {
    writer.write_bytes(std::span<const std::uint8_t>(item.outpoint->txid.data(), item.outpoint->txid.size()));
    writer.write_u32(item.outpoint->vout);
    writer.write_u64(item.entry->amount_atoms);
    writer.write_u8(item.entry->coinbase ? 1 : 0);
    writer.write_u32(item.entry->height);
    writer.write_bytes(std::span<const std::uint8_t>(item.entry->script_pubkey.data(),
                                                     item.entry->script_pubkey.size()));
  }
  return sha256d(writer.buffer());
}

std::string utxo_set_commitment_hex(const UtxoSet& set) {
  const auto hash = utxo_set_commitment(set);
  return to_hex(std::span<const std::uint8_t>(hash.data(), hash.size()));
}

}  // namespace phantomx::utxo
