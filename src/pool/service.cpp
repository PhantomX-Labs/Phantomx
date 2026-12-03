#include "phantomx/pool/service.hpp"

#include <chrono>
#include <thread>

#ifndef _WIN32
#include <fcntl.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif
#endif

namespace phantomx::pool {

#ifndef _WIN32
static bool pid_alive(long pid) {
  if (pid <= 0) return false;
  return ::kill(static_cast<pid_t>(pid), 0) == 0;
}
#endif

bool PoolService::coordinator_alive_locked() const {
#ifndef _WIN32
  if (coordinator_pid_ <= 0) return false;
  int st = 0;
  const pid_t r = ::waitpid(static_cast<pid_t>(coordinator_pid_), &st, WNOHANG);
  if (r == 0) return true;
  if (r == static_cast<pid_t>(coordinator_pid_)) {
    return false;
  }
  // error (ECHILD etc.) - fall back to kill(0)
  return pid_alive(coordinator_pid_);
#else
  return false;
#endif
}

void PoolService::stop_coordinator_locked() {
#ifndef _WIN32
  if (coordinator_pid_ <= 0) return;
  const pid_t pid = static_cast<pid_t>(coordinator_pid_);
  ::kill(pid, SIGTERM);
  for (int i = 0; i < 20; ++i) {
    int st = 0;
    const pid_t r = ::waitpid(pid, &st, WNOHANG);
    if (r == pid || r < 0) {
      coordinator_pid_ = -1;
      status_.coordinator_running = false;
      status_.coordinator_pid = 0;
      return;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  ::kill(pid, SIGKILL);
  int st = 0;
  ::waitpid(pid, &st, 0);
  coordinator_pid_ = -1;
  status_.coordinator_running = false;
  status_.coordinator_pid = 0;
#else
  coordinator_pid_ = -1;
  status_.coordinator_running = false;
  status_.coordinator_pid = 0;
#endif
}

Result<void> PoolService::start(PoolServiceConfig cfg) {
  std::scoped_lock lk(mu_);
  if (running_.load()) return MakeError(ErrorCode::kInvalidArgument, "pool service already running");
  status_ = PoolServiceStatus{};
  status_.enabled = cfg.enabled;
  status_.listen = cfg.listen;
  status_.api_listen = cfg.api_listen;
  status_.coordinator_mode = cfg.coordinator_mode;

  if (!cfg.enabled) {
    status_.running = false;
    status_.state = "disabled";
    status_.note = "Pool subsystem disabled.";
    return Result<void>{};
  }

  if (cfg.coordinator_mode == "managed_external") {
#ifndef _WIN32
    if (cfg.coordinator_command.empty()) {
      status_.state = "error";
      status_.note = "managed_external requires pool.coordinator_command";
      return MakeError(ErrorCode::kInvalidArgument, status_.note);
    }
    const pid_t pid = ::fork();
    if (pid < 0) {
      status_.state = "error";
      status_.note = "failed to fork coordinator process";
      return MakeError(ErrorCode::kInternalError, status_.note);
    }
    if (pid == 0) {
#ifdef __linux__
      ::prctl(PR_SET_PDEATHSIG, SIGTERM);
#endif
      if (!cfg.coordinator_workdir.empty()) {
        ::chdir(cfg.coordinator_workdir.c_str());
      }
      int fd = ::open("/dev/null", O_RDWR);
      if (!cfg.coordinator_log_file.empty()) {
        int lfd = ::open(cfg.coordinator_log_file.c_str(), O_CREAT | O_WRONLY | O_APPEND, 0644);
        if (lfd >= 0) fd = lfd;
      }
      if (fd >= 0) {
        ::dup2(fd, STDIN_FILENO);
        ::dup2(fd, STDOUT_FILENO);
        ::dup2(fd, STDERR_FILENO);
        if (fd > STDERR_FILENO) ::close(fd);
      }
      ::execl("/bin/sh", "sh", "-c", cfg.coordinator_command.c_str(), static_cast<char*>(nullptr));
      _exit(127);
    }
    coordinator_pid_ = static_cast<long>(pid);
    status_.coordinator_pid = coordinator_pid_;
    status_.coordinator_running = true;
    running_.store(true);
    status_.running = true;
    status_.state = "enabled_managed_external";
    status_.note = "Managed external pool coordinator started by phantomxd (UD-5 transitional).";
    return Result<void>{};
#else
    status_.state = "error";
    status_.note = "managed_external coordinator not supported on this platform";
    return MakeError(ErrorCode::kInternalError, status_.note);
#endif
  }

  // Default: embedded pool ledger and RPC endpoints are active in the unified daemon.
  // This is NOT a full pool coordinator. External stratum coordinator (poi-pool)
  // remains the official coordinator until UD-5 is fully implemented.
  running_.store(true);
  status_.running = true;
  status_.state = "enabled_ledger_only";
  status_.note = "Embedded pool ledger/status only. Official coordinator: external poi-pool until UD-5 full implementation.";
  return Result<void>{};
}

void PoolService::stop() {
  std::scoped_lock lk(mu_);
  stop_coordinator_locked();
  if (!running_.load()) return;
  running_.store(false);
  status_.running = false;
  if (status_.state != "disabled") status_.state = "stopped";
}

PoolServiceStatus PoolService::status() const {
  std::scoped_lock lk(mu_);
  auto s = status_;
  s.running = running_.load();
#ifndef _WIN32
  if (coordinator_pid_ > 0) {
    int st = 0;
    const pid_t r = ::waitpid(static_cast<pid_t>(coordinator_pid_), &st, WNOHANG);
    if (r == static_cast<pid_t>(coordinator_pid_)) {
      const_cast<PoolService*>(this)->coordinator_pid_ = -1;
      const_cast<PoolService*>(this)->status_.coordinator_running = false;
      const_cast<PoolService*>(this)->status_.coordinator_pid = 0;
      const_cast<PoolService*>(this)->status_.coordinator_last_error = "coordinator exited";
      s.coordinator_running = false;
      s.coordinator_pid = 0;
      s.coordinator_last_error = "coordinator exited";
    } else if (r == 0) {
      s.coordinator_running = true;
      s.coordinator_pid = coordinator_pid_;
    } else {
      s.coordinator_running = pid_alive(coordinator_pid_);
      s.coordinator_pid = s.coordinator_running ? coordinator_pid_ : 0;
    }
  }
#endif
  return s;
}

}  // namespace phantomx::pool
