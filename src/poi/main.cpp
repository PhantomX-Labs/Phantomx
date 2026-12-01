#include <atomic>
#include <chrono>
#include <csignal>
#include <iostream>
#include <string>
#include <thread>

#include "phantomx/common/cli.hpp"
#include "phantomx/common/logging.hpp"
#include "phantomx/poi/service.hpp"

namespace {
std::atomic<bool> g_stop{false};
void on_sig(int) { g_stop.store(true); }
}  // namespace

int main(int argc, char* argv[]) {
  phantomx::CliParser parser("phantomx-poi");
  parser.add_option("--mode", "PoI mode (verifier|contributor)", "verifier");
  parser.add_option("--rpc", "Node RPC URL", "http://127.0.0.1:8332");
  parser.add_option("--token", "Node RPC token", "");
  parser.add_option("--reg-token", "Verifier registration token (if required by node)", "");
  parser.add_option("--domain", "Verifier domain/endpoint", "");
  parser.add_option("--bandwidth-mb", "Bandwidth limit in MB", "100");
  parser.add_option("--interval", "Poll/heartbeat interval seconds", "10");
  parser.add_option("--id", "Verifier ID", "verifier-1");
  parser.add_option("--owner", "Verifier owner identifier", "verifier-owner");
  parser.add_option("--address", "Verifier payout address", "");
  parser.add_option("--endpoint", "Verifier endpoint", "");
  parser.add_option("--name", "Verifier display name", "");
  parser.add_option("--key-file", "Path to Ed25519 secret key hex file (generated if missing)", "");
  parser.add_option("--eligibility-utxo", "Eligibility UTXO txid:vout (when I6 enforcement is active)", "");
  parser.add_option("--log-level", "Log level", "info");

  auto parsed = parser.parse(argc, argv);
  if (!parsed.ok()) {
    std::cerr << parsed.error().to_string() << "\n" << parser.help_text();
    return 2;
  }
  const auto& args = parsed.value();
  auto has = [&](const char* k) {
    return std::find(args.flags.begin(), args.flags.end(), k) != args.flags.end();
  };
  auto get = [&](const char* k, const char* def) {
    auto it = args.options.find(k);
    return it != args.options.end() ? it->second : std::string(def);
  };

  if (has("--help")) {
    std::cout << parser.help_text();
    return 0;
  }
  if (has("--version")) {
    std::cout << "phantomx-poi 0.1.0\n";
    return 0;
  }

  auto logger = phantomx::Logger("phantomx-poi", std::clog);
  logger.set_level(phantomx::parse_log_level(get("--log-level", "info")));
  logger.warn("deprecated_binary", {
      {"binary", "phantomx-poi"},
      {"message", "phantomx-poi is a legacy transition wrapper; prefer enabling verifier subsystem in phantomxd (--verifier / verifier.enabled=1)."}
  });

  phantomx::poi::VerifierServiceConfig cfg;
  cfg.enabled = true;
  cfg.mode = get("--mode", "verifier");
  cfg.rpc_url = get("--rpc", "http://127.0.0.1:8332");
  cfg.rpc_token = get("--token", "");
  cfg.reg_token = get("--reg-token", "");
  cfg.domain = get("--domain", "");
  cfg.bandwidth_mb = get("--bandwidth-mb", "100");
  cfg.verifier_id = get("--id", "verifier-1");
  cfg.owner = get("--owner", "verifier-owner");
  cfg.address = get("--address", "");
  cfg.endpoint = get("--endpoint", "");
  cfg.name = get("--name", "");
  cfg.key_file = get("--key-file", "");
  cfg.eligibility_utxo = get("--eligibility-utxo", "");
  try {
    cfg.interval_seconds = static_cast<std::uint32_t>(std::max(2, std::stoi(get("--interval", "10"))));
  } catch (...) {
    cfg.interval_seconds = 10;
  }

  std::signal(SIGINT, on_sig);
  std::signal(SIGTERM, on_sig);

  phantomx::poi::VerifierService svc;
  auto started = svc.start(cfg);
  if (!started.ok()) {
    logger.error("service_start_failed", {{"error", started.error().to_string()}});
    return 1;
  }

  logger.info("service_started", {{"mode", cfg.mode}, {"rpc", cfg.rpc_url}, {"id", cfg.verifier_id}});
  while (!g_stop.load() && svc.running()) {
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
  }
  svc.stop();
  logger.info("service_stopped", {{"mode", cfg.mode}});
  return 0;
}
