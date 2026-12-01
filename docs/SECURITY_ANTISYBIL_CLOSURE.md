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
- `scripts/smoke-negative-regtest.sh`: PASS (wrong token, RPC down, admin denial, invalid config handling, anti-sybil challenge rejection, operator cap rejection, unsigned remote identity rejection, **mainnet auto-activate blocked by default**).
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
1. **Full cross-repo E2E (regtest/integration, ideally testnet staging):** worker → submit → attestation/certificate → finality → payout, with no block/finality regression and no fake verification. *Blocked on integrated E2E environment and full coordinator flow; smoke/connectivity E2E already passed.*
2. **`phantomx-security-services` real integration:** audit-sink/policy-authority/stake-verifier/pki-tools with real backends/keys/mTLS. *Blocked on external infra/credentials; must remain fail-closed and not in consensus path until integrated.*
3. **CI/contract coverage additional:** broader anti-sybil rejection matrix (wallet/endpoint window/collusion), RPC contract tests across repos, dedicated C++ unit test for mainnet auto-activate guard. *Partially covered by smoke-negative.*
4. **Production audit:** ensure no dev/unsigned/auto-activate on public; align POI master/env tokens across core/poi-pool/security-services.

## Production audit checklist
- [ ] `verifier.auto_activate=0` on public/mainnet (or explicit override understood and controlled).
- [ ] `PHANTOMX_ADMIN_TOKEN` strong, not reused as RPC token; role tokens separated.
- [ ] `PHANTOMX_VERIFIER_REG_TOKEN` set when required.
- [ ] `verification.require_verifier_attestation=true` and `verifier.eligibility_enforcement=true` on production as policy requires.
- [ ] `anti_sybil.require_verified_identity_remote=true`, `require_full_signed_identity_remote=true` on production.
- [ ] No `PHANTOMX_POI_ALLOW_UNSIGNED_IDENTITY=1` on public.
- [ ] `poi-pool` verification secrets/keys operator-managed, not defaults.
- [ ] `phantomx-security-services` endpoints authenticated/mTLS and fail-closed.