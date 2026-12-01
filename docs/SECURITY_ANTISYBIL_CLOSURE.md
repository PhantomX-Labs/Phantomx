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
- `ctest --test-dir build --output-on-failure -j4`: **9/9 PASS**.
- `scripts/smoke-unified-subsystems-regtest.sh`: **PASS** (subsystems, pool status, verifier PoP register, auto-activate, heartbeat).
- `scripts/smoke-negative-regtest.sh`: **PASS** (wrong token, RPC down, admin denial, invalid config, anti-sybil challenge rejection, operator cap rejection, unsigned remote identity rejection, wallet cap rejection, mainnet auto-activate blocked by default).
- `scripts/smoke-rpc-contract.sh`: **PASS** (core RPC method contract used by integrations).
- `scripts/e2e-anti-sybil-regtest.sh`: **PASS** on regtest with available resources. Validated flow: daemon/subsystems up → verifier PoP registered + heartbeat real → worker register accepted → share submit accepted → dashboard/stats real → finality status real (no regression) → payout on unfinalized epoch **fail-closed** (no fake payout) → chain alive/regtest unchanged.
- `poi-pool` unit tests: **PASS** (`npm test`, 21 files) - mocked/unit coverage including PoP/finality/RPC protocol guards.
- Linux CI wired to run unified/negative/RPC-contract/E2E smoke scripts.

## Cross-repo E2E (current evidence)
- **Validated with available resources:** `phantomxd` regtest E2E script covers worker register → share submit → attestation/certificate/finality status inspection → payout fail-closed path, with no block/finality regression and no fake verification/status.
- **Validated connectivity/contract smoke:** `phantomxd` + `poi-pool` started together on regtest; probed RPC methods compatible (`getblockchaininfo`, `getbestblockhash`, `getnetworkinfo`, `getfinalityinfo`, `getcheckpointstatus`, `getsubsystems`, `pool_service_status`, `verifier_service_status`, `getblockreward` named params). No RPC method/param/auth mismatch observed in probed set.
- **Not fully validated:** full production coordinator flow with finalized epoch producing attestation/certificate → finality advancement → paid payout on a live integrated chain. This requires integrated environment/coordinator + finality progression beyond current regtest smoke.

## phantomx-security-services (external)
- Status: **PARTIAL/BLOCKED** (per its own docs). Services (audit-sink, policy-authority, stake-verifier, pki-tools) are external and **must not** be in consensus/block/tx/mempool/P2P paths.
- Fail-closed is required for security-sensitive admission/PoI/payout operations when required verifiers unavailable.
- Real integration still needed: trusted key custody/HSM, TLS/mTLS deployment, real on-chain/indexer stake backend, PhantomX policy/stake integration, durable audit delivery, revocation/rotation workflows. **Cannot be validated in this sandbox without external infra/credentials.**

## Config / token audit (alignment)
- Core admin/role env: `PHANTOMX_ADMIN_TOKEN`, `PHANTOMX_OPERATOR_TOKEN`, `PHANTOMX_AUDITOR_TOKEN`; verifier reg token: `PHANTOMX_VERIFIER_REG_TOKEN`.
- `poi-pool` uses `PHANTOMX_ADMIN_TOKEN` / `verification.admin_token` for verifier activation/finality flows; compatible with core admin role token.
- Verifier auto-activate: `verifier.auto_activate=1` is explicit opt-in, requires admin token, and is **blocked by default on mainnet** unless `verifier.auto_activate_allow_mainnet=true`.
- POI master: keep `verification.require_verifier_attestation`, `verifier.eligibility_enforcement`, and production policy flags aligned with deployment intent; dev/unsigned modes must not be used on public networks.

## Remaining blockers before declaring “fully closed in production”
1. **Full finalized E2E on integrated environment:** worker register → submit → attestation/certificate → finality advancement → payout paid, on regtest/integration/testnet with real epoch finalization and no regression/fake verification. *Partially covered by regtest smoke; finalization/payout-paid path needs integrated finality progression.*
2. **Real `phantomx-security-services` integration:** real backends/keys/mTLS, fail-closed operational validation. *External infra/credentials blocker.*
3. **Broader CI/contract matrix:** endpoint/window/collusion anti-sybil rejection matrix, cross-repo RPC contract tests in CI, dedicated C++ unit test for mainnet auto-activate guard.
4. **Production deployment audit:** verify public configs/tokens have no dev/unsigned/auto-activate; POI master/env aligned across core/poi-pool/security-services.

## Production audit checklist
- [ ] `verifier.auto_activate=0` on public/mainnet (or explicit override understood and controlled).
- [ ] `PHANTOMX_ADMIN_TOKEN` strong, not reused as RPC token; role tokens separated.
- [ ] `PHANTOMX_VERIFIER_REG_TOKEN` set when required.
- [ ] `verification.require_verifier_attestation=true` and `verifier.eligibility_enforcement=true` on production as policy requires.
- [ ] `anti_sybil.require_verified_identity_remote=true`, `require_full_signed_identity_remote=true` on production.
- [ ] No `PHANTOMX_POI_ALLOW_UNSIGNED_IDENTITY=1` on public.
- [ ] `poi-pool` verification secrets/keys operator-managed, not defaults.
- [ ] `phantomx-security-services` endpoints authenticated/mTLS and fail-closed.