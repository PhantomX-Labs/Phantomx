# PhantomX Anti-Sybil

> **NOTE (retired standalone consensus path):** PhantomX block finality uses a BFT finalization stamp for pool-authorized candidates backed by verifier attestation. Older standalone PoI+Verifier wording in this document is historical and must not be used to reintroduce that path.


## Scope

This module provides identity and anti-Sybil foundation for PoI. It is **not** a claim of perfect Sybil resistance. PoI alone is not Sybil-resistant; final Sybil resistance depends on identity policy, verifier/PoI+Verifier rules, economic costs, evidence verification, and operational monitoring.

## Core Rules

- **IP is not sole identity.** Endpoint/network prefix is only a diversity signal.
- **Operator identity is separate from wallet address.** Node registration binds node key, operator key, and wallet address as distinct fields.
- **No self-reported final proof.** Evidence must have independent verifier attestations.
- **Evidence freshness required.** Stale evidence/identity is rejected by policy.

## Implemented Features

| Feature | Implementation | Notes |
|---|---|---|
| Node registration | `AntiSybilRegistry::register_identity` | Verifies signed identity, freshness, duplicate, operator cap |
| Identity key | `NodeIdentity.node_pubkey` (Ed25519) | Node key signs identity |
| Signed identity | `sign_identity` / `verify_identity` | Domain-separated hash `PHX/poi/identity/v1` |
| Operator/wallet ownership proof | `OwnershipProof`, `sign_ownership_proof`, `verify_ownership_proof` | Operator and wallet keys co-sign the same identity commitment with domain separation; wallet key must derive `wallet_address` |
| Stake ownership binding | `AntiSybilRegistry::verify_stake_bind_proof` | Optional policy gate; verifies the stake-owner key controls the committed script and signs the configured chain/network, outpoint, and matching node key; rejects future-issued or expired proofs |
| Pool identity handoff | `anti_sybil_register_identity` / `anti_sybil_verify_identity` / `anti_sybil_prove_ownership` | The pool sends the complete signed identity to Core and stores only its verified node-key binding per worker |
| Challenge nonce | `registration_nonce`, PoI challenge nonce registry | Replay prevention |
| Identity rotation | `IdentityRotation`, `sign_rotation`, `verify_rotation`, `rotate_identity` | Requires old+new key signatures and new signed identity |
| Duplicate detection | Registry duplicate node pubkey rejection | Also wallet/operator/endpoint signals |
| Suspicious activity detection | `AntiSybilAssessment.signals`/risk score | Heuristic, not perfect |
| Network diversity signals | Endpoint prefix counts | IPv4 is grouped by `/24`, IPv6 (including IPv4-mapped) by `/64`; signal only, not identity |
| Collusion analysis | `detect_collusion_signals` | Operator cluster, endpoint cluster, wallet reuse heuristics |
| Contribution caps | `max_nodes_per_operator`, `max_contribution_per_operator/node` | Policy-configurable caps; failed contribution checks do not advance counters/windows, and RPC admission fails closed |
| Evidence freshness | `identity_fresh`, `evidence_fresh` | Timestamp/age checks |

## Threat Model

| Threat | Foundation handling | Residual risk |
|---|---|---|
| VPS farms | Operator node cap, endpoint diversity signal, contribution caps | Operator can distribute across operators/ASNs/endpoints |
| Many identities one operator | Operator pubkey cap, collusion operator cluster signal | Fake/operator key splitting possible |
| Fake bandwidth | Verifier-measured challenge-response, independent attestations, no self-report final | Colluding verifiers or compromised measurement path |
| Fake uptime | Signed heartbeat/evidence windows, independent attestations, freshness | Collusion or forged verifier keys |
| Replay | Nonce registry, challenge nonce, evidence hash binding | Poor nonce TTL/persistence outside scope |
| Verifier collusion | Independent attestation requirement, collusion signals, diversity policy needed | Requires quorum/governance/slashing layer |
| Pool collusion | Operator/pool separation, anti-self-verify policy required at consensus/runtime | Economic collusion remains possible |
| Sybil networks | Heuristics + caps + attestations + freshness | No perfect Sybil resistance |
| Compromised identity | Identity rotation with old+new signatures, expiry/freshness | Compromise before rotation, key theft |

## Pool identity handoff

When a signed anti-sybil policy requires verified remote identities, `poi-pool`
requires a `node_identity` object on worker registration, capacity updates, and
share submissions. It does not trust client-provided `verified_identity` or
`identity_pubkey_hex` flags. Registration is forwarded to Core's
`anti_sybil_register_identity`; later requests are checked against the exact
registered identity by `anti_sybil_verify_identity`. Core requires a valid
Ed25519 signature, an unexpired fresh identity, and an active registry record.
Exact registration retries are idempotent; a different identity for an already
registered node key is rejected.

The pool binds the verified node public key to the worker ID in its database and
will not allow that binding to change or be reused by another worker. The
operator ID and wallet used for pool policy counts come from the signed
identity; conflicting request values are rejected. Endpoint-prefix policy uses
the client IP observed by the pool, not the endpoint string claimed by a
client. Core RPC failures and identity mismatches fail closed.

The `node_identity` request object contains `node_pubkey_hex`,
`operator_pubkey_hex`, `wallet_address`, `network_endpoint`, `registered_at`,
`expires_at`, `version`, `nonce_hex`, and `signature_hex`. Timestamps are Unix
seconds; the current version is `1`. The signature uses the existing
`PHX/poi/identity/v1` identity encoding. Private keys never go to the pool.

### Operator/wallet ownership proof

The node signature only proves that the node key signed the identity. It does
not prove that the operator key or wallet key belongs to the same owner. When
`anti_sybil.require_operator_wallet_proof=1` (or the equivalent pool policy
flag `anti_sybil.require_operator_wallet_proof`), registration also requires a
challenge-response over the identity commitment:

- The challenge is `NodeIdentity.registration_nonce`; the validity window is
  the identity's `registered_at`/`expires_at`.
- The operator key signs `PHX/poi/ownership/operator/v1` plus the ownership
  preimage; the wallet key signs `PHX/poi/ownership/wallet/v1` plus the same
  preimage. Both use the same SHA-256d construction as identity signatures.
- The wallet public key must derive `wallet_address` (a canonical PhantomX
  bech32m address for any network HRP, or the raw 64-char public key hex).
- The proof must bind `node_pubkey`, `operator_pubkey`, `wallet_address`,
  nonce, and both timestamps to the registered identity.

Because Core RPC parameters are flat strings, the proof travels as
`ownership_wallet_pubkey_hex`, `ownership_operator_signature_hex`, and
`ownership_wallet_signature_hex` alongside the flat identity fields. The proof
is optional unless the policy flag is enabled; if supplied, an invalid proof is
rejected. `anti_sybil_prove_ownership` can attach or refresh a proof for an
already registered identity. Provenance (`operator_proven`, `wallet_proven`) is
persisted in the anti-sybil snapshot and reported by
`getantisibylstatus`.

The regtest regression `scripts/e2e-anti-sybil-contribution-cap-regtest.sh`
checks that an over-cap share is rejected and is not added to the pool ledger.
`scripts/e2e-anti-sybil-identity-regtest.sh` covers signed identity
registration, ownership-proof requirement/tamper rejection, idempotent replay,
and the live pool handoff. The `phantomx.poi.anti_sybil` unit target also checks
stake-binding proof acceptance, node-key mismatch rejection, and future-issued
proof rejection.

## Limitations

- Heuristic signals can produce false positives/negatives.
- Endpoint prefix is a weak signal and must not be used as sole identity.
- Collusion detection requires off-chain/runtime telemetry and governance policy for enforcement.
- No hardware attestation, no personhood proof, and no perfect uniqueness guarantee.
- Contribution caps and thresholds are policy parameters and must be versioned/audited before consensus use.

## Files

- `include/phantomx/poi/identity/identity.hpp`
- `src/poi/identity/identity.cpp`
- `include/phantomx/poi/anti_sybil/anti_sybil.hpp`
- `src/poi/anti_sybil/anti_sybil.cpp`
- `tests/poi/anti_sybil/test_anti_sybil.cpp`