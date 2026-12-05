#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "phantomx/common/error.hpp"
#include "phantomx/primitives/hash.hpp"

namespace phantomx {

inline constexpr std::uint32_t kTxVersionV1 = 1;
inline constexpr std::uint8_t kTxKindStandard = 0;
inline constexpr std::uint8_t kTxKindCoinbase = 1;
// Pool/verifier registry tx kinds (v7.2). Payload carried in OP_RETURN output.
inline constexpr std::uint8_t kTxKindPoolRegister   = 2;
inline constexpr std::uint8_t kTxKindPoolUpdate     = 3;
inline constexpr std::uint8_t kTxKindPoolExit       = 4;
inline constexpr std::uint8_t kTxKindPoolTopUp      = 5;
inline constexpr std::uint8_t kTxKindPoolWithdraw   = 6;
inline constexpr std::uint8_t kTxKindVerifierRegister = 7;
inline constexpr std::uint8_t kTxKindVerifierExit     = 8;
inline constexpr std::uint8_t kTxKindVerifierSlash    = 9;
inline constexpr std::uint8_t kTxKindPoolSlash        = 10;

inline constexpr std::uint8_t kBondRolePool = 1;
inline constexpr std::uint8_t kBondRoleVerifier = 2;
inline constexpr std::uint8_t kScriptBondV1 = 0x02; // 0x02 || role(1) || entity_id32 || owner_hash32
inline constexpr std::uint8_t kScriptIncentivePoolV1 = 0x03; // 0x03 || "PHXINC1" tag (unspendable except consensus release)

struct OutPoint {
  Hash256Bytes txid{};
  std::uint32_t vout = 0;
};

struct TxIn {
  OutPoint prevout;
  std::vector<std::uint8_t> script_sig;
  std::uint32_t sequence = 0xFFFFFFFFu;
};

struct TxOut {
  std::uint64_t amount_atoms = 0;
  std::vector<std::uint8_t> script_pubkey;
};

struct Transaction {
  std::uint32_t version = kTxVersionV1;
  std::uint8_t kind = kTxKindStandard;
  std::vector<TxIn> inputs;
  std::vector<TxOut> outputs;
  std::uint32_t locktime = 0;
};

[[nodiscard]] std::vector<std::uint8_t> serialize_transaction(const Transaction& tx);
[[nodiscard]] Result<Transaction> deserialize_transaction(std::span<const std::uint8_t> bytes);
[[nodiscard]] Hash256Bytes txid(const Transaction& tx);

}  // namespace phantomx
