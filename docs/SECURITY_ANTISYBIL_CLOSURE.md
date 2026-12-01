# Anti-Sybil Closure Status (Core + Cross-Repo)

## Scope
This document tracks anti-sybil closure for PhantomX as a system: `phantomxd` (core), `poi-pool` (external coordinator), and `phantomx-security-services` (external security services).

## Core status (implemented / smoke-validated)
- Anti-sybil registry/enforcement active in core RPC write paths (pool register/submit/share/payout, PoI submit/attestation/session/measurement/heartbeat/start, identity/challenge paths).
- Caps/signals: operator/endpoint/wallet caps, endpoint window cap, contribution caps/window, collusion signals, audit events, challenge/identity requirements by config.
- Verifier embedded in `phantomxd`: real PoP challenge/sign/register, optional auto-activate (opt-in, admin token required, blocked by default on mainnet unless explicit override), heartbeat from real RPC state.
- `startpoi` identity claims signed by embedded verifier (anti-sybil identity compliance).
- No fake status: subsystem/verifier status comes from real service/RPC state; pool coordinator remains honest (`ledger_only` / `managed_external` supervision, not full in-daemon coordinator).

## Smoke / negative tests
- `scripts/smoke-unified-subsystems-regtest.sh`: PASS (subsystems, pool status, verifier PoP register, auto-activate, heartbeat).
- `scripts/smoke-negative-regtest.sh`: PASS (wrong token, RPC down, admin denial, invalid config handling, anti-sybil challenge rejection, operator cap rejection, unsigned remote identity rejection).
- `poi-pool` unit tests: PASS (`npm test` in `poi-pool`, mocked/unit coverage including PoP/finality/RPC protocol guards).

## Cross-repo E2E (current evidence)
- Regtest smoke E2E executed: `phantomxd` + `poi-pool` started together; `poi-pool` RPC health OK; probed RPC methods compatible (including `getblockchaininfo`, `getbestblockhash`, `getnetworkinfo`, `getfinalityinfo`, `getcheckpointstatus`, `getsubsystems`, `pool_service_status`, `verifier_service_status`, `getblockreward` named params). No RPC method/param/auth mismatch observed in probed set.
- **Not yet full closure:** full worker register/submit/certificate/finality/payout production flow and long-running regtest/integration evidence still required.

## Config / token audit (alignment)
- Core admin/role env: `PHANTOMX_ADMIN_TOKEN`, `PHANTOMX_OPERATOR_TOKEN`, `PHANTOMX_AUDITOR_TOKEN`; verifier reg token: `PHANTOMX_VERIFIER_REG_TOKEN`.
- `poi-pool` uses `PHANTOMX_ADMIN_TOKEN` / `verification.admin_token` for verifier activation/finality flows; compatible with core admin role token.
- Verifier auto-activate config: `verifier.auto_activate`, `verifier.admin_token`, `verifier.retry_interval_seconds`, `verifier.auto_activate_allow_mainnet` (default guard). Do not enable on public mainnet without strict controls.
- POI master: keep `verification.require_verifier_attestation`, `verifier.eligibility_enforcement`, and production policy flags aligned with deployment intent; dev/unsigned modes must not be used on public networks.

## phantomx-security-services (external)
- Status: **PARTIAL/BLOCKED** per its own docs. Services (audit-sink, policy-authority, stake-verifier, pki-tools) are external and **must not** be in consensus/block/tx/mempool/P2P paths.
- Fail-closed required for security-sensitive admission/PoI/payout operations when required verifiers unavailable.
- Real integration still needs: trusted key custody/HSM, TLS/mTLS deployment, real on-chain/indexer stake backend, PhantomX policy/stake integration, durable audit delivery, revocation/rotation workflows.

## Remaining to declare “closed”
1. Full cross-repo E2E (regtest/integration, ideally testnet staging): worker → submit → attestation/certificate → finality → payout, with no block/finality regression and no fake verification.
2. CI coverage: anti-sybil rejection matrix (caps/windows/collusion/identity/challenge), RPC contract tests across repos, mainnet auto-activate guard unit test.
3. Production config audit: ensure no dev/unsigned/auto-activate on public; align tokens and POI master across core/poi-pool/security-services.
4. Complete or formally gate external security-services dependencies (fail-closed) before claiming production-grade closure.