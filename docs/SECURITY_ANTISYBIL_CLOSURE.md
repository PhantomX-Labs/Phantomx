# Anti-Sybil Closure Status (Core + Cross-Repo)

## Scope
This document tracks anti-sybil closure for PhantomX as a system: `phantomxd` (core), `poi-pool` (external coordinator), and `phantomx-security-services` (external security services).

## Core status (implemented / smoke-validated)
- Anti-sybil registry/enforcement active in core RPC write paths (pool register/submit/share/payout, PoI submit/attestation/session/measurement/heartbeat/start, identity/challenge paths).
- Caps/signals: operator/endpoint/wallet caps, endpoint window cap, contribution caps/window, collusion signals, audit events, challenge/identity requirements by config.
- Verifier embedded in `phantomxd`: real PoP challenge/sign/register, optional auto-activate (opt-in, admin token required, blocked by default on mainnet unless explicit override), heartbeat from real RPC state.
- `startpoi` identity claims signed by embedded verifier (anti-sybil identity compliance).
- No fake status: subsystem/verifier status comes from real service/RPC state; pool coordinator remains honest (`ledger_only` / `managed_external` supervision, not full in-daemon coordinator).

## Smoke / negative / E2E tests (validated)
- `ctest --preset linux-gcc-debug`: **9/9 PASS**, including `poi_auto_activate_mainnet_guard`.
- `scripts/smoke-unified-subsystems-regtest.sh`: **PASS** (subsystems, pool status, verifier PoP register, auto-activate, heartbeat).
- `scripts/smoke-negative-regtest.sh`: **PASS** (wrong token, RPC down, admin denial, invalid config, anti-sybil challenge rejection, operator cap rejection, unsigned remote identity rejection, wallet cap rejection, endpoint prefix cap rejection, endpoint registration window cap rejection, collusion wallet-reuse rejection, mainnet auto-activate blocked by default).
- `scripts/smoke-rpc-contract.sh`: **PASS** (core RPC method contract used by integrations).
- `scripts/e2e-anti-sybil-regtest.sh`: **PASS** on regtest with available resources. Validated flow: daemon/subsystems up → verifier PoP registered + heartbeat real → worker register accepted → share submit accepted → dashboard/stats real → finality status real (no regression) → payout on unfinalized epoch **fail-closed** (no fake payout) → chain alive/regtest unchanged.
- `scripts/e2e-full-poi-regtest.sh`: **PASS**. Validated flow: subsystems → verifier PoP → worker register → share → verifier attestation → v2 certificate → PoI participant → pool session authorized → attested block → block attestation → **finality advanced** (`finalized_height=1`) → payout recorded and reflected in dashboard → chain height advanced.
- `scripts/e2e-poi-pool-integration.sh`: **PASS** against `../poi-pool`. Validated flow: coordinator worker register → core register → coordinator certificate → share submit → participant/session authorized → attested block → coordinator certificate submit → **coordinator finality finalized** → core finality match → reward binding → 100 real attested maturity blocks → payout recorded → **real coordinator payout transaction sent** (paid `txid` observed) → chain at height 101.
- `poi-pool` unit tests: **PASS** (`npm test`, 22 files) - mocked/unit coverage including PoP/finality/RPC protocol guards.
- Linux CI runs unified/negative/RPC-contract/anti-sybil/full-PoI smoke scripts, with the cross-repo coordinator E2E available opt-in via `RUN_POOL_E2E=true`.

## Cross-repo E2E (current evidence)
- **Validated with available resources:** `scripts/e2e-full-poi-regtest.sh` covers the complete core path through finalized block and recorded payout.
- **Validated integrated coordinator flow:** `scripts/e2e-poi-pool-integration.sh` starts `phantomxd` + `poi-pool` together on regtest, builds a real coordinator certificate, submits it, finalizes the block through the coordinator, advances core finality, matures 100 real attested blocks, and observes a **real payout transaction** from the coordinator payout timer.
- **Cross-repo defect fixed during validation:** `poi-pool` replaced the shared `cfg.network` object without preserving `network`/`network_id`, so certificate helpers fell back to `mainnet` and produced a second, conflicting certificate for the same snapshot. `lib/coin_rpc.js` now preserves network identity, allowing the coordinator to reuse the canonical certificate.
- **Still not validated:** public testnet/mainnet deployment with external `phantomx-security-services` infrastructure.

## phantomx-security-services (external)
- Status: **PARTIAL/BLOCKED** (per its own docs). Services (audit-sink, policy-authority, stake-verifier, pki-tools) are external and **must not** be in consensus/block/tx/mempool/P2P paths.
- Fail-closed is required for security-sensitive admission/PoI/payout operations when required verifiers unavailable.
- Real integration still needed: trusted key custody/HSM, TLS/mTLS deployment, real on-chain/indexer stake backend, PhantomX policy/stake integration, durable audit delivery, revocation/rotation workflows. **Cannot be validated in this sandbox without external infra/credentials.**
- Separate-host deployment prepared: `phantomx-security-services/deploy/` (systemd units, env examples, WireGuard topology, runbook) plus node/pool wiring in `deploy/security/` (`README.md`, `pool.security.yaml.example`). The security services stay on a dedicated host; only `poi-pool` calls them over WireGuard.
- Loopback wire-contract smoke **PASS** (`phantomx-security-services/scripts/smoke-loopback.sh`): health for all three services, signed policy publish/fetch/verify, rollback/policy-id/expiry rejection, non-authoritative stake fail-closed, and audit hash-chain accept/reject paths. With `POOL_SRC` set, the real `poi-pool` client also passes (`POOL_CLIENT_CONTRACT_OK`).
- Cross-repo client compatibility fixed: `poi-pool` now accepts the Rust services' `{status:"ok",data:...,error:null}` envelope (and the legacy `{ok,result}` shape) and fails closed on service error envelopes.

## Config / token audit (alignment)
- Core admin/role env: `PHANTOMX_ADMIN_TOKEN`, `PHANTOMX_OPERATOR_TOKEN`, `PHANTOMX_AUDITOR_TOKEN`; verifier reg token: `PHANTOMX_VERIFIER_REG_TOKEN`.
- `poi-pool` uses `PHANTOMX_ADMIN_TOKEN` / `verification.admin_token` for verifier activation/finality flows; compatible with core admin role token.
- Verifier auto-activate: `verifier.auto_activate=1` is explicit opt-in, requires admin token, and is **blocked by default on mainnet** unless `verifier.auto_activate_allow_mainnet=true`.
- POI master: keep `verification.require_verifier_attestation`, `verifier.eligibility_enforcement`, and production policy flags aligned with deployment intent; dev/unsigned modes must not be used on public networks.

## Remaining blockers before declaring “fully closed in production”
1. **Public-network finalized E2E:** regtest and integrated-coordinator finalization/payout-paid paths now pass (`e2e-full-poi-regtest.sh`, `e2e-poi-pool-integration.sh`). Remaining work is repeating this on public testnet/mainnet with production keys and external services. *Regtest/integration evidence complete.*
2. **Real `phantomx-security-services` integration:** separate-host deployment runbook and loopback wire-contract smoke are ready and passing, but production still needs trusted key custody/HSM, TLS/mTLS, a real authoritative stake backend, and durable audit delivery. *External infra/credentials blocker; do not claim closure from running the services alone.*
3. **Broader CI/contract matrix:** **closed.** Endpoint-prefix/window/collusion/wallet/operator rejection matrix covered by `smoke-negative-regtest.sh`; cross-repo RPC contract exercised by `e2e-poi-pool-integration.sh`; mainnet auto-activate guard covered by `poi_auto_activate_mainnet_guard` unit test.
4. **Production deployment audit:** verify public configs/tokens have no dev/unsigned/auto-activate; POI master/env aligned across core/poi-pool/security-services. *Not yet executed; checklist below remains open.*

## Production audit checklist
- [ ] `verifier.auto_activate=0` on public/mainnet (or explicit override understood and controlled).
- [ ] `PHANTOMX_ADMIN_TOKEN` strong, not reused as RPC token; role tokens separated.
- [ ] `PHANTOMX_VERIFIER_REG_TOKEN` set when required.
- [ ] `verification.require_verifier_attestation=true` and `verifier.eligibility_enforcement=true` on production as policy requires.
- [ ] `anti_sybil.require_verified_identity_remote=true`, `require_full_signed_identity_remote=true` on production.
- [ ] No `PHANTOMX_POI_ALLOW_UNSIGNED_IDENTITY=1` on public.
- [ ] `poi-pool` verification secrets/keys operator-managed, not defaults.
- [ ] `phantomx-security-services` endpoints authenticated/mTLS and fail-closed.