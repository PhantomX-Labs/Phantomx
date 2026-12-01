#include "phantomx/poi/service.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <optional>
#include <span>
#include <thread>
#include <vector>

#include <curl/curl.h>
#include <jansson.h>

#include "phantomx/common/crypto.hpp"
#include "phantomx/common/logging.hpp"
#include "phantomx/primitives/hash.hpp"

namespace phantomx::poi {
namespace {

size_t write_cb(void* contents, size_t size, size_t nmemb, void* userp) {
  const size_t total = size * nmemb;
  static_cast<std::string*>(userp)->append(static_cast<char*>(contents), total);
  return total;
}

struct RpcCallResult {
  bool ok = false;
  std::string body;
  std::string error;
};

RpcCallResult rpc_call(const std::string& url, const std::string& token, const std::string& method,
                       json_t* params_obj) {
  RpcCallResult out;
  json_t* root = json_object();
  json_object_set_new(root, "id", json_string("1"));
  json_object_set_new(root, "method", json_string(method.c_str()));
  json_object_set_new(root, "token", json_string(token.c_str()));
  json_object_set_new(root, "params", params_obj ? params_obj : json_object());
  char* dumped = json_dumps(root, JSON_COMPACT);
  std::string body = dumped ? dumped : "{}";
  if (dumped) free(dumped);
  json_decref(root);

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
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, 15L);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  const auto rc = curl_easy_perform(curl);
  if (rc == CURLE_OK) {
    out.ok = true;
    out.body = std::move(resp);
  } else {
    out.error = curl_easy_strerror(rc);
  }
  curl_slist_free_all(hdrs);
  curl_easy_cleanup(curl);
  return out;
}

json_t* parse_json(const std::string& s) {
  json_error_t err{};
  return json_loads(s.c_str(), 0, &err);
}

bool json_rpc_ok(json_t* root) {
  if (!root || !json_is_object(root)) return false;
  json_t* err = json_object_get(root, "error");
  if (err && !json_is_null(err)) return false;
  json_t* result = json_object_get(root, "result");
  return result != nullptr && !json_is_null(result);
}

std::string json_string_field(json_t* obj, const char* key) {
  if (!obj || !json_is_object(obj)) return {};
  json_t* v = json_object_get(obj, key);
  if (v && json_is_string(v)) return json_string_value(v);
  if (v && json_is_integer(v)) return std::to_string(json_integer_value(v));
  if (v && json_is_boolean(v)) return json_is_true(v) ? "true" : "false";
  return {};
}

std::string json_result_string(json_t* root, const char* key) {
  if (!root || !json_is_object(root)) return {};
  json_t* result = json_object_get(root, "result");
  if (!result || !json_is_object(result)) return {};
  return json_string_field(result, key);
}

std::string json_error_message(json_t* root) {
  if (!root || !json_is_object(root)) return {};
  json_t* err = json_object_get(root, "error");
  if (!err || json_is_null(err)) return {};
  if (json_is_object(err)) {
    const char* msg = json_string_value(json_object_get(err, "message"));
    return msg ? msg : "rpc error";
  }
  if (json_is_string(err)) return json_string_value(err);
  return "rpc error";
}

std::optional<crypto::KeyPair> load_or_generate_key(const std::string& path, std::string& err_out) {
  namespace fs = std::filesystem;
  if (!path.empty() && fs::exists(path)) {
    std::ifstream in(path, std::ios::binary);
    std::string hex((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    // trim whitespace
    hex.erase(std::remove_if(hex.begin(), hex.end(), [](unsigned char c) { return std::isspace(c) != 0; }), hex.end());
    auto sec = crypto::parse_secret_key_hex(hex);
    if (!sec.ok()) {
      err_out = "invalid key file: " + sec.error().to_string();
      return std::nullopt;
    }
    // Derive public key from secret key by signing? libsodium secret key contains public key in last 32 bytes for ed25519.
    crypto::PublicKey pub{};
    std::copy(sec.value().bytes.begin() + 32, sec.value().bytes.end(), pub.bytes.begin());
    crypto::KeyPair kp;
    kp.role = crypto::KeyRole::kVerifierIdentity;
    kp.pub = pub;
    kp.sec = sec.value();
    return kp;
  }

  auto gen = crypto::generate_keypair(crypto::KeyRole::kVerifierIdentity);
  if (!gen.ok()) {
    err_out = "key generation failed: " + gen.error().to_string();
    return std::nullopt;
  }
  if (!path.empty()) {
    std::error_code ec;
    fs::create_directories(fs::path(path).parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
      err_out = "failed to write key file: " + path;
      return std::nullopt;
    }
    out << crypto::serialize_secret_key_hex(gen.value().sec);
    out.close();
#ifndef _WIN32
    fs::permissions(path, fs::perms::owner_read | fs::perms::owner_write, ec);
#endif
  }
  return gen.value();
}

std::string rpc_or_transport_error(const RpcCallResult& call, json_t* root) {
  if (!call.ok) return call.error.empty() ? "rpc transport failed" : call.error;
  if (root && !json_rpc_ok(root)) {
    auto msg = json_error_message(root);
    return msg.empty() ? "rpc error" : msg;
  }
  return "rpc error";
}

}  // namespace

VerifierService::~VerifierService() { stop(); }

Result<void> VerifierService::start(VerifierServiceConfig cfg) {
  if (running_.load()) return MakeError(ErrorCode::kInvalidArgument, "verifier service already running");
  stop_.store(false);
  {
    std::scoped_lock lk(mu_);
    status_ = VerifierServiceStatus{};
    status_.enabled = cfg.enabled;
    status_.running = true;
    status_.mode = cfg.mode;
    status_.verifier_id = cfg.verifier_id;
    status_.address = cfg.address;
  }
  running_.store(true);
  try {
    thread_ = std::thread([this, cfg = std::move(cfg)]() mutable { run_loop(std::move(cfg)); });
  } catch (...) {
    running_.store(false);
    std::scoped_lock lk(mu_);
    status_.running = false;
    status_.last_error = "failed to start verifier thread";
    return MakeError(ErrorCode::kInternalError, "failed to start verifier thread");
  }
  return Result<void>{};
}

void VerifierService::stop() {
  stop_.store(true);
  if (thread_.joinable()) thread_.join();
  running_.store(false);
  std::scoped_lock lk(mu_);
  status_.running = false;
}

bool VerifierService::running() const { return running_.load(); }

VerifierServiceStatus VerifierService::status() const {
  std::scoped_lock lk(mu_);
  return status_;
}

void VerifierService::set_error(std::string msg) {
  std::scoped_lock lk(mu_);
  status_.last_error = std::move(msg);
}

void VerifierService::run_loop(VerifierServiceConfig cfg) {
  auto logger = Logger("phantomx-verifier", std::clog);
  auto crypto_init = crypto::init();
  if (!crypto_init.ok()) {
    set_error("crypto init failed: " + crypto_init.error().to_string());
    running_.store(false);
    return;
  }

  std::string key_err;
  auto kp_opt = load_or_generate_key(cfg.key_file, key_err);
  if (!kp_opt.has_value()) {
    set_error(key_err);
    running_.store(false);
    return;
  }
  const auto kp = *kp_opt;
  const std::string pubkey_hex = crypto::serialize_public_key_hex(kp.pub);
  {
    std::scoped_lock lk(mu_);
    status_.pubkey_hex = pubkey_hex;
  }

  // Resolve address if missing
  if (cfg.address.empty()) {
    json_t* p = json_object();
    json_object_set_new(p, "label", json_string("verifier"));
    auto call = rpc_call(cfg.rpc_url, cfg.rpc_token, "getnewaddress", p);
    json_t* root = call.ok ? parse_json(call.body) : nullptr;
    if (root && json_rpc_ok(root)) {
      cfg.address = json_result_string(root, "address");
      std::scoped_lock lk(mu_);
      status_.address = cfg.address;
    }
    if (root) json_decref(root);
  }

  if (cfg.endpoint.empty()) cfg.endpoint = cfg.domain.empty() ? "local.verifier:9000" : cfg.domain;
  if (cfg.name.empty()) cfg.name = cfg.verifier_id;
  if (cfg.auto_register && cfg.mode == "verifier" && cfg.address.empty()) {
    set_error("verifier address is required (set --address or configure address)");
    running_.store(false);
    return;
  }

  bool registered = false;
  if (cfg.auto_register && cfg.mode == "verifier") {
    const auto retry_s = std::max<std::uint32_t>(2, cfg.retry_interval_seconds);
    while (!stop_.load() && !registered) {
      // 1) Challenge
      json_t* cp = json_object();
      json_object_set_new(cp, "id", json_string(cfg.verifier_id.c_str()));
      json_object_set_new(cp, "pubkey", json_string(pubkey_hex.c_str()));
      json_object_set_new(cp, "owner", json_string(cfg.owner.c_str()));
      auto ccall = rpc_call(cfg.rpc_url, cfg.rpc_token, "verifier_register_challenge", cp);
      json_t* croot = ccall.ok ? parse_json(ccall.body) : nullptr;
      if (!croot || !json_rpc_ok(croot)) {
        set_error("verifier_register_challenge failed: " + rpc_or_transport_error(ccall, croot));
        if (croot) json_decref(croot);
        for (std::uint32_t i = 0; i < retry_s && !stop_.load(); ++i) std::this_thread::sleep_for(std::chrono::seconds(1));
        continue;
      }
      const std::string challenge_id = json_result_string(croot, "challenge_id");
      const std::string payload_hex = json_result_string(croot, "payload_hex");
      json_decref(croot);

      std::vector<std::uint8_t> payload;
      if (challenge_id.empty() || payload_hex.empty() || !from_hex(payload_hex, payload)) {
        set_error("invalid challenge response");
        for (std::uint32_t i = 0; i < retry_s && !stop_.load(); ++i) std::this_thread::sleep_for(std::chrono::seconds(1));
        continue;
      }

      auto sig = crypto::sign(std::span<const std::uint8_t>(payload.data(), payload.size()), kp.sec);
      if (!sig.ok()) {
        set_error("PoP signing failed: " + sig.error().to_string());
        for (std::uint32_t i = 0; i < retry_s && !stop_.load(); ++i) std::this_thread::sleep_for(std::chrono::seconds(1));
        continue;
      }
      const std::string pop_sig = crypto::serialize_signature_hex(sig.value());

      // 2) Register
      json_t* rp = json_object();
      json_object_set_new(rp, "id", json_string(cfg.verifier_id.c_str()));
      json_object_set_new(rp, "address", json_string(cfg.address.c_str()));
      json_object_set_new(rp, "endpoint", json_string(cfg.endpoint.c_str()));
      json_object_set_new(rp, "pubkey", json_string(pubkey_hex.c_str()));
      json_object_set_new(rp, "owner", json_string(cfg.owner.c_str()));
      json_object_set_new(rp, "challenge_id", json_string(challenge_id.c_str()));
      json_object_set_new(rp, "pop_sig", json_string(pop_sig.c_str()));
      json_object_set_new(rp, "node_pubkey", json_string(pubkey_hex.c_str()));
      json_object_set_new(rp, "name", json_string(cfg.name.c_str()));
      if (!cfg.eligibility_utxo.empty()) json_object_set_new(rp, "eligibility_utxo", json_string(cfg.eligibility_utxo.c_str()));
      if (!cfg.reg_token.empty()) json_object_set_new(rp, "reg_token", json_string(cfg.reg_token.c_str()));
      auto rcall = rpc_call(cfg.rpc_url, cfg.rpc_token, "verifier_register", rp);
      json_t* rroot = rcall.ok ? parse_json(rcall.body) : nullptr;
      if (!rroot || !json_rpc_ok(rroot)) {
        set_error("verifier_register failed: " + rpc_or_transport_error(rcall, rroot));
        if (rroot) json_decref(rroot);
        for (std::uint32_t i = 0; i < retry_s && !stop_.load(); ++i) std::this_thread::sleep_for(std::chrono::seconds(1));
        continue;
      }
      const std::string pop_verified = json_result_string(rroot, "pop_verified");
      json_decref(rroot);
      registered = true;
      {
        std::scoped_lock lk(mu_);
        status_.registered = true;
        status_.pop_verified = (pop_verified == "true");
        status_.last_error.clear();
      }
      logger.info("verifier_registered", {{"id", cfg.verifier_id}, {"pubkey", pubkey_hex}, {"pop_verified", pop_verified}});

      if (cfg.auto_activate) {
        if (cfg.admin_token.empty()) {
          logger.warn("verifier_auto_activate_skipped", {{"reason", "admin_token_missing"}, {"id", cfg.verifier_id}});
        } else {
          json_t* ap = json_object();
          json_object_set_new(ap, "id", json_string(cfg.verifier_id.c_str()));
          json_object_set_new(ap, "status", json_string("ACTIVE"));
          json_object_set_new(ap, "admin_token", json_string(cfg.admin_token.c_str()));
          auto acall = rpc_call(cfg.rpc_url, cfg.rpc_token, "verifier_set_status", ap);
          json_t* aroot = acall.ok ? parse_json(acall.body) : nullptr;
          if (aroot && json_rpc_ok(aroot)) {
            logger.info("verifier_auto_activated", {{"id", cfg.verifier_id}});
            std::scoped_lock lk(mu_);
            status_.last_error.clear();
          } else {
            const auto err = rpc_or_transport_error(acall, aroot);
            logger.warn("verifier_auto_activate_failed", {{"id", cfg.verifier_id}, {"error", err}});
            std::scoped_lock lk(mu_);
            status_.last_error = "auto_activate_failed: " + err;
          }
          if (aroot) json_decref(aroot);
        }
      }
    }
  }

  // Optional startpoi for contributor/verifier mode (signed identity for anti-sybil compliance)
  {
    json_t* p = json_object();
    json_object_set_new(p, "bandwidth_value", json_string(cfg.bandwidth_mb.c_str()));
    json_object_set_new(p, "bandwidth_unit", json_string("MB"));
    if (!cfg.domain.empty()) json_object_set_new(p, "domain", json_string(cfg.domain.c_str()));
    const std::string participant = cfg.verifier_id;
    const std::string owner = !cfg.address.empty() ? cfg.address : cfg.owner;
    const std::string machine = cfg.verifier_id;
    const auto ts = static_cast<std::uint64_t>(std::time(nullptr));
    const std::string id_msg = "PHX/poi/identity/v1|" + owner + "|" + machine + "|" + participant + "|" + std::to_string(ts);
    auto id_sig = crypto::sign(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(id_msg.data()), id_msg.size()), kp.sec);
    json_object_set_new(p, "participant", json_string(participant.c_str()));
    json_object_set_new(p, "owner_address", json_string(owner.c_str()));
    json_object_set_new(p, "machine_id", json_string(machine.c_str()));
    json_object_set_new(p, "identity_pubkey", json_string(pubkey_hex.c_str()));
    json_object_set_new(p, "identity_ts", json_string(std::to_string(ts).c_str()));
    if (id_sig.ok()) {
      json_object_set_new(p, "identity_sig", json_string(crypto::serialize_signature_hex(id_sig.value()).c_str()));
    }
    auto call = rpc_call(cfg.rpc_url, cfg.rpc_token, "startpoi", p);
    json_t* root = call.ok ? parse_json(call.body) : nullptr;
    if (root && json_rpc_ok(root)) {
      logger.info("startpoi_ok", {{"status", json_result_string(root, "status")}});
    } else {
      logger.warn("startpoi_failed", {{"error", rpc_or_transport_error(call, root)}});
    }
    if (root) json_decref(root);
  }

  const auto interval = std::max<std::uint32_t>(2, cfg.interval_seconds);
  while (!stop_.load()) {
    if (cfg.auto_heartbeat && cfg.mode == "verifier") {
      json_t* hp = json_object();
      json_object_set_new(hp, "id", json_string(cfg.verifier_id.c_str()));
      json_object_set_new(hp, "endpoint", json_string(cfg.endpoint.c_str()));
      if (!cfg.reg_token.empty()) json_object_set_new(hp, "reg_token", json_string(cfg.reg_token.c_str()));
      auto hcall = rpc_call(cfg.rpc_url, cfg.rpc_token, "verifier_heartbeat", hp);
      json_t* hroot = hcall.ok ? parse_json(hcall.body) : nullptr;
      const bool ok = hroot && json_rpc_ok(hroot);
      std::string hb_err = ok ? "ok" : rpc_or_transport_error(hcall, hroot);
      if (hroot) json_decref(hroot);

      if (!ok && cfg.auto_activate && !cfg.admin_token.empty()) {
        json_t* ap = json_object();
        json_object_set_new(ap, "id", json_string(cfg.verifier_id.c_str()));
        json_object_set_new(ap, "status", json_string("ACTIVE"));
        json_object_set_new(ap, "admin_token", json_string(cfg.admin_token.c_str()));
        auto acall = rpc_call(cfg.rpc_url, cfg.rpc_token, "verifier_set_status", ap);
        json_t* aroot = acall.ok ? parse_json(acall.body) : nullptr;
        if (aroot && json_rpc_ok(aroot)) {
          logger.info("verifier_auto_activated_retry", {{"id", cfg.verifier_id}});
        }
        if (aroot) json_decref(aroot);
      }

      {
        std::scoped_lock lk(mu_);
        status_.heartbeat_ok = ok;
        status_.last_heartbeat_status = hb_err;
        if (ok) ++status_.heartbeats_ok;
        else {
          ++status_.heartbeats_failed;
          status_.last_error = hb_err;
        }
        status_.registered = registered || status_.registered;
      }
    }

    for (std::uint32_t i = 0; i < interval && !stop_.load(); ++i) {
      std::this_thread::sleep_for(std::chrono::seconds(1));
    }
  }

  // best-effort stoppoi
  {
    auto call = rpc_call(cfg.rpc_url, cfg.rpc_token, "stoppoi", json_object());
    json_t* root = call.ok ? parse_json(call.body) : nullptr;
    if (root) json_decref(root);
  }
  running_.store(false);
  std::scoped_lock lk(mu_);
  status_.running = false;
}

}  // namespace phantomx::poi