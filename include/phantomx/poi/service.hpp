#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

#include "phantomx/common/error.hpp"

namespace phantomx::poi {

struct VerifierServiceConfig {
  bool enabled = false;
  std::string mode = "verifier";  // verifier|contributor
  std::string rpc_url = "http://127.0.0.1:8332";
  std::string rpc_token;
  std::string reg_token;
  std::string domain;
  std::string bandwidth_mb = "100";
  std::uint32_t interval_seconds = 10;

  // Verifier identity / registration
  std::string verifier_id = "verifier-1";
  std::string owner = "verifier-owner";
  std::string address;   // payout/network address
  std::string endpoint;  // verifier endpoint/domain identifier
  std::string name;
  std::string key_file;  // path to ed25519 secret key hex (32 bytes hex)
  std::string node_pubkey_hex; // optional; defaults to verifier pubkey
  std::string eligibility_utxo; // optional txid:vout

  // Behavior
  bool auto_register = true;
  bool auto_heartbeat = true;
  // Dev/regtest only: explicitly opt-in auto activation. Requires admin_token.
  bool auto_activate = false;
  std::string admin_token;
  std::uint32_t retry_interval_seconds = 5;
};

struct VerifierServiceStatus {
  bool enabled = false;
  bool running = false;
  bool registered = false;
  bool pop_verified = false;
  bool heartbeat_ok = false;
  std::string mode;
  std::string verifier_id;
  std::string pubkey_hex;
  std::string address;
  std::string last_error;
  std::string last_heartbeat_status;
  std::uint64_t heartbeats_ok = 0;
  std::uint64_t heartbeats_failed = 0;
};

class VerifierService {
 public:
  VerifierService() = default;
  ~VerifierService();

  VerifierService(const VerifierService&) = delete;
  VerifierService& operator=(const VerifierService&) = delete;

  [[nodiscard]] Result<void> start(VerifierServiceConfig cfg);
  void stop();
  [[nodiscard]] bool running() const;
  [[nodiscard]] VerifierServiceStatus status() const;

 private:
  void run_loop(VerifierServiceConfig cfg);
  void set_error(std::string msg);
  void set_status(std::string key, std::string value);

  mutable std::mutex mu_;
  std::thread thread_;
  std::atomic<bool> stop_{false};
  std::atomic<bool> running_{false};

  VerifierServiceStatus status_{};
};

}  // namespace phantomx::poi