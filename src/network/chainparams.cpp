#include "phantomx/network/chainparams.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "phantomx/common/paths.hpp"

namespace phantomx::network {
namespace {

std::string_view trim(std::string_view value) {
  const auto first = value.find_first_not_of(" \t\r\n");
  if (first == std::string_view::npos) return {};
  const auto last = value.find_last_not_of(" \t\r\n");
  return value.substr(first, last - first + 1);
}

bool all_digits(std::string_view value) {
  if (value.empty()) return false;
  return std::all_of(value.begin(), value.end(),
                     [](unsigned char c) { return std::isdigit(c) != 0; });
}

std::uint16_t parse_port(std::string_view value) {
  if (!all_digits(value)) return 0;
  std::uint32_t port = 0;
  const auto parsed = std::from_chars(value.data(), value.data() + value.size(), port);
  if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size()) return 0;
  if (port == 0 || port > std::numeric_limits<std::uint16_t>::max()) return 0;
  return static_cast<std::uint16_t>(port);
}

// Strips URL/userinfo/path decoration from an operator-supplied seed entry.
std::string_view clean_seed_target(std::string_view entry) {
  entry = trim(entry);
  if (const auto scheme = entry.find("://"); scheme != std::string_view::npos) {
    entry.remove_prefix(scheme + 3);
  }
  if (const auto at = entry.find('@'); at != std::string_view::npos) {
    entry.remove_prefix(at + 1);
  }
  const auto end = entry.find_first_of("/?#");
  if (end != std::string_view::npos) entry = entry.substr(0, end);
  return trim(entry);
}

// True when a colon-delimited suffix is present but is not a valid port. A
// bare IPv6 address (multiple colons, no brackets) is not treated as host:port.
bool has_malformed_port(std::string_view entry) {
  entry = clean_seed_target(entry);
  if (entry.empty()) return true;
  if (entry.front() == '[') {
    const auto close = entry.find(']');
    if (close == std::string_view::npos) return true;
    if (close + 1 == entry.size()) return false;
    if (entry[close + 1] != ':') return true;
    return parse_port(entry.substr(close + 2)) == 0;
  }
  const auto colon = entry.rfind(':');
  if (colon == std::string_view::npos) return false;
  if (entry.find(':') != colon) return false;  // bare IPv6
  return parse_port(entry.substr(colon + 1)) == 0;
}

// Returns an explicit port when the entry carries one; otherwise zero means
// "use the network default". This accepts bare hosts, URLs, host:port and
// bracketed IPv6 with an optional port.
std::uint16_t explicit_port(std::string_view entry) {
  entry = clean_seed_target(entry);
  if (entry.empty() || entry.front() != '[') {
    const auto colon = entry.rfind(':');
    if (colon == std::string_view::npos || entry.find(':') != colon) return 0;
    return parse_port(entry.substr(colon + 1));
  }
  const auto close = entry.find(']');
  if (close == std::string_view::npos || close + 1 >= entry.size() ||
      entry[close + 1] != ':') {
    return 0;
  }
  return parse_port(entry.substr(close + 2));
}

}  // namespace

std::string normalize_seed_host(std::string_view value) {
  value = clean_seed_target(value);
  if (!value.empty() && value.front() == '[') {
    const auto close = value.find(']');
    if (close != std::string_view::npos) {
      return std::string(value.substr(1, close - 1));
    }
  }
  const auto colon = value.rfind(':');
  if (colon != std::string_view::npos && value.find(':') == colon &&
      all_digits(value.substr(colon + 1))) {
    value = value.substr(0, colon);
  }
  return std::string(value);
}

std::vector<NetAddress> default_seed_peers(Network network) {
  // Production seed nodes supplied by the operator. They are DNS names, not
  // HTTP URLs; explorer/pool front ends also speak the P2P protocol.
  static constexpr std::array<std::string_view, 3> kMainnetSeeds{
      "explorer.phantomx.biz.id",
      "pool.phantomx.biz.id",
      "node.phantomx.biz.id",
  };

  if (network != Network::kMainnet) return {};
  const auto port = default_p2p_port(network);
  std::vector<NetAddress> seeds;
  seeds.reserve(kMainnetSeeds.size());
  for (const auto host : kMainnetSeeds) {
    seeds.push_back(NetAddress{std::string(host), port, 0, 0});
  }
  return seeds;
}

Result<std::vector<NetAddress>> parse_seed_peers(std::string_view csv, Network network) {
  const auto default_port = default_p2p_port(network);
  std::vector<NetAddress> seeds;
  std::size_t cursor = 0;
  while (cursor < csv.size()) {
    const auto comma = csv.find(',', cursor);
    const auto item = trim(csv.substr(cursor, comma == std::string_view::npos
                                                   ? std::string_view::npos
                                                   : comma - cursor));
    cursor = comma == std::string_view::npos ? csv.size() : comma + 1;
    if (item.empty()) continue;

    if (has_malformed_port(item)) {
      return MakeError(ErrorCode::kConfigError, "invalid seed port in: " + std::string(item));
    }
    const auto host = normalize_seed_host(item);
    if (host.empty()) {
      return MakeError(ErrorCode::kConfigError, "empty seed host in seed list");
    }
    auto port = explicit_port(item);
    if (port == 0) port = default_port;
    if (port == 0) {
      return MakeError(ErrorCode::kConfigError, "invalid seed port in: " + std::string(item));
    }
    seeds.push_back(NetAddress{host, port, 0, 0});
  }
  return seeds;
}

}  // namespace phantomx::network
