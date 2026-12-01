#pragma once

#include <atomic>
#include <mutex>
#include <string>

#include "phantomx/common/error.hpp"

namespace phantomx::pool {

struct PoolServiceConfig {
  bool enabled = false;
  std::string listen = "0.0.0.0:8750";
  std::string api_listen = "127.0.0.1:8751";
  // UD-5: "managed_external" spawns an external coordinator process (e.g. poi-pool)
  // under phantomxd supervision. "ledger_only" keeps only embedded ledger/status.
  std::string coordinator_mode = "ledger_only"; // ledger_only|managed_external
  std::string coordinator_command;              // e.g. "node /path/to/poi-pool/bin/pool.js start --foreground"
  std::string coordinator_workdir;
  std::string coordinator_log_file;
};

struct PoolServiceStatus {
  bool enabled = false;
  bool running = false;
  std::string listen;
  std::string api_listen;
  std::string state;
  std::string note;
  std::string coordinator_mode;
  bool coordinator_running = false;
  long coordinator_pid = 0;
  std::string coordinator_last_error;
};

class PoolService {
 public:
  PoolService() = default;
  ~PoolService() { stop(); }

  PoolService(const PoolService&) = delete;
  PoolService& operator=(const PoolService&) = delete;

  [[nodiscard]] Result<void> start(PoolServiceConfig cfg);
  void stop();
  [[nodiscard]] bool running() const { return running_.load(); }
  [[nodiscard]] PoolServiceStatus status() const;

 private:
  void stop_coordinator_locked();
  bool coordinator_alive_locked() const;

  mutable std::mutex mu_;
  std::atomic<bool> running_{false};
  long coordinator_pid_ = -1;
  PoolServiceStatus status_{};
};

}  // namespace phantomx::pool