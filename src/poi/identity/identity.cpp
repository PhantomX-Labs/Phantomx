#include "phantomx/poi/identity/identity.hpp"

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>
#include <vector>

#include "phantomx/common/serialization.hpp"
#include "phantomx/primitives/bech32m.hpp"

namespace phantomx::poi {
namespace {
std::vector<std::uint8_t> identity_preimage(const NodeIdentity& id) {
  BinaryWriter w;
  w.write_u64(id.version);
  w.write_bytes(std::span<const std::uint8_t>(id.node_pubkey.data(), id.node_pubkey.size()));
  w.write_bytes(std::span<const std::uint8_t>(id.operator_pubkey.data(), id.operator_pubkey.size()));
  w.write_bytes(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(id.wallet_address.data()), id.wallet_address.size()));
  w.write_bytes(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(id.network_endpoint.data()), id.network_endpoint.size()));
  w.write_u64(id.registered_at);
  w.write_u64(id.expires_at);
  w.write_bytes(std::span<const std::uint8_t>(id.registration_nonce.data(), id.registration_nonce.size()));
  return w.take();
}

std::vector<std::uint8_t> ownership_preimage(const OwnershipProof& proof) {
  BinaryWriter w;
  w.write_u64(proof.version);
  w.write_bytes(std::span<const std::uint8_t>(proof.node_pubkey.data(), proof.node_pubkey.size()));
  w.write_bytes(std::span<const std::uint8_t>(proof.operator_pubkey.data(), proof.operator_pubkey.size()));
  w.write_bytes(std::span<const std::uint8_t>(proof.wallet_pubkey.data(), proof.wallet_pubkey.size()));
  w.write_bytes(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(proof.wallet_address.data()), proof.wallet_address.size()));
  w.write_u64(proof.issued_at);
  w.write_u64(proof.expires_at);
  w.write_bytes(std::span<const std::uint8_t>(proof.nonce.data(), proof.nonce.size()));
  return w.take();
}

Hash256Bytes ownership_digest(const char* domain, const OwnershipProof& proof) {
  const auto pre = ownership_preimage(proof);
  std::vector<std::uint8_t> msg(domain, domain + std::char_traits<char>::length(domain));
  msg.insert(msg.end(), pre.begin(), pre.end());
  return sha256d(msg);
}

bool wallet_address_binds_pubkey(const std::string& address, const std::array<std::uint8_t, 32>& pubkey) {
  // Accept a canonical PhantomX address (any network HRP, version 0) whose
  // 32-byte payload is the wallet public key, or the raw 64-char hex public
  // key. The HRP only labels the network; the key binding is what matters.
  auto decoded = bech32m_decode(address);
  if (decoded.ok()) {
    const auto& data5 = decoded.value().second;
    if (!data5.empty() && data5.front() == 0) {
      std::vector<std::uint8_t> payload5(data5.begin() + 1, data5.end());
      auto payload = convert_bits(payload5, 5, 8, false);
      if (payload.size() == 32 && std::equal(payload.begin(), payload.end(), pubkey.begin())) {
        return true;
      }
    }
  }
  std::string lower;
  lower.reserve(address.size());
  for (const char ch : address) lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
  return lower == to_hex(std::span<const std::uint8_t>(pubkey.data(), pubkey.size()));
}
}  // namespace

std::vector<std::uint8_t> serialize_identity(const NodeIdentity& id) {
  auto pre = identity_preimage(id);
  BinaryWriter w;
  w.write_bytes(pre);
  w.write_bytes(std::span<const std::uint8_t>(id.signature.data(), id.signature.size()));
  return w.take();
}

Hash256Bytes identity_hash(const NodeIdentity& id) {
  auto pre = identity_preimage(id);
  const std::string domain = "PHX/poi/identity/v1";
  std::vector<std::uint8_t> msg(domain.begin(), domain.end());
  msg.insert(msg.end(), pre.begin(), pre.end());
  return sha256d(msg);
}

Result<NodeIdentity> sign_identity(NodeIdentity id, const crypto::SecretKey& node_secret) {
  const auto h = identity_hash(id);
  auto sig = crypto::sign(std::span<const std::uint8_t>(h.data(), h.size()), node_secret);
  if (!sig.ok()) return sig.error();
  id.signature = sig.value().bytes;
  return id;
}

bool verify_identity(const NodeIdentity& id) {
  const auto h = identity_hash(id);
  crypto::PublicKey pk{}; pk.bytes = id.node_pubkey;
  crypto::Signature sig{}; sig.bytes = id.signature;
  return crypto::verify(std::span<const std::uint8_t>(h.data(), h.size()), sig, pk);
}

bool identity_fresh(const NodeIdentity& id, std::uint64_t now, std::uint64_t max_age_seconds) {
  if (id.registered_at > now) return false;
  if (id.expires_at != 0 && now > id.expires_at) return false;
  return (now - id.registered_at) <= max_age_seconds;
}

OwnershipProof ownership_proof_template(const NodeIdentity& id, const crypto::PublicKey& wallet_pubkey) {
  OwnershipProof proof;
  proof.node_pubkey = id.node_pubkey;
  proof.operator_pubkey = id.operator_pubkey;
  proof.wallet_pubkey = wallet_pubkey.bytes;
  proof.wallet_address = id.wallet_address;
  proof.nonce = id.registration_nonce;
  proof.issued_at = id.registered_at;
  proof.expires_at = id.expires_at;
  proof.version = 1;
  return proof;
}

std::vector<std::uint8_t> serialize_ownership_proof(const OwnershipProof& proof) {
  auto pre = ownership_preimage(proof);
  BinaryWriter w;
  w.write_bytes(pre);
  w.write_bytes(std::span<const std::uint8_t>(proof.operator_signature.data(), proof.operator_signature.size()));
  w.write_bytes(std::span<const std::uint8_t>(proof.wallet_signature.data(), proof.wallet_signature.size()));
  return w.take();
}

Hash256Bytes ownership_operator_hash(const OwnershipProof& proof) {
  return ownership_digest("PHX/poi/ownership/operator/v1", proof);
}

Hash256Bytes ownership_wallet_hash(const OwnershipProof& proof) {
  return ownership_digest("PHX/poi/ownership/wallet/v1", proof);
}

std::string ownership_operator_message(const OwnershipProof& proof) {
  const auto h = ownership_operator_hash(proof);
  return to_hex(std::span<const std::uint8_t>(h.data(), h.size()));
}

std::string ownership_wallet_message(const OwnershipProof& proof) {
  const auto h = ownership_wallet_hash(proof);
  return to_hex(std::span<const std::uint8_t>(h.data(), h.size()));
}

Result<OwnershipProof> sign_ownership_proof(OwnershipProof proof, const crypto::SecretKey& operator_secret,
                                            const crypto::SecretKey& wallet_secret) {
  const auto op_hash = ownership_operator_hash(proof);
  auto op_sig = crypto::sign(std::span<const std::uint8_t>(op_hash.data(), op_hash.size()), operator_secret);
  if (!op_sig.ok()) return op_sig.error();
  const auto wallet_hash = ownership_wallet_hash(proof);
  auto wallet_sig = crypto::sign(std::span<const std::uint8_t>(wallet_hash.data(), wallet_hash.size()), wallet_secret);
  if (!wallet_sig.ok()) return wallet_sig.error();
  proof.operator_signature = op_sig.value().bytes;
  proof.wallet_signature = wallet_sig.value().bytes;
  return proof;
}

bool verify_ownership_proof(const OwnershipProof& proof) {
  if (proof.version != 1) return false;
  if (proof.expires_at <= proof.issued_at) return false;
  if (!wallet_address_binds_pubkey(proof.wallet_address, proof.wallet_pubkey)) return false;

  const auto op_hash = ownership_operator_hash(proof);
  crypto::PublicKey op_pk{}; op_pk.bytes = proof.operator_pubkey;
  crypto::Signature op_sig{}; op_sig.bytes = proof.operator_signature;
  if (!crypto::verify(std::span<const std::uint8_t>(op_hash.data(), op_hash.size()), op_sig, op_pk)) return false;

  const auto wallet_hash = ownership_wallet_hash(proof);
  crypto::PublicKey wallet_pk{}; wallet_pk.bytes = proof.wallet_pubkey;
  crypto::Signature wallet_sig{}; wallet_sig.bytes = proof.wallet_signature;
  return crypto::verify(std::span<const std::uint8_t>(wallet_hash.data(), wallet_hash.size()), wallet_sig, wallet_pk);
}

bool ownership_proof_fresh(const OwnershipProof& proof, std::uint64_t now) {
  if (proof.issued_at > now) return false;
  if (proof.expires_at == 0 || now > proof.expires_at) return false;
  return true;
}

bool ownership_proof_binds_identity(const OwnershipProof& proof, const NodeIdentity& id) {
  return proof.node_pubkey == id.node_pubkey &&
         proof.operator_pubkey == id.operator_pubkey &&
         proof.wallet_address == id.wallet_address &&
         proof.nonce == id.registration_nonce &&
         proof.issued_at == id.registered_at &&
         proof.expires_at == id.expires_at;
}

std::vector<std::uint8_t> serialize_rotation(const IdentityRotation& r) {
  BinaryWriter w;
  w.write_bytes(std::span<const std::uint8_t>(r.old_node_pubkey.data(), r.old_node_pubkey.size()));
  w.write_bytes(std::span<const std::uint8_t>(r.new_node_pubkey.data(), r.new_node_pubkey.size()));
  w.write_u64(r.rotated_at);
  w.write_bytes(std::span<const std::uint8_t>(r.nonce.data(), r.nonce.size()));
  w.write_bytes(std::span<const std::uint8_t>(r.signature_by_old.data(), r.signature_by_old.size()));
  w.write_bytes(std::span<const std::uint8_t>(r.signature_by_new.data(), r.signature_by_new.size()));
  return w.take();
}

Hash256Bytes rotation_hash(const IdentityRotation& r) {
  BinaryWriter w;
  w.write_bytes(std::span<const std::uint8_t>(r.old_node_pubkey.data(), r.old_node_pubkey.size()));
  w.write_bytes(std::span<const std::uint8_t>(r.new_node_pubkey.data(), r.new_node_pubkey.size()));
  w.write_u64(r.rotated_at);
  w.write_bytes(std::span<const std::uint8_t>(r.nonce.data(), r.nonce.size()));
  auto bytes = w.take();
  const std::string domain = "PHX/poi/identity-rotation/v1";
  std::vector<std::uint8_t> msg(domain.begin(), domain.end());
  msg.insert(msg.end(), bytes.begin(), bytes.end());
  return sha256d(msg);
}

Result<IdentityRotation> sign_rotation(IdentityRotation r, const crypto::SecretKey& old_secret,
                                       const crypto::SecretKey& new_secret) {
  const auto h = rotation_hash(r);
  auto s1 = crypto::sign(std::span<const std::uint8_t>(h.data(), h.size()), old_secret);
  if (!s1.ok()) return s1.error();
  auto s2 = crypto::sign(std::span<const std::uint8_t>(h.data(), h.size()), new_secret);
  if (!s2.ok()) return s2.error();
  r.signature_by_old = s1.value().bytes;
  r.signature_by_new = s2.value().bytes;
  return r;
}

bool verify_rotation(const IdentityRotation& r) {
  const auto h = rotation_hash(r);
  crypto::PublicKey old_pk{}; old_pk.bytes = r.old_node_pubkey;
  crypto::PublicKey new_pk{}; new_pk.bytes = r.new_node_pubkey;
  crypto::Signature s1{}; s1.bytes = r.signature_by_old;
  crypto::Signature s2{}; s2.bytes = r.signature_by_new;
  const auto msg = std::span<const std::uint8_t>(h.data(), h.size());
  return crypto::verify(msg, s1, old_pk) && crypto::verify(msg, s2, new_pk);
}

}  // namespace phantomx::poi
