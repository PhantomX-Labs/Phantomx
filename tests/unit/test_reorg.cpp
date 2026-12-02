#include <chrono>
#include <filesystem>
#include <set>
#include <string>

#include "../test_framework.hpp"
#include "phantomx/blockchain/chain.hpp"
#include "phantomx/blockchain/genesis.hpp"
#include "phantomx/primitives/merkle.hpp"

namespace {

std::filesystem::path tmp_db(const std::string& name) {
  auto p = std::filesystem::temp_directory_path() / ("phantomx-reorg-" + name + "-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".db");
  std::error_code ec;
  std::filesystem::remove(p, ec);
  std::filesystem::remove(p.string() + "-wal", ec);
  std::filesystem::remove(p.string() + "-shm", ec);
  return p;
}

phantomx::Block make_block(std::uint32_t height, const phantomx::Hash256Bytes& prev, std::uint32_t nonce = 0, std::uint32_t bits = 0x207fffff) {
  phantomx::Block b;
  b.header.version = phantomx::kBlockVersionV1;
  b.header.prev_hash = prev;
  b.header.timestamp = 1767225600ULL + height;
  b.header.height = height;
  b.header.nonce = nonce;
  b.header.bits = bits;
  phantomx::Transaction cb;
  cb.version = phantomx::kTxVersionV1;
  cb.kind = phantomx::kTxKindCoinbase;
  phantomx::TxIn in;
  in.prevout.txid = {};
  in.prevout.vout = 0xFFFFFFFFu;
  std::string msg = "cb-" + std::to_string(height) + "-" + std::to_string(nonce);
  in.script_sig.assign(msg.begin(), msg.end());
  cb.inputs.push_back(in);
  phantomx::TxOut out;
  out.amount_atoms = 0;
  std::string spk = "out";
  out.script_pubkey.assign(spk.begin(), spk.end());
  cb.outputs.push_back(out);
  b.transactions.push_back(cb);
  std::vector<phantomx::Hash256Bytes> txids{phantomx::txid(cb)};
  b.header.merkle_root = phantomx::merkle_root(std::move(txids));
  return b;
}

} // namespace

PHX_TEST(rc2_reorg_to_higher_chainwork) {
  auto path = tmp_db("higher");
  auto db = phantomx::blockchain::ChainDatabase::open(path);
  PHX_EXPECT(db.ok());
  auto genesis = phantomx::genesis_block(phantomx::Network::kRegtest);
  auto ghash = phantomx::block_hash(genesis.header);

  auto a1 = make_block(1, ghash, 1);
  auto a2 = make_block(2, phantomx::block_hash(a1.header), 1);
  PHX_EXPECT(db.value().apply_block(a1).ok());
  PHX_EXPECT(db.value().apply_block(a2).ok());

  // Fork from genesis: b1,b2,b3 (more cumulative work)
  auto b1 = make_block(1, ghash, 2);
  auto b2 = make_block(2, phantomx::block_hash(b1.header), 2);
  auto b3 = make_block(3, phantomx::block_hash(b2.header), 2);
  PHX_EXPECT(db.value().consider_block_for_reorg(b1).ok());
  auto r2 = db.value().consider_block_for_reorg(b2);
  PHX_EXPECT(r2.ok());
  // b2 has equal chainwork to a2; D02 tie-break may or may not reorg.
  auto r3 = db.value().consider_block_for_reorg(b3);
  PHX_EXPECT(r3.ok());
  // After b3, candidate has more chainwork than a2 - must be on b3.
  auto tip = db.value().tip();
  PHX_EXPECT(tip.ok() && tip.value().has_value());
  PHX_EXPECT_EQ(static_cast<long long>(tip.value()->height), 3LL);
  PHX_EXPECT(tip.value()->hash == phantomx::block_hash(b3.header));
  // If b2 didn't reorg, b3 must have reorged. If b2 did reorg, b3 extended.
  if (!r2.value().reorged) {
    PHX_EXPECT(r3.value().reorged);
  }
  std::error_code ec; std::filesystem::remove(path, ec);
}

PHX_TEST(rc2_reorg_rejected_max_depth) {
  auto path = tmp_db("depth");
  auto db = phantomx::blockchain::ChainDatabase::open(path);
  PHX_EXPECT(db.ok());
  auto genesis = phantomx::genesis_block(phantomx::Network::kRegtest);
  auto prev = phantomx::block_hash(genesis.header);
  // build active chain of 102 blocks
  for (uint32_t h = 1; h <= 102; ++h) {
    auto b = make_block(h, prev, h);
    auto r = db.value().apply_block(b);
    PHX_EXPECT(r.ok());
    prev = phantomx::block_hash(b.header);
  }
  // fork from genesis (depth 102 > 100)
  auto f1 = make_block(1, phantomx::block_hash(genesis.header), 999);
  auto fprev = phantomx::block_hash(f1.header);
  PHX_EXPECT(db.value().consider_block_for_reorg(f1).ok());
  for (uint32_t h = 2; h <= 103; ++h) {
    auto fb = make_block(h, fprev, 999 + h);
    auto rr = db.value().consider_block_for_reorg(fb);
    PHX_EXPECT(rr.ok());
    if (rr.value().reorged) { PHX_EXPECT(false); break; }
    fprev = phantomx::block_hash(fb.header);
  }
  auto tip = db.value().tip();
  PHX_EXPECT(tip.ok() && tip.value().has_value());
  PHX_EXPECT_EQ(static_cast<long long>(tip.value()->height), 102LL);
  std::error_code ec; std::filesystem::remove(path, ec);
}

PHX_TEST(rc2_reorg_rejected_finality_boundary) {
  auto path = tmp_db("finality");
  auto db = phantomx::blockchain::ChainDatabase::open(path);
  PHX_EXPECT(db.ok());
  auto genesis = phantomx::genesis_block(phantomx::Network::kRegtest);
  auto ghash = phantomx::block_hash(genesis.header);
  auto a1 = make_block(1, ghash, 1);
  auto a2 = make_block(2, phantomx::block_hash(a1.header), 1);
  PHX_EXPECT(db.value().apply_block(a1).ok());
  PHX_EXPECT(db.value().apply_block(a2).ok());
  // finalize height 1
  PHX_EXPECT(db.value().set_metadata("finalized_height", "1").ok());
  PHX_EXPECT(db.value().set_metadata("finalized_hash", phantomx::to_hex(std::span<const std::uint8_t>(phantomx::block_hash(a1.header).data(), 32))).ok());

  // fork from genesis would need to disconnect below finalized - should reject
  auto b1 = make_block(1, ghash, 2);
  auto b2 = make_block(2, phantomx::block_hash(b1.header), 2);
  auto b3 = make_block(3, phantomx::block_hash(b2.header), 2);
  PHX_EXPECT(db.value().consider_block_for_reorg(b1).ok());
  PHX_EXPECT(db.value().consider_block_for_reorg(b2).ok());
  auto r3 = db.value().consider_block_for_reorg(b3);
  PHX_EXPECT(r3.ok());
  PHX_EXPECT(!r3.value().reorged);
  PHX_EXPECT(r3.value().reason == "finality_boundary");
  auto tip = db.value().tip();
  PHX_EXPECT(tip.ok() && tip.value().has_value());
  PHX_EXPECT_EQ(static_cast<long long>(tip.value()->height), 2LL);
  std::error_code ec; std::filesystem::remove(path, ec);
}
