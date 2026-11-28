#include "../test_framework.hpp"
#include "phantomx/rpc/rpc.hpp"

namespace phantomx::rpc {
extern thread_local std::string g_rpc_remote_ip;
}

PHX_TEST(rpc_authz_rate_limit_audit) {
  phantomx::rpc::RpcServer server;
  phantomx::rpc::register_default_methods(server);
  server.add_user({"admin", "t1", {}});
  server.add_user({"readonly", "t2", {"getblockcount"}});
  server.set_rate_limit(2, 60);

  phantomx::rpc::RpcRequest req;
  req.id = "1"; req.method = "getblockcount"; req.auth_token = "bad";
  auto r1 = server.call(req, 1);
  PHX_EXPECT(!r1.ok);
  PHX_EXPECT(r1.code == phantomx::rpc::RpcErrorCode::kUnauthorized);

  req.auth_token = "t2";
  auto r2 = server.call(req, 1);
  PHX_EXPECT(r2.ok);

  req.method = "sendrawtransaction";
  auto r3 = server.call(req, 2);
  PHX_EXPECT(!r3.ok);
  PHX_EXPECT(r3.code == phantomx::rpc::RpcErrorCode::kForbidden);

  req.method = "getblockcount";
  auto r4 = server.call(req, 2);
  PHX_EXPECT(r4.ok); // second allowed call within limit

  auto r5 = server.call(req, 3);
  PHX_EXPECT(!r5.ok); // third allowed call exceeds limit 2
  PHX_EXPECT(r5.code == phantomx::rpc::RpcErrorCode::kRateLimited);

  PHX_EXPECT(server.audit_log().size() == 5);
}

PHX_TEST(rpc_loopback_bursts_are_not_rate_limited) {
  phantomx::rpc::RpcServer server;
  phantomx::rpc::register_default_methods(server);
  server.add_user({"local", "local-token", {}});
  server.set_rate_limit(2, 60);

  phantomx::rpc::RpcRequest req;
  req.id = "loopback"; req.method = "getblockcount"; req.auth_token = "local-token";
  phantomx::rpc::g_rpc_remote_ip = "127.0.0.1";
  for (int i = 0; i < 10; ++i) {
    auto r = server.call(req, 1);
    PHX_EXPECT(r.ok);
  }
  phantomx::rpc::g_rpc_remote_ip.clear();

  server.set_rate_limit(2, 60);
  auto r1 = server.call(req, 1);
  auto r2 = server.call(req, 1);
  auto r3 = server.call(req, 1);
  PHX_EXPECT(r1.ok && r2.ok);
  PHX_EXPECT(!r3.ok);
  PHX_EXPECT(r3.code == phantomx::rpc::RpcErrorCode::kRateLimited);
}

PHX_TEST(rpc_default_methods_registered) {
  phantomx::rpc::RpcServer server;
  phantomx::rpc::register_default_methods(server);
  auto methods = server.methods();
  PHX_EXPECT(!methods.empty());
  bool has_getnodeinfo = false;
  bool has_getpoolrewards = false;
  bool has_sendmany = false;
  for (const auto& m : methods) {
    if (m == "getnodeinfo") has_getnodeinfo = true;
    if (m == "getpoolrewards") has_getpoolrewards = true;
    if (m == "sendmany") has_sendmany = true;
  }
  PHX_EXPECT(has_getnodeinfo);
  PHX_EXPECT(has_getpoolrewards);
  PHX_EXPECT(has_sendmany);
}

PHX_TEST(rpc_response_escapes_control_characters) {
  phantomx::rpc::RpcResponse resp;
  resp.id = "1";
  resp.ok = true;
  resp.result = {{"domain", std::string("PHXVERPOP") + '\x01'}};
  const std::string json = phantomx::rpc::rpc_response_to_json(resp);
  PHX_EXPECT(json.find("PHXVERPOP\\u0001") != std::string::npos);
  PHX_EXPECT(json.find(std::string("PHXVERPOP") + '\x01') == std::string::npos);
}

