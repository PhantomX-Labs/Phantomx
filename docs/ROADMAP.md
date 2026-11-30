# PhantomX Roadmap

> **NOTE (PoI+Verifier removed):** PhantomX consensus/finality has moved to **PoI + Verifier attestation**. Any remaining PoI+Verifier/verifier wording in this document is historical and must not be used to reintroduce PoI+Verifier.


## Status
Aligned to `prompt.txt` (Prompt 01-14). This roadmap tracks implementation phases. Items are not complete unless verified by build/tests and documented evidence.

## Master Plan Amendment — Pool-Authorized PoI Production (2026-11-27)

> **Controlling amendment.** This section overrides any earlier roadmap wording that permits a daemon timer, RPC generation call, BFT self-proposal, persisted local PoI state, or genesis/seed retry to create a block. It does not reintroduce the retired standalone PoI+Verifier consensus path; verifiers, aggregators, and BFT/QC finality are used only to attest, certify, and finalize a block candidate that was first authorized by a running PoI pool session.

### Observed failure being corrected

A local daemon advanced from height `21` to `34` while no Qt wallet process was running. The SSH P2P tunnel to the VPS was active and the local peer was ready, but all four VPS nodes and the explorer remained at height `21`. Therefore two separate failures must be corrected: unauthorized local production, and missing propagation/verification before final display.

### Invariants

1. **Pool-session authority:** No block may be created unless a live, registered, submitting PoI worker session exists at the MiningPool for the current epoch.
2. **One candidate per snapshot:** One accepted epoch contribution snapshot produces exactly one block candidate, bound to one pool session, one epoch, one canonical `pool_id`, and the verifier-attested reward address. Permissionless multi-pool allocation selects the eligible candidate for each height; it never creates a second candidate for the same snapshot.
3. **Fail closed:** If the pool API is unreachable, no worker is active, no current-epoch share is accepted, verifier attestation is missing, aggregator certificate is unavailable, BFT/QC finality cannot be formed, or the reward address is invalid, the node must produce zero blocks.
4. **No fallback production:** Local autoproduce, daemon-only `g_poi_running`/`g_poi_autoproduce`, RPC `generatetoaddress`/`generateblock`/`submitblock`, BFT self-proposal, genesis/seed retry, and wallet-derived fallback reward addresses are prohibited as production authorities.
5. **Reward binding:** The candidate coinbase must pay the `pool_poi_reward_address` carried in the verifier-attested candidate for that snapshot and the canonical `90% PoI contributors / 10% verifiers` split. No owner-configured reward fallback or manual pool reward address is used in permissionless pool mode; worker payout addresses remain pool-ledger identities. There is no pool subsidy category; any pool fee is taken only from the PoI contributor portion.
6. **Contribution-weighted rewards:** Rewards are derived from verified, accepted, non-duplicated contribution in the snapshot (units/shares plus PoI score components), not from block count alone. Zero contribution, offline workers, and duplicate evidence receive zero reward.
7. **Finality evidence:** Finality must reference the exact `(block_hash, height, epoch, snapshot_id, session_id)` tuple and require verifier attestation, aggregator certificate, and BFT/QC confirmation where configured.
8. **Propagation before final display:** A block is not final in the explorer until it is announced, received by VPS peers, applied by the indexer, and matched to finality evidence. `index_lag=0` only means the indexer is caught up to the node it reads; it does not prove network convergence.
9. **Audit mapping:** Every produced block must map to one pool session, one accepted contribution set, one attestation set, one certificate/QC, one reward-address binding, and one settlement snapshot.
10. **Explorer honesty:** Availability and finality labels must be derived from actual RPC/indexer evidence, not hardcoded `partial`, and coinbase inputs must be decoded instead of shown as empty prevouts.
11. **Live-rate semantics:** Cumulative counters must never be presented as live speed. `contribution_units` and `shares` each have a rolling-window live rate that can rise and fall, plus a clearly labelled cumulative accounting total.
12. **Network-wide measurement:** Network speed and target are computed from all active miners/workers, not from one wallet, one node, or the pool operator alone.
13. **Start is not a contribution:** Starting PoI never submits a share by itself. A share represents one contribution interval and is submitted only by the interval timer; rapid Start/Stop cycles cannot mint accounting units/shares.
14. **Stop revokes authority:** Stopping the last participant clears the daemon pool session, its cached rates, and its authorization. A heartbeat from a stopped participant cannot re-enable production, and wallet worker rates/counters return to zero while cumulative accounting is retained.

### Required production state machine

```text
no session
  -> worker registered
  -> current-epoch share accepted
  -> contribution snapshot
  -> verifier attestation
  -> aggregator certificate
  -> candidate created
  -> validator announcement for finality
  -> BFT/QC finality
  -> peer propagation
  -> indexer
  -> explorer final display
```

No state may skip pool authorization. `locally applied` is not `authorized`; `authorized` is not `final`; `final` is not `visible everywhere`.

### Workstreams

- **WS-0 — Pool-session authority.** Introduce a mandatory session token and contribution proof. Set `production.require_active_pool_session=true` and fail closed on every missing condition.
- **WS-1 — Prohibit independent production.** On both local and VPS daemons, disable the one-second autoproduce timer, daemon-only state authority, restored `poi_state_json.running`, RPC block generation, BFT block creation, genesis/seed production fallback, and wallet reward fallback. Genesis and seed retry are sync-only. BFT becomes finalization-only.
- **WS-2 — Pool-authorized candidate creation.** Token-free clients register and submit to a permissionless MiningPool; the pool accepts one current-epoch snapshot; verifier/aggregator attest that snapshot including `pool_id` and `pool_poi_reward_address`; the node creates exactly one candidate bound to session, epoch, snapshot, pool, and attested reward address.
- **WS-3 — Propagation, verification, and finality.** Announce the finalized candidate, require VPS receipt and finality evidence, then index it. Explorer marks a block final only after all of these states are present.
- **WS-4 — Contribution-based rewards.** Use snapshot-based accounting with deterministic integer atoms, `90/10` split, no pool subsidy category, idempotency keys, duplicate-payout prevention across restarts, unclaimed-category handling, and per-worker/address audit records.
- **WS-5 — MiningPool verification enablement.** Add and enable `verification/attestationChecker`, `verification/aggregatorClient`, `verification/finalityWatcher`, `verification/settlementGate`, and `verification/sessionAuthority`. Existing `verify_shares` and `verifier_list` are accounting/helper paths and are not sufficient to verify a block.
- **WS-6 — Explorer honesty.** Remove hardcoded `partial` status, add finality/QC/certificate/session/epoch/snapshot fields, correct stale `70/20/10` display to `90/10/no pool`, and stop treating `index_lag=0` as network convergence.
- **WS-7 — Coinbase input/script UX.** A zero txid with `vout=0xffffffff` is the normal coinbase sentinel. Expose `is_coinbase`, render it as `Coinbase / no prevout`, decode `PHXPOI-<height>|POI|e=<epoch>|m=<miners>` from `script_sig`, and retain raw hex for audit.
- **WS-8 — Acceptance evidence.** Acceptance requires: Qt stopped produces no new local block; every block maps to one pool snapshot/certificate/QC/reward binding; VPS and explorer heights converge; explorer displays verified finality; and reward payments map one-to-one to finalized snapshots.
- **WS-9 — Live contribution rate, not lifetime counters.** Split `contribution_units` into `poi_rate` (rolling-window accepted contribution that rises and falls) and `cumulative_units` (accounting only). Apply the same split to `shares`: `share_rate` live, `cumulative_shares` accounting. Qt, pool API, and explorer must show the same semantics. Current mismatch evidence: `MiningPool/lib/db.js:1339` sums `units` cumulatively, `MiningPool/lib/dashboard.js:421-422` publishes those sums as `poi_shares`/`poi_units`, and `MiningPool/lib/dashboard.js:411-415` nulls hashrate/difficulty in PoI mode. A monotonically increasing sum must not be plotted as current miner speed.
- **WS-10 — Network aggregate and target.** Use our own terms: **PoI Contribution Rate** (per-worker live rate), **Network Contribution Rate** (sum of all active workers over the same window), and **Network Contribution Target** (network-wide threshold derived from total rate and target block interval). These replace PoW-style `hashrate`/`difficulty` labels as the primary user-facing signals while serving the same purpose. Expose all three in Qt, MiningPool, and explorer, record them per epoch, and include them in finality/reward evidence.
- **WS-11 — Session lifecycle correctness.** Qt Start/Stop uses participant-scoped, identity-bound RPC calls; an in-flight HTTP submit is discarded when the mining generation changes; the pool enforces `min_share_interval_seconds` per worker; the daemon clears the pool session when the last participant stops and rejects heartbeats from stopped participants. Worker rates decay from the pool rolling window instead of freezing after Stop. Applying a bandwidth/domain change while PoI is running re-sends the identity-bound `startpoi` call and re-registers the pool worker so daemon scoring, wallet settings, and the pool's advertised `capacity_bytes` stay in sync.

### Required configuration surface (design-only)

```text
production.require_active_pool_session=true
production.fail_closed=true
production.allow_local_autoproduce=false
production.allow_daemon_state_production=false
rpc.disable_block_generation=["generatetoaddress","generateblock","submitblock"]
bft.block_creation_enabled=false
bft.finalize_pool_candidates_only=true
genesis.runtime_apply_for_production=false
p2p.seed_retry.mode=sync_only
pool.api_url=<MiningPool HTTP API>
pool.api_token=<session token>
pool.session_heartbeat_seconds=<configured>
verification.enabled=true
verification.require_verifier_attestation=true
verification.require_aggregator_certificate=true
verification.require_bft_qc=true
verification.min_quorum=<configured>
verification.certificate_required=true
reward.mode=pool_session_bound
reward.weight_source=verified_contribution
reward.split.poi_contributors_percent=90
reward.split.verifier_operators_percent=10
reward.pool_subsidy_percent=0
metrics.poi_rate_window_seconds=<configured>
metrics.share_rate_window_seconds=<configured>
metrics.network_rate_window_seconds=<configured>
metrics.cumulative_units_visible=true
metrics.cumulative_units_as_speed=false
metrics.network_poi_rate_enabled=true
metrics.network_poi_target_enabled=true
metrics.target_block_interval_seconds=<configured>
metrics.min_share_interval_seconds=<configured>
```

### Metrics vocabulary (our own terms)

| Our term | Meaning | Do not present it as |
|---|---|---|
| **PoI Contribution Rate** | Live accepted contribution of one worker over a rolling window; rises and falls. | `hashrate` |
| **Network Contribution Rate** | Sum of PoI Contribution Rate across all active miners/workers over the same window. | `network hashrate` |
| **Network Contribution Target** | Network-wide threshold derived from total contribution rate and the target block interval. | `difficulty` |
| **Cumulative Contribution Units** | Lifetime accepted accounting units used for reward snapshots only. | current speed |
| **Cumulative Shares** | Lifetime accepted share count used for audit only. | share rate |
| **PoI Power** | Aggregate verified effective throughput of online workers (`min(download, upload)` from pool-counted bytes and duration), shown in binary byte units. Declared capacity is configuration only. | `hashrate` |
| **PoI Threshold** | Not available. It is not a declared-capacity aggregate and not a PoW target. | `difficulty` |

`hashrate_availability`, `difficulty_availability`, and `poi_threshold_bytes`/`poi_threshold_display` remain `not_available`. `poi_power_bytes`/`poi_power_display` are the PoI-native binary-unit fields for verified pool-observed throughput; `declared_capacity_bytes`/`declared_capacity_display` report configuration only. `poi_bandwidth_mib_s` and `poi_network_bandwidth_mib_s` remain for compatibility only.

The two most important network signals are **Network Contribution Rate** and **Network Contribution Target**. They must be visible, recorded per epoch, and derived from every participating miner.

## Phase 1 — Architecture & Audit (Prompt 01)
- [x] Baseline build/test run recorded (12/12 PASS in build/dev at audit time).
- [x] Storage code remnants removed/disabled (VerifierType storage/both, PoolRole storage, KeyRole storage, storage role mapping).
- [x] Major storage-subsystem references removed/patched in code/docs; remaining historical diagram/text cleanup tracked.
- [x] Tokenomics decision finalized: master plan is 90% PoI contributors / 10% verifiers, no pool subsidy category. Code/docs/config/tests reconciled.
- [x] Created/refreshed: VERIFIER_PROTOCOL, AGGREGATOR_PROTOCOL, THREAT_MODEL, ROADMAP, PROMPT01_AUDIT_REPORT; updated ARCHITECTURE/CONSENSUS/PROOF_OF_INTERNET/TOKENOMICS/KNOWN_LIMITATIONS partially.

## Phase 2 — Core Foundation (Prompt 02)
- [x] Canonical serialization/types/amount/fixed-point/hash/crypto interfaces (existing + added `common/amount.hpp`, `common/chain_params.hpp`).
- [x] Block/header/tx/outpoint/address/chain params/genesis/error/logging present.
- [x] Deterministic hash/serialization tests passing (ctest 12/12).

## Phase 3 — UTXO & Transactions (Prompt 03)
- [x] UTXO/mempool/tx validation/tx_builder/p2pk ed25519 signing present; regtest_e2e + unit tests pass.
- [ ] Dust rule and full tx-size/fee policy documentation still need explicit final spec.

## Phase 4 — Chainstate DB (Prompt 04)
- [x] SQLite chain DB with TransactionGuard atomic apply/disconnect, undo, recovery, snapshot/verify present.
- [ ] Full PoI+Verifier finality-aware reorg prevention and deeper crash-consistency/property tests still needed.

## Phase 5 — P2P & Sync (Prompt 05)
- [x] Network/P2P modules and genesis/mainnet/testnet/regtest params exist; network tests pass.
- [ ] Full multi-node regtest sync, hardened peer scoring/ban/rate-limit/malformed-message protection need deeper adversarial tests.

## Phase 6 — PoI Engine (Prompt 06)
- [x] PoI modules exist (identity/measurement/challenge/evidence/scoring/anti_sybil/simulator); unit/anti-sybil tests pass.
- [ ] Live network probing, production verifier quorum policy, and stronger anti-Sybil/collusion defenses remain.

## Phase 7 — Verifier Network (Prompt 07)
- [x] Verifier registry/assignment/service foundation exists; verifier tests pass.
- [ ] Authenticated delivery, signed registration/heartbeat hardening, dispute/slashing, full rotation/failure recovery remain.

## Phase 8 — Aggregator Engine (Prompt 08)
- [x] Aggregator module: attestation collection, duplicate/conflict/quorum checks, certificate build/sign/verify, certificate store/lookup, dispute open/resolve, assignment register/get/rotate.
- [x] Persistence: file state + SQLite DB index (`aggregator.db`, cert_hash PK, assignment/subject indexes, full cert+attestations). Daemon loads/saves.
- [x] RPC wiring: aggregator_register/list/set_status, submitattestation, buildcertificate, getaggregation, getcertificate, verifycertificate (stored cert full verify + signature-only fallback), dispute/assignment RPCs.
- [x] Unit tests including SQLite roundtrip (`tests/unit/test_aggregator.cpp`).
- [ ] Deep integration of verifier attestations and aggregator certificates into the pool-authorized finality/reward path (WS-5, WS-3); production arbitration/slashing governance (BLOCKED on governance/design).

## Phase 9 — PoI+Verifier Consensus & Finality (Prompt 09)
- [x] PoI+Verifier foundation: vote/QC verify, equivocation detection, finalize, timeout/view change, verifier rotation.
- [x] Hardening: lock/unlock by view, precommit-vs-lock rejection, finalize lock/locked_view, save/load persistence including equivocations+votes, durable_path auto-persist, pacemaker hooks (backoff timeout/tick).
- [x] Fuzz/chaos unit tests: invalid vote fuzz, timeout/view chaos (executed in ctest).
- [ ] Remaining: full pacemaker network round sync, crash-safe WAL vote/QC store, unbiased production randomness, slashing/governance enforcement, BftEngine<->P2PNode daemon wiring, full Byzantine/partition/long-running cluster suite. BFT must be finalization-only for pool-authorized candidates (WS-1).

## Phase 10 — Rewards & Epoch Settlement (Prompt 10)
- [x] Reward split aligned to 90/10 (no pool) in code/config/tests; deterministic overflow-safe integer math, halving, claim Merkle/ClaimRegistry present.
- [ ] Full on-chain epoch settlement, persistent claim nullifiers, duplicate payout prevention across restarts, complete accounting audit remain. Rewards must be snapshot-based and contribution-weighted (WS-4).

## Phase 11 — RPC & CLI (Prompt 11)
- [x] `phantomxd`/`phantomx-cli` exist; RPC server, auth token, basic rate limit, node handlers present; smoke tests pass.
- [ ] Full required RPC method coverage, RBAC, stronger authz, complete RPC docs, safe shutdown hardening pending.

## Phase 12 — Wallet/Pool (Prompt 12)
- [x] Wallet/Qt/pool foundations exist in repo.
- [ ] Full secure key handling, mobile light wallet production flows, pool accounting transparency, and monitoring/finality visibility completeness pending, including MiningPool verification enablement (WS-5), explorer honesty (WS-6), coinbase script decoding (WS-7), live contribution rate (WS-9), and network aggregate rate/target (WS-10).

## Phase 13 — Regtest Multi-node (Prompt 13)
- [x] Regtest config and E2E integration test exist; basic regtest flow passes.
- [x] Added foundation scripts: `scripts/start-regtest.sh`, `stop-regtest.sh`, `reset-regtest.sh`, `check-regtest.sh`, `create-regtest-wallet.sh`, `send-regtest-transaction.sh` (syntax checked).
- [ ] Full 4-verifier multi-node orchestration, contributor/verifier/aggregator/pool services, and documented E2E acceptance evidence pending. Propagation and finality acceptance must follow WS-3 and WS-8.

## Phase 14 — Security & Testnet Release (Prompt 14)
- [x] Initial security/threat docs created (`THREAT_MODEL.md`, `SECURITY.md`); test baseline passing.
- [ ] Independent audit, fuzz/property/chaos/partition/Byzantine/collusion tests, operator guides, release packaging, and long-running testnet evidence pending. No mainnet claim.
