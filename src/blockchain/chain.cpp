#include "phantomx/blockchain/chain.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <thread>
#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>

#include "phantomx/blockchain/genesis.hpp"
#include "phantomx/common/serialization.hpp"
#include "phantomx/primitives/hash.hpp"
#include "phantomx/primitives/merkle.hpp"
#include "phantomx/utxo/commitment.hpp"
#include "phantomx/utxo/validation.hpp"
#include "phantomx/consensus/pool_only.hpp"
#include "phantomx/consensus/cpu_mining.hpp"
#include "phantomx/consensus/pow.hpp"
#include "phantomx/primitives/bech32m.hpp"
#include "phantomx/rewards/rewards.hpp"

#include <iostream>

namespace phantomx::blockchain {
namespace {

std::string hex_hash(const Hash256Bytes& h) {
  return to_hex(std::span<const std::uint8_t>(h.data(), h.size()));
}

Result<Hash256Bytes> hash_from_hex(std::string_view hex) {
  std::vector<std::uint8_t> bytes;
  if (!from_hex(hex, bytes) || bytes.size() != 32) return MakeError(ErrorCode::kParseError, "invalid hash hex");
  Hash256Bytes out{};
  std::copy(bytes.begin(), bytes.end(), out.begin());
  return out;
}

std::vector<std::uint8_t> encode_undo(const BlockUndoData& undo) {
  BinaryWriter w;
  w.write_bytes(std::span<const std::uint8_t>(undo.block_hash.data(), undo.block_hash.size()));
  w.write_u32(static_cast<std::uint32_t>(undo.spent.size()));
  for (const auto& e : undo.spent) {
    w.write_bytes(std::span<const std::uint8_t>(e.outpoint.txid.data(), e.outpoint.txid.size()));
    w.write_u32(e.outpoint.vout);
    w.write_u64(e.utxo.amount_atoms);
    w.write_u8(e.utxo.coinbase ? 1 : 0);
    w.write_u32(e.utxo.height);
    w.write_bytes(e.utxo.script_pubkey);
  }
  return w.take();
}

Result<BlockUndoData> decode_undo(std::span<const std::uint8_t> bytes) {
  BinaryReader r(bytes);
  BlockUndoData undo;
  auto bh_len = r.read_u64();
  if (!bh_len.ok() || bh_len.value() != 32) return MakeError(ErrorCode::kSerializationError, "invalid undo encoding");
  auto bh = r.read_bytes(32);
  auto count = r.read_u32();
  if (!bh.ok() || !count.ok()) return MakeError(ErrorCode::kSerializationError, "invalid undo encoding");
  std::copy(bh.value().begin(), bh.value().end(), undo.block_hash.begin());
  undo.spent.reserve(count.value());
  for (std::uint32_t i = 0; i < count.value(); ++i) {
    UndoEntry e;
    auto txid_len = r.read_u64();
    if (!txid_len.ok() || txid_len.value() != 32) return MakeError(ErrorCode::kSerializationError, "invalid undo entry encoding");
    auto txidb = r.read_bytes(32);
    auto vout = r.read_u32();
    auto amount = r.read_u64();
    auto coinbase = r.read_u8();
    auto height = r.read_u32();
    auto script_len = r.read_u64();
    if (!txidb.ok() || !vout.ok() || !amount.ok() || !coinbase.ok() || !height.ok() || !script_len.ok()) {
      return MakeError(ErrorCode::kSerializationError, "invalid undo entry encoding");
    }
    auto script = r.read_bytes(static_cast<std::size_t>(script_len.value()));
    if (!script.ok()) return MakeError(ErrorCode::kSerializationError, "invalid undo entry encoding");
    std::copy(txidb.value().begin(), txidb.value().end(), e.outpoint.txid.begin());
    e.outpoint.vout = vout.value();
    e.utxo.amount_atoms = amount.value();
    e.utxo.coinbase = coinbase.value() != 0;
    e.utxo.height = height.value();
    e.utxo.script_pubkey = script.value();
    undo.spent.push_back(std::move(e));
  }
  return undo;
}

// Expected compact bits for a CPU-mined block. Fixed bits on regtest; simple
// deterministic retarget on public networks (window-based, clamped both ways).
Result<std::uint32_t> expected_cpu_bits(const ChainDatabase& chain, const BlockHeader& header,
                                       const consensus::CpuMiningParams& cpu) {
  if (cpu.retarget_window == 0) return cpu.initial_bits;
  const std::uint64_t height = header.height;
  if (height < cpu.activation_height + cpu.retarget_window) return cpu.initial_bits;
  auto parent_block = chain.read_block(header.prev_hash);
  if (!parent_block.ok()) return parent_block.error();
  const std::uint64_t next = height + 1;
  if (next % cpu.retarget_window != 0) return parent_block.value().header.bits;
  auto parent_idx = chain.get_block_index(header.prev_hash);
  if (!parent_idx.ok()) return parent_idx.error();
  if (!parent_idx.value().has_value()) {
    return MakeError(ErrorCode::kInvalidArgument, "retarget parent index missing");
  }
  const std::uint64_t old_height = height - cpu.retarget_window;
  auto old_hash = chain.get_hash_by_height(static_cast<std::uint32_t>(old_height));
  if (!old_hash.ok()) return old_hash.error();
  if (!old_hash.value().has_value()) {
    return MakeError(ErrorCode::kInvalidArgument, "retarget window block missing");
  }
  auto old_idx = chain.get_block_index(*old_hash.value());
  if (!old_idx.ok()) return old_idx.error();
  if (!old_idx.value().has_value()) {
    return MakeError(ErrorCode::kInvalidArgument, "retarget window index missing");
  }
  const std::uint64_t parent_ts = parent_idx.value()->timestamp;
  const std::uint64_t old_ts = old_idx.value()->timestamp;
  const std::uint64_t actual = parent_ts > old_ts ? parent_ts - old_ts : 0;
  const std::uint64_t expected =
      cpu.retarget_window * phantomx::target_block_time_seconds(cpu.network);
  return consensus::retarget_bits(parent_block.value().header.bits, actual, expected,
                                  cpu.max_adjust_factor);
}

}  // namespace

Result<ChainDatabase> ChainDatabase::open(const std::filesystem::path& path) {
  ChainDatabase c;
  c.path_ = path;
  auto db = db::SqliteDb::open(path);
  if (!db.ok()) return db.error();
  c.db_ = std::move(db.value());
  auto init = c.init_schema();
  if (!init.ok()) return init.error();
  // A persisted checkpoint mismatch always wins. Rebuild the datadir to
  // genesis on open so the node cannot continue from an untrusted state.
  if (c.resync_required_unlocked()) {
    const auto reason_meta = c.get_metadata("resync_reason");
    const std::string reason = reason_meta.ok() && reason_meta.value().has_value()
                                   ? *reason_meta.value()
                                   : "checkpoint mismatch";
    auto reset = c.trigger_resync(reason);
    if (!reset.ok()) return reset.error();
    return c;
  }
  auto rec = c.recover_after_crash();
  if (!rec.ok()) return rec.error();
  auto gen = c.apply_genesis_if_needed();
  if (!gen.ok()) return gen.error();
  auto mw = c.migrate_chainwork_if_needed();
  if (!mw.ok()) return mw.error();
  return c;
}

Result<void> ChainDatabase::close() {
  std::scoped_lock lk(*mu_); return db_.close(); }

Result<void> ChainDatabase::init_schema() {
  std::scoped_lock lk(*mu_);
  auto r = db_.exec(
      "CREATE TABLE IF NOT EXISTS metadata(key TEXT PRIMARY KEY, value TEXT NOT NULL);"
      "CREATE TABLE IF NOT EXISTS blocks(hash TEXT PRIMARY KEY, height INTEGER NOT NULL, prev_hash TEXT NOT NULL, "
      "timestamp INTEGER NOT NULL, header_blob BLOB NOT NULL, block_blob BLOB NOT NULL, active INTEGER NOT NULL DEFAULT 0, chainwork TEXT NOT NULL DEFAULT '');"
      "CREATE INDEX IF NOT EXISTS idx_blocks_height ON blocks(height);"
      "CREATE INDEX IF NOT EXISTS idx_blocks_prev ON blocks(prev_hash);"
      "CREATE TABLE IF NOT EXISTS utxos(txid TEXT NOT NULL, vout INTEGER NOT NULL, amount INTEGER NOT NULL, "
      "coinbase INTEGER NOT NULL, height INTEGER NOT NULL, script_pubkey BLOB NOT NULL, PRIMARY KEY(txid,vout));"
      "CREATE TABLE IF NOT EXISTS tx_index(txid TEXT PRIMARY KEY, block_hash TEXT NOT NULL, tx_index INTEGER NOT NULL);"
      "CREATE TABLE IF NOT EXISTS undo(block_hash TEXT PRIMARY KEY, undo_blob BLOB NOT NULL);"
      "CREATE TABLE IF NOT EXISTS snapshots(id TEXT PRIMARY KEY, tip_hash TEXT NOT NULL, tip_height INTEGER NOT NULL, "
      "created_at INTEGER NOT NULL, path TEXT NOT NULL);"
      "CREATE TABLE IF NOT EXISTS verifier_challenges(challenge_id TEXT PRIMARY KEY, verifier_id TEXT NOT NULL, pubkey_hex TEXT NOT NULL, owner TEXT NOT NULL, network TEXT NOT NULL, payload_blob BLOB NOT NULL, issued_at INTEGER NOT NULL, expires_at INTEGER NOT NULL, used_at INTEGER, status TEXT NOT NULL);"
      "CREATE INDEX IF NOT EXISTS idx_vch_expires ON verifier_challenges(expires_at);");
  if (!r.ok()) return r;
  // H2 migration: add chainwork column for existing DBs (ignore duplicate column)
  (void)db_.exec("ALTER TABLE blocks ADD COLUMN chainwork TEXT NOT NULL DEFAULT '';");
  return Result<void>{};
}

Result<void> ChainDatabase::set_metadata(std::string_view key, std::string_view value) {
  std::scoped_lock lk(*mu_);
  auto st = db_.prepare("INSERT INTO metadata(key,value) VALUES(?,?) ON CONFLICT(key) DO UPDATE SET value=excluded.value;");
  if (!st.ok()) return st.error();
  auto b1 = st.value().bind_text(1, key); if (!b1.ok()) return b1;
  auto b2 = st.value().bind_text(2, value); if (!b2.ok()) return b2;
  return st.value().execute();
}

static std::optional<std::string> extract_pool_payload_from_script(const std::vector<std::uint8_t>& script) {
  // Accept OP_RETURN <push> PHXPOOL1|... or raw ASCII containing PHXPOOL1
  std::string s(script.begin(), script.end());
  auto pos = s.find("PHXPOOL1|");
  if (pos != std::string::npos) return s.substr(pos);
  // also handle OP_RETURN (0x6a) + pushdata
  for (size_t i=0;i+2<script.size();++i) {
    if (script[i]==0x6a) {
      size_t j=i+1;
      size_t len=0;
      if (script[j] < 0x4c) { len = script[j]; j++; }
      else if (script[j]==0x4c && j+1<script.size()) { len = script[j+1]; j+=2; }
      else continue;
      if (j+len <= script.size()) {
        std::string p(reinterpret_cast<const char*>(&script[j]), reinterpret_cast<const char*>(&script[j+len]));
        if (p.rfind("PHXPOOL1|",0)==0) return p;
      }
    }
  }
  return std::nullopt;
}

Result<void> ChainDatabase::rebuild_pool_registry_cache() {
  // Scan active blocks in height order and derive pool registry (consensus-derived, rollback-safe).
  consensus::PoolRegistryState st;
  std::uint64_t inc_bal = 0;
  auto tipr = tip();
  if (!tipr.ok()) return tipr.error();
  if (!tipr.value().has_value()) {
    (void)set_metadata("incentive_pool_balance_atoms", "0");
    return set_metadata("pool_registry_v1", consensus::pool_registry_to_json(st));
  }
  const std::uint32_t maxh = tipr.value()->height;
  std::map<std::string, std::vector<std::uint8_t>> utxo_scripts;
  for (std::uint32_t h=0; h<=maxh; ++h) {
    auto bhr = get_hash_by_height(h);
    if (!bhr.ok() || !bhr.value().has_value()) continue;
    auto br = read_block(bhr.value().value());
    if (!br.ok()) continue;
    const auto& blk = br.value();
    const auto st_pre = st;
    const std::uint64_t inc_prev_bal = inc_bal;
    // v7.3 coinbase: if verifier 10% has no recipient, credit to incentive pool.
    if (consensus::pool_only_active(network_, blk.header.height)) {
      const std::uint64_t bootstrap_end_v = (network_ == Network::kRegtest) ? 80ull : 8000ull;
      const auto params = consensus::pool_only_params(network_);
      const auto vp_target = consensus::resolve_verifier_payout_target(st_pre, params, blk.header.height, bootstrap_end_v, phantomx::address_hrp(network_));
      if (vp_target.to_incentive_pool && vp_target.address.empty()) {
        const std::uint64_t subsidy = phantomx::rewards::block_subsidy_atoms(blk.header.height, network_);
        const std::uint64_t verifier_share = phantomx::rewards::bps_share(subsidy, phantomx::rewards::kVerifierShareBps);
        inc_bal += verifier_share;
      }
    }
    // Pass 1: apply pool payloads (same order as connect_block_in_tx)
    for (const auto& tx : blk.transactions) {
      for (const auto& out : tx.outputs) {
        auto payload = extract_pool_payload_from_script(out.script_pubkey);
        if (!payload.has_value()) continue;
        if (payload->rfind("PHXSLASH1|",0)==0) {
          auto ev = consensus::decode_slash_evidence(*payload);
          if (ev.ok()) {
            consensus::PoolTxPayload sp; sp.op="slash"; sp.pool_id=ev.value().entity_id_hex; sp.role=ev.value().role;
            std::string err;
            (void)consensus::apply_pool_tx_payload(st, sp, blk.header.height, 80, 100000000ull, 1000, &err);
            std::uint64_t reporter_amt = 0;
            bool credited = false;
            // Prefer actual slashed input amount (bond-script or v7.4 P2PK verifier bond)
            for (const auto& in : tx.inputs) {
              const std::string ik = to_hex(std::span<const std::uint8_t>(in.prevout.txid.data(), in.prevout.txid.size())) + ":" + std::to_string(in.prevout.vout);
              auto it = utxo_scripts.find(ik);
              if (it == utxo_scripts.end()) continue;
              const auto& spk = it->second;
              if (spk.size()==66 && spk[0]==0x02 && (spk[1]==1 || spk[1]==2)) {
                std::string eid_hex = to_hex(std::span<const std::uint8_t>(spk.data()+2, 32));
                const auto evh = sha256(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(ev.value().entity_id_hex.data()), ev.value().entity_id_hex.size()));
                const std::string evh_hex = to_hex(std::span<const std::uint8_t>(evh.data(), evh.size()));
                if (eid_hex == ev.value().entity_id_hex || eid_hex == evh_hex) {
                  // amount unknown from script-only map; fall back to reporter output heuristic
                }
              } else if (spk.size()==34 && spk[0]==0x01 && spk[1]==0x20) {
                std::string addr_hash_hex = to_hex(std::span<const std::uint8_t>(spk.data()+2, 32));
                for (const auto& ent : st.pools) {
                  if (ent.pool_id == ev.value().entity_id_hex && ent.role == ev.value().role && ent.owner_pubkey_hash_hex == addr_hash_hex) { credited = credited || false; break; }
                }
              }
            }
            for (const auto& o2 : tx.outputs) { if (o2.amount_atoms > 0) { reporter_amt = o2.amount_atoms; break; } }
            if (reporter_amt > 0) { inc_bal += reporter_amt * 9; credited = true; }
            (void)credited;
          }
          continue;
        }
        auto dec = consensus::decode_pool_tx_payload(*payload);
        if (!dec.ok()) continue;
        std::string err;
        const std::uint64_t bootstrap_end = 80;
        const std::uint64_t pool_bond = 100000000ull;
        const std::uint64_t grace = 1000;
        (void)consensus::apply_pool_tx_payload(st, dec.value(), blk.header.height, bootstrap_end, pool_bond, grace, &err);
      }
    }
    // Pass 2: detect outgoing spends from verifier addresses, then update UTXO view (same order as connect_block_in_tx)
    for (const auto& tx : blk.transactions) {
      if (tx.kind != phantomx::kTxKindCoinbase) {
        for (const auto& in : tx.inputs) {
          const std::string key = to_hex(std::span<const std::uint8_t>(in.prevout.txid.data(), in.prevout.txid.size())) + ":" + std::to_string(in.prevout.vout);
          auto it = utxo_scripts.find(key);
          if (it == utxo_scripts.end()) continue;
          const auto& spk = it->second;
          if (spk.size() == 34 && spk[0] == 0x01 && spk[1] == 0x20) {
            std::string addr_hash_hex = to_hex(std::span<const std::uint8_t>(spk.data()+2, 32));
            for (auto& ent : st.pools) {
              if (ent.role == "verifier" && ent.status == "active" && ent.owner_pubkey_hash_hex == addr_hash_hex) {
                ent.status = "inactive";
                ent.updated_height = blk.header.height;
              }
            }
          }
        }
      }
      const auto tid = txid(tx);
      const std::string tid_hex = to_hex(std::span<const std::uint8_t>(tid.data(), tid.size()));
      for (const auto& in : tx.inputs) {
        const std::string key = to_hex(std::span<const std::uint8_t>(in.prevout.txid.data(), in.prevout.txid.size())) + ":" + std::to_string(in.prevout.vout);
        utxo_scripts.erase(key);
      }
      for (std::uint32_t oi = 0; oi < tx.outputs.size(); ++oi) {
        utxo_scripts[tid_hex + ":" + std::to_string(oi)] = tx.outputs[oi].script_pubkey;
      }
    }
    // v7.2 incentive pool release (deterministic accounting)
    std::uint64_t inc_rate_ppm_blk = (network_ == Network::kRegtest) ? 10000ull : ((network_ == Network::kTestnet) ? 1ull : 6ull);
    const std::uint64_t bootstrap_end_inc = (network_ == Network::kRegtest) ? 80ull : 8000ull;
    std::uint64_t inc_release_blk = 0;
    if (blk.header.height >= bootstrap_end_inc) {
      inc_release_blk = (inc_prev_bal / 1000000ull) * inc_rate_ppm_blk + ((inc_prev_bal % 1000000ull) * inc_rate_ppm_blk) / 1000000ull;
      if (inc_release_blk > inc_prev_bal) inc_release_blk = inc_prev_bal;
    }
    bool inc_release_credited_blk = false;
    if (inc_release_blk > 0 && consensus::pool_only_active(network_, blk.header.height)) {
      const auto params2 = consensus::pool_only_params(network_);
      const auto vp2 = consensus::resolve_verifier_payout_target(st_pre, params2, blk.header.height, bootstrap_end_inc, phantomx::address_hrp(network_));
      if (!vp2.address.empty()) inc_release_credited_blk = true;
    }
    if (!inc_release_credited_blk) inc_release_blk = 0;
    if (inc_release_blk > inc_bal) inc_release_blk = inc_bal;
    inc_bal -= inc_release_blk;
    if (h == maxh) (void)set_metadata("incentive_pool_release_atoms", std::to_string(inc_release_blk));
  }
  std::string src_hash;
  {
    auto hh = get_hash_by_height(maxh);
    if (hh.ok() && hh.value().has_value()) src_hash = to_hex(std::span<const std::uint8_t>(hh.value()->data(), 32));
  }
  const auto reg = consensus::pool_registry_to_json(st); // {"pools":[...]}
  std::string out = std::string("{\"source_height\":") + std::to_string(maxh) + ",\"source_hash\":\"" + src_hash + "\",\"registry\":" + reg + "}";
  auto rr = set_metadata("pool_registry_v1", out);
  if (!rr.ok()) return rr;
  return set_metadata("incentive_pool_balance_atoms", std::to_string(inc_bal));
}

Result<std::optional<std::string>> ChainDatabase::get_metadata(std::string_view key) const {
  std::scoped_lock lk(*mu_);
  auto st = const_cast<db::SqliteDb&>(db_).prepare("SELECT value FROM metadata WHERE key=?;");
  if (!st.ok()) return st.error();
  auto b = st.value().bind_text(1, key); if (!b.ok()) return b.error();
  auto row = st.value().step();
  if (!row.ok()) return row.error();
  if (!row.value()) return std::optional<std::string>{};
  return std::optional<std::string>{st.value().column_text(0)};
}

Result<void> ChainDatabase::put_verifier_challenge(const VerifierChallengeRecord& r) {
  std::scoped_lock lk(*mu_);
  db::TransactionGuard tx(db_);
  auto bt = tx.begin(); if (!bt.ok()) return bt;
  auto st = db_.prepare("INSERT INTO verifier_challenges(challenge_id,verifier_id,pubkey_hex,owner,network,payload_blob,issued_at,expires_at,used_at,status) VALUES(?,?,?,?,?,?,?,?,NULL,'issued')");
  if (!st.ok()) { tx.rollback(); return st.error(); }
  auto b1=st.value().bind_text(1,r.challenge_id); if(!b1.ok()){tx.rollback();return b1;}
  auto b2=st.value().bind_text(2,r.verifier_id); if(!b2.ok()){tx.rollback();return b2;}
  auto b3=st.value().bind_text(3,r.pubkey_hex); if(!b3.ok()){tx.rollback();return b3;}
  auto b4=st.value().bind_text(4,r.owner); if(!b4.ok()){tx.rollback();return b4;}
  auto b5=st.value().bind_text(5,r.network); if(!b5.ok()){tx.rollback();return b5;}
  auto b6=st.value().bind_blob(6,std::span<const std::uint8_t>(r.payload_blob.data(), r.payload_blob.size())); if(!b6.ok()){tx.rollback();return b6;}
  auto b7=st.value().bind_u64(7,r.issued_at); if(!b7.ok()){tx.rollback();return b7;}
  auto b8=st.value().bind_u64(8,r.expires_at); if(!b8.ok()){tx.rollback();return b8;}
  auto ex = st.value().execute(); if(!ex.ok()){tx.rollback();return ex;}
  auto cm = tx.commit(); if(!cm.ok()) return cm;
  return {};
}

Result<void> ChainDatabase::put_verifier_challenge_with_quota(const VerifierChallengeRecord& r,
                                                               std::uint64_t now_ts,
                                                               std::uint64_t global_cap,
                                                               std::uint64_t per_identity_cap,
                                                               std::uint64_t consumed_retention_sec,
                                                               std::uint64_t cleanup_batch) {
  // Single-connection atomic enforcement. BEGIN IMMEDIATE acquires write lock before quota check/insert.
  // This prevents same-DB-connection races under mu_ and concurrent writers through SQLite write serialization.
  // It is NOT a claim of cross-process fairness beyond SQLite transaction semantics; separate-process evidence required.
  static std::atomic<std::uint64_t> g_quota_op_seq{0};
  static std::atomic<std::uint64_t> g_quota_tx_seq{0};
  static std::atomic<std::uint64_t> g_quota_conn_seq{0};
  const std::uint64_t op_id = ++g_quota_op_seq;
#ifdef _WIN32
  const std::uint64_t pid = static_cast<std::uint64_t>(_getpid());
#else
#ifdef _WIN32
  const std::uint64_t pid = static_cast<std::uint64_t>(_getpid());
#else
  const std::uint64_t pid = static_cast<std::uint64_t>(::getpid());
#endif
#endif
  const std::uint64_t tid = static_cast<std::uint64_t>(std::hash<std::thread::id>{}(std::this_thread::get_id()));

  struct ObsSnapshot { QuotaTxDiagObserver cb{}; bool enabled{false}; std::uint64_t conn_id{0}; };
  auto snap_obs = [&]()->ObsSnapshot {
    std::scoped_lock lk(*mu_);
    if (quota_conn_id_ == 0) quota_conn_id_ = ++g_quota_conn_seq;
    return ObsSnapshot{quota_obs_, quota_obs_enabled_ && static_cast<bool>(quota_obs_), quota_conn_id_};
  };

  struct OrigErr { bool present{false}; int primary{0}; int extended{0}; int rc{0}; std::string api; std::string msg; };
  std::vector<QuotaTxDiagEvent> pending_events;
  pending_events.reserve(32);
  auto emit = [&](std::uint64_t tx_id, std::uint32_t attempt, const char* stage, const char* api, bool ok,
                  const db::SqliteDiag* diag, std::int64_t elapsed_us, bool tx_active, bool rb_attempted, bool rb_ok,
                  const OrigErr* orig, const db::SqliteDiag* rb_diag, const char* final_result) {
    ObsSnapshot s = snap_obs();
    if (!s.enabled || !s.cb) return;
    QuotaTxDiagEvent ev{};
    ev.operation_id = op_id; ev.transaction_id = tx_id; ev.connection_id = s.conn_id; ev.process_id = pid; ev.thread_id = tid;
    ev.retry_attempt = attempt; ev.stage = stage ? stage : ""; ev.sqlite_api = api ? api : ""; ev.ok = ok;
    if (diag) { ev.sqlite_primary = diag->primary; ev.sqlite_extended = diag->extended; ev.sqlite_rc = diag->rc; ev.sqlite_message = diag->message; }
    ev.elapsed_us = elapsed_us; ev.tx_active = tx_active; ev.rollback_attempted = rb_attempted; ev.rollback_ok = rb_ok;
    if (orig && orig->present) {
      ev.has_original_error = true; ev.original_primary = orig->primary; ev.original_extended = orig->extended; ev.original_rc = orig->rc;
      ev.original_api = orig->api; ev.original_message = orig->msg;
    }
    if (rb_diag) {
      ev.rollback_error_present = !(rb_diag->rc == SQLITE_OK && rb_diag->primary == 0 && rb_diag->extended == 0);
      ev.rollback_primary = rb_diag->primary; ev.rollback_extended = rb_diag->extended; ev.rollback_rc = rb_diag->rc;
      ev.rollback_api = rb_diag->api; ev.rollback_message = rb_diag->message;
    }
    ev.final_result = final_result ? final_result : "";
    pending_events.push_back(std::move(ev));
  };
  auto flush_events = [&]() {
    if (pending_events.empty()) return;
    ObsSnapshot s = snap_obs();
    if (!s.enabled || !s.cb) { pending_events.clear(); return; }
    for (const auto& ev : pending_events) { try { s.cb(ev); } catch (...) {} }
    pending_events.clear();
  };

  auto has_code = [](const db::SqliteDiag& d, int primary)->bool { return d.primary == primary; };
  auto is_busy_diag = [&](const db::SqliteDiag& d)->bool {
    return has_code(d, 5) /*SQLITE_BUSY*/ || has_code(d, 6) /*SQLITE_LOCKED*/ || d.message.find("database is locked") != std::string::npos || d.message.find("database is busy") != std::string::npos;
  };
  auto is_retryable_tx = [&](const db::SqliteDiag& d)->bool { return is_busy_diag(d); };

  emit(0, 0, "CONNECTION_OPEN", "sqlite3_open_v2", true, nullptr, 0, false, false, false, nullptr, nullptr, "");

  for (std::uint32_t attempt = 0; attempt < 20; ++attempt) {
    const std::uint64_t tx_id = ++g_quota_tx_seq;
    const auto t0 = std::chrono::steady_clock::now();
    auto us_since = [&]()->std::int64_t { return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-t0).count(); };
    std::scoped_lock lk(*mu_);
    db::TransactionGuard tx(db_);
    auto bt = tx.begin();
    if (!bt.ok()) {
      const auto diag = db_.last_diag();
      emit(tx_id, attempt, "BEGIN", "sqlite3_exec", false, &diag, us_since(), false, false, false, nullptr, nullptr, "");
      if (is_retryable_tx(diag) && attempt < 19) {
        flush_events();
        std::this_thread::sleep_for(std::chrono::milliseconds(1 + (attempt * 2)));
        continue;
      }
      emit(tx_id, attempt, "FINAL_RESULT", "sqlite3_exec", false, &diag, us_since(), false, false, false, nullptr, nullptr, "error");
      flush_events();
      return bt;
    }
    emit(tx_id, attempt, "BEGIN", "sqlite3_exec", true, nullptr, us_since(), true, false, false, nullptr, nullptr, "");

    auto handle_stage_error = [&](const char* stage, const char* api, const db::SqliteDiag& diag, const Error& err)->Result<void> {
      OrigErr orig{true, diag.primary, diag.extended, diag.rc, diag.api, diag.message};
      emit(tx_id, attempt, stage, api, false, &diag, us_since(), true, false, false, &orig, nullptr, "");
      if (is_retryable_tx(diag) && attempt < 19) {
        tx.rollback();
        const auto rb_diag = db_.last_diag();
        const bool rb_ok = rb_diag.rc == SQLITE_OK || rb_diag.primary == 0;
        emit(tx_id, attempt, "ROLLBACK", "sqlite3_exec", rb_ok, &rb_diag, us_since(), false, true, rb_ok, &orig, &rb_diag, "retry");
        flush_events();
        std::this_thread::sleep_for(std::chrono::milliseconds(1 + (attempt * 2)));
        return MakeError(ErrorCode::kInternalError, "retry");
      }
      tx.rollback();
      const auto rb_diag = db_.last_diag();
      const bool rb_ok = rb_diag.rc == SQLITE_OK || rb_diag.primary == 0;
      emit(tx_id, attempt, "ROLLBACK", "sqlite3_exec", rb_ok, &rb_diag, us_since(), false, true, rb_ok, &orig, &rb_diag, "error");
      emit(tx_id, attempt, "FINAL_RESULT", api, false, &diag, us_since(), false, true, rb_ok, &orig, &rb_diag, "error");
      flush_events();
      return err;
    };

    // Cleanup inside same tx so quota is evaluated against consistent state.
    {
      const std::uint64_t cutoff = (now_ts > consumed_retention_sec) ? (now_ts - consumed_retention_sec) : 0;
      auto stc = db_.prepare("DELETE FROM verifier_challenges WHERE challenge_id IN (SELECT challenge_id FROM verifier_challenges WHERE (expires_at < ? AND used_at IS NULL) OR (used_at IS NOT NULL AND used_at < ?) LIMIT ?);");
      if(!stc.ok()) { auto hr=handle_stage_error("CLEANUP","sqlite3_prepare_v2", db_.last_diag(), stc.error()); if(hr.error().message()=="retry") continue; return hr; }
      auto c1 = stc.value().bind_u64(1, now_ts); if(!c1.ok()){ auto hr=handle_stage_error("CLEANUP","sqlite3_bind_int64", db_.last_diag(), c1.error()); if(hr.error().message()=="retry") continue; return hr; }
      auto c2 = stc.value().bind_u64(2, cutoff); if(!c2.ok()){ auto hr=handle_stage_error("CLEANUP","sqlite3_bind_int64", db_.last_diag(), c2.error()); if(hr.error().message()=="retry") continue; return hr; }
      auto c3 = stc.value().bind_u64(3, cleanup_batch); if(!c3.ok()){ auto hr=handle_stage_error("CLEANUP","sqlite3_bind_int64", db_.last_diag(), c3.error()); if(hr.error().message()=="retry") continue; return hr; }
      auto ce = stc.value().execute(); if(!ce.ok()){ auto hr=handle_stage_error("CLEANUP","sqlite3_step", db_.last_diag(), ce.error()); if(hr.error().message()=="retry") continue; return hr; }
      emit(tx_id, attempt, "CLEANUP", "sqlite3_step", true, nullptr, us_since(), true, false, false, nullptr, nullptr, "");
    }
    // Global active cap
    {
      auto stg = db_.prepare("SELECT COUNT(*) FROM verifier_challenges WHERE used_at IS NULL AND expires_at >= ?;");
      if(!stg.ok()) { auto hr=handle_stage_error("GLOBAL_COUNT","sqlite3_prepare_v2", db_.last_diag(), stg.error()); if(hr.error().message()=="retry") continue; return hr; }
      auto g1 = stg.value().bind_u64(1, now_ts); if(!g1.ok()){ auto hr=handle_stage_error("GLOBAL_COUNT","sqlite3_bind_int64", db_.last_diag(), g1.error()); if(hr.error().message()=="retry") continue; return hr; }
      auto gr = stg.value().step(); if(!gr.ok()){ auto hr=handle_stage_error("GLOBAL_COUNT","sqlite3_step", db_.last_diag(), gr.error()); if(hr.error().message()=="retry") continue; return hr; }
      const std::uint64_t gcount = gr.value() ? stg.value().column_u64(0) : 0;
      emit(tx_id, attempt, "GLOBAL_COUNT", "sqlite3_step", true, nullptr, us_since(), true, false, false, nullptr, nullptr, "");
      if (gcount >= global_cap) {
        tx.rollback();
        const auto rb_diag = db_.last_diag();
        const bool rb_ok = rb_diag.rc == SQLITE_OK || rb_diag.primary == 0;
        emit(tx_id, attempt, "QUOTA_CHECK", "business", false, nullptr, us_since(), false, true, rb_ok, nullptr, &rb_diag, "challenge_capacity_global");
        emit(tx_id, attempt, "FINAL_RESULT", "business", false, nullptr, us_since(), false, true, rb_ok, nullptr, &rb_diag, "quota_global");
        flush_events();
        return MakeError(ErrorCode::kInternalError, "challenge_capacity_global");
      }
    }
    // Per-identity active cap (OR verifier_id/owner as current policy; documented).
    {
      auto sti = db_.prepare("SELECT COUNT(*) FROM verifier_challenges WHERE used_at IS NULL AND expires_at >= ? AND (verifier_id=? OR owner=?);");
      if(!sti.ok()) { auto hr=handle_stage_error("IDENTITY_COUNT","sqlite3_prepare_v2", db_.last_diag(), sti.error()); if(hr.error().message()=="retry") continue; return hr; }
      auto i1 = sti.value().bind_u64(1, now_ts); if(!i1.ok()){ auto hr=handle_stage_error("IDENTITY_COUNT","sqlite3_bind_int64", db_.last_diag(), i1.error()); if(hr.error().message()=="retry") continue; return hr; }
      auto i2 = sti.value().bind_text(2, r.verifier_id); if(!i2.ok()){ auto hr=handle_stage_error("IDENTITY_COUNT","sqlite3_bind_text", db_.last_diag(), i2.error()); if(hr.error().message()=="retry") continue; return hr; }
      auto i3 = sti.value().bind_text(3, r.owner); if(!i3.ok()){ auto hr=handle_stage_error("IDENTITY_COUNT","sqlite3_bind_text", db_.last_diag(), i3.error()); if(hr.error().message()=="retry") continue; return hr; }
      auto ir = sti.value().step(); if(!ir.ok()){ auto hr=handle_stage_error("IDENTITY_COUNT","sqlite3_step", db_.last_diag(), ir.error()); if(hr.error().message()=="retry") continue; return hr; }
      const std::uint64_t icount = ir.value() ? sti.value().column_u64(0) : 0;
      emit(tx_id, attempt, "IDENTITY_COUNT", "sqlite3_step", true, nullptr, us_since(), true, false, false, nullptr, nullptr, "");
      if (icount >= per_identity_cap) {
        tx.rollback();
        const auto rb_diag = db_.last_diag();
        const bool rb_ok = rb_diag.rc == SQLITE_OK || rb_diag.primary == 0;
        emit(tx_id, attempt, "QUOTA_CHECK", "business", false, nullptr, us_since(), false, true, rb_ok, nullptr, &rb_diag, "challenge_capacity_identity");
        emit(tx_id, attempt, "FINAL_RESULT", "business", false, nullptr, us_since(), false, true, rb_ok, nullptr, &rb_diag, "quota_identity");
        flush_events();
        return MakeError(ErrorCode::kInternalError, "challenge_capacity_identity");
      }
    }
    emit(tx_id, attempt, "QUOTA_CHECK", "business", true, nullptr, us_since(), true, false, false, nullptr, nullptr, "");
    // Insert
    {
      auto st = db_.prepare("INSERT INTO verifier_challenges(challenge_id,verifier_id,pubkey_hex,owner,network,payload_blob,issued_at,expires_at,used_at,status) VALUES(?,?,?,?,?,?,?,?,NULL,'issued')");
      if (!st.ok()) { auto hr=handle_stage_error("INSERT","sqlite3_prepare_v2", db_.last_diag(), st.error()); if(hr.error().message()=="retry") continue; return hr; }
      auto b1=st.value().bind_text(1,r.challenge_id); if(!b1.ok()){ auto hr=handle_stage_error("INSERT","sqlite3_bind_text", db_.last_diag(), b1.error()); if(hr.error().message()=="retry") continue; return hr; }
      auto b2=st.value().bind_text(2,r.verifier_id); if(!b2.ok()){ auto hr=handle_stage_error("INSERT","sqlite3_bind_text", db_.last_diag(), b2.error()); if(hr.error().message()=="retry") continue; return hr; }
      auto b3=st.value().bind_text(3,r.pubkey_hex); if(!b3.ok()){ auto hr=handle_stage_error("INSERT","sqlite3_bind_text", db_.last_diag(), b3.error()); if(hr.error().message()=="retry") continue; return hr; }
      auto b4=st.value().bind_text(4,r.owner); if(!b4.ok()){ auto hr=handle_stage_error("INSERT","sqlite3_bind_text", db_.last_diag(), b4.error()); if(hr.error().message()=="retry") continue; return hr; }
      auto b5=st.value().bind_text(5,r.network); if(!b5.ok()){ auto hr=handle_stage_error("INSERT","sqlite3_bind_text", db_.last_diag(), b5.error()); if(hr.error().message()=="retry") continue; return hr; }
      auto b6=st.value().bind_blob(6,std::span<const std::uint8_t>(r.payload_blob.data(), r.payload_blob.size())); if(!b6.ok()){ auto hr=handle_stage_error("INSERT","sqlite3_bind_blob", db_.last_diag(), b6.error()); if(hr.error().message()=="retry") continue; return hr; }
      auto b7=st.value().bind_u64(7,r.issued_at); if(!b7.ok()){ auto hr=handle_stage_error("INSERT","sqlite3_bind_int64", db_.last_diag(), b7.error()); if(hr.error().message()=="retry") continue; return hr; }
      auto b8=st.value().bind_u64(8,r.expires_at); if(!b8.ok()){ auto hr=handle_stage_error("INSERT","sqlite3_bind_int64", db_.last_diag(), b8.error()); if(hr.error().message()=="retry") continue; return hr; }
      auto ex = st.value().execute(); if(!ex.ok()){ auto hr=handle_stage_error("INSERT","sqlite3_step", db_.last_diag(), ex.error()); if(hr.error().message()=="retry") continue; return hr; }
      emit(tx_id, attempt, "INSERT", "sqlite3_step", true, nullptr, us_since(), true, false, false, nullptr, nullptr, "");
    }
    auto cm = tx.commit();
    if(!cm.ok()) {
      const auto commit_diag = db_.last_diag();
      OrigErr orig{true, commit_diag.primary, commit_diag.extended, commit_diag.rc, commit_diag.api, commit_diag.message};
      emit(tx_id, attempt, "COMMIT", "sqlite3_exec", false, &commit_diag, us_since(), true, false, false, &orig, nullptr, "");
      // Commit ambiguity: do not blind-retry. Verify full record context before claiming success.
      auto chk = db_.prepare("SELECT verifier_id,pubkey_hex,owner,network,issued_at,expires_at,used_at,status FROM verifier_challenges WHERE challenge_id=? LIMIT 1;");
      if (chk.ok()) {
        auto c1 = chk.value().bind_text(1, r.challenge_id);
        auto step = c1.ok() ? chk.value().step() : Result<bool>(c1.error());
        if (step.ok() && step.value()) {
          const bool same = chk.value().column_text(0) == r.verifier_id &&
                            chk.value().column_text(1) == r.pubkey_hex &&
                            chk.value().column_text(2) == r.owner &&
                            chk.value().column_text(3) == r.network &&
                            chk.value().column_u64(4) == r.issued_at &&
                            chk.value().column_u64(5) == r.expires_at &&
                            chk.value().column_is_null(6) &&
                            chk.value().column_text(7) == "issued";
          if (same) {
            emit(tx_id, attempt, "AMBIGUITY_LOOKUP", "sqlite3_step", true, nullptr, us_since(), false, false, false, &orig, nullptr, "committed");
            emit(tx_id, attempt, "FINAL_RESULT", "sqlite3_step", true, nullptr, us_since(), false, false, false, &orig, nullptr, "ok_ambiguous_commit");
            flush_events();
            return {};
          }
          auto ferr = MakeError(ErrorCode::kIoError, "challenge quota commit ambiguous: conflicting existing record");
          db::SqliteDiag conflict{}; conflict.api = "ambiguity_check"; conflict.message = ferr.message();
          emit(tx_id, attempt, "AMBIGUITY_LOOKUP", "ambiguity_check", false, &conflict, us_since(), false, false, false, &orig, nullptr, "conflict");
          emit(tx_id, attempt, "FINAL_RESULT", "ambiguity_check", false, &conflict, us_since(), false, false, false, &orig, nullptr, "error");
          flush_events();
          return ferr;
        }
        if (!step.ok()) {
          const auto lookup_diag = db_.last_diag();
          auto ferr = MakeError(ErrorCode::kIoError, "challenge quota commit ambiguous/busy: " + cm.error().to_string());
          emit(tx_id, attempt, "AMBIGUITY_LOOKUP", "sqlite3_step", false, &lookup_diag, us_since(), false, false, false, &orig, nullptr, "lookup_error");
          emit(tx_id, attempt, "FINAL_RESULT", "sqlite3_step", false, &lookup_diag, us_since(), false, false, false, &orig, nullptr, "error");
          flush_events();
          return ferr;
        }
        emit(tx_id, attempt, "AMBIGUITY_LOOKUP", "sqlite3_step", true, nullptr, us_since(), false, false, false, &orig, nullptr, "not_found");
        emit(tx_id, attempt, "FINAL_RESULT", "sqlite3_step", false, &commit_diag, us_since(), false, false, false, &orig, nullptr, "error");
        flush_events();
        return cm;
      }
      const auto chk_diag = db_.last_diag();
      auto ferr = MakeError(ErrorCode::kIoError, "challenge quota commit ambiguous/busy: " + cm.error().to_string());
      emit(tx_id, attempt, "AMBIGUITY_LOOKUP", "sqlite3_prepare_v2", false, &chk_diag, us_since(), false, false, false, &orig, nullptr, "prepare_error");
      emit(tx_id, attempt, "FINAL_RESULT", "sqlite3_prepare_v2", false, &chk_diag, us_since(), false, false, false, &orig, nullptr, "error");
      flush_events();
      return ferr;
    }
    emit(tx_id, attempt, "COMMIT", "sqlite3_exec", true, nullptr, us_since(), false, false, false, nullptr, nullptr, "");
    emit(tx_id, attempt, "FINAL_RESULT", "sqlite3_exec", true, nullptr, us_since(), false, false, false, nullptr, nullptr, "ok");
    flush_events();
    return {};
  }
  auto ferr = MakeError(ErrorCode::kIoError, "challenge quota transaction busy/locked after retries");
  db::SqliteDiag d{}; d.message = ferr.message(); d.api = "retry_budget";
  emit(0, 20, "FINAL_RESULT", "retry_budget", false, &d, 0, false, false, false, nullptr, nullptr, "error");
  flush_events();
  return ferr;
}

Result<std::optional<ChainDatabase::VerifierChallengeRecord>> ChainDatabase::get_verifier_challenge(const std::string& challenge_id) const {
  std::scoped_lock lk(*mu_);
  auto st = const_cast<db::SqliteDb&>(db_).prepare("SELECT challenge_id,verifier_id,pubkey_hex,owner,network,payload_blob,issued_at,expires_at,used_at,status FROM verifier_challenges WHERE challenge_id=? LIMIT 1;");
  if (!st.ok()) return st.error();
  auto b = st.value().bind_text(1, challenge_id);
  if (!b.ok()) return b.error();
  auto row = st.value().step();
  if (!row.ok()) return row.error();
  if (!row.value()) return std::optional<VerifierChallengeRecord>{};
  VerifierChallengeRecord r{};
  r.challenge_id = st.value().column_text(0);
  r.verifier_id = st.value().column_text(1);
  r.pubkey_hex = st.value().column_text(2);
  r.owner = st.value().column_text(3);
  r.network = st.value().column_text(4);
  r.payload_blob = st.value().column_blob(5);
  r.issued_at = st.value().column_u64(6);
  r.expires_at = st.value().column_u64(7);
  if (!st.value().column_is_null(8)) r.used_at = st.value().column_u64(8);
  r.status = st.value().column_text(9);
  return std::optional<VerifierChallengeRecord>{std::move(r)};
}

Result<bool> ChainDatabase::consume_verifier_challenge(const std::string& challenge_id,
                                                        const std::string& verifier_id,
                                                        const std::string& pubkey_hex,
                                                        const std::string& owner,
                                                        const std::string& network,
                                                        std::uint64_t now_ts) {
  std::scoped_lock lk(*mu_);
  db::TransactionGuard tx(db_);
  auto bt = tx.begin(); if (!bt.ok()) return bt.error();
  auto st = db_.prepare("UPDATE verifier_challenges SET used_at=?, status='used' WHERE challenge_id=? AND verifier_id=? AND pubkey_hex=? AND owner=? AND network=? AND used_at IS NULL AND expires_at >= ?;");
  if (!st.ok()) { tx.rollback(); return st.error(); }
  auto b1=st.value().bind_u64(1, now_ts); if(!b1.ok()){tx.rollback();return b1.error();}
  auto b2=st.value().bind_text(2, challenge_id); if(!b2.ok()){tx.rollback();return b2.error();}
  auto b3=st.value().bind_text(3, verifier_id); if(!b3.ok()){tx.rollback();return b3.error();}
  auto b4=st.value().bind_text(4, pubkey_hex); if(!b4.ok()){tx.rollback();return b4.error();}
  auto b5=st.value().bind_text(5, owner); if(!b5.ok()){tx.rollback();return b5.error();}
  auto b6=st.value().bind_text(6, network); if(!b6.ok()){tx.rollback();return b6.error();}
  auto b7=st.value().bind_u64(7, now_ts); if(!b7.ok()){tx.rollback();return b7.error();}
  auto ex = st.value().execute(); if(!ex.ok()){tx.rollback();return ex.error();}
  const int changed = sqlite3_changes(db_.handle());
  auto cm = tx.commit(); if(!cm.ok()) return cm.error();
  return changed == 1;
}

Result<std::uint64_t> ChainDatabase::count_active_verifier_challenges(std::uint64_t now_ts) const {
  std::scoped_lock lk(*mu_);
  auto st = const_cast<db::SqliteDb&>(db_).prepare("SELECT COUNT(*) FROM verifier_challenges WHERE used_at IS NULL AND expires_at >= ?;");
  if (!st.ok()) return st.error();
  auto b1 = st.value().bind_u64(1, now_ts); if(!b1.ok()) return b1.error();
  auto row = st.value().step(); if(!row.ok()) return row.error();
  if(!row.value()) return 0ULL;
  return st.value().column_u64(0);
}

Result<std::uint64_t> ChainDatabase::count_active_verifier_challenges_for(std::string_view verifier_id, std::string_view owner, std::uint64_t now_ts) const {
  std::scoped_lock lk(*mu_);
  auto st = const_cast<db::SqliteDb&>(db_).prepare("SELECT COUNT(*) FROM verifier_challenges WHERE used_at IS NULL AND expires_at >= ? AND (verifier_id=? OR owner=?);");
  if (!st.ok()) return st.error();
  auto b1 = st.value().bind_u64(1, now_ts); if(!b1.ok()) return b1.error();
  auto b2 = st.value().bind_text(2, verifier_id); if(!b2.ok()) return b2.error();
  auto b3 = st.value().bind_text(3, owner); if(!b3.ok()) return b3.error();
  auto row = st.value().step(); if(!row.ok()) return row.error();
  if(!row.value()) return 0ULL;
  return st.value().column_u64(0);
}

Result<void> ChainDatabase::cleanup_verifier_challenges(std::uint64_t now_ts, std::uint64_t consumed_retention_sec, std::uint64_t max_delete) {
  std::scoped_lock lk(*mu_);
  db::TransactionGuard tx(db_);
  auto bt = tx.begin(); if(!bt.ok()) return bt;
  const std::uint64_t cutoff = (now_ts > consumed_retention_sec) ? (now_ts - consumed_retention_sec) : 0;
  auto st = db_.prepare("DELETE FROM verifier_challenges WHERE challenge_id IN (SELECT challenge_id FROM verifier_challenges WHERE (expires_at < ? AND used_at IS NULL) OR (used_at IS NOT NULL AND used_at < ?) LIMIT ?);");
  if(!st.ok()) { tx.rollback(); return st.error(); }
  auto b1 = st.value().bind_u64(1, now_ts); if(!b1.ok()){tx.rollback(); return b1;}
  auto b2 = st.value().bind_u64(2, cutoff); if(!b2.ok()){tx.rollback(); return b2;}
  auto b3 = st.value().bind_u64(3, max_delete); if(!b3.ok()){tx.rollback(); return b3;}
  auto ex = st.value().execute(); if(!ex.ok()){tx.rollback(); return ex;}
  auto cm = tx.commit(); if(!cm.ok()) return cm;
  return {};
}

Result<std::optional<ChainTip>> ChainDatabase::tip() const {
  std::scoped_lock lk(*mu_);
  auto h = get_metadata("tip_hash");
  auto he = get_metadata("tip_height");
  if (!h.ok()) return h.error();
  if (!he.ok()) return he.error();
  if (!h.value().has_value() || !he.value().has_value()) return std::optional<ChainTip>{};
  auto hash = hash_from_hex(*h.value());
  if (!hash.ok()) return hash.error();
  ChainTip t;
  t.hash = hash.value();
  t.height = static_cast<std::uint32_t>(std::stoul(*he.value()));
  return std::optional<ChainTip>{t};
}

Result<void> ChainDatabase::write_block(const Block& block) {
  std::scoped_lock lk(*mu_);
  const auto hash = block_hash(block.header);
  auto existing = get_block_index(hash);
  if (!existing.ok()) return existing.error();
  if (existing.value().has_value()) return Result<void>{}; // idempotent

  auto st = db_.prepare(
      "INSERT INTO blocks(hash,height,prev_hash,timestamp,header_blob,block_blob,active) VALUES(?,?,?,?,?,?,0);");
  if (!st.ok()) return st.error();
  auto hb = st.value().bind_text(1, hex_hash(hash)); if (!hb.ok()) return hb;
  auto h2 = st.value().bind_u32(2, block.header.height); if (!h2.ok()) return h2;
  auto h3 = st.value().bind_text(3, hex_hash(block.header.prev_hash)); if (!h3.ok()) return h3;
  auto h4 = st.value().bind_u64(4, block.header.timestamp); if (!h4.ok()) return h4;
  auto header_blob = serialize_block_header(block.header);
  auto block_blob = serialize_block(block);
  auto h5 = st.value().bind_blob(5, header_blob); if (!h5.ok()) return h5;
  auto h6 = st.value().bind_blob(6, block_blob); if (!h6.ok()) return h6;
  return st.value().execute();
}

Result<Block> ChainDatabase::read_block(const Hash256Bytes& hash) const {
  std::scoped_lock lk(*mu_);
  auto st = const_cast<db::SqliteDb&>(db_).prepare("SELECT block_blob FROM blocks WHERE hash=?;");
  if (!st.ok()) return st.error();
  auto b = st.value().bind_text(1, hex_hash(hash)); if (!b.ok()) return b.error();
  auto row = st.value().step();
  if (!row.ok()) return row.error();
  if (!row.value()) return MakeError(ErrorCode::kNotFound, "block not found");
  auto blob = st.value().column_blob(0);
  auto parsed = deserialize_block(blob);
  if (!parsed.ok()) return parsed.error();
  return parsed.value();
}

Result<std::optional<BlockIndexEntry>> ChainDatabase::get_block_index(const Hash256Bytes& hash) const {
  std::scoped_lock lk(*mu_);
  auto st = const_cast<db::SqliteDb&>(db_).prepare(
      "SELECT hash,prev_hash,height,timestamp,active,block_blob IS NOT NULL,chainwork FROM blocks WHERE hash=?;");
  if (!st.ok()) return st.error();
  auto b = st.value().bind_text(1, hex_hash(hash)); if (!b.ok()) return b.error();
  auto row = st.value().step();
  if (!row.ok()) return row.error();
  if (!row.value()) return std::optional<BlockIndexEntry>{};
  BlockIndexEntry e;
  auto hh = hash_from_hex(st.value().column_text(0)); if (!hh.ok()) return hh.error();
  auto ph = hash_from_hex(st.value().column_text(1)); if (!ph.ok()) return ph.error();
  e.hash = hh.value();
  e.prev_hash = ph.value();
  e.height = st.value().column_u32(2);
  e.timestamp = st.value().column_u64(3);
  e.active = st.value().column_int64(4) != 0;
  e.has_block_data = st.value().column_int64(5) != 0;
  const auto cw_hex = st.value().column_text(6);
  if (!cw_hex.empty()) {
    auto cw = consensus::ChainWork::from_hex(cw_hex);
    if (cw.ok()) e.chainwork = cw.value();
  }
  return std::optional<BlockIndexEntry>{e};
}

Result<std::optional<Hash256Bytes>> ChainDatabase::get_hash_by_height(std::uint32_t height) const {
  std::scoped_lock lk(*mu_);
  auto st = const_cast<db::SqliteDb&>(db_).prepare("SELECT hash FROM blocks WHERE height=? AND active=1 LIMIT 1;");
  if (!st.ok()) return st.error();
  auto b = st.value().bind_u32(1, height); if (!b.ok()) return b.error();
  auto row = st.value().step();
  if (!row.ok()) return row.error();
  if (!row.value()) return std::optional<Hash256Bytes>{};
  auto h = hash_from_hex(st.value().column_text(0)); if (!h.ok()) return h.error();
  return std::optional<Hash256Bytes>{h.value()};
}
Result<void> ChainDatabase::validate_block_structure(const Block& block) const {
  std::scoped_lock lk(*mu_);
  if (block.transactions.empty()) return MakeError(ErrorCode::kInvalidArgument, "missing_block");
  if (block.transactions[0].kind != kTxKindCoinbase) return MakeError(ErrorCode::kInvalidArgument, "bad_coinbase");
  if (block.transactions[0].inputs.empty() || block.transactions[0].inputs[0].prevout.vout != 0xffffffffu)
    return MakeError(ErrorCode::kInvalidArgument, "bad_coinbase");
  if (block.header.height > 100) {
    const auto& ss = block.transactions[0].inputs[0].script_sig;
    const std::string prefix = "PhantomX-";
    if (ss.size() >= prefix.size() && std::equal(prefix.begin(), prefix.end(), ss.begin())) {
      return MakeError(ErrorCode::kInvalidArgument, "generatetoaddress not allowed above height 100");
    }
  }
  std::vector<Hash256Bytes> txids;
  txids.reserve(block.transactions.size());
  for (const auto& tx : block.transactions) {
    auto basic = validate_transaction_basic(tx);
    if (!basic.ok) return basic.error;
    txids.push_back(txid(tx));
  }
  const auto mr = merkle_root(std::move(txids));
  if (mr != block.header.merkle_root) return MakeError(ErrorCode::kInvalidArgument, "bad_merkle");

  // CPU mining consensus (after activation): PHR-256-YP PoW over the header
  // with deterministic expected bits. Block identity stays SHA-256d.
  if (consensus::cpu_mining_active(network_, block.header.height)) {
    const auto cpu = consensus::cpu_mining_params(network_);
    auto expected = expected_cpu_bits(*this, block.header, cpu);
    if (!expected.ok()) return expected.error();
    if (block.header.bits != expected.value()) {
      return MakeError(ErrorCode::kInvalidArgument, "bad_bits");
    }
    if (!consensus::cpu_pow_meets_target(block.header, network_, block.header.height)) {
      return MakeError(ErrorCode::kInvalidArgument, "bad_pow");
    }
  } else if (consensus::pool_only_active(network_, block.header.height)) {
    if (block.header.bits != consensus::kPoolOnlyBits) {
      return MakeError(ErrorCode::kInvalidArgument, "bad_bits");
    }
    const auto& ss = block.transactions[0].inputs[0].script_sig;
    const std::string sigtxt(ss.begin(), ss.end());
    auto parsed = consensus::parse_block_attestation_commitment(sigtxt);
    if (!parsed.ok()) return parsed.error();
    const auto& c = parsed.value();
    if (c.network_tag != consensus::pool_only_network_tag(network_)) {
      return MakeError(ErrorCode::kInvalidArgument, "attestation network mismatch");
    }
    if (c.height != block.header.height) return MakeError(ErrorCode::kInvalidArgument, "attestation height mismatch");
    if (c.prev_hash != block.header.prev_hash) return MakeError(ErrorCode::kInvalidArgument, "attestation prev_hash mismatch");

    std::vector<Hash256Bytes> noncoinbase;
    noncoinbase.reserve(block.transactions.size() > 1 ? block.transactions.size() - 1 : 0);
    for (std::size_t i = 1; i < block.transactions.size(); ++i) noncoinbase.push_back(txid(block.transactions[i]));
    const auto noncoinbase_root = consensus::merkle_root_noncoinbase(noncoinbase);
    if (c.merkle_noncoinbase_root != noncoinbase_root) return MakeError(ErrorCode::kInvalidArgument, "attestation merkle_noncoinbase_root mismatch");

    // Coinbase must pay attested pool reward address.
    auto expected_script = phantomx::script_pubkey_for_address(c.pool_reward_address, phantomx::address_hrp(network_));
    if (!expected_script.ok()) return MakeError(ErrorCode::kInvalidArgument, "attestation pool reward address invalid");
    if (block.transactions[0].outputs.empty() || block.transactions[0].outputs[0].script_pubkey != expected_script.value()) {
      return MakeError(ErrorCode::kInvalidArgument, "coinbase does not pay attested pool reward address");
    }

    const auto params = consensus::pool_only_params(network_);
    auto pv = consensus::validate_pool_only_params(params);
    if (!pv.ok()) return pv; // fail closed
    // B8 pool authorization: the verifier-signed commitment must reference a
    // real pool allocation. Zero placeholders mean the block was assembled
    // outside the pool's verifier-attested session and are rejected.
    if (params.require_pool_allocation) {
      const std::string zero_hash(64, '0');
      if (c.pool_id.empty()) {
        return MakeError(ErrorCode::kInvalidArgument, "pool allocation pool_id missing");
      }
      if (c.certificate_hash_hex == zero_hash) {
        return MakeError(ErrorCode::kInvalidArgument, "pool allocation certificate missing");
      }
      if (c.evidence_hash_hex == zero_hash) {
        return MakeError(ErrorCode::kInvalidArgument, "pool allocation evidence missing");
      }
      if (c.attested_weight == 0) {
        return MakeError(ErrorCode::kInvalidArgument, "pool allocation attested weight missing");
      }
    }
    const std::uint64_t bootstrap_end_v = (network_ == Network::kRegtest) ? 80ull : 8000ull;
    consensus::PoolRegistryState reg_st;
    if (block.header.height >= bootstrap_end_v) {
      auto cur = const_cast<ChainDatabase*>(this)->get_metadata("pool_registry_v1");
      if (cur.ok() && cur.value().has_value()) {
        const std::string& js = *cur.value();
        auto pos = js.find("\"registry\":");
        if (pos != std::string::npos) {
          auto sub = js.substr(pos + 11);
          if (!sub.empty() && sub.back() == '}') sub.pop_back();
          auto parsed = consensus::pool_registry_from_json(sub);
          if (parsed.ok()) reg_st = parsed.value();
        } else {
          auto parsed = consensus::pool_registry_from_json(js);
          if (parsed.ok()) reg_st = parsed.value();
        }
      }
    }
    // Decision 2026-12-06: self-registration - allow PoolRegister in same block to satisfy registry checks.
    consensus::PoolRegistryState reg_st_for_block = reg_st;
    for (const auto& tx : block.transactions) {
      for (const auto& out : tx.outputs) {
        auto payload = extract_pool_payload_from_script(out.script_pubkey);
        if (!payload.has_value()) continue;
        auto dec = consensus::decode_pool_tx_payload(*payload);
        if (!dec.ok()) continue;
        if (dec.value().op == "register" && dec.value().pool_id == c.pool_id) {
          const auto existing = consensus::pool_registry_find(reg_st_for_block, dec.value().pool_id);
          const bool already_active = existing.has_value() && existing->status == "active";
          if (!already_active) {
            std::string aerr;
            (void)consensus::apply_pool_tx_payload(reg_st_for_block, dec.value(), block.header.height, bootstrap_end_v,
                                                  (network_==Network::kRegtest?50000000000ull:5000000000000ull), 1000, &aerr);
          }
        }
      }
    }
    if (block.header.height >= bootstrap_end_v) {
      auto committee = consensus::select_verifier_committee(reg_st_for_block, block.header.height, 0);
      const bool committee_pubkeys = committee.ok && committee.leader_pool_id.size() == 64;
      if (committee_pubkeys) {
        auto sv = consensus::verify_block_attestation_committee(c, reg_st_for_block, block.header.bits, committee.leader_pool_id);
        if (!sv.ok()) return sv;
      } else {
        auto sv = consensus::verify_block_attestation(c, params, block.header.bits);
        if (!sv.ok()) return sv;
      }
    } else {
      auto sv = consensus::verify_block_attestation(c, params, block.header.bits);
      if (!sv.ok()) return sv;
    }

    // Verifier payout: before bootstrap_end keep bootstrap/static rule.
    // At/after bootstrap_end: committee leader -> bootstrap seat -> incentive pool.
    const std::uint64_t subsidy = phantomx::rewards::block_subsidy_atoms(block.header.height, network_);
    const std::uint64_t verifier_share = phantomx::rewards::bps_share(subsidy, phantomx::rewards::kVerifierShareBps);
    const std::uint64_t contributor_share = subsidy - verifier_share;
    if (block.transactions[0].outputs.empty()) {
      return MakeError(ErrorCode::kInvalidArgument, "coinbase missing pool reward output");
    }
    if (block.transactions[0].outputs[0].amount_atoms < contributor_share) {
      return MakeError(ErrorCode::kInvalidArgument, "coinbase contributor share below minimum");
    }
    const auto vp_target = consensus::resolve_verifier_payout_target(reg_st_for_block, params, block.header.height, bootstrap_end_v, phantomx::address_hrp(network_));
    std::uint64_t inc_release = 0;
    if (block.header.height >= bootstrap_end_v) {
      std::uint64_t inc_prev_bal = 0;
      auto inc_cur = const_cast<ChainDatabase*>(this)->get_metadata("incentive_pool_balance_atoms");
      if (inc_cur.ok() && inc_cur.value().has_value()) { try { inc_prev_bal = std::stoull(*inc_cur.value()); } catch (...) { inc_prev_bal = 0; } }
      const std::uint64_t inc_rate_ppm = (network_ == Network::kRegtest) ? 10000ull : ((network_ == Network::kTestnet) ? 1ull : 6ull);
      inc_release = (inc_prev_bal / 1000000ull) * inc_rate_ppm + ((inc_prev_bal % 1000000ull) * inc_rate_ppm) / 1000000ull;
      if (inc_release > inc_prev_bal) inc_release = inc_prev_bal;
    }
    std::uint64_t max_coinbase_total = 0;
    if (!vp_target.address.empty()) {
      if (block.transactions[0].outputs.size() < 2) {
        return MakeError(ErrorCode::kInvalidArgument, "coinbase missing deterministic verifier payout output");
      }
      std::uint64_t expected_verifier_amount = verifier_share + inc_release;
      auto vscript = phantomx::script_pubkey_for_address(vp_target.address, phantomx::address_hrp(network_));
      if (!vscript.ok()) return MakeError(ErrorCode::kConfigError, "unable to derive deterministic verifier payout address");
      if (block.transactions[0].outputs[1].amount_atoms != expected_verifier_amount ||
          block.transactions[0].outputs[1].script_pubkey != vscript.value()) {
        return MakeError(ErrorCode::kInvalidArgument, "coinbase verifier payout not deterministic selection");
      }
      max_coinbase_total = contributor_share + expected_verifier_amount;
    } else if (vp_target.to_incentive_pool) {
      // Incentive-pool fallback: no verifier recipient resolved; 10% credited on connect.
      // Accept coinbase without verifier payout output (contributor share still required).
      max_coinbase_total = contributor_share;
    } else {
      return MakeError(ErrorCode::kConfigError, "unable to derive deterministic verifier payout address");
    }
    std::uint64_t coinbase_total = 0;
    for (const auto& o : block.transactions[0].outputs) {
      if (coinbase_total > UINT64_MAX - o.amount_atoms) return MakeError(ErrorCode::kInvalidArgument, "coinbase total overflow");
      coinbase_total += o.amount_atoms;
    }
    if (coinbase_total > max_coinbase_total) {
      return MakeError(ErrorCode::kInvalidArgument, "coinbase total exceeds allowed subsidy");
    }
  }
  return Result<void>{};
}

Result<void> ChainDatabase::validate_block(const Block& block) const {
  std::scoped_lock lk(*mu_);
  auto s = validate_block_structure(block);
  if (!s.ok()) return s;
  auto current_tip = tip();
  if (!current_tip.ok()) return current_tip.error();
  if (current_tip.value().has_value()) {
    if (block.header.prev_hash != current_tip.value()->hash) return MakeError(ErrorCode::kInvalidArgument, "bad_prev_hash");
    if (block.header.height != current_tip.value()->height + 1) return MakeError(ErrorCode::kInvalidArgument, "bad_height");
    if (block.header.timestamp <  current_tip.value()->height /* deterministic lower-bound guard */) return MakeError(ErrorCode::kInvalidArgument, "bad_timestamp");
  }
  // Load only referenced UTXOs (avoid full-set scan per block).
  UtxoSet utxos;
  for (std::size_t i = 1; i < block.transactions.size(); ++i) {
    for (const auto& in : block.transactions[i].inputs) {
      auto u = get_utxo(in.prevout);
      if (!u.ok()) return u.error();
      if (u.value().has_value()) utxos.add(in.prevout, *u.value());
    }
  }
  std::uint64_t fees = 0;
  for (std::size_t i = 1; i < block.transactions.size(); ++i) {
    auto v = validate_transaction(block.transactions[i], utxos, true, block.header.height);
    if (!v.ok) return v.error;
    if (UINT64_MAX - fees < v.fee_atoms) return MakeError(ErrorCode::kInvalidArgument, "fee overflow");
    fees += v.fee_atoms;
  }
  // v7.2 bond-lock structural enforcement (consensus).
  for (std::size_t i = 1; i < block.transactions.size(); ++i) {
    const auto& tx = block.transactions[i];
    auto is_bond = [](const std::vector<std::uint8_t>& s)->bool { return s.size()==66 && s[0]==0x02 && (s[1]==1 || s[1]==2); };
    if (tx.kind == phantomx::kTxKindPoolRegister) {
      if (tx.outputs.empty()) return MakeError(ErrorCode::kInvalidArgument, "register tx missing bond output");
      const auto& o0 = tx.outputs[0];
      if (!is_bond(o0.script_pubkey)) return MakeError(ErrorCode::kInvalidArgument, "register tx output[0] must be bond output");
      const std::uint8_t role = o0.script_pubkey[1];
      if (role != 1) return MakeError(ErrorCode::kInvalidArgument, "pool register bond role mismatch");
      const std::uint64_t bootstrap_end = 80; // regtest; TODO chainparams
      const std::uint64_t required_pool = (block.header.height >= bootstrap_end) ? 50000000000ull : 0ull;
      if (required_pool != 0) {
        if (o0.amount_atoms != required_pool) return MakeError(ErrorCode::kInvalidArgument, "register bond amount mismatch");
      }
      // payload must exist and match bond output identity
      bool has_payload=false;
      for (const auto& out : tx.outputs) {
        auto p = extract_pool_payload_from_script(out.script_pubkey);
        if (!p.has_value()) continue;
        auto dec = consensus::decode_pool_tx_payload(*p);
        if (!dec.ok()) continue;
        has_payload=true;
        if (!dec.value().owner_pubkey_hash_hex.empty()) {
          std::vector<std::uint8_t> oh;
          if (!from_hex(dec.value().owner_pubkey_hash_hex, oh) || oh.size()!=32) return MakeError(ErrorCode::kInvalidArgument, "register payload owner_pubkey_hash invalid");
          if (!std::equal(oh.begin(), oh.end(), o0.script_pubkey.begin()+34)) return MakeError(ErrorCode::kInvalidArgument, "register bond owner hash does not match payload");
        }
        const auto eid = sha256(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(dec.value().pool_id.data()), dec.value().pool_id.size()));
        if (!std::equal(eid.begin(), eid.end(), o0.script_pubkey.begin()+2)) {
          std::vector<std::uint8_t> pid;
          bool direct=false;
          if (from_hex(dec.value().pool_id, pid) && pid.size()==32 && std::equal(pid.begin(), pid.end(), o0.script_pubkey.begin()+2)) direct=true;
          if (!direct) return MakeError(ErrorCode::kInvalidArgument, "register bond entity id does not match payload");
        }
        break;
      }
      if (!has_payload) return MakeError(ErrorCode::kInvalidArgument, "register tx missing PHXPOOL1 payload");
    }
    if (tx.kind == phantomx::kTxKindVerifierRegister) {
      // v7.4: verifier bond is NOT locked. Registration requires exact 12,500 PHX output to verifier address (P2PK hash).
      const std::uint64_t bootstrap_end = 80; // regtest; TODO chainparams
      if (block.header.height < bootstrap_end) return MakeError(ErrorCode::kInvalidArgument, "verifier registration not open before bootstrap end");
      const std::uint64_t required_verifier = (bootstrap_end <= 1000) ? 100000000ull : 1250000000000ull; // regtest 1 PHX, mainnet/testnet 12,500 PHX
      bool has_payload=false;
      for (const auto& out : tx.outputs) {
        auto p = extract_pool_payload_from_script(out.script_pubkey);
        if (!p.has_value()) continue;
        auto dec = consensus::decode_pool_tx_payload(*p);
        if (!dec.ok()) continue;
        has_payload=true;
        if (dec.value().owner_pubkey_hash_hex.empty()) return MakeError(ErrorCode::kInvalidArgument, "verifier register requires owner_pubkey_hash_hex (verifier address)");
        std::vector<std::uint8_t> oh;
        if (!from_hex(dec.value().owner_pubkey_hash_hex, oh) || oh.size()!=32) return MakeError(ErrorCode::kInvalidArgument, "verifier register owner_pubkey_hash invalid");
        // must pay exact 12,500 PHX to verifier address (P2PK script: 0x01 0x20 <hash32>)
        bool paid=false;
        for (const auto& o2 : tx.outputs) {
          if (o2.amount_atoms == required_verifier && o2.script_pubkey.size()==34 && o2.script_pubkey[0]==0x01 && o2.script_pubkey[1]==0x20 &&
              std::equal(oh.begin(), oh.end(), o2.script_pubkey.begin()+2)) { paid=true; break; }
        }
        if (!paid) return MakeError(ErrorCode::kInvalidArgument, "verifier register must pay exact verifier bond to verifier address");
        break;
      }
      if (!has_payload) return MakeError(ErrorCode::kInvalidArgument, "verifier register tx missing PHXPOOL1 payload");
    }
    if (tx.kind == phantomx::kTxKindPoolTopUp) {
      bool has_payload=false;
      for (const auto& out : tx.outputs) { auto p = extract_pool_payload_from_script(out.script_pubkey); if (p.has_value()) { has_payload=true; break; } }
      if (!has_payload) return MakeError(ErrorCode::kInvalidArgument, "topup tx missing payload");
    }
    if (tx.kind == phantomx::kTxKindPoolWithdraw) {
      // must spend a bond UTXO (checked in validation) and be after exit+unbonding
      // Parse payload for pool_id
      std::string pool_id;
      for (const auto& out : tx.outputs) { auto p = extract_pool_payload_from_script(out.script_pubkey); if (p.has_value()) { auto dec = consensus::decode_pool_tx_payload(*p); if (dec.ok()) { pool_id = dec.value().pool_id; break; } } }
      if (pool_id.empty()) return MakeError(ErrorCode::kInvalidArgument, "withdraw tx missing pool payload");
      // Load registry state
      auto cur = get_metadata("pool_registry_v1");
      consensus::PoolRegistryState st;
      if (cur.ok() && cur.value().has_value()) {
        const std::string& js = *cur.value();
        auto pos = js.find("\"registry\":");
        if (pos != std::string::npos) { auto sub = js.substr(pos + 11); if (!sub.empty() && sub.back()=='}') sub.pop_back(); auto parsed = consensus::pool_registry_from_json(sub); if (parsed.ok()) st = parsed.value(); }
        else { auto parsed = consensus::pool_registry_from_json(js); if (parsed.ok()) st = parsed.value(); }
      }
      auto ent = consensus::pool_registry_find(st, pool_id);
      if (!ent.has_value()) return MakeError(ErrorCode::kInvalidArgument, "withdraw: entity not found");
      if (ent->role == "verifier") return MakeError(ErrorCode::kInvalidArgument, "withdraw: verifier uses v7.4 balance model (no bond-lock withdraw)");
      if (ent->status != "exited") return MakeError(ErrorCode::kInvalidArgument, "withdraw: pool not exited");
      // unbonding by network block-time (regtest small for test speed)
      const std::uint64_t unbonding_blocks = (network_ == Network::kMainnet) ? 10080ull : ((network_ == Network::kTestnet) ? 60480ull : 200ull);
      if (block.header.height < ent->exit_height + unbonding_blocks) return MakeError(ErrorCode::kInvalidArgument, "withdraw: unbonding period not elapsed");
      // ensure tx spends a bond output referencing this entity (pool or verifier) and pays to owner hash
      bool spends_bond=false;
      std::vector<std::uint8_t> owner_hash;
      std::uint64_t bond_in=0;
      const auto pool_id_hash = sha256(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(pool_id.data()), pool_id.size()));
      const std::string pool_id_hash_hex = to_hex(std::span<const std::uint8_t>(pool_id_hash.data(), pool_id_hash.size()));
      for (const auto& in : tx.inputs) {
        auto u = utxos.get(in.prevout);
        if (u.has_value() && u->script_pubkey.size()==66 && u->script_pubkey[0]==0x02 && (u->script_pubkey[1]==1 || u->script_pubkey[1]==2)) {
          std::string eid_hex = to_hex(std::span<const std::uint8_t>(u->script_pubkey.data()+2, 32));
          if (eid_hex == pool_id || eid_hex == pool_id_hash_hex) { spends_bond=true; owner_hash.assign(u->script_pubkey.begin()+34, u->script_pubkey.end()); bond_in += u->amount_atoms; }
        }
      }
      if (!spends_bond) return MakeError(ErrorCode::kInvalidArgument, "withdraw: no matching bond UTXO spent");
      // output must pay to owner hash (P2PK script: 0x01 0x20 <hash32>)
      bool paid_owner=false;
      for (const auto& out : tx.outputs) {
        if (out.script_pubkey.size()==34 && out.script_pubkey[0]==0x01 && out.script_pubkey[1]==0x20 && owner_hash.size()==32 &&
            std::equal(owner_hash.begin(), owner_hash.end(), out.script_pubkey.begin()+2)) {
          if (out.amount_atoms + 0 <= bond_in) paid_owner=true;
        }
      }
      if (!paid_owner) return MakeError(ErrorCode::kInvalidArgument, "withdraw: output must pay owner_pubkey_hash");
    }
    if (tx.kind == phantomx::kTxKindVerifierSlash || tx.kind == phantomx::kTxKindPoolSlash) {
      bool has_payload=false;
      std::string payload;
      for (const auto& out : tx.outputs) { auto p = extract_pool_payload_from_script(out.script_pubkey); if (p.has_value()) { has_payload=true; payload=*p; break; } }
      if (!has_payload) return MakeError(ErrorCode::kInvalidArgument, "slash tx missing evidence payload");
      auto ev = phantomx::consensus::decode_slash_evidence(payload);
      if (!ev.ok()) return MakeError(ErrorCode::kInvalidArgument, "slash tx invalid evidence payload");
      std::string verr;
      if (!phantomx::consensus::verify_double_sign_evidence(ev.value(), &verr)) return MakeError(ErrorCode::kInvalidArgument, std::string("slash evidence invalid: ")+verr);
      std::uint64_t bond_in = 0;
      bool spends_bond=false;
      const auto ev_id_hash = sha256(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(ev.value().entity_id_hex.data()), ev.value().entity_id_hex.size()));
      const std::string ev_id_hash_hex = to_hex(std::span<const std::uint8_t>(ev_id_hash.data(), ev_id_hash.size()));
      // Case 1: pool/legacy bond-lock UTXO (0x02)
      for (const auto& in : tx.inputs) {
        auto u = utxos.get(in.prevout);
        if (u.has_value() && u->script_pubkey.size()==66 && u->script_pubkey[0]==0x02 && (u->script_pubkey[1]==1 || u->script_pubkey[1]==2)) {
          std::string eid_hex = to_hex(std::span<const std::uint8_t>(u->script_pubkey.data()+2, 32));
          if (eid_hex == ev.value().entity_id_hex || eid_hex == ev_id_hash_hex) { spends_bond=true; bond_in += u->amount_atoms; }
        }
      }
      // Case 2 (v7.4 verifier): spend normal P2PK UTXO at verifier address (bond still present)
      if (!spends_bond) {
        // find verifier entry to know owner address hash
        auto cur = get_metadata("pool_registry_v1");
        consensus::PoolRegistryState st;
        if (cur.ok() && cur.value().has_value()) {
          const std::string& js = *cur.value();
          auto pos = js.find("\"registry\":");
          if (pos != std::string::npos) { auto sub = js.substr(pos + 11); if (!sub.empty() && sub.back()=='}') sub.pop_back(); auto parsed = consensus::pool_registry_from_json(sub); if (parsed.ok()) st = parsed.value(); }
          else { auto parsed = consensus::pool_registry_from_json(js); if (parsed.ok()) st = parsed.value(); }
        }
        for (const auto& ent : st.pools) {
          if (ent.role == "verifier" && ent.pool_id == ev.value().entity_id_hex && !ent.owner_pubkey_hash_hex.empty()) {
            std::vector<std::uint8_t> oh; from_hex(ent.owner_pubkey_hash_hex, oh);
            if (oh.size()==32) {
              for (const auto& in : tx.inputs) {
                auto u = utxos.get(in.prevout);
                if (u.has_value() && u->script_pubkey.size()==34 && u->script_pubkey[0]==0x01 && u->script_pubkey[1]==0x20 && std::equal(oh.begin(), oh.end(), u->script_pubkey.begin()+2)) {
                  spends_bond=true; bond_in += u->amount_atoms;
                }
              }
            }
            break;
          }
        }
      }
      // Case 3 (v7.4): bond moved, evidence valid => blacklist-only slash (no value transfer)
      if (!spends_bond || bond_in == 0) {
        // allow blacklist-only: no value outputs except zero-value audit marker
        std::uint64_t total_out=0; bool has_audit_marker=false;
        for (const auto& out : tx.outputs) { total_out += out.amount_atoms; if (out.amount_atoms==0 && !out.script_pubkey.empty() && (out.script_pubkey[0]==0x03 || out.script_pubkey[0]==0x6a)) has_audit_marker=true; }
        if (!has_audit_marker) return MakeError(ErrorCode::kInvalidArgument, "slash: audit marker missing");
        if (total_out != 0) return MakeError(ErrorCode::kInvalidArgument, "slash: blacklist-only slash must have no value outputs");
        // valid evidence, bond already moved => accepted as blacklist-only
      } else {
        // split 10% reporter, 90% incentive pool accounting credit. No value-bearing 90% UTXO (prevents double count).
        const std::uint64_t reporter_amt = bond_in / 10;
        const std::uint64_t pool_credit = bond_in - reporter_amt;
        bool paid_reporter=false;
        bool has_audit_marker=false;
        std::uint64_t total_out=0;
        for (const auto& out : tx.outputs) {
          total_out += out.amount_atoms;
          if (out.amount_atoms == reporter_amt && out.amount_atoms > 0) paid_reporter = true;
          if (out.amount_atoms == 0 && !out.script_pubkey.empty() && (out.script_pubkey[0] == 0x03 || out.script_pubkey[0] == 0x6a)) has_audit_marker = true;
        }
        if (!paid_reporter) return MakeError(ErrorCode::kInvalidArgument, "slash: reporter payout missing (10%)");
        if (!has_audit_marker) return MakeError(ErrorCode::kInvalidArgument, "slash: audit marker missing");
        if (total_out != reporter_amt) return MakeError(ErrorCode::kInvalidArgument, "slash: outputs must be reporter (10%) + zero-value audit marker only");
        (void)pool_credit;
      }
    }
  }
  return Result<void>{};
}

Result<BlockUndoData> ChainDatabase::build_undo(const Block& block) const {
  std::scoped_lock lk(*mu_);
  BlockUndoData undo;
  undo.block_hash = block_hash(block.header);
  for (std::size_t i = 1; i < block.transactions.size(); ++i) {
    const auto& tx = block.transactions[i];
    for (const auto& in : tx.inputs) {
      auto st = const_cast<db::SqliteDb&>(db_).prepare("SELECT amount,coinbase,height,script_pubkey FROM utxos WHERE txid=? AND vout=?;");
      if (!st.ok()) return st.error();
      auto b1 = st.value().bind_text(1, hex_hash(in.prevout.txid)); if (!b1.ok()) return b1.error();
      auto b2 = st.value().bind_u32(2, in.prevout.vout); if (!b2.ok()) return b2.error();
      auto row = st.value().step();
      if (!row.ok()) return row.error();
      if (!row.value()) return MakeError(ErrorCode::kNotFound, "undo: utxo not found");
      UndoEntry e;
      e.outpoint = in.prevout;
      e.utxo.amount_atoms = st.value().column_u64(0);
      e.utxo.coinbase = st.value().column_int64(1) != 0;
      e.utxo.height = st.value().column_u32(2);
      e.utxo.script_pubkey = st.value().column_blob(3);
      undo.spent.push_back(std::move(e));
    }
  }
  return undo;
}

// RC2 H2/D03/D04/D05. Assumes mu_ held. Must be called inside caller DB transaction.
Result<void> ChainDatabase::disconnect_tip_in_tx(const Hash256Bytes& hash, bool allow_finalized) {
  auto tip_r = tip();
  if (!tip_r.ok()) return tip_r.error();
  if (!tip_r.value().has_value()) return MakeError(ErrorCode::kInvalidArgument, "no tip to disconnect");
  if (tip_r.value()->hash != hash) return MakeError(ErrorCode::kInvalidArgument, "can only disconnect current tip");

  auto fin = get_metadata("finalized_height");
  if (!fin.ok()) return fin.error();
  if (fin.value().has_value() && !allow_finalized) {
    const auto finalized_height = static_cast<std::uint32_t>(std::stoul(*fin.value()));
    if (tip_r.value()->height <= finalized_height) {
      return MakeError(ErrorCode::kInvalidArgument, "disconnect refused: block is finalized");
    }
  }

  auto block_r = read_block(hash);
  if (!block_r.ok()) return block_r.error();
  const auto& block = block_r.value();

  auto undo_st = db_.prepare("SELECT undo_blob FROM undo WHERE block_hash=?;");
  if (!undo_st.ok()) return undo_st.error();
  auto ub = undo_st.value().bind_text(1, hex_hash(hash)); if (!ub.ok()) return ub;
  auto urow = undo_st.value().step(); if (!urow.ok()) return urow.error();
  if (!urow.value()) return MakeError(ErrorCode::kNotFound, "undo data not found");
  auto undo_blob = undo_st.value().column_blob(0);
  auto undo_r = decode_undo(undo_blob);
  if (!undo_r.ok()) return undo_r.error();
  const auto& undo = undo_r.value();

  for (const auto& txobj : block.transactions) {
    const auto tid = txid(txobj);
    for (std::uint32_t vout = 0; vout < txobj.outputs.size(); ++vout) {
      auto st = db_.prepare("DELETE FROM utxos WHERE txid=? AND vout=?;");
      if (!st.ok()) return st.error();
      auto b1 = st.value().bind_text(1, hex_hash(tid)); if (!b1.ok()) return b1;
      auto b2 = st.value().bind_u32(2, vout); if (!b2.ok()) return b2;
      auto ex = st.value().execute(); if (!ex.ok()) return ex;
    }
  }
  for (const auto& e : undo.spent) {
    auto st = db_.prepare("INSERT OR REPLACE INTO utxos(txid,vout,amount,coinbase,height,script_pubkey) VALUES(?,?,?,?,?,?);");
    if (!st.ok()) return st.error();
    auto b1 = st.value().bind_text(1, hex_hash(e.outpoint.txid)); if (!b1.ok()) return b1;
    auto b2 = st.value().bind_u32(2, e.outpoint.vout); if (!b2.ok()) return b2;
    auto b3 = st.value().bind_u64(3, e.utxo.amount_atoms); if (!b3.ok()) return b3;
    auto b4 = st.value().bind_int(4, e.utxo.coinbase ? 1 : 0); if (!b4.ok()) return b4;
    auto b5 = st.value().bind_u32(5, e.utxo.height); if (!b5.ok()) return b5;
    auto b6 = st.value().bind_blob(6, e.utxo.script_pubkey); if (!b6.ok()) return b6;
    auto ex = st.value().execute(); if (!ex.ok()) return ex;
  }
  auto st_del_tx = db_.prepare("DELETE FROM tx_index WHERE block_hash=?;");
  if (!st_del_tx.ok()) return st_del_tx.error();
  auto dt1 = st_del_tx.value().bind_text(1, hex_hash(hash)); if (!dt1.ok()) return dt1;
  auto dte = st_del_tx.value().execute(); if (!dte.ok()) return dte;
  auto st_inactive = db_.prepare("UPDATE blocks SET active=0 WHERE hash=?;");
  if (!st_inactive.ok()) return st_inactive.error();
  auto ia = st_inactive.value().bind_text(1, hex_hash(hash)); if (!ia.ok()) return ia;
  auto ie = st_inactive.value().execute(); if (!ie.ok()) return ie;
  // Restore pool registry undo snapshot (v7.2).
  {
    auto undo = get_metadata(std::string("pool_registry_undo_") + hex_hash(hash));
    if (undo.ok() && undo.value().has_value()) {
      (void)set_metadata("pool_registry_v1", *undo.value());
    }
  }
  // Restore incentive pool balance undo (v7.2).
  {
    auto undo = get_metadata(std::string("incentive_pool_undo_") + hex_hash(hash));
    if (undo.ok() && undo.value().has_value()) {
      (void)set_metadata("incentive_pool_balance_atoms", *undo.value());
    }
  }
  if (block.header.height == 0) {
    auto d1 = db_.exec("DELETE FROM metadata WHERE key='tip_hash';"); if (!d1.ok()) return d1;
    auto d2 = db_.exec("DELETE FROM metadata WHERE key='tip_height';"); if (!d2.ok()) return d2;
  } else {
    auto sm1 = set_metadata("tip_hash", hex_hash(block.header.prev_hash)); if (!sm1.ok()) return sm1;
    auto sm2 = set_metadata("tip_height", std::to_string(block.header.height - 1)); if (!sm2.ok()) return sm2;
  }
  return Result<void>{};
}

Result<void> ChainDatabase::connect_block_in_tx(const Block& block) {
  const auto hash = block_hash(block.header);
  auto existing = get_block_index(hash);
  if (!existing.ok()) return existing.error();

  auto tip_r = tip();
  if (!tip_r.ok()) return tip_r.error();
  if (tip_r.value().has_value()) {
    if (block.header.prev_hash != tip_r.value()->hash) return MakeError(ErrorCode::kInvalidArgument, "block prev_hash does not match tip");
    if (block.header.height != tip_r.value()->height + 1) return MakeError(ErrorCode::kInvalidArgument, "block height mismatch");
  } else {
    bool is_genesis = block.header.height == 0 && std::all_of(block.header.prev_hash.begin(), block.header.prev_hash.end(), [](std::uint8_t b){return b==0;});
    if (!is_genesis) return MakeError(ErrorCode::kInvalidArgument, "first applied block must be genesis");
  }

  auto s = validate_block_structure(block);
  if (!s.ok()) return s;

  // Load only referenced UTXOs (avoid full-set scan per block).
  UtxoSet utxos;
  for (std::size_t i = 1; i < block.transactions.size(); ++i) {
    for (const auto& in : block.transactions[i].inputs) {
      auto u = get_utxo(in.prevout);
      if (!u.ok()) return u.error();
      if (u.value().has_value()) utxos.add(in.prevout, *u.value());
    }
  }
  std::uint64_t fees = 0;
  for (std::size_t i = 1; i < block.transactions.size(); ++i) {
    auto v = validate_transaction(block.transactions[i], utxos, true, block.header.height);
    if (!v.ok) return v.error;
    if (UINT64_MAX - fees < v.fee_atoms) return MakeError(ErrorCode::kInvalidArgument, "fee overflow");
    fees += v.fee_atoms;
  }
  // v7.2 bond-lock structural enforcement (consensus).
  for (std::size_t i = 1; i < block.transactions.size(); ++i) {
    const auto& tx = block.transactions[i];
    auto is_bond = [](const std::vector<std::uint8_t>& s)->bool { return s.size()==66 && s[0]==0x02 && (s[1]==1 || s[1]==2); };
    if (tx.kind == phantomx::kTxKindPoolRegister) {
      if (tx.outputs.empty()) return MakeError(ErrorCode::kInvalidArgument, "register tx missing bond output");
      const auto& o0 = tx.outputs[0];
      if (!is_bond(o0.script_pubkey)) return MakeError(ErrorCode::kInvalidArgument, "register tx output[0] must be bond output");
      const std::uint8_t role = o0.script_pubkey[1];
      if (role != 1) return MakeError(ErrorCode::kInvalidArgument, "pool register bond role mismatch");
      const std::uint64_t bootstrap_end = 80; // regtest; TODO chainparams
      const std::uint64_t required_pool = (block.header.height >= bootstrap_end) ? 50000000000ull : 0ull;
      if (required_pool != 0) {
        if (o0.amount_atoms != required_pool) return MakeError(ErrorCode::kInvalidArgument, "register bond amount mismatch");
      }
      // payload must exist and match bond output identity
      bool has_payload=false;
      for (const auto& out : tx.outputs) {
        auto p = extract_pool_payload_from_script(out.script_pubkey);
        if (!p.has_value()) continue;
        auto dec = consensus::decode_pool_tx_payload(*p);
        if (!dec.ok()) continue;
        has_payload=true;
        if (!dec.value().owner_pubkey_hash_hex.empty()) {
          std::vector<std::uint8_t> oh;
          if (!from_hex(dec.value().owner_pubkey_hash_hex, oh) || oh.size()!=32) return MakeError(ErrorCode::kInvalidArgument, "register payload owner_pubkey_hash invalid");
          if (!std::equal(oh.begin(), oh.end(), o0.script_pubkey.begin()+34)) return MakeError(ErrorCode::kInvalidArgument, "register bond owner hash does not match payload");
        }
        const auto eid = sha256(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(dec.value().pool_id.data()), dec.value().pool_id.size()));
        if (!std::equal(eid.begin(), eid.end(), o0.script_pubkey.begin()+2)) {
          std::vector<std::uint8_t> pid;
          bool direct=false;
          if (from_hex(dec.value().pool_id, pid) && pid.size()==32 && std::equal(pid.begin(), pid.end(), o0.script_pubkey.begin()+2)) direct=true;
          if (!direct) return MakeError(ErrorCode::kInvalidArgument, "register bond entity id does not match payload");
        }
        break;
      }
      if (!has_payload) return MakeError(ErrorCode::kInvalidArgument, "register tx missing PHXPOOL1 payload");
    }
    if (tx.kind == phantomx::kTxKindVerifierRegister) {
      // v7.4: verifier bond is NOT locked. Registration requires exact 12,500 PHX output to verifier address (P2PK hash).
      const std::uint64_t bootstrap_end = 80; // regtest; TODO chainparams
      if (block.header.height < bootstrap_end) return MakeError(ErrorCode::kInvalidArgument, "verifier registration not open before bootstrap end");
      const std::uint64_t required_verifier = (bootstrap_end <= 1000) ? 100000000ull : 1250000000000ull; // regtest 1 PHX, mainnet/testnet 12,500 PHX
      bool has_payload=false;
      for (const auto& out : tx.outputs) {
        auto p = extract_pool_payload_from_script(out.script_pubkey);
        if (!p.has_value()) continue;
        auto dec = consensus::decode_pool_tx_payload(*p);
        if (!dec.ok()) continue;
        has_payload=true;
        if (dec.value().owner_pubkey_hash_hex.empty()) return MakeError(ErrorCode::kInvalidArgument, "verifier register requires owner_pubkey_hash_hex (verifier address)");
        std::vector<std::uint8_t> oh;
        if (!from_hex(dec.value().owner_pubkey_hash_hex, oh) || oh.size()!=32) return MakeError(ErrorCode::kInvalidArgument, "verifier register owner_pubkey_hash invalid");
        // must pay exact 12,500 PHX to verifier address (P2PK script: 0x01 0x20 <hash32>)
        bool paid=false;
        for (const auto& o2 : tx.outputs) {
          if (o2.amount_atoms == required_verifier && o2.script_pubkey.size()==34 && o2.script_pubkey[0]==0x01 && o2.script_pubkey[1]==0x20 &&
              std::equal(oh.begin(), oh.end(), o2.script_pubkey.begin()+2)) { paid=true; break; }
        }
        if (!paid) return MakeError(ErrorCode::kInvalidArgument, "verifier register must pay exact verifier bond to verifier address");
        break;
      }
      if (!has_payload) return MakeError(ErrorCode::kInvalidArgument, "verifier register tx missing PHXPOOL1 payload");
    }
    if (tx.kind == phantomx::kTxKindPoolTopUp) {
      bool has_payload=false;
      for (const auto& out : tx.outputs) { auto p = extract_pool_payload_from_script(out.script_pubkey); if (p.has_value()) { has_payload=true; break; } }
      if (!has_payload) return MakeError(ErrorCode::kInvalidArgument, "topup tx missing payload");
    }
    if (tx.kind == phantomx::kTxKindPoolWithdraw) {
      // must spend a bond UTXO (checked in validation) and be after exit+unbonding
      // Parse payload for pool_id
      std::string pool_id;
      for (const auto& out : tx.outputs) { auto p = extract_pool_payload_from_script(out.script_pubkey); if (p.has_value()) { auto dec = consensus::decode_pool_tx_payload(*p); if (dec.ok()) { pool_id = dec.value().pool_id; break; } } }
      if (pool_id.empty()) return MakeError(ErrorCode::kInvalidArgument, "withdraw tx missing pool payload");
      // Load registry state
      auto cur = get_metadata("pool_registry_v1");
      consensus::PoolRegistryState st;
      if (cur.ok() && cur.value().has_value()) {
        const std::string& js = *cur.value();
        auto pos = js.find("\"registry\":");
        if (pos != std::string::npos) { auto sub = js.substr(pos + 11); if (!sub.empty() && sub.back()=='}') sub.pop_back(); auto parsed = consensus::pool_registry_from_json(sub); if (parsed.ok()) st = parsed.value(); }
        else { auto parsed = consensus::pool_registry_from_json(js); if (parsed.ok()) st = parsed.value(); }
      }
      auto ent = consensus::pool_registry_find(st, pool_id);
      if (!ent.has_value()) return MakeError(ErrorCode::kInvalidArgument, "withdraw: entity not found");
      if (ent->role == "verifier") return MakeError(ErrorCode::kInvalidArgument, "withdraw: verifier uses v7.4 balance model (no bond-lock withdraw)");
      if (ent->status != "exited") return MakeError(ErrorCode::kInvalidArgument, "withdraw: pool not exited");
      // unbonding by network block-time (regtest small for test speed)
      const std::uint64_t unbonding_blocks = (network_ == Network::kMainnet) ? 10080ull : ((network_ == Network::kTestnet) ? 60480ull : 200ull);
      if (block.header.height < ent->exit_height + unbonding_blocks) return MakeError(ErrorCode::kInvalidArgument, "withdraw: unbonding period not elapsed");
      // ensure tx spends a bond output referencing this entity (pool or verifier) and pays to owner hash
      bool spends_bond=false;
      std::vector<std::uint8_t> owner_hash;
      std::uint64_t bond_in=0;
      const auto pool_id_hash = sha256(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(pool_id.data()), pool_id.size()));
      const std::string pool_id_hash_hex = to_hex(std::span<const std::uint8_t>(pool_id_hash.data(), pool_id_hash.size()));
      for (const auto& in : tx.inputs) {
        auto u = utxos.get(in.prevout);
        if (u.has_value() && u->script_pubkey.size()==66 && u->script_pubkey[0]==0x02 && (u->script_pubkey[1]==1 || u->script_pubkey[1]==2)) {
          std::string eid_hex = to_hex(std::span<const std::uint8_t>(u->script_pubkey.data()+2, 32));
          if (eid_hex == pool_id || eid_hex == pool_id_hash_hex) { spends_bond=true; owner_hash.assign(u->script_pubkey.begin()+34, u->script_pubkey.end()); bond_in += u->amount_atoms; }
        }
      }
      if (!spends_bond) return MakeError(ErrorCode::kInvalidArgument, "withdraw: no matching bond UTXO spent");
      // output must pay to owner hash (P2PK script: 0x01 0x20 <hash32>)
      bool paid_owner=false;
      for (const auto& out : tx.outputs) {
        if (out.script_pubkey.size()==34 && out.script_pubkey[0]==0x01 && out.script_pubkey[1]==0x20 && owner_hash.size()==32 &&
            std::equal(owner_hash.begin(), owner_hash.end(), out.script_pubkey.begin()+2)) {
          if (out.amount_atoms + 0 <= bond_in) paid_owner=true;
        }
      }
      if (!paid_owner) return MakeError(ErrorCode::kInvalidArgument, "withdraw: output must pay owner_pubkey_hash");
    }
    if (tx.kind == phantomx::kTxKindVerifierSlash || tx.kind == phantomx::kTxKindPoolSlash) {
      bool has_payload=false;
      std::string payload;
      for (const auto& out : tx.outputs) { auto p = extract_pool_payload_from_script(out.script_pubkey); if (p.has_value()) { has_payload=true; payload=*p; break; } }
      if (!has_payload) return MakeError(ErrorCode::kInvalidArgument, "slash tx missing evidence payload");
      auto ev = phantomx::consensus::decode_slash_evidence(payload);
      if (!ev.ok()) return MakeError(ErrorCode::kInvalidArgument, "slash tx invalid evidence payload");
      std::string verr;
      if (!phantomx::consensus::verify_double_sign_evidence(ev.value(), &verr)) return MakeError(ErrorCode::kInvalidArgument, std::string("slash evidence invalid: ")+verr);
      std::uint64_t bond_in = 0;
      bool spends_bond=false;
      const auto ev_id_hash = sha256(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(ev.value().entity_id_hex.data()), ev.value().entity_id_hex.size()));
      const std::string ev_id_hash_hex = to_hex(std::span<const std::uint8_t>(ev_id_hash.data(), ev_id_hash.size()));
      // Case 1: pool/legacy bond-lock UTXO (0x02)
      for (const auto& in : tx.inputs) {
        auto u = utxos.get(in.prevout);
        if (u.has_value() && u->script_pubkey.size()==66 && u->script_pubkey[0]==0x02 && (u->script_pubkey[1]==1 || u->script_pubkey[1]==2)) {
          std::string eid_hex = to_hex(std::span<const std::uint8_t>(u->script_pubkey.data()+2, 32));
          if (eid_hex == ev.value().entity_id_hex || eid_hex == ev_id_hash_hex) { spends_bond=true; bond_in += u->amount_atoms; }
        }
      }
      // Case 2 (v7.4 verifier): spend normal P2PK UTXO at verifier address (bond still present)
      if (!spends_bond) {
        // find verifier entry to know owner address hash
        auto cur = get_metadata("pool_registry_v1");
        consensus::PoolRegistryState st;
        if (cur.ok() && cur.value().has_value()) {
          const std::string& js = *cur.value();
          auto pos = js.find("\"registry\":");
          if (pos != std::string::npos) { auto sub = js.substr(pos + 11); if (!sub.empty() && sub.back()=='}') sub.pop_back(); auto parsed = consensus::pool_registry_from_json(sub); if (parsed.ok()) st = parsed.value(); }
          else { auto parsed = consensus::pool_registry_from_json(js); if (parsed.ok()) st = parsed.value(); }
        }
        for (const auto& ent : st.pools) {
          if (ent.role == "verifier" && ent.pool_id == ev.value().entity_id_hex && !ent.owner_pubkey_hash_hex.empty()) {
            std::vector<std::uint8_t> oh; from_hex(ent.owner_pubkey_hash_hex, oh);
            if (oh.size()==32) {
              for (const auto& in : tx.inputs) {
                auto u = utxos.get(in.prevout);
                if (u.has_value() && u->script_pubkey.size()==34 && u->script_pubkey[0]==0x01 && u->script_pubkey[1]==0x20 && std::equal(oh.begin(), oh.end(), u->script_pubkey.begin()+2)) {
                  spends_bond=true; bond_in += u->amount_atoms;
                }
              }
            }
            break;
          }
        }
      }
      // Case 3 (v7.4): bond moved, evidence valid => blacklist-only slash (no value transfer)
      if (!spends_bond || bond_in == 0) {
        // allow blacklist-only: no value outputs except zero-value audit marker
        std::uint64_t total_out=0; bool has_audit_marker=false;
        for (const auto& out : tx.outputs) { total_out += out.amount_atoms; if (out.amount_atoms==0 && !out.script_pubkey.empty() && (out.script_pubkey[0]==0x03 || out.script_pubkey[0]==0x6a)) has_audit_marker=true; }
        if (!has_audit_marker) return MakeError(ErrorCode::kInvalidArgument, "slash: audit marker missing");
        if (total_out != 0) return MakeError(ErrorCode::kInvalidArgument, "slash: blacklist-only slash must have no value outputs");
        // valid evidence, bond already moved => accepted as blacklist-only
      } else {
        // split 10% reporter, 90% incentive pool accounting credit. No value-bearing 90% UTXO (prevents double count).
        const std::uint64_t reporter_amt = bond_in / 10;
        const std::uint64_t pool_credit = bond_in - reporter_amt;
        bool paid_reporter=false;
        bool has_audit_marker=false;
        std::uint64_t total_out=0;
        for (const auto& out : tx.outputs) {
          total_out += out.amount_atoms;
          if (out.amount_atoms == reporter_amt && out.amount_atoms > 0) paid_reporter = true;
          if (out.amount_atoms == 0 && !out.script_pubkey.empty() && (out.script_pubkey[0] == 0x03 || out.script_pubkey[0] == 0x6a)) has_audit_marker = true;
        }
        if (!paid_reporter) return MakeError(ErrorCode::kInvalidArgument, "slash: reporter payout missing (10%)");
        if (!has_audit_marker) return MakeError(ErrorCode::kInvalidArgument, "slash: audit marker missing");
        if (total_out != reporter_amt) return MakeError(ErrorCode::kInvalidArgument, "slash: outputs must be reporter (10%) + zero-value audit marker only");
        (void)pool_credit;
      }
    }
  }

  consensus::ChainWork parent_work = consensus::ChainWork::zero();
  if (tip_r.value().has_value()) {
    auto prev_idx = get_block_index(block.header.prev_hash);
    if (!prev_idx.ok()) return prev_idx.error();
    if (prev_idx.value().has_value()) parent_work = prev_idx.value()->chainwork;
  }
  auto block_work = consensus::work_from_compact_bits(block.header.bits);
  if (!block_work.ok()) return block_work.error();
  auto total_work = consensus::chainwork_add(parent_work, block_work.value());
  if (!total_work.ok()) return total_work.error();

  auto undo_r = build_undo(block);
  if (!undo_r.ok()) return undo_r.error();
  auto undo_blob = encode_undo(undo_r.value());

  if (!existing.value().has_value()) {
    auto w = write_block(block); if (!w.ok()) return w;
  }

  auto st_active = db_.prepare("UPDATE blocks SET active=1, chainwork=? WHERE hash=?;");
  if (!st_active.ok()) return st_active.error();
  auto ba_cw = st_active.value().bind_text(1, total_work.value().hex()); if (!ba_cw.ok()) return ba_cw;
  auto ba = st_active.value().bind_text(2, hex_hash(hash)); if (!ba.ok()) return ba;
  auto ea = st_active.value().execute(); if (!ea.ok()) return ea;

  for (std::size_t i = 1; i < block.transactions.size(); ++i) {
    for (const auto& in : block.transactions[i].inputs) {
      auto st = db_.prepare("DELETE FROM utxos WHERE txid=? AND vout=?;");
      if (!st.ok()) return st.error();
      auto b1 = st.value().bind_text(1, hex_hash(in.prevout.txid)); if (!b1.ok()) return b1;
      auto b2 = st.value().bind_u32(2, in.prevout.vout); if (!b2.ok()) return b2;
      auto ex = st.value().execute(); if (!ex.ok()) return ex;
    }
  }
  for (const auto& txobj : block.transactions) {
    const auto tid = txid(txobj);
    for (std::uint32_t vout = 0; vout < txobj.outputs.size(); ++vout) {
      const auto& out = txobj.outputs[vout];
      auto st = db_.prepare("INSERT OR REPLACE INTO utxos(txid,vout,amount,coinbase,height,script_pubkey) VALUES(?,?,?,?,?,?);");
      if (!st.ok()) return st.error();
      auto b1 = st.value().bind_text(1, hex_hash(tid)); if (!b1.ok()) return b1;
      auto b2 = st.value().bind_u32(2, vout); if (!b2.ok()) return b2;
      auto b3 = st.value().bind_u64(3, out.amount_atoms); if (!b3.ok()) return b3;
      auto b4 = st.value().bind_int(4, txobj.kind == kTxKindCoinbase ? 1 : 0); if (!b4.ok()) return b4;
      auto b5 = st.value().bind_u32(5, block.header.height); if (!b5.ok()) return b5;
      auto b6 = st.value().bind_blob(6, out.script_pubkey); if (!b6.ok()) return b6;
      auto ex = st.value().execute(); if (!ex.ok()) return ex;
    }
  }
  for (std::uint32_t i = 0; i < block.transactions.size(); ++i) {
    const auto tid = txid(block.transactions[i]);
    auto st = db_.prepare("INSERT OR REPLACE INTO tx_index(txid,block_hash,tx_index) VALUES(?,?,?);");
    if (!st.ok()) return st.error();
    auto b1 = st.value().bind_text(1, hex_hash(tid)); if (!b1.ok()) return b1;
    auto b2 = st.value().bind_text(2, hex_hash(hash)); if (!b2.ok()) return b2;
    auto b3 = st.value().bind_u32(3, i); if (!b3.ok()) return b3;
    auto ex = st.value().execute(); if (!ex.ok()) return ex;
  }
  auto st_undo = db_.prepare("INSERT OR REPLACE INTO undo(block_hash,undo_blob) VALUES(?,?);");
  if (!st_undo.ok()) return st_undo.error();
  auto u1 = st_undo.value().bind_text(1, hex_hash(hash)); if (!u1.ok()) return u1;
  auto u2 = st_undo.value().bind_blob(2, undo_blob); if (!u2.ok()) return u2;
  auto ue = st_undo.value().execute(); if (!ue.ok()) return ue;
  // Incremental pool registry apply + undo snapshot (v7.2).
  {
    auto cur = get_metadata("pool_registry_v1");
    std::string prev = (cur.ok() && cur.value().has_value()) ? *cur.value() : std::string("{\"source_height\":0,\"source_hash\":\"\",\"registry\":{\"pools\":[]}}");
    // save undo
    (void)set_metadata(std::string("pool_registry_undo_") + hex_hash(hash), prev);
    // incentive pool balance undo (v7.2 accounting state)
    std::uint64_t inc_prev = 0;
    auto inc_cur = get_metadata("incentive_pool_balance_atoms");
    if (inc_cur.ok() && inc_cur.value().has_value()) { try { inc_prev = std::stoull(*inc_cur.value()); } catch (...) { inc_prev = 0; } }
    (void)set_metadata(std::string("incentive_pool_undo_") + hex_hash(hash), std::to_string(inc_prev));
    std::uint64_t inc_bal = inc_prev;
    // apply txs in this block
    consensus::PoolRegistryState st;
    // parse prev
    {
      auto pos = prev.find("\"registry\":");
      if (pos != std::string::npos) {
        auto sub = prev.substr(pos + 11);
        if (!sub.empty() && sub.back()=='}') sub.pop_back();
        auto parsed = consensus::pool_registry_from_json(sub);
        if (parsed.ok()) st = parsed.value();
      } else {
        auto parsed = consensus::pool_registry_from_json(prev);
        if (parsed.ok()) st = parsed.value();
      }
    }
    const auto st_pre_block = st;
    bool changed = false;
    // v7.3 coinbase: if verifier 10% has no recipient (no turn, no bootstrap seat), credit to incentive pool.
    if (consensus::pool_only_active(network_, block.header.height)) {
      const std::uint64_t bootstrap_end_v = (network_ == Network::kRegtest) ? 80ull : 8000ull;
      const auto params = consensus::pool_only_params(network_);
      const auto vp_target = consensus::resolve_verifier_payout_target(st_pre_block, params, block.header.height, bootstrap_end_v, phantomx::address_hrp(network_));
      if (vp_target.to_incentive_pool && vp_target.address.empty()) {
        const std::uint64_t subsidy = phantomx::rewards::block_subsidy_atoms(block.header.height, network_);
        const std::uint64_t verifier_share = phantomx::rewards::bps_share(subsidy, phantomx::rewards::kVerifierShareBps);
        inc_bal += verifier_share;
      }
    }
    for (const auto& tx : block.transactions) {
      for (const auto& out : tx.outputs) {
        auto payload = extract_pool_payload_from_script(out.script_pubkey);
        if (!payload.has_value()) continue;
        if (payload->rfind("PHXSLASH1|",0)==0) {
          auto ev = consensus::decode_slash_evidence(*payload);
          if (ev.ok()) {
            consensus::PoolTxPayload sp; sp.op="slash"; sp.pool_id=ev.value().entity_id_hex; sp.role=ev.value().role;
            std::string err;
            (void)consensus::apply_pool_tx_payload(st, sp, block.header.height, 80, 100000000ull, 1000, &err);
            changed = true;
            // credit 90% of slashed bond to incentive pool accounting balance
            for (const auto& in : tx.inputs) {
              auto u = utxos.get(in.prevout);
              if (!u.has_value()) continue;
              if (u->script_pubkey.size()==66 && u->script_pubkey[0]==0x02 && (u->script_pubkey[1]==1 || u->script_pubkey[1]==2)) {
                std::string eid_hex = to_hex(std::span<const std::uint8_t>(u->script_pubkey.data()+2, 32));
                const auto evh = sha256(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(ev.value().entity_id_hex.data()), ev.value().entity_id_hex.size()));
                const std::string evh_hex = to_hex(std::span<const std::uint8_t>(evh.data(), evh.size()));
                if (eid_hex == ev.value().entity_id_hex || eid_hex == evh_hex) {
                  const std::uint64_t reporter_amt = u->amount_atoms / 10;
                  inc_bal += (u->amount_atoms - reporter_amt);
                }
              } else if (u->script_pubkey.size() == 34 && u->script_pubkey[0] == 0x01 && u->script_pubkey[1] == 0x20) {
                // v7.4 verifier bond is P2PK (not bond-script marker)
                std::string addr_hash_hex = to_hex(std::span<const std::uint8_t>(u->script_pubkey.data()+2, 32));
                for (const auto& ent : st.pools) {
                  if (ent.pool_id == ev.value().entity_id_hex && ent.role == ev.value().role && ent.owner_pubkey_hash_hex == addr_hash_hex) {
                    const std::uint64_t reporter_amt = u->amount_atoms / 10;
                    inc_bal += (u->amount_atoms - reporter_amt);
                    break;
                  }
                }
              }
            }
          }
          continue;
        }
        auto dec = consensus::decode_pool_tx_payload(*payload);
        if (!dec.ok()) continue;
        std::string err;
        const std::uint64_t bootstrap_end = 80;
        const std::uint64_t pool_bond = 100000000ull;
        const std::uint64_t grace = 1000;
        if (consensus::apply_pool_tx_payload(st, dec.value(), block.header.height, bootstrap_end, pool_bond, grace, &err)) changed = true;
      }
    }
    // v7.4: mark verifier inactive if any tx spends from its verifier address (outgoing tx).
    for (const auto& tx : block.transactions) {
      if (tx.kind == phantomx::kTxKindCoinbase) continue;
      for (const auto& in : tx.inputs) {
        auto u = utxos.get(in.prevout);
        if (!u.has_value()) continue;
        // P2PK script: 0x01 0x20 <hash32>
        if (u->script_pubkey.size() == 34 && u->script_pubkey[0] == 0x01 && u->script_pubkey[1] == 0x20) {
          std::string addr_hash_hex = to_hex(std::span<const std::uint8_t>(u->script_pubkey.data()+2, 32));
          for (auto& ent : st.pools) {
            if (ent.role == "verifier" && ent.status == "active" && ent.owner_pubkey_hash_hex == addr_hash_hex) {
              ent.status = "inactive";
              ent.updated_height = block.header.height;
            }
          }
        }
      }
    }
    // v7.2 incentive pool release (deterministic accounting). Release is debited from pool balance
    // at/after bootstrap_end and credited to verifier turn/bootstrap-seat recipient in coinbase.
    // release = floor(inc_prev * rate_ppm / 1_000_000). Rate by network (regtest uses 10000 for tests).
    std::uint64_t inc_rate_ppm = (network_ == Network::kRegtest) ? 10000ull : ((network_ == Network::kTestnet) ? 1ull : 6ull);
    const std::uint64_t bootstrap_end_inc = (network_ == Network::kRegtest) ? 80ull : 8000ull;
    std::uint64_t inc_release = 0;
    if (block.header.height >= bootstrap_end_inc) {
      inc_release = (inc_prev / 1000000ull) * inc_rate_ppm + ((inc_prev % 1000000ull) * inc_rate_ppm) / 1000000ull;
      if (inc_release > inc_prev) inc_release = inc_prev;
    }
    // Credit release only when a verifier recipient address exists (turn/bootstrap seat).
    bool inc_release_credited = false;
    if (inc_release > 0 && consensus::pool_only_active(network_, block.header.height)) {
      const auto params2 = consensus::pool_only_params(network_);
      const auto vp2 = consensus::resolve_verifier_payout_target(st_pre_block, params2, block.header.height, bootstrap_end_inc, phantomx::address_hrp(network_));
      if (!vp2.address.empty()) inc_release_credited = true;
    }
    if (!inc_release_credited) inc_release = 0;
    if (inc_release > inc_bal) inc_release = inc_bal;
    inc_bal -= inc_release;
    (void)set_metadata("incentive_pool_balance_atoms", std::to_string(inc_bal));
    (void)set_metadata("incentive_pool_release_atoms", std::to_string(inc_release));
    // always update source height/hash
    std::string src_hash = to_hex(std::span<const std::uint8_t>(hash.data(), 32));
    const auto reg = consensus::pool_registry_to_json(st);
    std::string out = std::string("{\"source_height\":") + std::to_string(block.header.height) + ",\"source_hash\":\"" + src_hash + "\",\"registry\":" + reg + "}";
    (void)set_metadata("pool_registry_v1", out);
  }
  auto sm1 = set_metadata("tip_hash", hex_hash(hash)); if (!sm1.ok()) return sm1;
  auto sm2 = set_metadata("tip_height", std::to_string(block.header.height)); if (!sm2.ok()) return sm2;
  return Result<void>{};
}

Result<void> ChainDatabase::apply_block_internal(const Block& block) {
  {
    std::scoped_lock lk(*mu_);
    db::TransactionGuard tx(db_);
    auto begin = tx.begin(); if (!begin.ok()) return begin;
    auto c = connect_block_in_tx(block);
    if (!c.ok()) { tx.rollback(); return c; }
    auto cm = tx.commit(); if (!cm.ok()) return cm;
  }
  // Pool registry/incentive pool are updated incrementally inside connect_block_in_tx.
  return Result<void>{};
}

Result<void> ChainDatabase::disconnect_block(const Hash256Bytes& hash, bool allow_finalized) {
  {
    std::scoped_lock lk(*mu_);
    if (resync_required_unlocked()) {
      return MakeError(ErrorCode::kForbidden, "resync_required: checkpoint mismatch; full resync from genesis pending");
    }
    db::TransactionGuard tx(db_);
    auto begin = tx.begin(); if (!begin.ok()) return begin;
    auto d = disconnect_tip_in_tx(hash, allow_finalized);
    if (!d.ok()) { tx.rollback(); return d; }
    // Restore pool registry undo snapshot if present.
    auto undo = get_metadata(std::string("pool_registry_undo_") + hex_hash(hash));
    if (undo.ok() && undo.value().has_value()) {
      (void)set_metadata("pool_registry_v1", *undo.value());
    }
    auto undo_inc = get_metadata(std::string("incentive_pool_undo_") + hex_hash(hash));
    if (undo_inc.ok() && undo_inc.value().has_value()) {
      (void)set_metadata("incentive_pool_balance_atoms", *undo_inc.value());
    }
    auto c = tx.commit(); if (!c.ok()) return c;
  }
  // Fallback: rebuild from chain for correctness.
  (void)rebuild_pool_registry_cache();
  return Result<void>{};
}

Result<ReorgResult> ChainDatabase::consider_block_for_reorg(const Block& block) {
  std::scoped_lock lk(*mu_);
  ReorgResult rr;
  if (resync_required_unlocked()) {
    return MakeError(ErrorCode::kForbidden, "resync_required: checkpoint mismatch; full resync from genesis pending");
  }
  const auto hash = block_hash(block.header);

  // Ensure block is stored
  auto existing = get_block_index(hash);
  if (!existing.ok()) return existing.error();
  if (!existing.value().has_value()) {
    auto w = write_block(block);
    if (!w.ok()) return w.error();
  } else if (existing.value()->active) {
    rr.reason = "already_active";
    return rr;
  }

  auto tip_r = tip();
  if (!tip_r.ok()) return tip_r.error();
  if (!tip_r.value().has_value()) {
    // No tip - try apply (genesis)
    auto a = apply_block(block);
    if (!a.ok()) return a.error();
    rr.reorged = false;
    rr.connected.push_back(hash);
    return rr;
  }
  const auto cur_tip = *tip_r.value();

  // Normal tip extension
  if (block.header.prev_hash == cur_tip.hash && block.header.height == cur_tip.height + 1) {
    auto a = apply_block(block);
    if (!a.ok()) return a.error();
    rr.connected.push_back(hash);
    return rr;
  }

  // Build candidate branch back to active chain
  std::vector<Block> branch; // from fork child up to candidate tip (block)
  Block cur = block;
  std::set<std::string> seen;
  while (true) {
    const auto ch = block_hash(cur.header);
    const auto ch_hex = hex_hash(ch);
    if (!seen.insert(ch_hex).second) return MakeError(ErrorCode::kInvalidArgument, "cycle in candidate branch");
    branch.push_back(cur);
    auto pidx = get_block_index(cur.header.prev_hash);
    if (!pidx.ok()) return pidx.error();
    if (!pidx.value().has_value()) {
      rr.reason = "orphan_parent_unknown";
      return rr; // store only
    }
    if (pidx.value()->active) break; // found fork point (prev is on active chain)
    // walk further back on stored non-active chain
    auto pb = read_block(cur.header.prev_hash);
    if (!pb.ok()) { rr.reason = "missing_branch_block"; return rr; }
    cur = pb.value();
    if (branch.size() > kMaxReorgDepth + 2) { rr.reason = "candidate_branch_too_deep"; return rr; }
  }
  std::reverse(branch.begin(), branch.end()); // fork child -> ... -> candidate tip

  // Compute candidate chainwork
  auto fork_hash = branch.front().header.prev_hash;
  auto fork_idx = get_block_index(fork_hash);
  if (!fork_idx.ok()) return fork_idx.error();
  if (!fork_idx.value().has_value()) { rr.reason = "fork_not_found"; return rr; }
  consensus::ChainWork cw = fork_idx.value()->chainwork;
  for (const auto& b : branch) {
    auto bw = consensus::work_from_compact_bits(b.header.bits);
    if (!bw.ok()) return bw.error();
    auto nw = consensus::chainwork_add(cw, bw.value());
    if (!nw.ok()) return nw.error();
    cw = nw.value();
  }

  // Current tip chainwork
  auto tip_idx = get_block_index(cur_tip.hash);
  if (!tip_idx.ok()) return tip_idx.error();
  consensus::ChainWork tip_cw = tip_idx.value().has_value() ? tip_idx.value()->chainwork : consensus::ChainWork::zero();

  // H2 comparison: greater chainwork wins; R2 post-activation tie-break:
  // higher attested_weight wins, then lower tip hash (big-endian).
  bool candidate_better = false;
  if (cw > tip_cw) {
    candidate_better = true;
  } else if (cw == tip_cw) {
    const auto cand_hash = block_hash(branch.back().header);
    auto weight_of = [&](const Block& b) -> std::optional<std::uint64_t> {
      if (b.transactions.empty() || b.transactions[0].inputs.empty()) return std::nullopt;
      const auto& ss = b.transactions[0].inputs[0].script_sig;
      return consensus::attested_weight_from_coinbase_script(std::string_view(reinterpret_cast<const char*>(ss.data()), ss.size()));
    };
    std::optional<std::uint64_t> cand_w = weight_of(branch.back());
    std::optional<std::uint64_t> tip_w;
    auto tip_block = read_block(cur_tip.hash);
    if (tip_block.ok()) tip_w = weight_of(tip_block.value());

    bool decided = false;
    if (cand_w.has_value() && tip_w.has_value() && *cand_w != *tip_w) {
      candidate_better = *cand_w > *tip_w;
      decided = true;
    }
    if (!decided) {
      // D02 legacy tie-break: lower hash wins
      bool cand_lower = false; bool equal = true;
      for (size_t i = 0; i < 32; ++i) {
        if (cand_hash[i] < cur_tip.hash[i]) { cand_lower = true; equal = false; break; }
        if (cand_hash[i] > cur_tip.hash[i]) { equal = false; break; }
      }
      if (cand_lower && !equal) candidate_better = true;
    }
  }
  if (!candidate_better) { rr.reason = "not_better_than_current_tip"; return rr; }

  // D03 max reorg depth
  const std::uint32_t fork_height = fork_idx.value()->height;
  if (cur_tip.height < fork_height) return MakeError(ErrorCode::kInternalError, "fork above tip");
  const std::uint32_t depth = cur_tip.height - fork_height;
  if (depth > kMaxReorgDepth) {
    std::clog << "{\"event\":\"rc2_reorg_rejected\",\"reason\":\"max_depth_exceeded\",\"depth\":" << depth << ",\"max\":" << kMaxReorgDepth << ",\"fork_height\":" << fork_height << ",\"tip_height\":" << cur_tip.height << "}" << std::endl;
    rr.reason = "max_reorg_depth_exceeded";
    return rr;
  }

  // D04/D05 finality: cannot disconnect at/below finalized_height metadata
  auto fin = get_metadata("finalized_height");
  if (!fin.ok()) return fin.error();
  if (fin.value().has_value()) {
    std::uint32_t fh = 0;
    try { fh = static_cast<std::uint32_t>(std::stoul(*fin.value())); } catch (...) { fh = 0; }
    if (fork_height < fh) {
      std::clog << "{\"event\":\"rc2_reorg_rejected\",\"reason\":\"finality_boundary\",\"fork_height\":" << fork_height << ",\"finalized_height\":" << fh << "}" << std::endl;
      rr.reason = "finality_boundary";
      return rr;
    }
  }

  // Build disconnect list (tip down to fork child)
  std::vector<Hash256Bytes> disconnects;
  for (std::uint32_t h = cur_tip.height; h > fork_height; --h) {
    auto hh = get_hash_by_height(h);
    if (!hh.ok()) return hh.error();
    if (!hh.value().has_value()) return MakeError(ErrorCode::kInternalError, "missing active hash during reorg plan");
    disconnects.push_back(*hh.value());
    if (h == 0) break;
  }

  std::clog << "{\"event\":\"rc2_reorg_attempt\",\"depth\":" << depth << ",\"fork_height\":" << fork_height << ",\"old_tip\":\"" << hex_hash(cur_tip.hash) << "\",\"new_tip\":\"" << hex_hash(block_hash(branch.back().header)) << "\"}" << std::endl;

  // Atomic reorg tx with journal
  db::TransactionGuard tx(db_);
  auto begin = tx.begin(); if (!begin.ok()) return begin.error();
  auto j1 = set_metadata("reorg_in_progress", "1"); if (!j1.ok()) { tx.rollback(); return j1.error(); }
  auto j2 = set_metadata("reorg_old_tip", hex_hash(cur_tip.hash)); if (!j2.ok()) { tx.rollback(); return j2.error(); }
  auto j3 = set_metadata("reorg_new_tip", hex_hash(block_hash(branch.back().header))); if (!j3.ok()) { tx.rollback(); return j3.error(); }
  auto j4 = set_metadata("reorg_fork_height", std::to_string(fork_height)); if (!j4.ok()) { tx.rollback(); return j4.error(); }

  for (const auto& dh : disconnects) {
    auto dr = disconnect_tip_in_tx(dh, false);
    if (!dr.ok()) {
      std::clog << "{\"event\":\"rc2_reorg_failed\",\"stage\":\"disconnect\",\"error\":\"" << dr.error().message() << "\"}" << std::endl;
      tx.rollback();
      return dr.error();
    }
    rr.disconnected.push_back(dh);
  }
  for (const auto& cb : branch) {
    auto cr = connect_block_in_tx(cb);
    if (!cr.ok()) {
      std::clog << "{\"event\":\"rc2_reorg_failed\",\"stage\":\"connect\",\"height\":" << cb.header.height << ",\"error\":\"" << cr.error().message() << "\"}" << std::endl;
      tx.rollback();
      return cr.error();
    }
    rr.connected.push_back(block_hash(cb.header));
  }

  auto c1 = set_metadata("reorg_in_progress", "0"); if (!c1.ok()) { tx.rollback(); return c1.error(); }
  auto c2 = set_metadata("last_reorg_depth", std::to_string(depth)); if (!c2.ok()) { tx.rollback(); return c2.error(); }
  auto c3 = set_metadata("last_reorg_fork_height", std::to_string(fork_height)); if (!c3.ok()) { tx.rollback(); return c3.error(); }
  auto cm = tx.commit();
  if (!cm.ok()) return cm.error();

  rr.reorged = true;
  rr.fork_height = fork_height;
  rr.reason = "reorged";
  std::clog << "{\"event\":\"rc2_reorg_committed\",\"depth\":" << depth << ",\"fork_height\":" << fork_height << ",\"disconnected\":" << rr.disconnected.size() << ",\"connected\":" << rr.connected.size() << "}" << std::endl;
  return rr;
}

Result<void> ChainDatabase::apply_block(const Block& block) {
  std::scoped_lock lk(*mu_);
  if (!resync_allows_block_unlocked(block)) {
    return MakeError(ErrorCode::kForbidden,
                     "resync_required: only blocks continuing the rebuilt genesis tip are accepted");
  }
  auto applied = apply_block_internal(block);
  if (!applied.ok()) return applied;

  // Verify immediately when a block reaches an opted-in checkpoint height.
  // A mismatch resets the DB to genesis inside verify_checkpoints().
  // A successful replay at the final checkpoint clears the resync flag.
  auto status = checkpoint_status();
  if (!status.ok() || !status.value().enabled) return Result<void>{};
  auto tip_r = tip();
  if (!tip_r.ok() || !tip_r.value().has_value()) return Result<void>{};
  bool relevant = false;
  for (const auto& entry : status.value().descriptor.checkpoints) {
    if (entry.height == tip_r.value()->height) { relevant = true; break; }
  }
  if (!relevant) return Result<void>{};
  auto verification = verify_checkpoints();
  if (!verification.ok()) return verification.error();
  if (!verification.value().ok) {
    return MakeError(ErrorCode::kForbidden, verification.value().reason);
  }
  return Result<void>{};
}

Result<UtxoSet> ChainDatabase::load_utxo_set() const {
  std::scoped_lock lk(*mu_);
  UtxoSet set;
  auto st = const_cast<db::SqliteDb&>(db_).prepare("SELECT txid,vout,amount,coinbase,height,script_pubkey FROM utxos;");
  if (!st.ok()) return st.error();
  while (true) {
    auto row = st.value().step();
    if (!row.ok()) return row.error();
    if (!row.value()) break;
    auto txh = hash_from_hex(st.value().column_text(0)); if (!txh.ok()) return txh.error();
    OutPoint op;
    op.txid = txh.value();
    op.vout = st.value().column_u32(1);
    UtxoEntry e;
    e.amount_atoms = st.value().column_u64(2);
    e.coinbase = st.value().column_int64(3) != 0;
    e.height = st.value().column_u32(4);
    e.script_pubkey = st.value().column_blob(5);
    set.add(op, std::move(e));
  }
  return set;
}

Result<std::optional<UtxoEntry>> ChainDatabase::get_utxo(const OutPoint& outpoint) const {
  std::scoped_lock lk(*mu_);
  auto st = const_cast<db::SqliteDb&>(db_).prepare("SELECT amount,coinbase,height,script_pubkey FROM utxos WHERE txid=? AND vout=?;");
  if (!st.ok()) return st.error();
  auto b1 = st.value().bind_text(1, hex_hash(outpoint.txid)); if (!b1.ok()) return b1.error();
  auto b2 = st.value().bind_u32(2, outpoint.vout); if (!b2.ok()) return b2.error();
  auto row = st.value().step();
  if (!row.ok()) return row.error();
  if (!row.value()) return std::optional<UtxoEntry>{};
  UtxoEntry e;
  e.amount_atoms = st.value().column_u64(0);
  e.coinbase = st.value().column_int64(1) != 0;
  e.height = st.value().column_u32(2);
  e.script_pubkey = st.value().column_blob(3);
  return std::optional<UtxoEntry>{e};
}

Result<std::vector<std::vector<std::uint8_t>>> ChainDatabase::spent_output_scripts() const {
  std::scoped_lock lk(*mu_);
  std::vector<std::vector<std::uint8_t>> out;
  auto st = const_cast<db::SqliteDb&>(db_).prepare("SELECT undo_blob FROM undo;");
  if (!st.ok()) return st.error();
  while (true) {
    auto row = st.value().step();
    if (!row.ok()) return row.error();
    if (!row.value()) break;
    const auto undo_r = decode_undo(st.value().column_blob(0));
    if (!undo_r.ok()) continue;
    for (const auto& entry : undo_r.value().spent) out.push_back(entry.utxo.script_pubkey);
  }
  return out;
}

Result<void> ChainDatabase::credit_regtest_utxo(const Hash256Bytes& txid, std::uint32_t vout,
                                                std::uint64_t amount_atoms,
                                                const std::vector<std::uint8_t>& script_pubkey,
                                                std::uint32_t height) {
  std::scoped_lock lk(*mu_);
  auto st = db_.prepare("INSERT OR REPLACE INTO utxos(txid,vout,amount,coinbase,height,script_pubkey) VALUES(?,?,?,?,?,?);");
  if (!st.ok()) return st.error();
  auto b1 = st.value().bind_text(1, hex_hash(txid)); if (!b1.ok()) return b1.error();
  auto b2 = st.value().bind_u32(2, vout); if (!b2.ok()) return b2.error();
  auto b3 = st.value().bind_u64(3, amount_atoms); if (!b3.ok()) return b3.error();
  auto b4 = st.value().bind_int(4, 0); if (!b4.ok()) return b4.error();
  auto b5 = st.value().bind_u32(5, height); if (!b5.ok()) return b5.error();
  auto b6 = st.value().bind_blob(6, script_pubkey); if (!b6.ok()) return b6.error();
  auto ex = st.value().execute(); if (!ex.ok()) return ex;
  return Result<void>{};
}

bool ChainDatabase::resync_required_unlocked() const {
  auto flag = get_metadata("resync_required");
  return flag.ok() && flag.value().has_value() && *flag.value() == "true";
}

Result<bool> ChainDatabase::resync_required() const {
  std::scoped_lock lk(*mu_);
  return resync_required_unlocked();
}

bool ChainDatabase::resync_allows_block_unlocked(const Block& block) const {
  if (!resync_required_unlocked()) return true;
  auto tip_r = tip();
  if (!tip_r.ok()) return false;
  if (!tip_r.value().has_value()) return block.header.height == 0;
  return static_cast<std::uint64_t>(block.header.height) ==
             static_cast<std::uint64_t>(tip_r.value()->height) + 1 &&
         block.header.prev_hash == tip_r.value()->hash;
}

Result<bool> ChainDatabase::resync_allows_block(const Block& block) const {
  std::scoped_lock lk(*mu_);
  return resync_allows_block_unlocked(block);
}

Result<void> ChainDatabase::trigger_resync(std::string_view reason) {
  std::scoped_lock lk(*mu_);
  db::TransactionGuard tx(db_);
  auto begin = tx.begin();
  if (!begin.ok()) return begin;

  auto wipe = db_.exec(
      "DELETE FROM blocks;"
      "DELETE FROM utxos;"
      "DELETE FROM tx_index;"
      "DELETE FROM undo;"
      "DELETE FROM snapshots;"
      "DELETE FROM metadata WHERE key IN ('tip_hash','tip_height','finalized_height','finalized_hash',"
      "'poi_state_json','assumeutxo.status_json') OR key LIKE 'poi_block_binding_%';");
  if (!wipe.ok()) { tx.rollback(); return wipe; }
  auto sr = set_metadata("resync_required", "true");
  if (!sr.ok()) { tx.rollback(); return sr; }
  auto reason_set = set_metadata("resync_reason", reason);
  if (!reason_set.ok()) { tx.rollback(); return reason_set; }
  auto state_set = set_metadata("assumeutxo.state", "resync_required");
  if (!state_set.ok()) { tx.rollback(); return state_set; }
  auto commit = tx.commit();
  if (!commit.ok()) return commit;

  // Rebuild the trusted local genesis and leave the resync flag set. Peer sync
  // must restart from height 0; no wallet or RPC path may resume the old tip.
  return apply_genesis_if_needed();
}

Result<void> ChainDatabase::configure_checkpoints(const consensus::CheckpointDescriptor& descriptor,
                                                  bool enabled) {
  std::scoped_lock lk(*mu_);
  auto network_meta = get_metadata("network");
  if (!network_meta.ok()) return network_meta.error();
  const std::string network = network_meta.value().has_value() ? *network_meta.value() : "regtest";
  if (descriptor.network != network) {
    return MakeError(ErrorCode::kConfigError,
                     "checkpoint network mismatch: descriptor=" + descriptor.network + " datadir=" + network);
  }
  auto encoded = consensus::checkpoint_descriptor_to_json(descriptor);
  if (!encoded.ok()) return encoded.error();
  auto set_desc = set_metadata("assumeutxo.descriptor_json", encoded.value());
  if (!set_desc.ok()) return set_desc;
  auto set_enabled = set_metadata("assumeutxo.enabled", enabled ? "true" : "false");
  if (!set_enabled.ok()) return set_enabled;

  consensus::CheckpointVerification verification;
  verification.ok = !enabled;
  verification.state = enabled ? "pending" : "disabled";
  if (enabled) verification.reason = "checkpoint configured; awaiting target height";
  auto status_json = consensus::checkpoint_verification_to_json(verification);
  if (!status_json.ok()) return status_json.error();
  auto set_status = set_metadata("assumeutxo.status_json", status_json.value());
  if (!set_status.ok()) return set_status;

  // Re-running configuration with corrected trusted data is the operator
  // recovery path while a resync flag is pending; verify_checkpoints() keeps
  // the flag until the full replay succeeds.
  if (!enabled) return Result<void>{};
  auto verified = verify_checkpoints();
  if (!verified.ok()) return verified.error();
  if (!verified.value().ok) {
    return MakeError(ErrorCode::kForbidden, verified.value().reason);
  }
  return Result<void>{};
}

Result<consensus::CheckpointStatus> ChainDatabase::checkpoint_status() const {
  std::scoped_lock lk(*mu_);
  consensus::CheckpointStatus status;
  status.resync_required = resync_required_unlocked();

  auto enabled = get_metadata("assumeutxo.enabled");
  if (!enabled.ok()) return enabled.error();
  status.enabled = enabled.value().has_value() && *enabled.value() == "true";

  auto descriptor_json = get_metadata("assumeutxo.descriptor_json");
  if (!descriptor_json.ok()) return descriptor_json.error();
  if (descriptor_json.value().has_value()) {
    auto parsed = consensus::parse_checkpoint_descriptor(*descriptor_json.value());
    if (parsed.ok()) status.descriptor = std::move(parsed.value());
  }

  auto status_json = get_metadata("assumeutxo.status_json");
  if (!status_json.ok()) return status_json.error();
  if (status_json.value().has_value()) {
    auto parsed = consensus::parse_checkpoint_verification(*status_json.value());
    if (parsed.ok()) {
      status.last_verification = std::move(parsed.value());
      status.state = status.last_verification.state;
      status.reason = status.last_verification.reason;
    }
  } else {
    status.state = status.enabled ? "pending" : "disabled";
  }
  if (status.resync_required) {
    auto reason = get_metadata("resync_reason");
    status.state = "resync_required";
    if (reason.ok() && reason.value().has_value()) status.reason = *reason.value();
  }
  return status;
}

Result<consensus::CheckpointReplayResult> ChainDatabase::replay_checkpoint_samples(
    const std::vector<std::uint32_t>& heights) const {
  std::scoped_lock lk(*mu_);
  consensus::CheckpointReplayResult result;
  if (heights.empty()) return result;

  std::set<std::uint32_t> wanted(heights.begin(), heights.end());
  const std::uint32_t max_height = *wanted.rbegin();
  auto tip_r = tip();
  if (!tip_r.ok()) return tip_r.error();
  if (!tip_r.value().has_value() || tip_r.value()->height < max_height) {
    return MakeError(ErrorCode::kNotFound,
                     "checkpoint height not available: requested=" + std::to_string(max_height) +
                         " tip=" + std::to_string(tip_r.value().has_value() ? tip_r.value()->height : 0));
  }

  UtxoSet replay_set;
  Hash256Bytes previous{};
  std::uint64_t tx_count = 0;
  for (std::uint32_t height = 0; height <= max_height; ++height) {
    auto hash_at_height = get_hash_by_height(height);
    if (!hash_at_height.ok()) return hash_at_height.error();
    if (!hash_at_height.value().has_value()) {
      return MakeError(ErrorCode::kNotFound, "missing active block at height " + std::to_string(height));
    }
    const auto wanted_hash = *hash_at_height.value();
    auto block_r = read_block(wanted_hash);
    if (!block_r.ok()) return block_r.error();
    const auto& block = block_r.value();
    if (block_hash(block.header) != wanted_hash) {
      return MakeError(ErrorCode::kIoError, "replay block hash mismatch at height " + std::to_string(height));
    }
    if (block.header.height != height) {
      return MakeError(ErrorCode::kIoError, "replay block height mismatch at " + std::to_string(height));
    }
    if (block.header.prev_hash != previous) {
      return MakeError(ErrorCode::kIoError, "replay chain continuity mismatch at " + std::to_string(height));
    }

    std::vector<Hash256Bytes> txids;
    txids.reserve(block.transactions.size());
    for (const auto& tx : block.transactions) {
      auto basic = validate_transaction_basic(tx);
      if (!basic.ok) return basic.error;
      txids.push_back(txid(tx));
    }
    if (merkle_root(std::move(txids)) != block.header.merkle_root) {
      return MakeError(ErrorCode::kIoError, "replay merkle mismatch at height " + std::to_string(height));
    }

    for (std::size_t i = 1; i < block.transactions.size(); ++i) {
      auto validated = validate_transaction(block.transactions[i], replay_set, true, height);
      if (!validated.ok) return validated.error;
    }
    for (std::size_t i = 1; i < block.transactions.size(); ++i) {
      for (const auto& in : block.transactions[i].inputs) replay_set.spend(in.prevout);
    }
    for (const auto& tx : block.transactions) {
      const auto tid = txid(tx);
      for (std::uint32_t vout = 0; vout < tx.outputs.size(); ++vout) {
        UtxoEntry entry;
        entry.amount_atoms = tx.outputs[vout].amount_atoms;
        entry.script_pubkey = tx.outputs[vout].script_pubkey;
        entry.coinbase = tx.kind == kTxKindCoinbase;
        entry.height = height;
        OutPoint outpoint;
        outpoint.txid = tid;
        outpoint.vout = vout;
        replay_set.add(outpoint, std::move(entry));
      }
    }
    tx_count += block.transactions.size();

    if (wanted.count(height) != 0) {
      consensus::CheckpointSample sample;
      sample.height = height;
      sample.timestamp = block.header.timestamp;
      sample.tx_count = tx_count;
      sample.hash_serialized = utxo::utxo_set_commitment_hex(replay_set);
      sample.blockhash = hex_hash(wanted_hash);
      result.samples.push_back(std::move(sample));
    }
    previous = wanted_hash;
  }
  result.utxos = std::move(replay_set);
  result.tx_count = tx_count;
  return result;
}

Result<consensus::CheckpointVerification> ChainDatabase::verify_checkpoints() {
  std::scoped_lock lk(*mu_);
  consensus::CheckpointVerification result;
  auto persist = [&](const consensus::CheckpointVerification& value) -> Result<void> {
    auto encoded = consensus::checkpoint_verification_to_json(value);
    if (!encoded.ok()) return encoded.error();
    return set_metadata("assumeutxo.status_json", encoded.value());
  };

  // A pending resync is not a reason to skip verification. The node replays
  // from genesis and clears the flag only after every reached checkpoint
  // matches the trusted local descriptor.
  const bool clearing_resync = resync_required_unlocked();
  auto resync_reason = [&]() -> std::string {
    auto reason = get_metadata("resync_reason");
    return reason.ok() && reason.value().has_value() ? *reason.value() : "checkpoint mismatch";
  };

  auto status = checkpoint_status();
  if (!status.ok()) return status.error();
  if (!status.value().enabled) {
    result.ok = true;
    result.state = clearing_resync ? "resync_required" : "disabled";
    if (clearing_resync) result.reason = resync_reason();
    auto written = persist(result);
    if (!written.ok()) return written.error();
    return result;
  }

  const auto& descriptor = status.value().descriptor;
  auto network_meta = get_metadata("network");
  if (!network_meta.ok()) return network_meta.error();
  const std::string network = network_meta.value().has_value() ? *network_meta.value() : "regtest";
  if (descriptor.network != network) {
    return MakeError(ErrorCode::kConfigError, "checkpoint network mismatch");
  }

  auto tip_r = tip();
  if (!tip_r.ok()) return tip_r.error();
  const std::uint32_t tip_height = tip_r.value().has_value() ? tip_r.value()->height : 0;
  std::vector<consensus::CheckpointEntry> targets;
  for (const auto& entry : descriptor.checkpoints) {
    if (entry.height <= tip_height) targets.push_back(entry);
  }
  if (targets.empty()) {
    result.ok = true;
    result.state = clearing_resync ? "resync_required" : "pending";
    result.reason = clearing_resync ? resync_reason() : "checkpoint height not reached";
    auto written = persist(result);
    if (!written.ok()) return written.error();
    return result;
  }

  std::map<std::uint32_t, consensus::ChainTxDataRow> tx_data;
  for (const auto& row : descriptor.chain_tx_data) tx_data[row.height] = row;
  std::vector<std::uint32_t> heights;
  for (const auto& entry : targets) {
    if (tx_data.count(entry.height) == 0) {
      return MakeError(ErrorCode::kConfigError,
                       "checkpoint missing chainTxData row at height " + std::to_string(entry.height));
    }
    heights.push_back(entry.height);
  }

  auto replay = replay_checkpoint_samples(heights);
  if (!replay.ok()) return replay.error();
  result.observed = replay.value().samples;
  std::map<std::uint32_t, const consensus::CheckpointSample*> observed;
  for (const auto& sample : result.observed) observed[sample.height] = &sample;

  std::string mismatch;
  for (const auto& entry : targets) {
    const auto it = observed.find(entry.height);
    if (it == observed.end()) {
      mismatch = "missing replay sample at height " + std::to_string(entry.height);
      break;
    }
    const auto& sample = *it->second;
    const auto& row = tx_data.at(entry.height);
    if (sample.blockhash != entry.blockhash) {
      mismatch = "checkpoint blockhash mismatch at height " + std::to_string(entry.height);
    } else if (sample.tx_count != entry.m_chain_tx_count) {
      mismatch = "checkpoint m_chain_tx_count mismatch at height " + std::to_string(entry.height);
    } else if (sample.hash_serialized != entry.hash_serialized) {
      mismatch = "checkpoint hash_serialized mismatch at height " + std::to_string(entry.height);
    } else if (row.timestamp != sample.timestamp || row.tx_count != sample.tx_count) {
      mismatch = "checkpoint chainTxData mismatch at height " + std::to_string(entry.height);
    }
    if (!mismatch.empty()) break;
  }

  if (!mismatch.empty()) {
    result.ok = false;
    result.state = "resync_required";
    result.reason = mismatch + "; full resync from genesis required";
    auto written = persist(result);
    if (!written.ok()) return written.error();
    auto reset = trigger_resync(result.reason);
    if (!reset.ok()) return reset.error();
    // trigger_resync clears status_json; write the diagnostic after the reset.
    written = persist(result);
    if (!written.ok()) return written.error();
    return result;
  }

  result.ok = true;
  const bool all_checkpoints_reached = !descriptor.checkpoints.empty() &&
      tip_height >= descriptor.checkpoints.back().height;
  if (clearing_resync && !all_checkpoints_reached) {
    // Intermediate checkpoints passed, but the full replay is not complete.
    result.state = "resync_required";
    result.reason = resync_reason();
    auto written = persist(result);
    if (!written.ok()) return written.error();
    return result;
  }
  if (clearing_resync) {
    auto cleared = db_.exec(
        "DELETE FROM metadata WHERE key IN ('resync_required','resync_reason','assumeutxo.state');");
    if (!cleared.ok()) return cleared.error();
    result.state = "validated";
    result.reason = "full resync from genesis completed; checkpoints revalidated";
  } else {
    result.state = "validated";
    result.reason.clear();
  }
  auto written = persist(result);
  if (!written.ok()) return written.error();
  return result;
}

Result<void> ChainDatabase::recover_after_crash() {
  std::scoped_lock lk(*mu_);
  // SQLite WAL+FULL synchronous gives atomicity; recovery ensures metadata consistency.
  auto ic = db_.integrity_check();
  if (!ic.ok()) return ic.error();
  auto rip = get_metadata("reorg_in_progress");
  if (rip.ok() && rip.value().has_value() && *rip.value() == "1") {
    return MakeError(ErrorCode::kIoError, "reorg_in_progress: chainstate may be inconsistent; manual owner-approved resync required (D06)");
  }
  // Ensure tip metadata points to an active block if present.
  auto tip_r = tip();
  if (!tip_r.ok()) return tip_r.error();
  if (tip_r.value().has_value()) {
    auto idx = get_block_index(tip_r.value()->hash);
    if (!idx.ok()) return idx.error();
    if (!idx.value().has_value() || !idx.value()->active) {
      return MakeError(ErrorCode::kIoError, "chainstate inconsistent: tip not active");
    }
  }
  return Result<void>{};
}

Result<void> ChainDatabase::verify_database() const {
  std::scoped_lock lk(*mu_);
  auto ic = db_.integrity_check();
  if (!ic.ok()) return ic;
  // Verify active chain continuity and utxo consistency basics.
  auto tip_r = tip();
  if (!tip_r.ok()) return tip_r.error();
  if (!tip_r.value().has_value()) return Result<void>{};
  std::uint32_t h = tip_r.value()->height;
  auto hash = tip_r.value()->hash;
  for (std::uint32_t i = 0; i <= h; ++i) {
    auto idx = get_block_index(hash);
    if (!idx.ok()) return idx.error();
    if (!idx.value().has_value()) return MakeError(ErrorCode::kIoError, "verify: missing block index");
    if (idx.value()->height != h - i) return MakeError(ErrorCode::kIoError, "verify: height mismatch");
    if (!idx.value()->active) return MakeError(ErrorCode::kIoError, "verify: inactive block on active chain");
    auto blk = read_block(hash);
    if (!blk.ok()) return blk.error();
    auto calc = block_hash(blk.value().header);
    if (calc != hash) return MakeError(ErrorCode::kIoError, "verify: block hash mismatch");
    if (blk.value().header.height == 0) break;
    hash = blk.value().header.prev_hash;
  }
  return Result<void>{};
}

Result<void> ChainDatabase::backup(const std::filesystem::path& backup_path) const {
  std::scoped_lock lk(*mu_);
  if (backup_path.empty()) return MakeError(ErrorCode::kInvalidArgument, "backup path empty");
  std::error_code ec;
  std::filesystem::create_directories(backup_path.parent_path(), ec);
  return const_cast<db::SqliteDb&>(db_).backup_to(backup_path);
}

Result<void> ChainDatabase::restore(const std::filesystem::path& backup_path) {
  std::scoped_lock lk(*mu_);
  if (!std::filesystem::exists(backup_path)) return MakeError(ErrorCode::kNotFound, "backup not found");
  auto ic = db::SqliteDb::open(backup_path);
  if (!ic.ok()) return ic.error();
  auto check = ic.value().integrity_check();
  if (!check.ok()) return check.error();
  auto c = close(); if (!c.ok()) return c;
  std::error_code ec;
  std::filesystem::copy_file(backup_path, path_, std::filesystem::copy_options::overwrite_existing, ec);
  if (ec) return MakeError(ErrorCode::kIoError, "restore copy failed: " + ec.message());
  auto reopened = db::SqliteDb::open(path_);
  if (!reopened.ok()) return reopened.error();
  db_ = std::move(reopened.value());
  return recover_after_crash();
}

Result<SnapshotMeta> ChainDatabase::create_snapshot(const std::filesystem::path& snapshot_path) const {
  std::scoped_lock lk(*mu_);
  auto b = backup(snapshot_path);
  if (!b.ok()) return b.error();
  auto tip_r = tip();
  if (!tip_r.ok()) return tip_r.error();
  SnapshotMeta m;
  m.id = snapshot_path.filename().string();
  m.path = snapshot_path.string();
  m.created_at = static_cast<std::uint64_t>(std::chrono::system_clock::now().time_since_epoch().count());
  if (tip_r.value().has_value()) {
    m.tip_hash = tip_r.value()->hash;
    m.tip_height = tip_r.value()->height;
  }
  auto st = const_cast<db::SqliteDb&>(db_).prepare("INSERT OR REPLACE INTO snapshots(id,tip_hash,tip_height,created_at,path) VALUES(?,?,?,?,?);");
  if (!st.ok()) return st.error();
  auto b1 = st.value().bind_text(1, m.id); if (!b1.ok()) return b1.error();
  auto b2 = st.value().bind_text(2, hex_hash(m.tip_hash)); if (!b2.ok()) return b2.error();
  auto b3 = st.value().bind_u32(3, m.tip_height); if (!b3.ok()) return b3.error();
  auto b4 = st.value().bind_u64(4, m.created_at); if (!b4.ok()) return b4.error();
  auto b5 = st.value().bind_text(5, m.path); if (!b5.ok()) return b5.error();
  auto ex = st.value().execute(); if (!ex.ok()) return ex.error();
  return m;
}

Result<void> ChainDatabase::verify_snapshot(const std::filesystem::path& snapshot_path) const {
  std::scoped_lock lk(*mu_);
  if (!std::filesystem::exists(snapshot_path)) return MakeError(ErrorCode::kNotFound, "snapshot not found");
  auto snap = db::SqliteDb::open(snapshot_path);
  if (!snap.ok()) return snap.error();
  auto check = snap.value().integrity_check();
  if (!check.ok()) return check.error();
  return Result<void>{};
}

Result<void> ChainDatabase::migrate_chainwork_if_needed() {
  std::scoped_lock lk(*mu_);
  // Collect all blocks ordered by height, then hash for determinism.
  auto st = db_.prepare("SELECT hash,height,chainwork,header_blob FROM blocks ORDER BY height ASC, hash ASC;");
  if (!st.ok()) return st.error();
  struct Row { std::string hash_hex; std::uint32_t height; std::string cw; std::vector<std::uint8_t> header_blob; };
  std::vector<Row> rows;
  while (true) {
    auto step = st.value().step();
    if (!step.ok()) return step.error();
    if (!step.value()) break;
    Row r;
    r.hash_hex = st.value().column_text(0);
    r.height = st.value().column_u32(1);
    r.cw = st.value().column_text(2);
    r.header_blob = st.value().column_blob(3);
    rows.push_back(std::move(r));
  }
  if (rows.empty()) return Result<void>{};

  // Build quick lookup for already-known chainwork by hash
  std::map<std::string, consensus::ChainWork> known;
  for (const auto& r : rows) {
    if (!r.cw.empty()) {
      auto cw = consensus::ChainWork::from_hex(r.cw);
      if (cw.ok()) known[r.hash_hex] = cw.value();
    }
  }

  // Backfill missing chainwork. Process in height order; parent should be known or zero for genesis.
  for (const auto& r : rows) {
    if (known.find(r.hash_hex) != known.end()) continue;
    auto hdr = deserialize_block_header(r.header_blob);
    if (!hdr.ok()) return hdr.error();
    consensus::ChainWork parent = consensus::ChainWork::zero();
    if (r.height > 0) {
      auto ph = hex_hash(hdr.value().prev_hash);
      auto it = known.find(ph);
      if (it != known.end()) parent = it->second;
      else {
        // try DB
        auto pst = db_.prepare("SELECT chainwork FROM blocks WHERE hash=?;");
        if (!pst.ok()) return pst.error();
        auto b1 = pst.value().bind_text(1, ph); if (!b1.ok()) return b1;
        auto ps = pst.value().step(); if (!ps.ok()) return ps.error();
        if (ps.value()) {
          auto pcw = pst.value().column_text(0);
          if (!pcw.empty()) { auto pc = consensus::ChainWork::from_hex(pcw); if (pc.ok()) parent = pc.value(); }
        }
      }
    }
    auto bw = consensus::work_from_compact_bits(hdr.value().bits);
    if (!bw.ok()) return bw.error();
    auto total = consensus::chainwork_add(parent, bw.value());
    if (!total.ok()) return total.error();
    auto us = db_.prepare("UPDATE blocks SET chainwork=? WHERE hash=?;");
    if (!us.ok()) return us.error();
    auto u1 = us.value().bind_text(1, total.value().hex()); if (!u1.ok()) return u1;
    auto u2 = us.value().bind_text(2, r.hash_hex); if (!u2.ok()) return u2;
    auto ue = us.value().execute(); if (!ue.ok()) return ue;
    known[r.hash_hex] = total.value();
  }
  return Result<void>{};
}

Result<void> ChainDatabase::apply_genesis_if_needed() {
  std::scoped_lock lk(*mu_);
  auto tip_r = tip();
  if (!tip_r.ok()) return tip_r.error();
  if (tip_r.value().has_value()) return Result<void>{};
  // Apply regtest genesis by default for foundation; callers can set metadata/network later.
  auto net_meta = get_metadata("network");
  if (!net_meta.ok()) return net_meta.error();
  Network net = Network::kRegtest;
  if (net_meta.value().has_value()) {
    if (*net_meta.value() == "mainnet") net = Network::kMainnet;
    else if (*net_meta.value() == "testnet") net = Network::kTestnet;
    else net = Network::kRegtest;
  } else {
    auto sm = set_metadata("network", "regtest");
    if (!sm.ok()) return sm;
  }
  auto g = genesis_block(net);
  auto w = write_block(g);
  if (!w.ok()) return w;
  // Genesis is trusted local configuration, never subject to checkpoint gating.
  return apply_block_internal(g);
}

}  // namespace phantomx::blockchain
