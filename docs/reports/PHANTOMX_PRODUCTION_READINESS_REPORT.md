# PHANTOMX PRODUCTION READINESS REPORT

**Generated:** 2026-12-02 (UTC, working session)  
**Scope:** PhantomX Core (`phantomxd`), `poi-pool`, `phantomx-security-services`  
**Method:** Repository audit, VPS inspection, baseline build/tests, phased remediation.  
**Rule:** No fabricated success. `IMPLEMENTED != VALIDATED != PRODUCTION_READY`.

## Executive Status

| Blocker | Status | Summary |
|---|---:|---|
| A. Authoritative stake verification | INTEGRATION_TESTED (regtest) | `phantomx-rpc` backend authoritative on regtest; vout/script/unspent/double-assignment checks added; fail-closed verified. Full adversarial reorg/spend and public chain validation still needed. |
| B. Immutable/WORM audit storage | BLOCKED_EXTERNAL | Archive adapter added (command/s3-object-lock stub); no real WORM provider configured. |
| C. HSM/token custody | PARTIAL (software) / BLOCKED_EXTERNAL | PKCS#11 software path exists in policy-authority; no production HSM/protected PIN/non-exportable key provisioning/rotation evidence. Tokens still file/env-based on VPS. |
| D. Managed CA lifecycle | PARTIAL (mTLS) / BLOCKED_EXTERNAL | Native mTLS works; certs are self-managed. No managed CA, scheduled rotation, CRL/OCSP revocation propagation, or RBAC-bound cert identity lifecycle. |
| E. Public testnet validation | NOT_IMPLEMENTED | Regtest validated. No public testnet deployment/evidence. |

## Phase 1 — Repository & Infrastructure Audit

### Repositories

- **PhantomX** (`/home/ubuntu/Documents/GitHub/Phantomx`, branch `Develop`)
  - HEAD: `a48663e feat: add anti-sybil external audit sink delivery and regtest validation hooks`
  - Dirty (pre-existing, preserved): `README.md`, `docs/CHANGELOG_ACTIONS.md`, `docs/ROADMAP.md`, `docs/TECHNICAL_DECISIONS.md`
- **poi-pool** (`/home/ubuntu/Documents/GitHub/poi-pool`, branch `Master`)
  - HEAD: `7b2ad4e feat: add durable security audit spool and stake admission wiring`
  - Dirty: `data/payout_state.json`, `lib/rpc.js`, `web/public/data/status.json`, `config/pool.yaml.bak-before-security` (runtime/local changes; preserve/review before commit)
- **phantomx-security-services** (`/home/ubuntu/Documents/GitHub/phantomx-security-services`, branch `encryption`)
  - HEAD: `bf359cd fix: keep backward-compatible TLS env/CLI args for VPS deployment`
  - Dirty: none

### Baseline Build & Tests (local, before Phase 2+ changes)

- `cmake --build build -j4 --target phantomxd`: **PASS**
- `ctest --test-dir build --output-on-failure`: **9/9 PASS**
  - `phantomx.unit`, `phantomx.integration`, `phantomx.integration.wallet`, `phantomx.network`, `phantomx.poi.anti_sybil`, `phantomx.verifier`, `phantomx.smoke.phantomxd`, `phantomx.smoke.cli`, `phantomx.smoke.wallet`

### VPS Snapshot (173.212.202.60:20175, audited read-only)

Services active: `phantomxd-regtest`, `phantomxd-regtest1..3`, `phantomx-audit-sink`, `phantomx-policy-authority`, `phantomx-stake-verifier`, `poi-pool`, `wg-quick@wg0`.

Observed:
- Regtest 4 nodes active, peers connected, synced height 6, chain `regtest`.
- Pool active on 0.0.0.0:3000/3333, RPC ok to regtest.
- Audit sink mTLS healthz: `ok`, `last_seq=1`.
- Stake verifier mTLS healthz: `ok`, `authoritative=false`, `backend=unconfigured`.
- Security services listen on WireGuard `10.129.215.230:8787-8789`; nginx proxies 9443-9445 present.
- Disk: 48G, ~15% used.

### Existing Security Controls (preserve)

- External audit sink spool/fsync/hash-chain in Core and pool.
- mTLS between pool and security services.
- Policy authority signed policy/guards.
- Stake verifier fail-closed when unconfigured.
- Anti-sybil enforcement/caps/audit in Core.

### Key Gaps Identified

1. **Stake verifier authoritative backend missing** - currently explicit fail-closed unconfigured.
2. **WORM not configured** - audit logs are local files, fsynced but deletable/modifiable by host admin; no object lock.
3. **HSM not configured** - policy signing key/tokens are files; PKCS#11 code exists but no production HSM provisioning.
4. **Managed CA not configured** - self-signed/self-managed certs, no CRL/OCSP/revocation propagation/automated rotation.
5. **Public testnet not validated** - only regtest evidence exists.

## Phase 2+ Plan

- Phase 2: Architecture/dependency mapping and adapter boundaries.
- Phase 3: Implement authoritative stake backend (on-chain RPC-based) with reorg/finality/conflict handling; fail-closed.
- Phase 4: WORM adapter interface + integration tests; mark BLOCKED_EXTERNAL until object-lock provider configured.
- Phase 5: HSM/KMS abstraction hardening; PKCS#11/non-exportable path validation where possible; BLOCKED_EXTERNAL without real HSM.
- Phase 6: CA lifecycle tooling/adapter, revocation checks, rotation tests; BLOCKED_EXTERNAL without managed CA.
- Phase 7-9: Public testnet/security regression/readiness assessment only with real evidence.


## Phase 3/4 — Authoritative Stake Verification (INTEGRATION_TESTED regtest, hardened)

### Implemented
- `phantomx-security-services` stake-verifier `phantomx-rpc` backend (commits `9070449`, `a9c2db0`).
- Chain checks: getblockchaininfo/gettransaction/getblockhash/getfinalityinfo/gettxout.
- Output checks: required `vout`, tx decode, amount match, required_min, optional script_pubkey match, unspent check (default required), double-assignment protection with persisted state (`STAKE_STATE_PATH`).
- Fail-closed: RPC unavailable, chain mismatch, tx missing/unconfirmed/insufficient confirmations, missing tx_hex/decode failure, missing/invalid vout, amount/script mismatch, spent/missing utxo when required, double assignment to different identity, reorg observation, tip lag, finality unavailable when required, expired stake, state persistence failure.

### VPS Evidence (regtest, 2026-12-02)
Tx: coinbase block 1 `379f61af141abd152d6e71aa764440ce57781dd5a1172dbbc6816957bfaafb57`, vout 0, amount 2500000000, script `0120731bf5e28284a0f5492cbddae3664af10697e19a50e0c8b2af5b3bc19d92d4c4`, unspent.

Validated: VALID; wrong vout INVALID; wrong amount INVALID; wrong script INVALID; missing vout INVALID; double assignment different identity INVALID; same identity replay VALID; concurrent 5 claims => 1 VALID/4 INVALID; restart recovery preserves assignment rejection; unknown tx INVALID; expired INVALID; amount below min INVALID; insufficient confirmations INVALID; RPC unavailable BLOCKED_BY_EXTERNAL_DEPENDENCY authoritative=false; tip lag BLOCKED_BY_EXTERNAL_DEPENDENCY authoritative=false. Pool verifyStake over mTLS returned VALID authoritative=true.

### Remaining for full closure
- Controlled on-chain reorg adversarial test (fork/reconnect) and spent-output adversarial spend test.
- Stronger on-chain owner/script identity binding per economic model.
- Public testnet/mainnet chain/indexer validation.



### Pool integration evidence
- From VPS poi-pool runtime (`lib/security-services.verifyStake` over mTLS to stake-verifier): returned `VALID, authoritative=true` for confirmed regtest tx `379f61af141abd152d6e71aa764440ce57781dd5a1172dbbc6816957bfaafb57`. This confirms pool->stake-verifier->phantomx-rpc path.

## Phase 4 (WORM) — Immutable Audit Storage (BLOCKED_EXTERNAL, adapter skeleton added)

### Implemented (software-side)
- Audit-sink archive hook: `archive_mode=none|command|s3-object-lock` (s3-object-lock explicitly fail-closed BLOCKED_EXTERNAL until configured), `archive_required` fail-closed semantics. Command mode smoke-tested locally (append archived).
- Existing fsync/hash-chain/idempotent/corruption-fail-closed preserved.

### Still required (external)
- Real WORM object storage with Object Lock/Compliance, retention, versioning, encryption at rest, independent creds, DR/restore, integrity verification, evidence export.

### Status
- **BLOCKED_EXTERNAL**. Local disk not WORM.

## Phase 5 — HSM / Token Custody (BLOCKED_EXTERNAL)

### Current state
- Policy-authority has PKCS#11 signing code path (SoftHSM test previously passed per docs). VPS currently uses file-based keys/tokens (`/var/lib/phantomx-security/policy/policy-signing.key`, publish token file, env tokens).
- No production HSM/Cloud KMS provisioning, non-exportable key ceremony, protected PIN delivery, rotation/revocation evidence, or role separation/audit for key ops.

### Required for closure
- HSM/KMS with non-exportable keys (or approved export policy), PKCS#11/KMS integration in production, protected signing ops, key generation/provisioning/rotation/versioning/revocation, role separation, admin approval, sensitive-op audit, recovery/backup policy.
- No secrets in logs/source/env files; no silent fallback to plaintext.

### Status
- **BLOCKED_EXTERNAL**.

## Phase 6 — Managed CA Lifecycle (BLOCKED_EXTERNAL)

### Current state
- Native mTLS works across security services/pool with self-managed certs in `/etc/phantomx-security/tls`. No managed CA, no automated renewal, no CRL/OCSP revocation propagation, no RBAC-bound cert identity lifecycle.

### Required for closure
- Managed CA or equivalent controlled CA service: issuance, identity binding, RBAC authorization, scheduled renewal, expiration monitoring, revocation, CRL/OCSP or equivalent propagation, CA rotation, cert replacement, recovery validation.
- Evidence: valid accepted, expired rejected, revoked rejected, wrong identity rejected, unauthorized service rejected, CA rotation without silent trust downgrade.

### Status
- **BLOCKED_EXTERNAL**.

## Phase 7 — Public Testnet Validation (NOT_IMPLEMENTED / BLOCKED_EXTERNAL)

- Regtest validation exists (4 nodes, peers, sync, mining, pool RPC, security services mTLS, audit delivery, stake verifier authoritative checks).
- No public testnet deployment, no public peer discovery/sync/block propagation/tx propagation/consensus/anti-sybil/stake/audit/cert lifecycle/stress/restart evidence.
- Mainnet deployment is not permitted before public testnet acceptance criteria pass.

## Phase 8 — Security Regression

- PhantomX ctest baseline: **9/9 PASS**.
- Existing smoke/negative/E2E scripts previously reported PASS in closure docs; not all rerun in this session except targeted stake-verifier and audit-delivery validations.
- Stake verifier negative/fail-closed tests: PASS on regtest (invalid/not found, expired, amount low, insufficient confirmations, backend unavailable, tip lag, restart recovery).
- Reorg/double-spend adversarial chain tests: **NOT FULLY EXECUTED** this session.

## Phase 7 / Task 1 — Consensus Recovery & Reorg Validation (NOT COMPLETED)

### RC1 fixed: live mine broadcast
- Root cause: `mine_one`/generatetoaddress did not broadcast mined blocks. Fix: broadcast in `mine_one` (`PhantomX@043f342`). Verified on VPS: `mine_one_broadcast has_p2p=true`, `p2p_block_broadcast`, receiver `p2p_block_recv/written/applied`; live tip propagated.

### RC2 blocking: no chain reorg support
- `ChainDatabase::apply_block_internal` only accepts tip extension; no disconnect/reorganize/fork-choice reorg. P2P stores fork blocks but cannot apply non-tip-extending forks.
- Controlled reorg attempt (VPS regtest, 2026-12-02, backup `/var/backups/phantomx/*-1796222777.tgz`): common ancestor h6. Node0 mined 7A `2630615fbc9b1ddb7a1cb48231a445f6f612f1c205315601871dd881ba145e48` with tx `13df2b1927472361d3905b1745d1245c43be172f14bfec79e6c510e95d189f8c` vout0 2500000000; stake verifier `VALID,true,conf 1,height 7`. Node1 mined 7B,8B (height 8, 7B `2b69c6fa0b93164d28c7be9cf59c5654041701d923ca2fdc519b99f0e4b3680e`). After reconnect: node0 stayed h7/263061..., node1 h8/2b69c6...; tx confirmations remained 1 on node0. **No reorg/convergence; no stale invalidation observed.**
- See `PHANTOMX_REORG_VALIDATION_REPORT.md`.

### Task 2 Spent output (PARTIALLY TESTED)
- gettxout unspent check implemented/verified (unspent found=true). Actual spend tx, concurrent verification during spend, restart after spend not executed.

### Task 3 Ownership/identity binding (NOT IMPLEMENTED - model decision required)
- Inspected Core anti-sybil/eligibility: script_pubkey/address binding exists; stake-verifier currently `request_consistent_with_verified_output`. No cryptographic challenge-signature proof of stake script ownership implemented because economic model semantics not defined. No semantics invented.

### Task 4 Multi-instance state safety (PARTIALLY HARDENED)
- Added local flock around stake-state read/write (`security-services@973542c`). Not distributed-consistent; shared DB/transactional store required for multi-instance. Corruption/storage-unavailable/multi-process adversarial tests not fully executed.

### Task 5 WORM (BLOCKED_EXTERNAL)
- Archive adapter hooks added (command/s3-object-lock fail-closed stub). No real Object Lock provider/credentials/tests.

### Task 6 HSM/KMS (BLOCKED_EXTERNAL)
- PKCS#11 path exists; no real HSM/KMS provisioning/tests. No fallback to file-based keys added.

### Task 7 Managed CA (BLOCKED_EXTERNAL)
- Self-managed mTLS only. No managed CA integration/tests.

### Task 8 Public testnet (NOT_IMPLEMENTED)
- No public testnet deployment/evidence. VPS inspected only.

### Task 9 Regression
- `cmake --build build -j4 --target phantomxd`: PASS
- `ctest --test-dir build --output-on-failure`: **9/9 PASS**
- `cargo build -p phantomx-audit-sink -p phantomx-stake-verifier`: PASS
- Full `cargo build`/`cargo test` workspace and full adversarial suites: **NOT FULLY EXECUTED** this phase.

## Phase 9 — Production Readiness Assessment

### Blocker summary

| Blocker | Status | Rationale |
|---|---:|---|
| A. Authoritative stake verification | INTEGRATION_TESTED (regtest) | vout/amount/script/unspent/double-assignment + fail-closed verified. Live mine broadcast fixed (`043f342`). **Chain reorg unsupported** (`apply_block_internal` tip-only) so controlled reorg/stale-invalidated evidence cannot pass; spent-output adversarial, cryptographic ownership binding, distributed multi-instance state, public chain validation incomplete. |
| B. WORM audit storage | BLOCKED_EXTERNAL | Archive adapter added; no object-lock WORM provider/config/evidence. |
| C. HSM/token custody | BLOCKED_EXTERNAL | No production HSM/KMS provisioning/rotation/non-exportable key evidence. |
| D. Managed CA lifecycle | BLOCKED_EXTERNAL | Self-managed mTLS only; no managed CA/revocation propagation/automated rotation evidence. |
| E. Public testnet validation | NOT_IMPLEMENTED | No public testnet evidence. |

### Overall
**NOT PRODUCTION_READY.** Testnet GO/READY, VPS UNFROZEN/READY, Mainnet NO-GO. Software-side stake/audit hardening improved and regtest-validated; adversarial reorg/spend/ownership/distributed-state and all external infra/public-testnet gates remain incomplete.

## RC2 Fork-Choice/Finality Analysis (2026-12-03, docs only)
- Added `PHANTOMX_FORK_CHOICE_COMPARISON.md` (H1/H2/H3), `PHANTOMX_FINALITY_ENFORCEMENT_AUDIT.md`, `PHANTOMX_REORG_DEPTH_ANALYSIS.md`, `PHANTOMX_CHAINWORK_MIGRATION_ANALYSIS.md`.
- **No code/consensus/schema change made.**
- Findings: fork-choice not implemented; BlockIndexEntry has no chainwork; finality is partially enforced (disconnect_block checks finalized_height metadata) but largely metadata/RPC reporting; getfinalityinfo is reporting; stake verifier finality is policy-dependent on RPC.
- RC2 remains **BLOCKED_PENDING_OWNER_DECISION** on fork-choice rule, deterministic tie-break, max reorg depth, finality boundary/enforcement, migration/rollout.

## RC2 Consensus Decision Gate (2026-12-03, docs only)
- Added `PHANTOMX_RC2_OWNER_DECISIONS.md` (H1/H2/H3 specs, D01-D10 decision matrix, PENDING_OWNER_APPROVAL) and `PHANTOMX_RC2_PHASE2_READINESS.md` (NOT_READY gate checklist).
- No consensus/fork-choice/schema/chain behavior changes made.
- Phase 2 implementation remains blocked until D01-D10 explicitly owner-approved.

## Public Testnet Preparation (2026-12-03, Phase A baseline)
- Created baseline/readiness/risk/register docs: `PHANTOMX_PRODUCTION_TESTNET_BASELINE.md`, `PHANTOMX_PRODUCTION_TESTNET_READINESS_REPORT.md`, `PHANTOMX_TESTNET_CONSENSUS_RISK_REGISTER.md`, `PHANTOMX_TESTNET_STAKE_VERIFIER_REPORT.md`, `PHANTOMX_TESTNET_AUDIT_REPORT.md`, `PHANTOMX_TESTNET_MONITORING_RUNBOOK.md`, `PHANTOMX_TESTNET_DISASTER_RECOVERY_REPORT.md`.
- Current VPS: regtest active, security services active, stake verifier authoritative but regtest-configured. No public testnet deployed.
- Blockers remain: RC2 incomplete, WORM/HSM/managed CA external, monitoring/backup/DR missing, testnet config/deployment/acceptance not done. Mainnet NO-GO, PRODUCTION_READY NO.

## RC2 Owner Decisions (2026-12-03)
- Owner provided D01-D10 selections. Recorded as APPROVED: D01=H2, D02=lower_tip_hash_big_endian, D03=100;on_exceed=reject_and_alert, D05=reject, D06=manual_owner_approved_resync_with_backup_and_audit, D07=approve_with_backup_regtest_snapshot_staged_rollout, D08=not_applicable, D09=min_confirmations=20;require_finality=true;margin>=D03, D10=controlled_upgrade_window_version_gate_no_mixed_consensus_nodes.
- **D04 PENDING_CLARIFICATION**: owner message included "hybrid_poi_bft_metadata_until_enforced (atau pilih yang tepat)" - explicit final value required before Phase 2.
- No consensus code/schema changes made.

## RC2 Decision Gate Cleared (2026-12-03)
- D04 approved by owner: `existing_poi_bft_finality_metadata_advisory; enforcement=reject_reorg_at_or_below_finalized_height_metadata_per_D05; no_new_finality_feature_until_RC2_consensus_enforcement_implemented`.
- D01-D10 all APPROVED. Decision gate cleared; no consensus code/schema changes made yet. Phase 2 implementation may proceed only after readiness checklist/design/backup plan completed.


## RC2 Controlled Reorg Acceptance (2026-12-03)

- **Code:** `6606680` H2 chainwork fork-choice/reorg engine per D01-D10. Unit tests 194/194 pass; ctest 9/9 pass.
- **VPS deploy:** RC2 binary deployed to 4 regtest nodes; backup `/var/backups/phantomx/rc2-predeploy-1796233542.tgz`.
- **Controlled reorg (VPS regtest): PASS.** N0 at h8 A reorged to N1's longer B h9 after reconnect. Logs: `rc2_reorg_attempt depth=1 fork_height=7 ...` and `rc2_reorg_committed depth=1 disconnected=1 connected=2`. Final both nodes: h9 `52aab329dec60bc9a9311b8a30dfa9df11384771f3ec589720fdd3586f8eb36a`.
- **Not yet complete:** stake reorg invalidation end-to-end NOT_RUN; crash-injection during reorg NOT_RUN; deep adversarial/mempool reconciliation explicit VPS assertion limited; public testnet/multi-node adversarial NOT_RUN.

## Status (post-RC2 acceptance, 2026-12-03)
- DEVELOPMENT: GO
- REGTEST: GO
- RC2_REORG (controlled scenario): PASS
- RC2_FULL_CLOSURE (crash injection, deeper adversarial, mempool explicit assertion, public testnet): INCOMPLETE
- STAKE_REORG_INVALIDATION: PASS (controlled VPS regtest, 2026-12-03)
- WORM: BLOCKED_EXTERNAL
- HSM/KMS: BLOCKED_EXTERNAL
- MANAGED_CA: BLOCKED_EXTERNAL
- PUBLIC_TESTNET_DEPLOYMENT: NOT_DEPLOYED
- PUBLIC_TESTNET_ACCEPTANCE: NOT_RUN
- MAINNET: NO-GO
- PRODUCTION_READY: NO


## 5-Blocker External Execution (2026-12-03, owner-authorized scope only)

Owner authorized execution for 5 blockers only (no scope expansion). Values `[ISI]` resolved for this run: step-ca endpoint `https://127.0.0.1:9000`, CRL `https://127.0.0.1:9000/1.0/crl`, host/IP `173.212.202.60`, domain TLS `vps.phantomx.biz.id`.

| Blocker | Status | Evidence / Notes |
|---|---:|---|
| 1. WORM/Object Lock | CONFIGURED_PENDING_CREDS | VPS script `/usr/local/bin/phantomx-audit-worm-archive.py` prepared for S3-compatible Object Lock COMPLIANCE, endpoint `https://worm.phantomx.biz.id`, bucket `phantomx-poi-testnet-worm`, region `us-east-1`, prefix `poi/testnet/`, retention 30 days, SSE default. **No live put-object verified**: `AWS_ACCESS_KEY_ID`/`AWS_SECRET_ACCESS_KEY` not provided in env; audit-sink not switched to fail-closed archive mode without creds. |
| 2. HSM/KMS SoftHSM2 | PARTIAL | SoftHSM2 present on VPS; token `phantomx-testnet` initialized; Ed25519 keypair generated `label=phantomx-policy-202612 id=01` in token (non-exportable, sensitive). `PKCS11_PIN` stored in `/etc/phantomx-security/pkcs11.env` (600, root). No rotation/revocation performed. Service PKCS#11 wiring/operational proof still limited. |
| 3. Managed CA (step-ca) | PARTIAL | `step-ca` installed on VPS, systemd `step-ca.service` active, health `{"status":"ok"}` on `https://127.0.0.1:9000/health`. ACME provisioner enabled; CRL endpoint returns 200 DER at `https://127.0.0.1:9000/1.0/crl`. Cert issuance/renewal automation for 90d server/client mTLS profiles and 30d renewal window not fully deployed; DNS for `vps.phantomx.biz.id` resolves to Cloudflare IPs, not VPS IP, blocking public ACME HTTP-01. |
| 4. Public testnet infra | NOT_DEPLOYED | No public testnet deployment performed. DNS `vps.phantomx.biz.id` currently resolves to `104.21.0.224, 172.67.128.88` (Cloudflare), not `173.212.202.60`; user stated DNS being pointed. Firewall/proxy hardening for P2P+RPC(mTLS)+80/443 only, TLS domain issuance, secrets env-file rollout, backup target, and public acceptance NOT_RUN. |
| 5. Stake ownership binding | IMPLEMENTED_PARTIAL | `phantomx-security-services@56655fe` adds `POST /v1/stake/bind/challenge` and `POST /v1/stake/bind/verify` implementing `PHANTOMX-STAKE-BIND-v1` domain-separated challenge, 10-min expiry, one-time nonce, spent-outpoint revocation, audit fields. VPS regtest evidence: challenge issued; verify with valid Ed25519 owner signature returned `bound:true, verification_result:VALID`; replay returned `nonce_reused`; spent-outpoint reverify returned `REVOKED, reason=stake_outpoint_spent`. Test used controlled synthetic UTXO row inserted/removed during regtest maintenance window. **Not yet integrated** into Core/poi-pool stake registration/admission end-to-end. |

## Status (post 5-blocker execution, 2026-12-03)
- DEVELOPMENT: GO
- REGTEST: GO
- RC2_REORG (controlled): PASS
- STAKE_REORG_INVALIDATION: PASS (controlled VPS regtest)
- STAKE_OWNERSHIP_BINDING: IMPLEMENTED_PARTIAL (stake-verifier endpoint, not full registration integration)
- WORM: CONFIGURED_PENDING_CREDS
- HSM/KMS: PARTIAL (SoftHSM2 token/key present; operational wiring incomplete)
- MANAGED_CA: PARTIAL (step-ca active/CRL/ACME enabled; issuance/renewal automation incomplete)
- PUBLIC_TESTNET_DEPLOYMENT: NOT_DEPLOYED
- PUBLIC_TESTNET_ACCEPTANCE: NOT_RUN
- MAINNET: NO-GO
- PRODUCTION_READY: NO


## VPS-only Scope Decision (2026-12-03, owner: "cukup pakai yang ada saja")

- **WORM Object Lock**: DE-SCOPED / ACCEPTED_RISK. Replacement: audit-sink append-only+fsync+hash-chain+mTLS, encrypted backups, monitoring. No compliance-grade immutability claim.
- **HSM/KMS external**: DE-SCOPED / ACCEPTED_RISK. Replacement: SoftHSM2 token `phantomx-testnet` (local VPS) + file permissions 600 + encrypted backup. No non-exportable cloud KMS claim.
- **Managed CA external**: DE-SCOPED / ACCEPTED_RISK. Replacement: local step-ca on VPS (`https://127.0.0.1:9000`, CRL active) + manual/cron renewal/revocation procedure. No managed CA SLA claim.
- **Public testnet infra**: use existing VPS `173.212.202.60` only. DNS `vps.phantomx.biz.id` still resolves to Cloudflare IPs at check time; owner to point DNS to VPS when ready. Deployment/acceptance remains NOT_DEPLOYED until executed with evidence.
- **PRODUCTION_READY**: still **NO** until RC2 full closure + testnet acceptance evidence pass.
