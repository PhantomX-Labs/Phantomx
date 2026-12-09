#include <algorithm>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

#include <curl/curl.h>
#include <jansson.h>

#include "phantomx/common/cli.hpp"
#include "phantomx/common/config.hpp"
#include "phantomx/common/logging.hpp"
#include "phantomx/common/paths.hpp"

namespace {
constexpr const char* kName = "phantomx-cli";
constexpr const char* kVersion = "0.1.0";

size_t write_cb(void* contents, size_t size, size_t nmemb, void* userp) {
  const size_t total = size * nmemb;
  static_cast<std::string*>(userp)->append(static_cast<char*>(contents), total);
  return total;
}

std::string build_request_json(const std::string& id, const std::string& method,
                               const std::string& token,
                               const std::vector<std::pair<std::string, std::string>>& params) {
  json_t* root = json_object();
  json_object_set_new(root, "id", json_string(id.c_str()));
  json_object_set_new(root, "method", json_string(method.c_str()));
  json_object_set_new(root, "token", json_string(token.c_str()));
  json_t* p = json_object();
  for (const auto& [k, v] : params) {
    json_object_set_new(p, k.c_str(), json_string(v.c_str()));
  }
  json_object_set_new(root, "params", p);
  char* dumped = json_dumps(root, JSON_COMPACT);
  std::string body = dumped ? dumped : "{}";
  if (dumped) free(dumped);
  json_decref(root);
  return body;
}

struct HttpResult {
  bool ok = false;
  long status = 0;
  std::string body;
  std::string error;
};

HttpResult http_post_json(const std::string& url, const std::string& body,
                          const std::string& user, const std::string& token) {
  HttpResult out;
  CURL* curl = curl_easy_init();
  if (!curl) {
    out.error = "curl init failed";
    return out;
  }
  std::string resp;
  struct curl_slist* hdrs = nullptr;
  hdrs = curl_slist_append(hdrs, "Content-Type: application/json");
  curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl, CURLOPT_POST, 1L);
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);
  curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
  curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_cb);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, 30L);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  if (!user.empty() || !token.empty()) {
    curl_easy_setopt(curl, CURLOPT_HTTPAUTH, CURLAUTH_BASIC);
    curl_easy_setopt(curl, CURLOPT_USERNAME, user.c_str());
    curl_easy_setopt(curl, CURLOPT_PASSWORD, token.c_str());
  }

  const auto rc = curl_easy_perform(curl);
  if (rc == CURLE_OK) {
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &out.status);
    out.body = std::move(resp);
    out.ok = true;
  } else {
    out.error = curl_easy_strerror(rc);
  }
  curl_slist_free_all(hdrs);
  curl_easy_cleanup(curl);
  return out;
}

bool response_is_ok(const std::string& body) {
  json_error_t err{};
  json_t* root = json_loads(body.c_str(), 0, &err);
  if (!root) return false;
  bool ok = false;
  json_t* error = json_object_get(root, "error");
  if (error == nullptr || json_is_null(error)) {
    ok = json_object_get(root, "result") != nullptr;
  } else if (json_is_object(error)) {
    json_t* code = json_object_get(error, "code");
    ok = json_is_integer(code) && json_integer_value(code) == 0;
  }
  json_decref(root);
  return ok;
}

void print_methods_hint() {
  std::cout << "No RPC method specified.\n"
            << "Usage: phantomx-cli <method> [--key value ...] [--rpc URL] [--rpc-token TOKEN]\n"
            << "Example: phantomx-cli getblockchaininfo --rpc http://127.0.0.1:8332 --rpc-token <token>\n";
}

}  // namespace

int main(int argc, char* argv[]) {
  phantomx::CliParser parser(kName);
  parser.add_option("--config", "Path to config file");
  parser.add_option("--datadir", "Data directory (default: network datadir)");
  parser.add_option("--rpc", "RPC endpoint URL (default: from config or http://127.0.0.1:<rpcport>)");
  parser.add_option("--rpc-token", "RPC authentication token");
  parser.add_option("--rpc-user", "RPC user name for HTTP Basic auth", "phantomx");
  parser.add_flag("--testnet", "Use testnet");
  parser.add_flag("--regtest", "Use regtest");
  auto parsed = parser.parse(argc, argv);
  if (!parsed.ok()) {
    std::cerr << parsed.error().to_string() << "\n" << parser.help_text();
    return 2;
  }
  auto args = parsed.value();
  auto has_flag = [&](const char* f) {
    return std::find(args.flags.begin(), args.flags.end(), f) != args.flags.end();
  };
  auto opt = [&](const char* k) -> std::optional<std::string> {
    auto it = args.options.find(k);
    if (it == args.options.end() || it->second.empty()) return std::nullopt;
    return it->second;
  };

  const bool cli_testnet = has_flag("--testnet");
  const bool cli_regtest = has_flag("--regtest");
  std::filesystem::path bootstrap_config = opt("--config").has_value()
      ? std::filesystem::path(*opt("--config"))
      : phantomx::default_config_path(phantomx::default_datadir(phantomx::Network::kMainnet));
  std::optional<std::string> cfg_testnet, cfg_regtest, cfg_chain;
  if (std::filesystem::exists(bootstrap_config)) {
    auto boot_cfg = phantomx::Config::load_file(bootstrap_config);
    if (boot_cfg.ok()) {
      cfg_testnet = boot_cfg.value().get("testnet");
      cfg_regtest = boot_cfg.value().get("regtest");
      cfg_chain = boot_cfg.value().get("chain");
    }
  }
  // --help/--version do not need a resolvable network: mainnet may be
  // administratively disabled while the CLI still answers these flags.
  if (has_flag("--help")) {
    std::cout << parser.help_text();
    std::cout << "\nRPC methods are dispatched to the running phantomxd daemon.\n"
              << "Example:\n"
              << "  phantomx-cli getblockchaininfo --rpc http://127.0.0.1:8332 --rpc-token <token>\n";
    return 0;
  }
  if (has_flag("--version")) {
    auto nr = phantomx::resolve_network(cli_testnet, cli_regtest, cfg_testnet, cfg_regtest, cfg_chain);
    std::cout << kName << " " << kVersion;
    if (nr.ok()) std::cout << " (" << phantomx::network_name(nr.value()) << ")";
    std::cout << "\n";
    return 0;
  }

  auto network_r = phantomx::resolve_network(cli_testnet, cli_regtest, cfg_testnet, cfg_regtest, cfg_chain);
  if (!network_r.ok()) {
    std::cerr << network_r.error().to_string() << "\n";
    return 2;
  }
  const auto network = network_r.value();

  const std::filesystem::path datadir = opt("--datadir").has_value()
      ? std::filesystem::path(*opt("--datadir"))
      : phantomx::default_datadir(network);
  const std::filesystem::path config_path = opt("--config").has_value()
      ? std::filesystem::path(*opt("--config"))
      : phantomx::default_config_path(datadir);
  phantomx::Config cfg;
  if (std::filesystem::exists(config_path)) {
    auto loaded = phantomx::Config::load_file(config_path);
    if (loaded.ok()) cfg = std::move(loaded.value());
  }

  auto logger = phantomx::Logger(kName, std::clog);
  auto log_level_it = args.options.find("--log-level");
  if (log_level_it != args.options.end()) logger.set_level(phantomx::parse_log_level(log_level_it->second));
  else logger.set_level(phantomx::parse_log_level(cfg.get_or("loglevel", "info")));

  const auto rpc_port = cfg.get_or("rpcport", std::to_string(phantomx::default_rpc_port(network)));
  const auto rpc_host = cfg.get_or("rpcbind", "127.0.0.1");
  const std::string default_rpc =
      "http://" + (rpc_host == "0.0.0.0" ? std::string("127.0.0.1") : rpc_host) + ":" + rpc_port;
  const std::string rpc_url = opt("--rpc").value_or(default_rpc);
  const std::string user = opt("--rpc-user").value_or("phantomx");
  const std::string token = opt("--rpc-token").value_or(cfg.get_or("rpctoken", cfg.get_or("rpcpassword", "")));

  if (args.command.empty()) {
    print_methods_hint();
    return 0;
  }

  std::vector<std::pair<std::string, std::string>> params;
  params.reserve(args.options.size());
  for (const auto& [k, v] : args.options) {
    if (k == "--rpc" || k == "--rpc-token" || k == "--rpc-user" || k == "--config" ||
        k == "--log-level" || k == "--datadir" || k == "--testnet" || k == "--regtest") {
      continue;
    }
    std::string key = k;
    if (key.rfind("--", 0) == 0) key = key.substr(2);
    params.push_back({key, v});
  }

  const std::string body = build_request_json("cli-1", args.command, token, params);
  const auto http = http_post_json(rpc_url, body, user, token);
  if (!http.ok) {
    logger.error("rpc_connect_failed", {{"rpc", rpc_url}, {"error", http.error}});
    std::cerr << "error: could not connect to RPC at " << rpc_url << ": " << http.error << "\n";
    return 1;
  }

  std::cout << http.body << "\n";
  if (http.status >= 400) return 1;
  return response_is_ok(http.body) ? 0 : 1;
}
