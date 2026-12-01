#include "phantomx/pool/pool.hpp"

#include <algorithm>

#include <jansson.h>

#include "phantomx/primitives/hash.hpp"

namespace phantomx::pool {
namespace {
bool is_zero(const std::array<std::uint8_t, 32>& id) {
  return std::all_of(id.begin(), id.end(), [](std::uint8_t b) { return b == 0; });
}
}  // namespace

std::string PoolLedger::worker_key(const std::array<std::uint8_t, 32>& id) {
  return to_hex(std::span<const std::uint8_t>(id.data(), id.size()));
}

std::string PoolLedger::payout_key(const std::array<std::uint8_t, 32>& worker_id, std::uint64_t epoch, const std::string& category) {
  return worker_key(worker_id) + ":" + std::to_string(epoch) + ":" + category;
}

Result<void> PoolLedger::register_worker(WorkerRecord w, std::uint64_t now) {
  if (is_zero(w.worker_id)) return MakeError(ErrorCode::kInvalidArgument, "worker_id empty");
  if (is_zero(w.operator_id)) return MakeError(ErrorCode::kInvalidArgument, "operator_id empty");
  if (w.auth_token_hash.empty()) return MakeError(ErrorCode::kInvalidArgument, "auth_token_hash required");
  std::scoped_lock lk(mu_);
  const auto k = worker_key(w.worker_id);
  if (worker_index_.find(k) != worker_index_.end()) return MakeError(ErrorCode::kInvalidArgument, "worker already registered");
  w.registered_at = now;
  w.last_seen = now;
  worker_index_[k] = workers_.size();
  workers_.push_back(std::move(w));
  return Result<void>{};
}

Result<void> PoolLedger::authenticate(const std::array<std::uint8_t, 32>& worker_id, const std::string& auth_token_hash) const {
  auto it = worker_index_.find(worker_key(worker_id));
  if (it == worker_index_.end()) return MakeError(ErrorCode::kNotFound, "worker not found");
  const auto& w = workers_[it->second];
  if (!w.active) return MakeError(ErrorCode::kInvalidArgument, "worker inactive");
  if (w.auth_token_hash != auth_token_hash) return MakeError(ErrorCode::kInvalidArgument, "authentication failed");
  return Result<void>{};
}

Result<void> PoolLedger::submit_share(const ShareRecord& share) {
  if (is_zero(share.worker_id)) return MakeError(ErrorCode::kInvalidArgument, "worker_id empty");
  if (share.units == 0) return MakeError(ErrorCode::kInvalidArgument, "share units must be > 0");
  if (share.evidence_hash_hex.empty()) return MakeError(ErrorCode::kInvalidArgument, "evidence hash required");
  std::scoped_lock lk(mu_);
  auto it = worker_index_.find(worker_key(share.worker_id));
  if (it == worker_index_.end()) return MakeError(ErrorCode::kNotFound, "worker not found");
  const auto& w = workers_[it->second];
  if (!w.active) return MakeError(ErrorCode::kInvalidArgument, "worker inactive");
  if (w.role != share.role) return MakeError(ErrorCode::kInvalidArgument, "role mismatch");
  for (const auto& s : shares_) {
    if (s.epoch == share.epoch && s.worker_id == share.worker_id && s.role == share.role && s.evidence_hash_hex == share.evidence_hash_hex) {
      return MakeError(ErrorCode::kInvalidArgument, "duplicate share");
    }
  }
  shares_.push_back(share);
  return Result<void>{};
}

Result<void> PoolLedger::record_payout(PayoutRecord payout, std::uint64_t finalized_epoch) {
  if (is_zero(payout.worker_id)) return MakeError(ErrorCode::kInvalidArgument, "worker_id empty");
  if (payout.amount_atoms == 0) return MakeError(ErrorCode::kInvalidArgument, "payout amount must be > 0");
  if (payout.epoch > finalized_epoch) {
    return MakeError(ErrorCode::kInvalidArgument, "payout epoch not finalized");
  }
  std::scoped_lock lk(mu_);
  if (!payout.idempotency_key.empty()) {
    auto it = payout_idem_index_.find(payout.idempotency_key);
    if (it != payout_idem_index_.end()) {
      const auto& existing = payouts_[it->second];
      if (existing.worker_id == payout.worker_id && existing.epoch == payout.epoch &&
          existing.amount_atoms == payout.amount_atoms && existing.category == payout.category) {
        return Result<void>{}; // idempotent replay
      }
      return MakeError(ErrorCode::kInvalidArgument, "idempotency key conflict");
    }
  }
  const auto k = payout_key(payout.worker_id, payout.epoch, payout.category);
  if (payout_index_.find(k) != payout_index_.end()) {
    if (!payout.idempotency_key.empty()) {
      // existing same logical payout - treat as idempotent if matches
      for (const auto& existing : payouts_) {
        if (existing.worker_id == payout.worker_id && existing.epoch == payout.epoch && existing.category == payout.category) {
          if (existing.amount_atoms == payout.amount_atoms) return Result<void>{};
          break;
        }
      }
    }
    return MakeError(ErrorCode::kInvalidArgument, "duplicate payout");
  }
  payout.paid = true;
  payout_index_[k] = true;
  const auto idx = payouts_.size();
  payouts_.push_back(payout);
  if (!payout.idempotency_key.empty()) payout_idem_index_[payout.idempotency_key] = idx;
  return Result<void>{};
}

bool PoolLedger::has_payout(const std::array<std::uint8_t, 32>& worker_id, std::uint64_t epoch, const std::string& category) const {
  std::scoped_lock lk(mu_);
  return payout_index_.find(payout_key(worker_id, epoch, category)) != payout_index_.end();
}

std::vector<rewards::EpochParticipant> PoolLedger::participants_for_role(PoolRole role, std::uint64_t epoch) const {
  std::unordered_map<std::string, rewards::EpochParticipant> agg;
  for (const auto& s : shares_) {
    if (s.epoch != epoch || s.role != role) continue;
    auto k = worker_key(s.worker_id);
    auto& p = agg[k];
    p.id = s.worker_id;
    p.work_units += s.units;
  }
  std::vector<rewards::EpochParticipant> out;
  out.reserve(agg.size());
  for (auto& [_, p] : agg) out.push_back(std::move(p));
  std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
  return out;
}

std::uint64_t PoolLedger::estimate_reward_atoms(const std::array<std::uint8_t, 32>& worker_id, PoolRole role, std::uint64_t epoch, std::uint64_t category_atoms) const {
  auto parts = participants_for_role(role, epoch);
  std::uint64_t total = 0;
  std::uint64_t mine = 0;
  for (const auto& p : parts) {
    total += p.work_units;
    if (p.id == worker_id) mine = p.work_units;
  }
  if (total == 0 || mine == 0) return 0;
  // integer floor estimate
#if defined(__SIZEOF_INT128__)
  return static_cast<std::uint64_t>((static_cast<__uint128_t>(category_atoms) * static_cast<__uint128_t>(mine)) / static_cast<__uint128_t>(total));
#else
  const std::uint64_t q = category_atoms / total;
  const std::uint64_t r = category_atoms % total;
  return q * mine + (r * mine) / total;
#endif
}

PoolDashboard PoolLedger::pool_dashboard() const {
  std::scoped_lock lk(mu_);
  PoolDashboard d;
  d.workers = workers_.size();
  for (const auto& w : workers_) if (w.active) ++d.active_workers;
  for (const auto& s : shares_) d.total_shares += s.units;
  for (const auto& p : payouts_) if (p.paid) d.total_paid_atoms += p.amount_atoms;
  return d;
}

WorkerDashboard PoolLedger::worker_dashboard(const std::array<std::uint8_t, 32>& worker_id, std::uint64_t epoch) const {
  std::scoped_lock lk(mu_);
  WorkerDashboard d;
  d.worker_id = worker_id;
  for (const auto& s : shares_) if (s.epoch == epoch && s.worker_id == worker_id) d.share_units += s.units;
  for (const auto& p : payouts_) if (p.worker_id == worker_id && p.paid) d.paid_atoms += p.amount_atoms;
  return d;
}

std::string PoolLedger::snapshot_json() const {
  std::scoped_lock lk(mu_);
  json_t* root = json_object();
  json_t* workers = json_array();
  for (const auto& w : workers_) {
    json_t* o = json_object();
    json_object_set_new(o, "worker_id", json_string(to_hex(std::span<const std::uint8_t>(w.worker_id.data(), w.worker_id.size())).c_str()));
    json_object_set_new(o, "operator_id", json_string(to_hex(std::span<const std::uint8_t>(w.operator_id.data(), w.operator_id.size())).c_str()));
    json_object_set_new(o, "role", json_integer(static_cast<json_int_t>(static_cast<std::uint8_t>(w.role))));
    json_object_set_new(o, "auth_token_hash", json_string(w.auth_token_hash.c_str()));
    json_object_set_new(o, "active", w.active ? json_true() : json_false());
    json_object_set_new(o, "registered_at", json_integer(static_cast<json_int_t>(w.registered_at)));
    json_object_set_new(o, "last_seen", json_integer(static_cast<json_int_t>(w.last_seen)));
    json_array_append_new(workers, o);
  }
  json_t* shares = json_array();
  for (const auto& s : shares_) {
    json_t* o = json_object();
    json_object_set_new(o, "worker_id", json_string(to_hex(std::span<const std::uint8_t>(s.worker_id.data(), s.worker_id.size())).c_str()));
    json_object_set_new(o, "role", json_integer(static_cast<json_int_t>(static_cast<std::uint8_t>(s.role))));
    json_object_set_new(o, "epoch", json_integer(static_cast<json_int_t>(s.epoch)));
    json_object_set_new(o, "units", json_integer(static_cast<json_int_t>(s.units)));
    json_object_set_new(o, "evidence_hash_hex", json_string(s.evidence_hash_hex.c_str()));
    json_array_append_new(shares, o);
  }
  json_t* payouts = json_array();
  for (const auto& p : payouts_) {
    json_t* o = json_object();
    json_object_set_new(o, "worker_id", json_string(to_hex(std::span<const std::uint8_t>(p.worker_id.data(), p.worker_id.size())).c_str()));
    json_object_set_new(o, "epoch", json_integer(static_cast<json_int_t>(p.epoch)));
    json_object_set_new(o, "amount_atoms", json_integer(static_cast<json_int_t>(p.amount_atoms)));
    json_object_set_new(o, "category", json_string(p.category.c_str()));
    json_object_set_new(o, "idempotency_key", json_string(p.idempotency_key.c_str()));
    json_object_set_new(o, "paid", p.paid ? json_true() : json_false());
    json_array_append_new(payouts, o);
  }
  json_object_set_new(root, "version", json_integer(1));
  json_object_set_new(root, "workers", workers);
  json_object_set_new(root, "shares", shares);
  json_object_set_new(root, "payouts", payouts);
  char* text = json_dumps(root, JSON_COMPACT);
  std::string out = text ? text : "{}";
  if (text) free(text);
  json_decref(root);
  return out;
}

Result<void> PoolLedger::restore_json(const std::string& json_text) {
  if (json_text.empty()) return Result<void>{};
  json_error_t err{};
  json_t* root = json_loads(json_text.c_str(), 0, &err);
  if (!root || !json_is_object(root)) { if (root) json_decref(root); return MakeError(ErrorCode::kInvalidArgument, "invalid pool ledger json"); }
  auto parse_hex32 = [](const char* hex, std::array<std::uint8_t, 32>& out) -> bool {
    if (!hex) return false;
    std::vector<std::uint8_t> bytes;
    if (!from_hex(hex, bytes) || bytes.size() != 32) return false;
    std::copy(bytes.begin(), bytes.end(), out.begin());
    return true;
  };
  std::vector<WorkerRecord> workers;
  std::vector<ShareRecord> shares;
  std::vector<PayoutRecord> payouts;
  json_t* jw = json_object_get(root, "workers");
  if (json_is_array(jw)) {
    size_t n = json_array_size(jw);
    for (size_t i = 0; i < n; ++i) {
      json_t* o = json_array_get(jw, i);
      if (!json_is_object(o)) continue;
      WorkerRecord w;
      auto* wid = json_object_get(o, "worker_id");
      auto* oid = json_object_get(o, "operator_id");
      if (!json_is_string(wid) || !parse_hex32(json_string_value(wid), w.worker_id)) continue;
      if (!json_is_string(oid) || !parse_hex32(json_string_value(oid), w.operator_id)) continue;
      auto* role = json_object_get(o, "role"); w.role = static_cast<PoolRole>(static_cast<std::uint8_t>(json_is_integer(role)?json_integer_value(role):2));
      auto* ath = json_object_get(o, "auth_token_hash"); w.auth_token_hash = json_is_string(ath)?json_string_value(ath):"";
      auto* active = json_object_get(o, "active"); w.active = !active || json_is_true(active);
      auto* ra = json_object_get(o, "registered_at"); w.registered_at = json_is_integer(ra)?static_cast<std::uint64_t>(json_integer_value(ra)):0;
      auto* ls = json_object_get(o, "last_seen"); w.last_seen = json_is_integer(ls)?static_cast<std::uint64_t>(json_integer_value(ls)):0;
      workers.push_back(std::move(w));
    }
  }
  json_t* js = json_object_get(root, "shares");
  if (json_is_array(js)) {
    size_t n = json_array_size(js);
    for (size_t i = 0; i < n; ++i) {
      json_t* o = json_array_get(js, i); if (!json_is_object(o)) continue;
      ShareRecord s;
      auto* wid = json_object_get(o, "worker_id");
      if (!json_is_string(wid) || !parse_hex32(json_string_value(wid), s.worker_id)) continue;
      auto* role = json_object_get(o, "role"); s.role = static_cast<PoolRole>(static_cast<std::uint8_t>(json_is_integer(role)?json_integer_value(role):2));
      auto* ep = json_object_get(o, "epoch"); s.epoch = json_is_integer(ep)?static_cast<std::uint64_t>(json_integer_value(ep)):0;
      auto* un = json_object_get(o, "units"); s.units = json_is_integer(un)?static_cast<std::uint64_t>(json_integer_value(un)):0;
      auto* eh = json_object_get(o, "evidence_hash_hex"); s.evidence_hash_hex = json_is_string(eh)?json_string_value(eh):"";
      shares.push_back(std::move(s));
    }
  }
  json_t* jp = json_object_get(root, "payouts");
  if (json_is_array(jp)) {
    size_t n = json_array_size(jp);
    for (size_t i = 0; i < n; ++i) {
      json_t* o = json_array_get(jp, i); if (!json_is_object(o)) continue;
      PayoutRecord p;
      auto* wid = json_object_get(o, "worker_id");
      if (!json_is_string(wid) || !parse_hex32(json_string_value(wid), p.worker_id)) continue;
      auto* ep = json_object_get(o, "epoch"); p.epoch = json_is_integer(ep)?static_cast<std::uint64_t>(json_integer_value(ep)):0;
      auto* am = json_object_get(o, "amount_atoms"); p.amount_atoms = json_is_integer(am)?static_cast<std::uint64_t>(json_integer_value(am)):0;
      auto* cat = json_object_get(o, "category"); p.category = json_is_string(cat)?json_string_value(cat):"";
      auto* idem = json_object_get(o, "idempotency_key"); p.idempotency_key = json_is_string(idem)?json_string_value(idem):"";
      auto* paid = json_object_get(o, "paid"); p.paid = !paid || json_is_true(paid);
      payouts.push_back(std::move(p));
    }
  }
  json_decref(root);

  std::scoped_lock lk(mu_);
  workers_ = std::move(workers);
  shares_ = std::move(shares);
  payouts_ = std::move(payouts);
  worker_index_.clear();
  payout_index_.clear();
  payout_idem_index_.clear();
  for (size_t i = 0; i < workers_.size(); ++i) worker_index_[worker_key(workers_[i].worker_id)] = i;
  for (size_t i = 0; i < payouts_.size(); ++i) {
    payout_index_[payout_key(payouts_[i].worker_id, payouts_[i].epoch, payouts_[i].category)] = true;
    if (!payouts_[i].idempotency_key.empty()) payout_idem_index_[payouts_[i].idempotency_key] = i;
  }
  return Result<void>{};
}

}  // namespace phantomx::pool
