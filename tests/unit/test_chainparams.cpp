#include <string>
#include <string_view>
#include <vector>

#include "../test_framework.hpp"
#include "phantomx/blockchain/genesis.hpp"
#include "phantomx/common/paths.hpp"
#include "phantomx/network/chainparams.hpp"

namespace {

using phantomx::Network;

PHX_TEST(chainparams_mainnet_seeds_are_built_in) {
  const auto seeds = phantomx::network::default_seed_peers(Network::kMainnet);
  PHX_EXPECT_EQ(seeds.size(), 3u);
  if (seeds.size() == 3) {
    PHX_EXPECT(seeds[0].host == "explorer.phantomx.biz.id");
    PHX_EXPECT(seeds[1].host == "pool.phantomx.biz.id");
    PHX_EXPECT(seeds[2].host == "node.phantomx.biz.id");
    for (const auto& seed : seeds) {
      PHX_EXPECT_EQ(seed.port, phantomx::default_p2p_port(Network::kMainnet));
      PHX_EXPECT_EQ(seed.port, 8742u);
    }
  }
}

PHX_TEST(chainparams_non_mainnet_seeds_are_empty) {
  const auto testnet = phantomx::network::default_seed_peers(Network::kTestnet);
  PHX_EXPECT_EQ(testnet.size(), 1u);
  if (!testnet.empty()) {
    PHX_EXPECT(testnet[0].host == "173.212.202.60");
    PHX_EXPECT_EQ(testnet[0].port, 19750u);
  }
  PHX_EXPECT(phantomx::network::default_seed_peers(Network::kRegtest).empty());
}

PHX_TEST(chainparams_seed_host_normalizes_urls) {
  PHX_EXPECT(phantomx::network::normalize_seed_host("https://explorer.phantomx.biz.id/") ==
             "explorer.phantomx.biz.id");
  PHX_EXPECT(phantomx::network::normalize_seed_host("http://node.example.com:8742?x=1") ==
             "node.example.com");
  PHX_EXPECT(phantomx::network::normalize_seed_host("[2001:db8::1]:8742") == "2001:db8::1");
  PHX_EXPECT(phantomx::network::normalize_seed_host("  pool.phantomx.biz.id  ") ==
             "pool.phantomx.biz.id");
}

PHX_TEST(chainparams_seed_parser_accepts_hosts_and_ports) {
  auto parsed = phantomx::network::parse_seed_peers(
      "https://explorer.phantomx.biz.id, pool.phantomx.biz.id:9999, node.phantomx.biz.id",
      Network::kMainnet);
  PHX_EXPECT(parsed.ok());
  if (!parsed.ok()) return;
  PHX_EXPECT_EQ(parsed.value().size(), 3u);
  if (parsed.value().size() != 3) return;
  PHX_EXPECT(parsed.value()[0].host == "explorer.phantomx.biz.id");
  PHX_EXPECT_EQ(parsed.value()[0].port, 8742u);
  PHX_EXPECT(parsed.value()[1].host == "pool.phantomx.biz.id");
  PHX_EXPECT_EQ(parsed.value()[1].port, 9999u);
  PHX_EXPECT(parsed.value()[2].host == "node.phantomx.biz.id");
  PHX_EXPECT_EQ(parsed.value()[2].port, 8742u);
}

PHX_TEST(chainparams_seed_parser_rejects_invalid_ports) {
  auto parsed = phantomx::network::parse_seed_peers("node.example.com:notaport",
                                                     Network::kMainnet);
  PHX_EXPECT(!parsed.ok());
}

PHX_TEST(chainparams_canonical_ports_match_chain_parameters) {
  PHX_EXPECT_EQ(phantomx::default_p2p_port(Network::kMainnet), 8742u);
  PHX_EXPECT_EQ(phantomx::default_p2p_port(Network::kTestnet), 18742u);
  PHX_EXPECT_EQ(phantomx::default_p2p_port(Network::kRegtest), 28742u);
  PHX_EXPECT_EQ(phantomx::default_rpc_port(Network::kMainnet), 8740u);
  PHX_EXPECT_EQ(phantomx::default_rpc_port(Network::kTestnet), 18740u);
  PHX_EXPECT_EQ(phantomx::default_rpc_port(Network::kRegtest), 28740u);
}

}  // namespace
