#include "phantomx/poi/anti_sybil/audit_sink.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>

#include <curl/curl.h>
#include <jansson.h>

#include <fcntl.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <io.h>
#ifndef fsync
#define fsync _commit
#endif
#ifndef O_DIRECTORY
#define O_DIRECTORY 0
#endif
#else
#include <unistd.h>
#endif

#include "phantomx/common/crypto.hpp"
#include "phantomx/primitives/hash.hpp"

namespace phantomx::poi {
namespace {

constexpr const char* kGenesisHash = "0000000000000000000000000000000000000000000000000000000000000000";

std::string hex64(const std::array<std::uint8_t, 32>& h) {
  static const char* kHex = "0123456789abcdef";
  std::string out;
  out.resize(64);
  for (size_t i = 0; i < 32; ++i) {
    out[i * 2] = kHex[(h[i] >> 4) & 0xF];
    out[i * 2 + 1] = kHex[h[i] & 0xF];
  }
  return out;
}

std::string sha256_hex_str(const std::string& s) {
  const auto h = sha256(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(s.data()), s.size()));
  return hex64(h);
}

void fsync_path(const std::string& path) {
  int fd = ::open(path.c_str(), O_RDONLY);
  if (fd < 0) return;
  ::fsync(fd);
  ::close(fd);
}

void fsync_dir(const std::string& path) {
  int fd = ::open(path.c_str(), O_DIRECTORY | O_RDONLY);
  if (fd < 0) return;
  ::fsync(fd);
  ::close(fd);
}

bool is_hex64(const std::string& s) {
  if (s.size() != 64) return false;
  for (char c : s) {
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  }
  return true;
}

size_t write_cb(void* contents, size_t size, size_t nmemb, void* userp) {
  const size_t total = size * nmemb;
  static_cast<std::string*>(userp)->append(static_cast<char*>(contents), total);
  return total;
}

std::string json_compact_sorted(json_t* obj) {
  char* dumped = json_dumps(obj, JSON_COMPACT | JSON_SORT_KEYS);
  std::string out = dumped ? dumped : "{}";
  if (dumped) free(dumped);
  return out;
}

std::string canonical_event_material(std::uint64_t seq, std::uint64_t ts, const std::string& type,
                                     const std::string& actor, const std::string& action,
                                     const std::string& result, const std::string& object_json,
                                     const std::string& prev_hash) {
  std::ostringstream oss;
  oss << "seq=" << seq
      << "|ts=" << ts
      << "|type=" << type
      << "|actor=" << actor
      << "|action=" << action
      << "|result=" << result
      << "|object=" << object_json
      << "|prev=" << prev_hash;
  return oss.str();
}

}  // namespace

ExternalAuditSink::ExternalAuditSink(ExternalAuditSinkConfig cfg) : cfg_(std::move(cfg)) {
  if (cfg_.flush_interval_ms == 0) cfg_.flush_interval_ms = 1000;
  if (cfg_.max_retry_ms < cfg_.flush_interval_ms) cfg_.max_retry_ms = cfg_.flush_interval_ms;
  retry_ms_ = cfg_.flush_interval_ms;
}

ExternalAuditSink::~ExternalAuditSink() { stop(); }

Result<void> ExternalAuditSink::start() {
  if (!cfg_.enabled) return Result<void>{};
  if (cfg_.url.empty()) return MakeError(ErrorCode::kInvalidArgument, "audit sink url required");
  if (cfg_.spool_path.empty() || cfg_.state_path.empty()) {
    return MakeError(ErrorCode::kInvalidArgument, "audit sink spool/state path required");
  }
  std::error_code ec;
  std::filesystem::create_directories(std::filesystem::path(cfg_.spool_path).parent_path(), ec);
  std::filesystem::create_directories(std::filesystem::path(cfg_.state_path).parent_path(), ec);

  auto loaded = load_state();
  if (!loaded.ok()) return loaded;

  bool expected = false;
  if (!started_.compare_exchange_strong(expected, true)) return Result<void>{};
  stop_.store(false);
  worker_ = std::thread([this]() { run(); });
  return Result<void>{};
}

void ExternalAuditSink::stop() {
  bool was_started = started_.exchange(false);
  if (!was_started) return;
  stop_.store(true);
  cv_.notify_all();
  if (worker_.joinable()) worker_.join();
}

void ExternalAuditSink::flush() { cv_.notify_all(); }

Result<void> ExternalAuditSink::load_state() {
  std::lock_guard<std::mutex> lk(mu_);
  base_seq_ = 0;
  base_hash_ = kGenesisHash;
  delivered_seq_ = 0;
  delivered_hash_ = kGenesisHash;
  next_seq_ = 1;
  next_prev_hash_ = kGenesisHash;
  queue_.clear();
  delivered_in_memory_ = 0;

  // Load state.
  if (std::filesystem::exists(cfg_.state_path)) {
    std::ifstream in(cfg_.state_path, std::ios::binary);
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    json_error_t jerr{};
    json_t* root = json_loads(content.c_str(), 0, &jerr);
    if (!root || !json_is_object(root)) {
      if (root) json_decref(root);
      return MakeError(ErrorCode::kInvalidArgument, "audit sink state corrupt");
    }
    auto get_u64 = [&](const char* k) -> std::uint64_t {
      json_t* v = json_object_get(root, k);
      return (v && json_is_integer(v) && json_integer_value(v) >= 0) ? static_cast<std::uint64_t>(json_integer_value(v)) : 0;
    };
    auto get_str = [&](const char* k) -> std::string {
      json_t* v = json_object_get(root, k);
      return (v && json_is_string(v)) ? json_string_value(v) : "";
    };
    base_seq_ = get_u64("base_seq");
    delivered_seq_ = get_u64("delivered_seq");
    base_hash_ = get_str("base_hash");
    delivered_hash_ = get_str("delivered_hash");
    json_decref(root);
    if (!is_hex64(base_hash_) || !is_hex64(delivered_hash_) || base_seq_ > delivered_seq_) {
      return MakeError(ErrorCode::kInvalidArgument, "audit sink state invalid");
    }
  }

  next_seq_ = delivered_seq_ + 1;
  next_prev_hash_ = delivered_hash_;

  // Load spool.
  if (std::filesystem::exists(cfg_.spool_path)) {
    std::ifstream in(cfg_.spool_path, std::ios::binary);
    std::string line;
    std::uint64_t line_no = 0;
    while (std::getline(in, line)) {
      ++line_no;
      if (line.empty()) continue;
      if (line.size() > 1024 * 1024) return MakeError(ErrorCode::kInvalidArgument, "audit spool line too large");
      json_error_t jerr{};
      json_t* root = json_loads(line.c_str(), 0, &jerr);
      if (!root || !json_is_object(root)) {
        if (root) json_decref(root);
        return MakeError(ErrorCode::kInvalidArgument, "audit spool corrupt at line " + std::to_string(line_no));
      }
      json_t* ev = json_object_get(root, "event");
      if (!ev || !json_is_object(ev)) { json_decref(root); return MakeError(ErrorCode::kInvalidArgument, "audit spool missing event"); }
      auto get_u64 = [&](json_t* o, const char* k) -> std::uint64_t {
        json_t* v = json_object_get(o, k);
        return (v && json_is_integer(v) && json_integer_value(v) >= 0) ? static_cast<std::uint64_t>(json_integer_value(v)) : 0;
      };
      auto get_str = [&](json_t* o, const char* k) -> std::string {
        json_t* v = json_object_get(o, k);
        return (v && json_is_string(v)) ? json_string_value(v) : "";
      };
      QueuedEvent q;
      q.seq = get_u64(ev, "seq");
      q.prev_hash = get_str(ev, "prev_hash");
      q.event_hash = get_str(ev, "event_hash");
      q.json_line = line;
      json_decref(root);
      if (q.seq == 0 || !is_hex64(q.prev_hash) || !is_hex64(q.event_hash)) {
        return MakeError(ErrorCode::kInvalidArgument, "audit spool invalid record at line " + std::to_string(line_no));
      }
      if (q.seq <= delivered_seq_) continue; // already delivered
      if (q.seq != next_seq_) {
        return MakeError(ErrorCode::kInvalidArgument, "audit spool sequence gap at line " + std::to_string(line_no));
      }
      if (q.prev_hash != next_prev_hash_) {
        return MakeError(ErrorCode::kInvalidArgument, "audit spool hash chain break at line " + std::to_string(line_no));
      }
      queue_.push_back(std::move(q));
      next_prev_hash_ = queue_.back().event_hash;
      next_seq_ = queue_.back().seq + 1;
    }
  }

  // If state says delivered beyond spool, that's inconsistent unless spool was compacted.
  // We accept delivered state as checkpoint; queue holds undelivered tail.
  return Result<void>{};
}

Result<void> ExternalAuditSink::persist_state_locked() {
  json_t* root = json_object();
  json_object_set_new(root, "base_seq", json_integer(static_cast<json_int_t>(base_seq_)));
  json_object_set_new(root, "base_hash", json_string(base_hash_.c_str()));
  json_object_set_new(root, "delivered_seq", json_integer(static_cast<json_int_t>(delivered_seq_)));
  json_object_set_new(root, "delivered_hash", json_string(delivered_hash_.c_str()));
  std::string content = json_compact_sorted(root);
  json_decref(root);
  content.push_back('\n');
  const std::string tmp = cfg_.state_path + ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) return MakeError(ErrorCode::kIoError, "audit state write failed");
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.flush();
    if (!out) return MakeError(ErrorCode::kIoError, "audit state flush failed");
  }
  fsync_path(tmp);
  std::error_code ec;
  std::filesystem::rename(tmp, cfg_.state_path, ec);
  if (ec) return MakeError(ErrorCode::kIoError, "audit state rename failed: " + ec.message());
  fsync_dir(std::filesystem::path(cfg_.state_path).parent_path().string());
  return Result<void>{};
}

Result<void> ExternalAuditSink::append_spool_locked(const QueuedEvent& q) {
  {
    std::ofstream out(cfg_.spool_path, std::ios::binary | std::ios::app);
    if (!out) return MakeError(ErrorCode::kIoError, "audit spool open failed");
    out.write(q.json_line.data(), static_cast<std::streamsize>(q.json_line.size()));
    out.write("\n", 1);
    out.flush();
    if (!out) return MakeError(ErrorCode::kIoError, "audit spool write failed");
  }
  fsync_path(cfg_.spool_path);
  fsync_dir(std::filesystem::path(cfg_.spool_path).parent_path().string());
  return Result<void>{};
}

Result<void> ExternalAuditSink::compact_spool_locked() {
  const std::string tmp = cfg_.spool_path + ".compact";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) return MakeError(ErrorCode::kIoError, "audit spool compact open failed");
    for (const auto& q : queue_) {
      out.write(q.json_line.data(), static_cast<std::streamsize>(q.json_line.size()));
      out.write("\n", 1);
    }
    out.flush();
    if (!out) return MakeError(ErrorCode::kIoError, "audit spool compact write failed");
  }
  fsync_path(tmp);
  std::error_code ec;
  std::filesystem::rename(tmp, cfg_.spool_path, ec);
  if (ec) return MakeError(ErrorCode::kIoError, "audit spool compact rename failed: " + ec.message());
  fsync_dir(std::filesystem::path(cfg_.spool_path).parent_path().string());
  return Result<void>{};
}

Result<void> ExternalAuditSink::enqueue(const AntiSybilAuditEvent& ev) {
  if (!cfg_.enabled) return Result<void>{};
  std::lock_guard<std::mutex> lk(mu_);
  if (!started_.load()) {
    if (cfg_.required) return MakeError(ErrorCode::kIoError, "audit sink not started");
    return Result<void>{};
  }
  if (queue_.size() >= cfg_.max_spool_events) {
    return MakeError(ErrorCode::kIoError, "audit spool full");
  }

  QueuedEvent q;
  q.seq = next_seq_;
  q.prev_hash = next_prev_hash_;

  json_t* obj = json_object();
  json_object_set_new(obj, "context", json_string(ev.context.c_str()));
  json_object_set_new(obj, "node_key", json_string(ev.node_key.c_str()));
  json_object_set_new(obj, "operator_key", json_string(ev.operator_key.c_str()));
  json_object_set_new(obj, "endpoint", json_string(ev.endpoint.c_str()));
  json_object_set_new(obj, "risk_score", json_integer(static_cast<json_int_t>(ev.risk_score)));
  json_object_set_new(obj, "signals", json_string(ev.signals.c_str()));
  json_object_set_new(obj, "decision", json_string(ev.decision.c_str()));
  json_object_set_new(obj, "registry_seq", json_integer(static_cast<json_int_t>(ev.seq)));
  json_object_set_new(obj, "registry_event_hash", json_string(ev.event_hash.c_str()));
  const std::string object_json = json_compact_sorted(obj);

  const std::string type = "ANTI_SYBIL";
  const std::string actor = ev.node_key.empty() ? (ev.operator_key.empty() ? "system" : ev.operator_key) : ev.node_key;
  const std::string action = ev.context;
  const std::string result = ev.decision;
  const std::uint64_t ts = ev.ts;
  const std::string material = canonical_event_material(q.seq, ts, type, actor, action, result, object_json, q.prev_hash);
  q.event_hash = sha256_hex_str(material);

  json_t* event = json_object();
  json_object_set_new(event, "seq", json_integer(static_cast<json_int_t>(q.seq)));
  json_object_set_new(event, "ts", json_integer(static_cast<json_int_t>(ts)));
  json_object_set_new(event, "event_type", json_string(type.c_str()));
  json_object_set_new(event, "actor", json_string(actor.c_str()));
  json_object_set_new(event, "action", json_string(action.c_str()));
  json_object_set_new(event, "result", json_string(result.c_str()));
  json_object_set_new(event, "object", obj); // takes ownership
  json_object_set_new(event, "prev_hash", json_string(q.prev_hash.c_str()));
  json_object_set_new(event, "event_hash", json_string(q.event_hash.c_str()));

  json_t* req = json_object();
  json_object_set_new(req, "source", json_string(cfg_.source.c_str()));
  json_object_set_new(req, "event", event);
  q.json_line = json_compact_sorted(req);
  json_decref(req);

  auto appended = append_spool_locked(q);
  if (!appended.ok()) return appended;

  next_prev_hash_ = q.event_hash;
  next_seq_ = q.seq + 1;
  queue_.push_back(std::move(q));
  cv_.notify_all();
  return Result<void>{};
}

bool ExternalAuditSink::deliver_one(const QueuedEvent& q, std::string& err_out) {
  CURL* curl = curl_easy_init();
  if (!curl) { err_out = "curl init failed"; return false; }
  std::string resp;
  struct curl_slist* hdrs = nullptr;
  hdrs = curl_slist_append(hdrs, "Content-Type: application/json");
  curl_easy_setopt(curl, CURLOPT_URL, (cfg_.url + "/v1/audit/append").c_str());
  curl_easy_setopt(curl, CURLOPT_POST, 1L);
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);
  curl_easy_setopt(curl, CURLOPT_POSTFIELDS, q.json_line.c_str());
  curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(q.json_line.size()));
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_cb);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  if (!cfg_.ca_file.empty()) curl_easy_setopt(curl, CURLOPT_CAINFO, cfg_.ca_file.c_str());
  if (!cfg_.cert_file.empty()) curl_easy_setopt(curl, CURLOPT_SSLCERT, cfg_.cert_file.c_str());
  if (!cfg_.key_file.empty()) curl_easy_setopt(curl, CURLOPT_SSLKEY, cfg_.key_file.c_str());
  curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
  curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);

  const auto rc = curl_easy_perform(curl);
  long http_code = 0;
  if (rc == CURLE_OK) curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
  curl_slist_free_all(hdrs);
  curl_easy_cleanup(curl);
  if (rc != CURLE_OK) { err_out = curl_easy_strerror(rc); return false; }
  if (http_code < 200 || http_code >= 300) { err_out = "http " + std::to_string(http_code); return false; }

  json_error_t jerr{};
  json_t* root = json_loads(resp.c_str(), 0, &jerr);
  if (!root || !json_is_object(root)) { if (root) json_decref(root); err_out = "invalid json"; return false; }
  json_t* status = json_object_get(root, "status");
  const bool ok = status && json_is_string(status) && std::string(json_string_value(status)) == "ok";
  if (!ok) {
    json_t* err = json_object_get(root, "error");
    std::string msg = "audit sink error";
    if (err && json_is_object(err)) {
      json_t* m = json_object_get(err, "message");
      json_t* c = json_object_get(err, "code");
      if (c && json_is_string(c)) msg = json_string_value(c);
      if (m && json_is_string(m)) msg += ": " + std::string(json_string_value(m));
    }
    json_decref(root);
    err_out = msg;
    return false;
  }
  json_t* data = json_object_get(root, "data");
  if (data && json_is_object(data)) {
    json_t* accepted = json_object_get(data, "accepted");
    json_t* seq = json_object_get(data, "seq");
    if (accepted && json_is_true(accepted) && seq && json_is_integer(seq) &&
        static_cast<std::uint64_t>(json_integer_value(seq)) == q.seq) {
      json_decref(root);
      return true;
    }
  }
  json_decref(root);
  err_out = "unexpected audit response";
  return false;
}

void ExternalAuditSink::run() {
  std::unique_lock<std::mutex> lk(mu_);
  while (!stop_.load()) {
    if (queue_.empty()) {
      cv_.wait_for(lk, std::chrono::milliseconds(cfg_.flush_interval_ms));
      continue;
    }
    QueuedEvent q = queue_.front();
    lk.unlock();
    std::string err;
    const bool ok = deliver_one(q, err);
    lk.lock();
    if (stop_.load()) break;
    if (ok) {
      if (!queue_.empty() && queue_.front().seq == q.seq) {
        delivered_seq_ = q.seq;
        delivered_hash_ = q.event_hash;
        queue_.pop_front();
        ++delivered_in_memory_;
        auto ps = persist_state_locked();
        (void)ps;
        // Compact occasionally.
        if (delivered_in_memory_ >= 1000) {
          base_seq_ = delivered_seq_;
          base_hash_ = delivered_hash_;
          auto cs = compact_spool_locked();
          auto ps2 = persist_state_locked();
          (void)cs; (void)ps2;
          delivered_in_memory_ = 0;
        }
        retry_ms_ = cfg_.flush_interval_ms;
      }
      continue;
    }
    // retry with backoff
    cv_.wait_for(lk, std::chrono::milliseconds(retry_ms_));
    retry_ms_ = std::min<std::uint64_t>(retry_ms_ * 2, cfg_.max_retry_ms);
  }
}

}  // namespace phantomx::poi
