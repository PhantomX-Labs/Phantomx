#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "phantomx/common/error.hpp"
#include "phantomx/poi/anti_sybil/anti_sybil.hpp"

namespace phantomx::poi {

struct ExternalAuditSinkConfig {
  bool enabled = false;
  bool required = false;
  std::string url;
  std::string ca_file;
  std::string cert_file;
  std::string key_file;
  std::string spool_path;
  std::string state_path;
  std::uint64_t flush_interval_ms = 1000;
  std::uint64_t max_retry_ms = 60000;
  std::size_t max_spool_events = 100000;
  std::string source = "phantomxd-anti-sybil";
};

class ExternalAuditSink {
 public:
  explicit ExternalAuditSink(ExternalAuditSinkConfig cfg);
  ~ExternalAuditSink();

  ExternalAuditSink(const ExternalAuditSink&) = delete;
  ExternalAuditSink& operator=(const ExternalAuditSink&) = delete;

  [[nodiscard]] Result<void> start();
  void stop();
  void flush();
  [[nodiscard]] Result<void> enqueue(const AntiSybilAuditEvent& ev);

 private:
  struct QueuedEvent {
    std::uint64_t seq = 0;
    std::string prev_hash;
    std::string event_hash;
    std::string json_line; // full AuditAppendRequest JSON line
  };

  [[nodiscard]] Result<void> load_state();
  [[nodiscard]] Result<void> persist_state_locked();
  [[nodiscard]] Result<void> append_spool_locked(const QueuedEvent& q);
  [[nodiscard]] Result<void> compact_spool_locked();
  void run();
  bool deliver_one(const QueuedEvent& q, std::string& err_out);

  ExternalAuditSinkConfig cfg_;
  mutable std::mutex mu_;
  std::condition_variable cv_;
  std::thread worker_;
  std::atomic<bool> stop_{false};
  std::atomic<bool> started_{false};

  std::uint64_t base_seq_ = 0;
  std::string base_hash_ = std::string(64, '0');
  std::uint64_t delivered_seq_ = 0;
  std::string delivered_hash_ = std::string(64, '0');
  std::uint64_t next_seq_ = 1;
  std::string next_prev_hash_ = std::string(64, '0');
  std::deque<QueuedEvent> queue_;
  std::size_t delivered_in_memory_ = 0;
  std::uint64_t retry_ms_ = 1000;
};

}  // namespace phantomx::poi
