#include "phantomx/pool/service.hpp"

namespace phantomx::pool {

Result<void> PoolService::start(PoolServiceConfig cfg) {
  std::scoped_lock lk(mu_);
  if (running_.load()) return MakeError(ErrorCode::kInvalidArgument, "pool service already running");
  status_ = PoolServiceStatus{};
  status_.enabled = cfg.enabled;
  status_.listen = cfg.listen;
  status_.api_listen = cfg.api_listen;
  if (!cfg.enabled) {
    status_.running = false;
    status_.state = "disabled";
    status_.note = "Pool subsystem disabled.";
    return Result<void>{};
  }
  // Minimal real scope: managed lifecycle/config/status in unified daemon.
  // Full pool coordinator (worker API, dashboard, Core bridge, settlement)
  // is intentionally pending until implemented.
  running_.store(true);
  status_.running = true;
  status_.state = "enabled_skeleton";
  status_.note = "Pool subsystem enabled in unified daemon. Full pool coordinator service implementation is pending.";
  return Result<void>{};
}

void PoolService::stop() {
  std::scoped_lock lk(mu_);
  if (!running_.load()) return;
  running_.store(false);
  status_.running = false;
  if (status_.state != "disabled") status_.state = "stopped";
}

PoolServiceStatus PoolService::status() const {
  std::scoped_lock lk(mu_);
  auto s = status_;
  s.running = running_.load();
  return s;
}

}  // namespace phantomx::pool