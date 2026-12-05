#include <filesystem>
#include <fstream>

#include "../test_framework.hpp"
#include "phantomx/common/config.hpp"

PHX_TEST(config_loads_key_values) {
  const auto path = std::filesystem::temp_directory_path() / "phantomx-test-config.cfg";
  {
    std::ofstream out(path);
    out << "# comment\n";
    out << "network=mainnet\n";
    out << "rpc_port = 8740 \n";
    out << "[section]\n";
    out << "log_level=debug\n";
  }
  auto cfg = phantomx::Config::load_file(path);
  PHX_EXPECT(cfg.ok());
  PHX_EXPECT(cfg.value().get_or("network", "") == "mainnet");
  PHX_EXPECT(cfg.value().get_or("rpc_port", "") == "8740");
  PHX_EXPECT(cfg.value().get_or("log_level", "") == "debug");
  std::filesystem::remove(path);
}

PHX_TEST(config_rejects_invalid_line) {
  const auto path = std::filesystem::temp_directory_path() / "phantomx-test-bad.cfg";
  {
    std::ofstream out(path);
    out << "bad_line_without_equals\n";
  }
  auto cfg = phantomx::Config::load_file(path);
  PHX_EXPECT(!cfg.ok());
  PHX_EXPECT(cfg.error().code() == phantomx::ErrorCode::kConfigError);
  std::filesystem::remove(path);
}


#include "phantomx/common/paths.hpp"
#include <optional>
#include <string_view>
PHX_TEST(resolve_network_rejects_disabled_networks) {
  auto r = phantomx::resolve_network(false, false, std::nullopt, std::nullopt, std::nullopt);
  PHX_EXPECT(!r.ok());
  auto t = phantomx::resolve_network(true, false, std::nullopt, std::nullopt, std::nullopt);
  PHX_EXPECT(!t.ok());
  auto m = phantomx::resolve_network(false, false, std::nullopt, std::nullopt, std::string_view("mainnet"));
  PHX_EXPECT(!m.ok());
  auto tn = phantomx::resolve_network(false, false, std::nullopt, std::nullopt, std::string_view("testnet"));
  PHX_EXPECT(!tn.ok());
  auto rr = phantomx::resolve_network(false, true, std::nullopt, std::nullopt, std::nullopt);
  PHX_EXPECT(rr.ok());
  if (rr.ok()) PHX_EXPECT(rr.value() == phantomx::Network::kRegtest);
}
