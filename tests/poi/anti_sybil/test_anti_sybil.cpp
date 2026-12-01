#include <array>
#include <string>
#include <vector>

#include "../../test_framework.hpp"
#include "phantomx/common/crypto.hpp"
#include "phantomx/poi/anti_sybil/anti_sybil.hpp"
#include "phantomx/poi/challenge/challenge.hpp"
#include "phantomx/poi/evidence/evidence.hpp"
#include "phantomx/poi/identity/identity.hpp"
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
  for (int i = 0; i < 3; ++i) {
    phantomx::poi::AntiSybilAuditEvent ev;
    ev.ts = 100 + i;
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

int main() { return phantomx::test::run_all(); }
