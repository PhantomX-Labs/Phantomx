# Anti-Sybil Closure Status (Core + Cross-Repo)

## Scope
This document tracks anti-sybil closure for PhantomX as a system: `phantomxd` (core), `poi-pool` (external coordinator), and `phantomx-security-services` (external security services).

## Core status (implemented / smoke-validated)
- Anti-sybil registry/enforcement active in core RPC write paths (pool register/submit/share/payout, PoI submit/attestation/session/measurement/heartbeat/start, identity/challenge paths).
- Anti-sybil persistence is fail-closed for security-sensitive mutations: a durable snapshot write failure is returned to the caller, and production startup refuses to continue if the persisted registry fails restore/integrity checks (the file is quarantined and startup stops).
- Caps/signals: operator/endpoint/wallet caps, endpoint window cap, contribution caps/window, collusion signals, audit events, challenge/identity requirements by config. Endpoint prefixes group IPv4 by `/24` and IPv6 (including IPv4-mapped) by `/64`.
- Verifier embedded in `phantomxd`: real PoP challenge/sign/register, optional auto-activate (opt-in, admin token required, blocked by default on mainnet unless explicit override), heartbeat from real RPC state.
- `startpoi` identity claims signed by embedded verifier (anti-sybil identity compliance).
- No fake status: subsystem/verifier status comes from real service/RPC state; pool coordinator remains honest (`ledger_only` / `managed_external` supervision, not full in-daemon coordinator).

## Smoke / negative / E2E tests (validated)
- `ctest --preset linux-gcc-debug`: **9/9 PASS**, including `poi_auto_activate_mainnet_guard`.
- `scripts/smoke-unified-subsystems-regtest.sh`: **PASS** (subsystems, pool status, verifier PoP register, auto-activate, heartbeat).
- `scripts/smoke-negative-regtest.sh`: **PASS** (wrong token, RPC down, admin denial, invalid config, anti-sybil challenge rejection, operator cap rejection, unsigned remote identity rejection, wallet cap rejection, endpoint prefix cap rejection, endpoint registration window cap rejection, collusion wallet-reuse rejection, mainnet auto-activate blocked by default).
- `scripts/smoke-rpc-contract.sh`: **PASS** (core RPC method contract used by integrations).
- `scripts/e2e-anti-sybil-regtest.sh`: **PASS** on regtest, including a rerun after the producer scheduling fix. Validated flow: daemon/subsystems up → verifier PoP registered + heartbeat real → worker register accepted → share submit accepted → dashboard/stats real → finality status real (no regression) → payout on unfinalized epoch **fail-closed** (no fake payout) → chain alive/regtest unchanged.
- `scripts/e2e-full-poi-regtest.sh`: **PASS**. Validated flow: subsystems → verifier PoP → worker register → share → verifier attestation → v2 certificate → PoI participant → pool session authorized → attested block → block attestation → **finality advanced** (`finalized_height=1`) → payout recorded and reflected in dashboard → chain height advanced.
- `scripts/e2e-anti-sybil-identity-regtest.sh`: **PASS**. A real Ed25519 `NodeIdentity` with operator/wallet ownership proof registered and verified by Core; exact registration retry was idempotent, a missing required ownership proof was rejected, and tampered identity/ownership signatures were rejected.
- `poi-pool` identity handoff test: **PASS**. Verified registration binds the Core-confirmed node key to one worker; capacity and share calls revalidate through Core; missing, mismatched, rejected, and unavailable identity proofs fail closed. The optional `ownership_*` proof fields are forwarded unchanged, and the policy can require them.
- `scripts/e2e-poi-pool-integration.sh`: **PASS** against `../poi-pool`. Latest run observed `MATURITY_100_CONFIRMATIONS_OK`, `COORDINATOR_PAYOUT_PAID_OK`, and `CHAIN_OK blocks=101`; validated flow includes coordinator finality, core finality, reward binding, and a real payout transaction.
- `poi-pool` unit tests: **PASS** (`npm test`, 22 files) - mocked/unit coverage including PoP/finality/RPC protocol guards.
- Linux CI runs unified/negative/RPC-contract/anti-sybil/full-PoI smoke scripts, with the cross-repo coordinator E2E available opt-in via `RUN_POOL_E2E=true`.

## Cross-repo E2E (current evidence)
- **Validated with available resources:** `scripts/e2e-full-poi-regtest.sh` covers the complete core path through finalized block and recorded payout.
- **Validated integrated coordinator flow:** `scripts/e2e-poi-pool-integration.sh` starts `phantomxd` + `poi-pool` together on regtest, builds a real coordinator certificate, submits it, finalizes the block through the coordinator, advances core finality, matures 100 real attested blocks, and observes a **real payout transaction** from the coordinator payout timer.
- **Producer interval race fixed:** RPC-produced attested blocks now update the shared last-produced timestamp, and the background producer observes it before applying its configured interval. This prevents an immediate un-attested automatic candidate from advancing the tip during maturity checks.
- **Cross-repo defect fixed during validation:** `poi-pool` replaced the shared `cfg.network` object without preserving `network`/`network_id`, so certificate helpers fell back to `mainnet` and produced a second, conflicting certificate for the same snapshot. `lib/coin_rpc.js` now preserves network identity, allowing the coordinator to reuse the canonical certificate.
- **Still not validated:** public testnet/mainnet deployment with external `phantomx-security-services` infrastructure.

## phantomx-security-services (external)
- Status: **PARTIAL/BLOCKED** (per its own docs). Services (audit-sink, policy-authority, stake-verifier, pki-tools) are external and **must not** be in consensus/block/tx/mempool/P2P paths.
- Fail-closed is required for security-sensitive admission/PoI/payout operations when required verifiers unavailable.
- Signed-policy enforcement is active in `poi-pool`: policy validity is checked at startup and admission, and operator, wallet, and endpoint-prefix registration caps are enforced. The remote pool-to-Core identity handoff is implemented: signed identities are registered/verified by Core, bound immutably to worker IDs, and revalidated for capacity changes and shares. Client-supplied identity flags are not trusted. This has local regtest/test coverage; cross-host policy retrieval over ZeroTier mTLS is now validated, but public testnet/mainnet deployment is not.
- Stake admission wiring is implemented in `poi-pool`: when `security_services.require_stake_verifier=true`, registration requires stake proof fields and calls the stake-verifier; non-authoritative/invalid/unavailable decisions fail closed. This is software-side wiring only - the stake-verifier backend remains non-authoritative until a real on-chain/escrow/indexer backend exists.
- Audit durability/delivery software is improved: `audit-sink` now fsyncs log/state, recovers acknowledged log records missing from state, truncates incomplete trailing writes, fails closed on corrupt state/log, and acknowledges exact duplicate last-event retries idempotently. `poi-pool` now has a durable local audit spool (`lib/security-audit.js`) that fsyncs events before acknowledging security-sensitive admission actions, retries with backoff, and can fail closed when `require_audit_sink=true`.
- PKCS#11 Ed25519 signing support is implemented in `policy-authority` and passed a local SoftHSM signing/publish test. This validates the software integration only, not a production HSM.
- Bearer-token authentication is now required by the policy-authority publish endpoint; production token provisioning and rotation are still operational requirements.
- Native mTLS support is implemented for all three Rust services and the `poi-pool` client. On 2026-12-02, strict-CA client handshakes succeeded on all three native service ports and configured Nginx proxies over ZeroTier; a client without a certificate was rejected, and `poi-pool` fetched and verified `anti-sybil-main` v1. This validates the current cross-host transport, not production CA operations or certificate lifecycle.
- Still blocked: production HSM/token provisioning and protected PIN delivery, managed mTLS certificate rotation/revocation/CRL or equivalent revocation propagation, authoritative on-chain/escrow/indexer stake backend and Core-side stake enforcement, PhantomX Core audit producer/delivery over mTLS, WORM/external immutable audit storage and operational retention, and public testnet/mainnet deployment. These require real external infrastructure and operational ownership; service health alone cannot close them.
- Separate-host deployment prepared: `phantomx-security-services/deploy/` (systemd units, env examples, WireGuard example topology, runbook) plus node/pool wiring in `deploy/security/` (`README.md`, `pool.security.yaml.example`). The current validation used ZeroTier; the security services remain on a dedicated host and only `poi-pool` calls them.
- Loopback wire-contract smoke **PASS** (`phantomx-security-services/scripts/smoke-loopback.sh`): health for all three services, unauthorized publish rejection, signed policy publish/fetch/verify, rollback/policy-id/expiry rejection, non-authoritative stake fail-closed, and audit hash-chain accept/reject paths. With `POOL_SRC` set, the real `poi-pool` client also passes (`POOL_CLIENT_CONTRACT_OK`). Security-services workspace tests pass, and the PKCS#11 signing path passed a SoftHSM-backed policy publish.
- Cross-host mTLS smoke **PASS** (2026-12-02): all three native endpoints and configured Nginx proxies returned HTTP 200 with CA and client-certificate verification; no-certificate access was rejected; the real pool client fetched and verified the signed policy.
- Cross-repo client compatibility fixed: `poi-pool` now accepts the Rust services' `{status:"ok",data:...,error:null}` envelope (and the legacy `{ok,result}` shape) and fails closed on service error envelopes.

## Config / token audit (alignment)
- Core admin/role env: `PHANTOMX_ADMIN_TOKEN`, `PHANTOMX_OPERATOR_TOKEN`, `PHANTOMX_AUDITOR_TOKEN`; verifier reg token: `PHANTOMX_VERIFIER_REG_TOKEN`.
- `poi-pool` uses `PHANTOMX_ADMIN_TOKEN` / `verification.admin_token` for verifier activation/finality flows; compatible with core admin role token.
- Verifier auto-activate: `verifier.auto_activate=1` is explicit opt-in, requires admin token, and is **blocked by default on mainnet** unless `verifier.auto_activate_allow_mainnet=true`.
- POI master: keep `verification.require_verifier_attestation`, `verifier.eligibility_enforcement`, and production policy flags aligned with deployment intent; dev/unsigned modes must not be used on public networks.

## Remaining blockers before declaring “fully closed in production”
1. **Public-network finalized E2E:** regtest and integrated-coordinator finalization/payout-paid paths now pass (`e2e-full-poi-regtest.sh`, `e2e-poi-pool-integration.sh`). Remaining work is repeating this on public testnet/mainnet with production keys and external services. *Regtest/integration evidence complete.*
2. **Real `phantomx-security-services` integration:** signed-policy caps and the Core-verified remote identity handoff are implemented and covered on regtest. `poi-pool` now has stake-verifier admission wiring and a durable audit spool/producer (fail-closed when required); `audit-sink` has improved durability/idempotency. The current cross-host mTLS handshake and pool policy fetch are validated. Production still needs an HSM/token provisioned for the new PKCS#11 signer, managed certificate rotation/revocation/CRL, an authoritative on-chain/escrow/indexer stake backend and Core-side enforcement, PhantomX Core audit delivery, WORM/external immutable audit storage, and retained ops evidence. *External infrastructure and operational ownership remain blockers; do not claim closure from service health alone.*
3. **Broader CI/contract matrix:** **closed.** Endpoint-prefix/window/collusion/wallet/operator rejection matrix covered by `smoke-negative-regtest.sh`; cross-repo RPC contract exercised by `e2e-poi-pool-integration.sh`; mainnet auto-activate guard covered by `poi_auto_activate_mainnet_guard` unit test.
4. **Production deployment audit:** verify public configs/tokens have no dev/unsigned/auto-activate; POI master/env aligned across core/poi-pool/security-services. *Not yet executed; checklist below remains open.*

## Production audit checklist
- [ ] `verifier.auto_activate=0` on public/mainnet (or explicit override understood and controlled).
- [ ] `PHANTOMX_ADMIN_TOKEN` strong, not reused as RPC token; role tokens separated.
- [ ] `PHANTOMX_VERIFIER_REG_TOKEN` set when required.
- [ ] `verification.require_verifier_attestation=true` and `verifier.eligibility_enforcement=true` on production as policy requires.
- [ ] `anti_sybil.require_verified_identity_remote=true`, `require_full_signed_identity_remote=true` on production.
- [ ] `anti_sybil.require_operator_wallet_proof=true` where operator/wallet ownership is part of the production admission policy.
- [ ] No `PHANTOMX_POI_ALLOW_UNSIGNED_IDENTITY=1` on public.
- [ ] `poi-pool` verification secrets/keys operator-managed, not defaults.
- [ ] `phantomx-security-services` endpoints authenticated/mTLS and fail-closed.