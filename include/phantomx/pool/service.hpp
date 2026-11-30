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
};

struct PoolServiceStatus {
  bool enabled = false;
  bool running = false;
  std::string listen;
  std::string api_listen;
  std::string state;
  std::string note;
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
  mutable std::mutex mu_;
  std::atomic<bool> running_{false};
  PoolServiceStatus status_{};
};

}  // namespace phantomx::pool