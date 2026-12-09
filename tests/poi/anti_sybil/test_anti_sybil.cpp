#include <array>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "../../test_framework.hpp"
#include "phantomx/common/crypto.hpp"
#include "phantomx/poi/anti_sybil/anti_sybil.hpp"
#include "phantomx/poi/challenge/challenge.hpp"
#include "phantomx/poi/evidence/evidence.hpp"
#include "phantomx/poi/identity/identity.hpp"
#include "phantomx/primitives/bech32m.hpp"
#include "phantomx/primitives/hash.hpp"

namespace {

phantomx::poi::NodeIdentity make_identity(const phantomx::crypto::KeyPair& node, const phantomx::crypto::KeyPair& op,
                                          std::string wallet, std::string endpoint, std::uint64_t now) {
  phantomx::poi::NodeIdentity id;
  id.node_pubkey = node.pub.bytes;
  id.operator_pubkey = op.pub.bytes;
  id.wallet_address = std::move(wallet);
  id.network_endpoint = std::move(endpoint);
  id.registered_at = now;
  id.expires_at = now + 3600;
  id.registration_nonce.fill(static_cast<std::uint8_t>(now & 0xFF));
  auto signed_id = phantomx::poi::sign_identity(id, node.sec);
  PHX_EXPECT(signed_id.ok());
  return signed_id.value();
}

std::string wallet_address_for(const phantomx::crypto::PublicKey& pub) {
  auto encoded = phantomx::encode_phantomx_address("rphx", 0, pub.bytes);
  PHX_EXPECT(encoded.ok());
  return encoded.ok() ? encoded.value() : std::string{};
}

std::string node_key_hex(const phantomx::poi::NodeIdentity& id) {
  return phantomx::to_hex(std::span<const std::uint8_t>(id.node_pubkey.data(), id.node_pubkey.size()));
}

phantomx::poi::StakeVerificationRecord make_stake_bind_record(
    const phantomx::crypto::KeyPair& stake_owner,
    const std::array<std::uint8_t, 32>& node_pubkey,
    const std::array<std::uint8_t, 32>& bind_node_pubkey,
    std::uint64_t issued_at) {
  using namespace phantomx;
  poi::StakeVerificationRecord rec;
  rec.node_key = to_hex(std::span<const std::uint8_t>(node_pubkey.data(), node_pubkey.size()));
  rec.owner = "operator";
  rec.asset = "PHX";
  rec.amount_atoms = 1000;
  rec.locked_until = 1000;
  rec.expires_at = 1000;
  rec.tx_ref = "stake-tx";
  rec.finality_confirmed = true;
  rec.source = "chain";
  rec.verified_at = issued_at;
  rec.stake_outpoint = std::string(64, 'a') + ":0";
  rec.bind_node_pubkey = to_hex(std::span<const std::uint8_t>(bind_node_pubkey.data(), bind_node_pubkey.size()));
  rec.bind_nonce_hex = std::string(64, 'b');
  rec.bind_issued_at = issued_at;
  rec.bind_expires_at = issued_at + 300;
  rec.bind_stake_owner_pubkey_hex = to_hex(
      std::span<const std::uint8_t>(stake_owner.pub.bytes.data(), stake_owner.pub.bytes.size()));

  const auto owner_hash = sha256(std::span<const std::uint8_t>(
      stake_owner.pub.bytes.data(), stake_owner.pub.bytes.size()));
  std::vector<std::uint8_t> script{0x01, 0x20};
  script.insert(script.end(), owner_hash.begin(), owner_hash.end());
  rec.script_pubkey_hex = to_hex(script);

  const std::string message =
      "PHANTOMX-STAKE-BIND-v1\nregtest\nregtest\n" + rec.stake_outpoint + "\n" +
      rec.script_pubkey_hex + "\n" + rec.bind_node_pubkey + "\n" + rec.bind_nonce_hex + "\n" +
      std::to_string(rec.bind_issued_at) + "\n" + std::to_string(rec.bind_expires_at);
  auto signature = crypto::sign(std::span<const std::uint8_t>(
      reinterpret_cast<const std::uint8_t*>(message.data()), message.size()), stake_owner.sec);
  PHX_EXPECT(signature.ok());
  if (signature.ok()) {
    rec.bind_signature_hex = to_hex(std::span<const std::uint8_t>(
        signature.value().bytes.data(), signature.value().bytes.size()));
  }
  return rec;
}

}  // namespace

PHX_TEST(anti_sybil_register_and_duplicate) {
  auto node = phantomx::crypto::generate_keypair(phantomx::crypto::KeyRole::kNodeIdentity);
  auto op = phantomx::crypto::generate_keypair(phantomx::crypto::KeyRole::kNodeIdentity);
  PHX_EXPECT(node.ok() && op.ok());
  auto id = make_identity(node.value(), op.value(), "PhantomX1wallet", "10.0.0.2:8742", 100);
  phantomx::poi::AntiSybilRegistry reg;
  PHX_EXPECT(reg.register_identity(id, 100).ok());
  PHX_EXPECT(!reg.register_identity(id, 100).ok()); // duplicate
}

PHX_TEST(anti_sybil_operator_cap_vps_farm) {
  auto op = phantomx::crypto::generate_keypair(phantomx::crypto::KeyRole::kNodeIdentity);
  PHX_EXPECT(op.ok());
  phantomx::poi::AntiSybilConfig cfg;
  cfg.max_nodes_per_operator = 2;
  phantomx::poi::AntiSybilRegistry reg(cfg);
  for (int i = 0; i < 2; ++i) {
    auto node = phantomx::crypto::generate_keypair(phantomx::crypto::KeyRole::kNodeIdentity);
    PHX_EXPECT(node.ok());
    auto id = make_identity(node.value(), op.value(), "PhantomX1w"+std::to_string(i), "10.0.1."+std::to_string(i)+":8742", 100);
    PHX_EXPECT(reg.register_identity(id, 100).ok());
  }
  auto node3 = phantomx::crypto::generate_keypair(phantomx::crypto::KeyRole::kNodeIdentity);
  PHX_EXPECT(node3.ok());
  auto id3 = make_identity(node3.value(), op.value(), "PhantomX1w3", "10.0.1.3:8742", 100);
  PHX_EXPECT(!reg.register_identity(id3, 100).ok()); // VPS farm / many identities one operator
}

PHX_TEST(anti_sybil_replay_nonce_rejected) {
  phantomx::poi::NonceRegistry reg;
  std::array<std::uint8_t, 32> nonce{};
  nonce[0] = 9;
  PHX_EXPECT(reg.mark_used(nonce, 1000));
  PHX_EXPECT(!reg.mark_used(nonce, 1001)); // replay
}

PHX_TEST(anti_sybil_fake_uptime_bandwidth_requires_attestation) {
  phantomx::poi::EvidenceRecord e;
  e.kind = phantomx::poi::EvidenceKind::kUptime;
  e.measured_value_a = 100; e.measured_value_b = 100;
  e.component_score = 100000;
  e.simulator = false;
  // self-reported/no attestation -> not acceptable as final proof
  PHX_EXPECT(!phantomx::poi::evidence_has_independent_attestation(e, 1));
}

PHX_TEST(anti_sybil_verifier_pool_collusion_signal) {
  std::vector<phantomx::poi::NodeIdentity> ids;
  auto op = phantomx::crypto::generate_keypair(phantomx::crypto::KeyRole::kNodeIdentity);
  PHX_EXPECT(op.ok());
  for (int i = 0; i < 4; ++i) {
    auto node = phantomx::crypto::generate_keypair(phantomx::crypto::KeyRole::kNodeIdentity);
    PHX_EXPECT(node.ok());
    ids.push_back(make_identity(node.value(), op.value(), "PhantomX1same", "10.0.2."+std::to_string(i)+":8742", 100));
  }
  auto signals = phantomx::poi::detect_collusion_signals(ids);
  bool found = false;
  for (const auto& s : signals) if (s.code == "collusion_operator_cluster" || s.code == "collusion_wallet_reuse") found = true;
  PHX_EXPECT(found);
}

PHX_TEST(anti_sybil_compromised_identity_rotation) {
  auto old_node = phantomx::crypto::generate_keypair(phantomx::crypto::KeyRole::kNodeIdentity);
  auto new_node = phantomx::crypto::generate_keypair(phantomx::crypto::KeyRole::kNodeIdentity);
  auto op = phantomx::crypto::generate_keypair(phantomx::crypto::KeyRole::kNodeIdentity);
  PHX_EXPECT(old_node.ok() && new_node.ok() && op.ok());
  auto id = make_identity(old_node.value(), op.value(), "PhantomX1w", "10.0.0.5:8742", 100);
  phantomx::poi::AntiSybilRegistry reg;
  PHX_EXPECT(reg.register_identity(id, 100).ok());

  phantomx::poi::IdentityRotation rot;
  rot.old_node_pubkey = old_node.value().pub.bytes;
  rot.new_node_pubkey = new_node.value().pub.bytes;
  rot.rotated_at = 120;
  rot.nonce.fill(1);
  auto signed_rot = phantomx::poi::sign_rotation(rot, old_node.value().sec, new_node.value().sec);
  PHX_EXPECT(signed_rot.ok());
  auto new_id = make_identity(new_node.value(), op.value(), "PhantomX1w", "10.0.0.5:8742", 120);
  PHX_EXPECT(reg.rotate_identity(signed_rot.value(), new_id, 120).ok());
  PHX_EXPECT(!reg.has_identity(old_node.value().pub.bytes));
  PHX_EXPECT(reg.has_identity(new_node.value().pub.bytes));
}

PHX_TEST(anti_sybil_evidence_freshness) {
  PHX_EXPECT(phantomx::poi::evidence_fresh(100, 150, 60));
  PHX_EXPECT(!phantomx::poi::evidence_fresh(100, 200, 60)); // stale
}

PHX_TEST(anti_sybil_full_identity_required_remote) {
  phantomx::poi::AntiSybilConfig cfg;
  cfg.require_full_signed_identity_remote = true;
  phantomx::poi::AntiSybilRegistry reg(cfg);
  phantomx::poi::SimpleParticipant sp;
  sp.node_key = "worker1";
  sp.operator_key = "op1";
  sp.wallet_address = "PhantomX1w";
  sp.network_endpoint = "1.2.3.4:1000";
  sp.registered_at = 100;
  auto r = reg.register_simple(sp, 100, true);
  PHX_EXPECT(!r.ok()); // no full signed NodeIdentity in records_
  auto a = reg.assess_simple(sp, 100);
  PHX_EXPECT(!a.allow_contribution);
}

PHX_TEST(anti_sybil_full_identity_allows_registered) {
  phantomx::poi::AntiSybilConfig cfg;
  cfg.require_full_signed_identity_remote = true;
  phantomx::poi::AntiSybilRegistry reg(cfg);
  auto node = phantomx::crypto::generate_keypair(phantomx::crypto::KeyRole::kNodeIdentity);
  auto op = phantomx::crypto::generate_keypair(phantomx::crypto::KeyRole::kNodeIdentity);
  PHX_EXPECT(node.ok() && op.ok());
  auto id = make_identity(node.value(), op.value(), "PhantomX1w", "1.2.3.4:1000", 100);
  PHX_EXPECT(reg.register_identity(id, 100).ok());
  phantomx::poi::SimpleParticipant sp;
  sp.node_key = "worker1";
  sp.operator_key = "op1";
  sp.wallet_address = "PhantomX1w";
  sp.network_endpoint = "1.2.3.4:1000";
  sp.registered_at = 100;
  sp.verified = true;
  sp.identity_pubkey_hex = phantomx::to_hex(std::span<const std::uint8_t>(id.node_pubkey.data(), id.node_pubkey.size()));
  auto r = reg.register_simple(sp, 100, true);
  PHX_EXPECT(r.ok());
  auto a = reg.assess_simple(sp, 100);
  PHX_EXPECT(a.allow_contribution);
}

PHX_TEST(anti_sybil_collusion_enforcement_blocks) {
  phantomx::poi::AntiSybilConfig cfg;
  cfg.enforce_collusion_signals = true;
  cfg.collusion_operator_cluster_max = 2;
  phantomx::poi::AntiSybilRegistry reg(cfg);
  for (int i = 0; i < 2; ++i) {
    phantomx::poi::SimpleParticipant sp;
    sp.node_key = "n" + std::to_string(i);
    sp.operator_key = "op_same";
    sp.wallet_address = "w" + std::to_string(i);
    sp.network_endpoint = "10.0.0." + std::to_string(i+1) + ":1000";
    sp.registered_at = 100;
    PHX_EXPECT(reg.register_simple(sp, 100, false).ok());
  }
  phantomx::poi::SimpleParticipant bad;
  bad.node_key = "n2";
  bad.operator_key = "op_same";
  bad.wallet_address = "w2";
  bad.network_endpoint = "10.0.0.3:1000";
  bad.registered_at = 100;
  auto a = reg.assess_simple(bad, 100);
  PHX_EXPECT(!a.allow_contribution);
}

PHX_TEST(anti_sybil_audit_ring_buffer) {
  phantomx::poi::AntiSybilConfig cfg;
  cfg.max_audit_events = 2;
  phantomx::poi::AntiSybilRegistry reg(cfg);
  for (std::uint64_t i = 0; i < std::uint64_t{3}; ++i) {
    phantomx::poi::AntiSybilAuditEvent ev;
    ev.ts = std::uint64_t{100} + i;
    ev.context = "test";
    ev.node_key = "n" + std::to_string(i);
    ev.decision = "reject";
    reg.record_audit(ev);
  }
  PHX_EXPECT(reg.audit_size() == 2);
  auto evs = reg.audit_events(10);
  PHX_EXPECT(evs.size() == 2);
  PHX_EXPECT(evs[0].node_key == "n1");
  PHX_EXPECT(evs[1].node_key == "n2");
}

PHX_TEST(anti_sybil_revoke_suspend_blocks) {
  phantomx::poi::AntiSybilRegistry reg;
  phantomx::poi::SimpleParticipant sp;
  sp.node_key = "worker1"; sp.operator_key = "op1"; sp.wallet_address = "w1"; sp.network_endpoint = "1.2.3.4:1"; sp.registered_at = 100;
  PHX_EXPECT(reg.register_simple(sp, 100, false).ok());
  PHX_EXPECT(reg.suspend_key("worker1", "revoked").ok());
  auto a = reg.assess_simple(sp, 101);
  PHX_EXPECT(!a.allow_contribution);
}

PHX_TEST(anti_sybil_stake_attestation_not_authoritative) {
  phantomx::poi::AntiSybilConfig cfg;
  cfg.require_bond_or_stake = true;
  cfg.stake_verifier_mode = "attestation"; // explicitly non-authoritative
  phantomx::poi::AntiSybilRegistry reg(cfg);
  phantomx::poi::SimpleParticipant sp;
  sp.node_key = "worker1"; sp.operator_key = "op1"; sp.wallet_address = "w1"; sp.network_endpoint = "1.2.3.4:1"; sp.registered_at = 100;
  PHX_EXPECT(reg.register_simple(sp, 100, false).ok());
  phantomx::poi::StakeVerificationRecord rec;
  rec.node_key = "worker1"; rec.owner = "op1"; rec.asset = "PHX"; rec.amount_atoms = 1000;
  rec.locked_until = 200; rec.expires_at = 300; rec.tx_ref = "tx1"; rec.finality_confirmed = true;
  rec.source = "attestation"; rec.verified_at = 100;
  PHX_EXPECT(reg.set_stake_record(rec).ok());
  PHX_EXPECT(!reg.has_valid_stake("worker1", 150, 0));
  auto a = reg.assess_simple(sp, 150);
  PHX_EXPECT(!a.allow_contribution);
}

PHX_TEST(anti_sybil_stake_duplicate_tx_ref_rejected) {
  phantomx::poi::AntiSybilConfig cfg;
  cfg.stake_verifier_mode = "chain";
  phantomx::poi::AntiSybilRegistry reg(cfg);
  phantomx::poi::StakeVerificationRecord r1;
  r1.node_key="n1"; r1.owner="o1"; r1.asset="PHX"; r1.amount_atoms=1000; r1.locked_until=200; r1.expires_at=300; r1.tx_ref="same_tx"; r1.finality_confirmed=true; r1.source="chain"; r1.verified_at=100;
  PHX_EXPECT(reg.set_stake_record(r1).ok());
  phantomx::poi::StakeVerificationRecord r2 = r1;
  r2.node_key="n2"; r2.owner="o2";
  auto r = reg.set_stake_record(r2);
  PHX_EXPECT(!r.ok());
}

PHX_TEST(anti_sybil_stake_bind_proof_binds_node_and_time) {
  auto owner = phantomx::crypto::generate_keypair(phantomx::crypto::KeyRole::kWalletSigning);
  auto node = phantomx::crypto::generate_keypair(phantomx::crypto::KeyRole::kNodeIdentity);
  auto other_node = phantomx::crypto::generate_keypair(phantomx::crypto::KeyRole::kNodeIdentity);
  PHX_EXPECT(owner.ok() && node.ok() && other_node.ok());
  if (!owner.ok() || !node.ok() || !other_node.ok()) return;

  phantomx::poi::AntiSybilConfig cfg;
  cfg.stake_verifier_mode = "chain";
  cfg.require_stake_ownership_binding = true;
  cfg.stake_bind_chain_id = "regtest";
  cfg.stake_bind_network = "regtest";
  phantomx::poi::AntiSybilRegistry reg(cfg);

  auto valid = make_stake_bind_record(owner.value(), node.value().pub.bytes, node.value().pub.bytes, 100);
  PHX_EXPECT(reg.set_stake_record(valid).ok());
  PHX_EXPECT(reg.has_valid_stake(valid.node_key, 150));

  auto mismatched = make_stake_bind_record(
      owner.value(), node.value().pub.bytes, other_node.value().pub.bytes, 100);
  auto mismatch_result = phantomx::poi::AntiSybilRegistry::verify_stake_bind_proof(
      mismatched, "regtest", "regtest", 150);
  PHX_EXPECT(!mismatch_result.ok);
  PHX_EXPECT(mismatch_result.reason == "stake_bind_node_key_mismatch");
  PHX_EXPECT(!reg.set_stake_record(mismatched).ok());

  auto future = make_stake_bind_record(owner.value(), node.value().pub.bytes, node.value().pub.bytes, 151);
  auto future_result = phantomx::poi::AntiSybilRegistry::verify_stake_bind_proof(
      future, "regtest", "regtest", 150);
  PHX_EXPECT(!future_result.ok);
  PHX_EXPECT(future_result.reason == "stake_bind_issued_in_future");
}

PHX_TEST(anti_sybil_audit_hash_chain) {
  phantomx::poi::AntiSybilRegistry reg;
  for (int i=0;i<3;++i) {
    phantomx::poi::AntiSybilAuditEvent ev;
    ev.ts = 100 + static_cast<std::uint64_t>(i);
    ev.context = "ctx"; ev.node_key = "n"; ev.decision = "reject";
    reg.record_audit(ev);
  }
  auto evs = reg.audit_events(10);
  PHX_EXPECT(evs.size() == 3);
  PHX_EXPECT(evs[0].seq == 1);
  PHX_EXPECT(evs[1].seq == 2);
  PHX_EXPECT(evs[2].prev_hash == evs[1].event_hash);
  PHX_EXPECT(!evs[0].event_hash.empty());
}

PHX_TEST(anti_sybil_local_audit_chain_required_and_tamper_rejected) {
  namespace fs = std::filesystem;
  const auto tmp = fs::temp_directory_path() / "phx_anti_sybil_local_audit";
  { std::error_code ec; fs::remove_all(tmp, ec); }
  fs::create_directories(tmp);
  const auto chain_path = (tmp / "audit.jsonl").string();

  phantomx::poi::AntiSybilConfig cfg;
  cfg.local_audit_required = true;
  cfg.local_audit_path = chain_path;

  // Required but not configured: recording must fail closed.
  {
    phantomx::poi::AntiSybilRegistry bare(cfg);
    phantomx::poi::AntiSybilAuditEvent ev;
    ev.ts = 1; ev.context = "ctx"; ev.node_key = "n"; ev.decision = "reject";
    PHX_EXPECT(!bare.record_audit(ev).ok());
  }
  // Empty path is rejected at configuration time.
  {
    phantomx::poi::AntiSybilConfig bad = cfg;
    bad.local_audit_path.clear();
    phantomx::poi::AntiSybilRegistry reg(bad);
    PHX_EXPECT(!reg.configure_local_audit().ok());
  }

  phantomx::poi::AntiSybilRegistry reg(cfg);
  PHX_EXPECT(reg.configure_local_audit().ok());
  for (int i = 0; i < 3; ++i) {
    phantomx::poi::AntiSybilAuditEvent ev;
    ev.ts = 100 + static_cast<std::uint64_t>(i);
    ev.context = "ctx"; ev.node_key = "n"; ev.decision = "reject";
    PHX_EXPECT(reg.record_audit(ev).ok());
  }

  // A fresh registry restores the snapshot, verifies the file, and continues it.
  phantomx::poi::AntiSybilRegistry reg2(cfg);
  PHX_EXPECT(reg2.restore_json(reg.snapshot_json()).ok());
  PHX_EXPECT(reg2.configure_local_audit().ok());
  phantomx::poi::AntiSybilAuditEvent ev4;
  ev4.ts = 200; ev4.context = "ctx2"; ev4.node_key = "n"; ev4.decision = "allow";
  PHX_EXPECT(reg2.record_audit(ev4).ok());

  auto read_file = [&chain_path]() {
    std::ifstream in(chain_path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  };
  auto write_file = [&chain_path](const std::string& content) {
    std::ofstream out(chain_path, std::ios::binary | std::ios::trunc);
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
  };

  const std::string good = read_file();
  PHX_EXPECT(!good.empty());

  // Tampered record: hash-chain verification fails.
  {
    std::string tampered = good;
    const std::string needle = "\"decision\":\"reject\"";
    const auto pos = tampered.find(needle);
    PHX_EXPECT(pos != std::string::npos);
    if (pos != std::string::npos) tampered.replace(pos, needle.size(), "\"decision\":\"allow\"");
    write_file(tampered);
    phantomx::poi::AntiSybilRegistry reg3(cfg);
    PHX_EXPECT(reg3.restore_json(reg2.snapshot_json()).ok());
    PHX_EXPECT(!reg3.configure_local_audit().ok());
  }
  // Truncated trailing record: rejected.
  {
    write_file(good.substr(0, good.size() - 5));
    phantomx::poi::AntiSybilRegistry reg4(cfg);
    PHX_EXPECT(reg4.restore_json(reg2.snapshot_json()).ok());
    PHX_EXPECT(!reg4.configure_local_audit().ok());
  }
  // Chain file that is valid but diverges from the registry snapshot: rejected.
  {
    write_file(good);
    phantomx::poi::AntiSybilRegistry reg5(cfg);
    PHX_EXPECT(!reg5.configure_local_audit().ok());
  }
  { std::error_code ec; fs::remove_all(tmp, ec); }
}

PHX_TEST(anti_sybil_asn_csv_offline_lookup_and_cap) {
  namespace fs = std::filesystem;
  const auto tmp = fs::temp_directory_path() / "phx_anti_sybil_asn";
  { std::error_code ec; fs::remove_all(tmp, ec); }
  fs::create_directories(tmp);
  const auto csv = (tmp / "asn.csv").string();
  {
    std::ofstream out(csv);
    out << "start_ip,end_ip,asn\n"
        << "10.0.0.0,10.0.255.255,64500\n"
        << "192.168.1.0,192.168.1.255,AS64501\n";
  }

  phantomx::poi::AntiSybilConfig cfg;
  cfg.asn_enabled = true;
  cfg.asn_db_path = csv;
  cfg.max_nodes_per_asn = 1;
  phantomx::poi::AntiSybilRegistry reg(cfg);
  PHX_EXPECT(reg.load_asn_db().ok());
  PHX_EXPECT(reg.asn_for_ip("10.0.3.4") == 64500u);
  PHX_EXPECT(reg.asn_for_ip("192.168.1.7:3000") == 64501u);
  PHX_EXPECT(reg.asn_for_ip("10.1.0.1") == 0u);
  PHX_EXPECT(reg.asn_for_ip("not-an-ip") == 0u);

  // Same ASN but different /24: the ASN cap still applies.
  phantomx::poi::SimpleParticipant a;
  a.node_key = "a"; a.operator_key = "op-a"; a.network_endpoint = "10.0.0.1:0"; a.registered_at = 1;
  PHX_EXPECT(reg.register_simple(a, 1).ok());
  phantomx::poi::SimpleParticipant b;
  b.node_key = "b"; b.operator_key = "op-b"; b.network_endpoint = "10.0.5.1:0"; b.registered_at = 1;
  PHX_EXPECT(!reg.register_simple(b, 1).ok());

  // Disabled: a missing path is ignored and lookups are unknown.
  phantomx::poi::AntiSybilConfig off;
  off.asn_enabled = false;
  off.asn_db_path = "/nonexistent/asn.csv";
  phantomx::poi::AntiSybilRegistry reg2(off);
  PHX_EXPECT(reg2.load_asn_db().ok());
  PHX_EXPECT(reg2.asn_for_ip("10.0.0.1") == 0u);

  // Enabled but missing file: fail closed.
  phantomx::poi::AntiSybilConfig missing = cfg;
  missing.asn_db_path = "/nonexistent/asn.csv";
  phantomx::poi::AntiSybilRegistry reg3(missing);
  PHX_EXPECT(!reg3.load_asn_db().ok());

  // Overlapping ranges are rejected.
  const auto overlap = (tmp / "overlap.csv").string();
  { std::ofstream out(overlap); out << "10.0.0.0,10.0.0.255,64500\n10.0.0.128,10.0.1.255,64501\n"; }
  phantomx::poi::AntiSybilConfig bad = cfg;
  bad.asn_db_path = overlap;
  phantomx::poi::AntiSybilRegistry reg4(bad);
  PHX_EXPECT(!reg4.load_asn_db().ok());

  { std::error_code ec; fs::remove_all(tmp, ec); }
}

PHX_TEST(anti_sybil_production_config_guard) {
  phantomx::poi::AntiSybilConfig cfg;
  // Defaults are not production-ready (identity requirements off).
  PHX_EXPECT(!phantomx::poi::validate_production_anti_sybil_config(cfg, true, false).ok());
  // Regtest is exempt.
  PHX_EXPECT(phantomx::poi::validate_production_anti_sybil_config(cfg, false, false).ok());

  cfg.require_verified_identity_remote = true;
  cfg.require_full_signed_identity_remote = true;
  // Missing wallet passphrase is rejected on production.
  PHX_EXPECT(!phantomx::poi::validate_production_anti_sybil_config(cfg, true, false).ok());
  PHX_EXPECT(phantomx::poi::validate_production_anti_sybil_config(cfg, true, true).ok());

  // Any disabled enforcement flag is rejected.
  cfg.enforce_endpoint_cap = false;
  PHX_EXPECT(!phantomx::poi::validate_production_anti_sybil_config(cfg, true, true).ok());
  cfg.enforce_endpoint_cap = true;

  // Audit sink, when enabled, needs complete TLS material.
  cfg.audit_sink_enabled = true;
  PHX_EXPECT(!phantomx::poi::validate_production_anti_sybil_config(cfg, true, true).ok());
  cfg.audit_sink_url = "https://audit.local";
  cfg.audit_sink_ca_file = "ca.pem";
  cfg.audit_sink_cert_file = "client.pem";
  cfg.audit_sink_key_file = "client.key";
  PHX_EXPECT(phantomx::poi::validate_production_anti_sybil_config(cfg, true, true).ok());
}

PHX_TEST(anti_sybil_audit_snapshot_tamper_rejected) {
  phantomx::poi::AntiSybilRegistry reg;
  phantomx::poi::AntiSybilAuditEvent ev;
  ev.ts = 100; ev.context = "ctx"; ev.node_key = "n"; ev.decision = "reject";
  reg.record_audit(ev);
  auto snap = reg.snapshot_json();
  auto pos = snap.find("\"decision\":\"reject\"");
  PHX_EXPECT(pos != std::string::npos);
  snap.replace(pos, std::string("\"decision\":\"reject\"").size(), "\"decision\":\"allow\"");
  phantomx::poi::AntiSybilRegistry reg2;
  auto r = reg2.restore_json(snap);
  PHX_EXPECT(!r.ok());
}

PHX_TEST(anti_sybil_snapshot_full_identity_roundtrip) {
  auto node = phantomx::crypto::generate_keypair(phantomx::crypto::KeyRole::kNodeIdentity);
  auto op = phantomx::crypto::generate_keypair(phantomx::crypto::KeyRole::kNodeIdentity);
  PHX_EXPECT(node.ok() && op.ok());
  auto id = make_identity(node.value(), op.value(), "PhantomX1w", "10.0.0.9:8742", 100);
  phantomx::poi::AntiSybilRegistry reg;
  PHX_EXPECT(reg.register_identity(id, 100).ok());

  const auto key = phantomx::to_hex(std::span<const std::uint8_t>(id.node_pubkey.data(), id.node_pubkey.size()));
  phantomx::poi::AntiSybilRegistry restored;
  PHX_EXPECT(restored.restore_json(reg.snapshot_json()).ok());
  PHX_EXPECT(restored.has_full_identity(key));
}

PHX_TEST(anti_sybil_existing_simple_participant_revalidates_caps) {
  phantomx::poi::AntiSybilConfig cfg;
  cfg.enforce_operator_cap = true;
  cfg.max_nodes_per_operator = 1;
  cfg.enforce_wallet_cap = true;
  cfg.max_nodes_per_wallet = 1;
  phantomx::poi::AntiSybilRegistry reg(cfg);

  phantomx::poi::SimpleParticipant first;
  first.node_key = "n1"; first.operator_key = "op1"; first.wallet_address = "w1";
  first.network_endpoint = "10.0.0.1:1000"; first.registered_at = 100;
  PHX_EXPECT(reg.register_simple(first, 100, false).ok());

  phantomx::poi::SimpleParticipant second;
  second.node_key = "n2"; second.operator_key = "op2"; second.wallet_address = "w2";
  second.network_endpoint = "10.0.1.1:1000"; second.registered_at = 100;
  PHX_EXPECT(reg.register_simple(second, 100, false).ok());

  first.operator_key = "op2";
  first.wallet_address = "w2";
  PHX_EXPECT(!reg.register_simple(first, 101, false).ok());

  first.operator_key = "op1";
  first.wallet_address = "w1";
  PHX_EXPECT(reg.register_simple(first, 101, false).ok());
}

PHX_TEST(anti_sybil_restore_tamper_is_atomic) {
  phantomx::poi::AntiSybilRegistry reg;
  phantomx::poi::SimpleParticipant original;
  original.node_key = "original"; original.operator_key = "op"; original.wallet_address = "w";
  original.network_endpoint = "10.0.0.1:1000"; original.registered_at = 100;
  PHX_EXPECT(reg.register_simple(original, 100, false).ok());
  phantomx::poi::AntiSybilAuditEvent ev;
  ev.ts = 100; ev.context = "ctx"; ev.node_key = "n"; ev.decision = "reject";
  reg.record_audit(ev);

  auto snap = reg.snapshot_json();
  snap.replace(snap.find("\"decision\":\"reject\""), std::string("\"decision\":\"reject\"").size(), "\"decision\":\"allow\"");

  phantomx::poi::AntiSybilRegistry target;
  phantomx::poi::SimpleParticipant existing;
  existing.node_key = "existing"; existing.operator_key = "op2"; existing.wallet_address = "w2";
  existing.network_endpoint = "10.0.1.1:1000"; existing.registered_at = 100;
  PHX_EXPECT(target.register_simple(existing, 100, false).ok());
  PHX_EXPECT(!target.restore_json(snap).ok());
  PHX_EXPECT(target.has_simple_key("existing"));
  PHX_EXPECT(!target.has_simple_key("original"));
}

PHX_TEST(anti_sybil_contribution_cap_rejection_is_atomic) {
  phantomx::poi::AntiSybilConfig cfg;
  cfg.enforce_contribution_caps = true;
  cfg.max_contribution_per_node = 5;
  cfg.max_contribution_per_operator = 100;
  cfg.max_contribution_per_wallet = 100;
  cfg.enforce_contribution_window = true;
  cfg.contribution_window_seconds = 60;
  cfg.max_contribution_per_window = 10;
  phantomx::poi::AntiSybilRegistry reg(cfg);

  phantomx::poi::SimpleParticipant participant;
  participant.node_key = "worker";
  participant.operator_key = "operator";
  participant.wallet_address = "wallet";
  participant.registered_at = 100;
  PHX_EXPECT(reg.register_simple(participant, 100, false).ok());

  PHX_EXPECT(!reg.record_contribution_by_key("worker", 6, 100).ok());
  PHX_EXPECT(reg.unsuspend_key("worker").ok());
  PHX_EXPECT(reg.record_contribution_by_key("worker", 5, 101).ok());
  PHX_EXPECT(!reg.record_contribution_by_key("worker", 1, 102).ok());
}

PHX_TEST(anti_sybil_ipv6_endpoint_prefix_groups_by_64) {
  using R = phantomx::poi::AntiSybilRegistry;
  // Same /64, whether bracketed with a port or given as a bare literal.
  PHX_EXPECT(R::endpoint_prefix("2001:db8:1:2::1:8742") ==
             R::endpoint_prefix("[2001:db8:1:2::abcd]:8742"));
  PHX_EXPECT(R::endpoint_prefix("2001:db8:1:2::1") ==
             R::endpoint_prefix("2001:db8:1:2:ffff:ffff:ffff:ffff"));
  // A different /64 must not collapse into the same bucket.
  PHX_EXPECT(R::endpoint_prefix("2001:db8:1:2::1") !=
             R::endpoint_prefix("2001:db8:1:3::1"));
  // IPv4-mapped IPv6 is grouped by the embedded IPv4 /24.
  PHX_EXPECT(R::endpoint_prefix("::ffff:192.0.2.10") == "192.0.2.0/24");
  PHX_EXPECT(R::endpoint_prefix("[::ffff:192.0.2.99]:8742") == "192.0.2.0/24");
  PHX_EXPECT(R::endpoint_prefix("10.1.2.3:8742") == "10.1.2.0/24");
  PHX_EXPECT(R::endpoint_prefix("[2001:db8::1]:8742") == "2001:0db8:0000:0000::/64");
}

PHX_TEST(anti_sybil_operator_wallet_ownership_proof) {
  auto node = phantomx::crypto::generate_keypair(phantomx::crypto::KeyRole::kNodeIdentity);
  auto op = phantomx::crypto::generate_keypair(phantomx::crypto::KeyRole::kNodeIdentity);
  auto wallet = phantomx::crypto::generate_keypair(phantomx::crypto::KeyRole::kWalletSigning);
  PHX_EXPECT(node.ok() && op.ok() && wallet.ok());
  auto id = make_identity(node.value(), op.value(), wallet_address_for(wallet.value().pub),
                          "2001:db8::1:8742", 100);

  auto proof = phantomx::poi::ownership_proof_template(id, wallet.value().pub);
  auto signed_proof = phantomx::poi::sign_ownership_proof(proof, op.value().sec, wallet.value().sec);
  PHX_EXPECT(signed_proof.ok());
  PHX_EXPECT(phantomx::poi::verify_ownership_proof(signed_proof.value()));
  PHX_EXPECT(phantomx::poi::ownership_proof_binds_identity(signed_proof.value(), id));
  PHX_EXPECT(phantomx::poi::ownership_proof_fresh(signed_proof.value(), 150));

  phantomx::poi::AntiSybilRegistry reg;
  PHX_EXPECT(reg.register_identity_with_ownership(id, signed_proof.value(), 100).ok());
  PHX_EXPECT(reg.has_operator_wallet_proof(node_key_hex(id)));

  // A plain identity registration must not claim ownership.
  auto node2 = phantomx::crypto::generate_keypair(phantomx::crypto::KeyRole::kNodeIdentity);
  PHX_EXPECT(node2.ok());
  auto id2 = make_identity(node2.value(), op.value(), wallet_address_for(wallet.value().pub),
                           "2001:db8::2:8742", 100);
  PHX_EXPECT(reg.register_identity(id2, 100).ok());
  PHX_EXPECT(!reg.has_operator_wallet_proof(node_key_hex(id2)));

  // Any network HRP is accepted when the address payload is the wallet key.
  auto node3 = phantomx::crypto::generate_keypair(phantomx::crypto::KeyRole::kNodeIdentity);
  PHX_EXPECT(node3.ok());
  auto custom_addr = phantomx::encode_phantomx_address("xphx", 0, wallet.value().pub.bytes);
  PHX_EXPECT(custom_addr.ok());
  auto id3 = make_identity(node3.value(), op.value(), custom_addr.value(),
                           "2001:db8::3:8742", 100);
  auto proof3 = phantomx::poi::ownership_proof_template(id3, wallet.value().pub);
  auto signed_proof3 = phantomx::poi::sign_ownership_proof(proof3, op.value().sec, wallet.value().sec);
  PHX_EXPECT(signed_proof3.ok());
  PHX_EXPECT(phantomx::poi::verify_ownership_proof(signed_proof3.value()));
}

PHX_TEST(anti_sybil_ownership_proof_tamper_and_binding_rejected) {
  auto node = phantomx::crypto::generate_keypair(phantomx::crypto::KeyRole::kNodeIdentity);
  auto op = phantomx::crypto::generate_keypair(phantomx::crypto::KeyRole::kNodeIdentity);
  auto wallet = phantomx::crypto::generate_keypair(phantomx::crypto::KeyRole::kWalletSigning);
  PHX_EXPECT(node.ok() && op.ok() && wallet.ok());
  auto id = make_identity(node.value(), op.value(), wallet_address_for(wallet.value().pub),
                          "10.0.0.20:8742", 100);
  auto proof = phantomx::poi::ownership_proof_template(id, wallet.value().pub);
  auto signed_proof = phantomx::poi::sign_ownership_proof(proof, op.value().sec, wallet.value().sec);
  PHX_EXPECT(signed_proof.ok());

  auto tampered = signed_proof.value();
  tampered.wallet_signature[0] ^= 0x01;
  PHX_EXPECT(!phantomx::poi::verify_ownership_proof(tampered));
  phantomx::poi::AntiSybilRegistry reg;
  PHX_EXPECT(!reg.register_identity_with_ownership(id, tampered, 100).ok());
  PHX_EXPECT(!reg.has_identity(id.node_pubkey));

  // A proof signed for a different nonce must not bind this identity.
  auto unbound = signed_proof.value();
  unbound.nonce[0] ^= 0xFF;
  PHX_EXPECT(!phantomx::poi::ownership_proof_binds_identity(unbound, id));
  PHX_EXPECT(!reg.register_identity_with_ownership(id, unbound, 100).ok());

  // The wallet address must be derived from the wallet public key.
  auto mismatched = phantomx::poi::ownership_proof_template(id, wallet.value().pub);
  mismatched.wallet_address = wallet_address_for(op.value().pub);
  auto mismatched_signed = phantomx::poi::sign_ownership_proof(
      mismatched, op.value().sec, wallet.value().sec);
  PHX_EXPECT(mismatched_signed.ok());
  PHX_EXPECT(!phantomx::poi::verify_ownership_proof(mismatched_signed.value()));
}

PHX_TEST(anti_sybil_ownership_proof_snapshot_roundtrip) {
  auto node = phantomx::crypto::generate_keypair(phantomx::crypto::KeyRole::kNodeIdentity);
  auto op = phantomx::crypto::generate_keypair(phantomx::crypto::KeyRole::kNodeIdentity);
  auto wallet = phantomx::crypto::generate_keypair(phantomx::crypto::KeyRole::kWalletSigning);
  PHX_EXPECT(node.ok() && op.ok() && wallet.ok());
  auto id = make_identity(node.value(), op.value(), wallet_address_for(wallet.value().pub),
                          "10.0.0.30:8742", 100);
  auto proof = phantomx::poi::ownership_proof_template(id, wallet.value().pub);
  auto signed_proof = phantomx::poi::sign_ownership_proof(proof, op.value().sec, wallet.value().sec);
  PHX_EXPECT(signed_proof.ok());

  phantomx::poi::AntiSybilRegistry reg;
  PHX_EXPECT(reg.register_identity_with_ownership(id, signed_proof.value(), 100).ok());
  phantomx::poi::AntiSybilRegistry restored;
  PHX_EXPECT(restored.restore_json(reg.snapshot_json()).ok());
  PHX_EXPECT(restored.has_operator_wallet_proof(node_key_hex(id)));
  const auto* rec = restored.find(id.node_pubkey);
  PHX_EXPECT(rec && rec->operator_proven && rec->wallet_proven);
}

int main() { return phantomx::test::run_all(); }
