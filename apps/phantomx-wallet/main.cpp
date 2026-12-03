#include <algorithm>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include "phantomx/common/cli.hpp"
#include "phantomx/common/logging.hpp"
#include "phantomx/common/types.hpp"
#include "phantomx/wallet/wallet.hpp"

namespace {
constexpr const char* kName = "phantomx-wallet";
constexpr const char* kVersion = "0.1.0";

std::string format_phx(std::uint64_t atoms) {
  const std::uint64_t whole = atoms / 100000000ULL;
  const std::uint64_t frac = atoms % 100000000ULL;
  std::string f = std::to_string(frac);
  while (f.size() < 8) f = "0" + f;
  while (!f.empty() && f.back() == '0') f.pop_back();
  return f.empty() ? std::to_string(whole) : (std::to_string(whole) + "." + f);
}

int usage(const phantomx::CliParser& parser) {
  std::cout << parser.help_text();
  std::cout << "\nCommands:\n"
               "  create                        Create a new wallet keystore\n"
               "  import <secret_hex>           Import wallet from secret hex\n"
               "  receive                       Print primary receive address\n"
               "  balance                       Show wallet balance from node RPC\n"
               "  history                       List wallet transactions\n"
               "  send <to> <amount_phx> [fee]  Send PHX (fee in atoms, default 2000)\n"
               "  backup <dest_path>            Backup keystore file\n"
               "  export                        Export wallet JSON\n";
  return 0;
}
}  // namespace

int main(int argc, char* argv[]) {
  phantomx::CliParser parser(kName);
  parser.add_option("--datadir", "Wallet data directory", "./phantomx-wallet-data");
  parser.add_option("--rpc", "PhantomX node RPC endpoint", "http://127.0.0.1:18740");
  parser.add_option("--rpc-token", "RPC token", "");
  parser.add_option("--network", "Network (mainnet|testnet|regtest)", "testnet");
  parser.add_option("--keystore", "Keystore file path", "");
  parser.add_option("--log-level", "Log level", "info");
  auto parsed = parser.parse(argc, argv);
  if (!parsed.ok()) {
    std::cerr << parsed.error().to_string() << "\n" << parser.help_text();
    return 2;
  }
  const auto& args = parsed.value();
  if (std::find(args.flags.begin(), args.flags.end(), "--help") != args.flags.end()) return usage(parser);
  if (std::find(args.flags.begin(), args.flags.end(), "--version") != args.flags.end()) {
    std::cout << kName << " " << kVersion << "\n";
    return 0;
  }

  auto logger = phantomx::Logger(kName, std::clog);
  auto ll = args.options.find("--log-level");
  if (ll != args.options.end()) logger.set_level(phantomx::parse_log_level(ll->second));

  const std::string datadir = args.options.count("--datadir") ? args.options.at("--datadir") : "./phantomx-wallet-data";
  const std::string rpc = args.options.count("--rpc") ? args.options.at("--rpc") : "http://127.0.0.1:18740";
  const std::string rpc_token = args.options.count("--rpc-token") ? args.options.at("--rpc-token") : "";
  const std::string network = args.options.count("--network") ? args.options.at("--network") : "testnet";
  const std::string keystore_path = args.options.count("--keystore") && !args.options.at("--keystore").empty()
      ? args.options.at("--keystore")
      : (datadir + "/wallet.keystore");

  std::filesystem::create_directories(std::filesystem::path(keystore_path).parent_path());
  phantomx::wallet::Wallet wallet(keystore_path, rpc);
  wallet.set_network(network);
  if (!rpc_token.empty()) wallet.set_rpc_token(rpc_token);

  const std::string cmd = args.command;
  if (cmd.empty()) return usage(parser);

  auto require_wallet = [&]() -> bool {
    auto r = wallet.open();
    if (!r.ok()) {
      std::cerr << "wallet open failed: " << r.error().to_string() << "\n";
      return false;
    }
    return true;
  };

  if (cmd == "create") {
    if (std::filesystem::exists(keystore_path)) {
      std::cerr << "keystore already exists: " << keystore_path << "\n";
      return 1;
    }
    auto r = wallet.create();
    if (!r.ok()) { std::cerr << r.error().to_string() << "\n"; return 1; }
    std::cout << "wallet_created keystore=" << keystore_path << "\n";
    std::cout << "address=" << wallet.address() << "\n";
    return 0;
  }
  if (cmd == "import") {
    if (args.positionals.empty()) { std::cerr << "usage: import <secret_hex>\n"; return 2; }
    if (std::filesystem::exists(keystore_path)) {
      std::cerr << "keystore already exists: " << keystore_path << "\n";
      return 1;
    }
    auto r = wallet.import_secret(args.positionals[0]);
    if (!r.ok()) { std::cerr << r.error().to_string() << "\n"; return 1; }
    std::cout << "wallet_imported keystore=" << keystore_path << "\n";
    std::cout << "address=" << wallet.address() << "\n";
    return 0;
  }
  if (cmd == "receive") {
    if (!require_wallet()) return 1;
    std::cout << wallet.address() << "\n";
    return 0;
  }
  if (cmd == "balance") {
    if (!require_wallet()) return 1;
    auto b = wallet.balance_info();
    if (!b.ok()) { std::cerr << b.error().to_string() << "\n"; return 1; }
    std::cout << "spendable_phx=" << format_phx(b.value().spendable_atoms) << "\n";
    std::cout << "immature_phx=" << format_phx(b.value().immature_atoms) << "\n";
    std::cout << "total_phx=" << format_phx(b.value().total_atoms()) << "\n";
    return 0;
  }
  if (cmd == "history") {
    if (!require_wallet()) return 1;
    auto h = wallet.history();
    if (!h.ok()) { std::cerr << h.error().to_string() << "\n"; return 1; }
    for (const auto& tx : h.value()) {
      std::cout << (tx.spent ? "out" : "in")
                << " txid=" << tx.txid
                << " vout=" << tx.vout
                << " amount_phx=" << format_phx(tx.amount_atoms)
                << " height=" << tx.height
                << " mempool=" << (tx.in_mempool ? "1" : "0")
                << "\n";
    }
    if (h.value().empty()) std::cout << "no transactions\n";
    return 0;
  }
  if (cmd == "send") {
    if (!require_wallet()) return 1;
    if (args.positionals.size() < 2) { std::cerr << "usage: send <to> <amount_phx> [fee_atoms]\n"; return 2; }
    std::uint64_t amount = 0;
    if (!phantomx::parse_phx_atoms(args.positionals[1], amount) || amount == 0) {
      std::cerr << "invalid amount\n"; return 2;
    }
    std::uint64_t fee = 2000;
    if (args.positionals.size() >= 3) {
      try { fee = std::stoull(args.positionals[2]); } catch (...) { std::cerr << "invalid fee\n"; return 2; }
    }
    auto tx = wallet.send(args.positionals[0], amount, fee);
    if (!tx.ok()) { std::cerr << tx.error().to_string() << "\n"; return 1; }
    std::cout << "txid=" << tx.value() << "\n";
    return 0;
  }
  if (cmd == "backup") {
    if (!require_wallet()) return 1;
    if (args.positionals.empty()) { std::cerr << "usage: backup <dest_path>\n"; return 2; }
    auto r = wallet.backup(args.positionals[0]);
    if (!r.ok()) { std::cerr << r.error().to_string() << "\n"; return 1; }
    std::cout << "backup_ok path=" << args.positionals[0] << "\n";
    return 0;
  }
  if (cmd == "export") {
    if (!require_wallet()) return 1;
    auto j = wallet.export_json();
    if (!j.ok()) { std::cerr << j.error().to_string() << "\n"; return 1; }
    std::cout << j.value() << "\n";
    return 0;
  }

  std::cerr << "unknown command: " << cmd << "\n";
  return usage(parser);
}
