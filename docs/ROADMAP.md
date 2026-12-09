# PhantomX Roadmap

> **NOTE (retired standalone consensus path):** PhantomX block finality uses a BFT finalization stamp for pool-authorized candidates backed by verifier attestation. Older standalone PoI+Verifier wording in this document is historical and must not be used to reintroduce that path.


## Status
Phase sequencing follows the original 14-part implementation plan. This roadmap tracks implementation status; items are not complete unless verified by build/tests and documented evidence.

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

## Unified Daemon Subsystems (Roadmap/Planning)

> **Status: IN PROGRESS / PARTIALLY IMPLEMENTED.** Standalone `phantomx-poi` and `phantomx-pool` binaries have been removed; pool/verifier subsystems are embedded in `phantomxd`. This item remains planning for any remaining coordinator/pool behavior scope and does not change consensus, block authority, or production safety rules defined above.

### Goal

Simplify operator UX by consolidating pool and PoI verifier subsystems into `phantomxd`, with subsystem activation controlled by CLI parameters or config file. `phantomx-cli` should call the unified daemon over RPC.

### Motivation

- **Reported issue:** In the current MiningPool flow, **PoI Power is not displayed immediately when a worker starts mining**. This creates unclear startup feedback and complicates operator setup.
- **Why unify:** Combining `phantomxd`, `phantomx-pool`, and `phantomx-poi` into one daemon with config/flag-enabled subsystems allows operators to start node + pool + verifier together, reducing coordination gaps and making PoI measurement/attestation flow easier to bring up and diagnose. Implementation must still preserve real-data rules: PoI Power is shown only when backed by fresh pool-observed/Core-attested measurement.

### Current baseline

- `phantomxd` (`src/daemon/main.cpp`) is the real daemon: chain, mempool, pool ledger, aggregator, P2P, BFT, RPC HTTP server, and embedded pool/verifier subsystems.
- The real `PoolLedger` already exists in `src/pool/pool.cpp` and is used by the daemon.
- Standalone `phantomx-pool` and `phantomx-poi` binaries were removed; subsystem activation is handled by `phantomxd` config/flags.
- `phantomx-cli` (`apps/phantomx-cli/main.cpp`) should be treated as the daemon RPC client interface.

### Confirmed decisions

- [x] **CLI direction agreed:** `phantomx-cli` becomes a pure HTTP JSON-RPC client to `phantomxd`.
- [x] **Roadmap placement agreed:** pool integration is tracked in roadmap/planning first before implementation.

### Planned workstreams

- [ ] **UD-1 — CLI RPC client.** Convert `phantomx-cli` to a pure HTTP JSON-RPC client targeting `phantomxd`; preserve `phantomx-cli <method> [--key value ...]` UX; add clear connection/auth/method errors.
- [ ] **UD-2 — Daemon subsystem config/flags.** Add `pool.enabled` / `--pool[=0|1]` and `verifier.enabled` / `--verifier[=0|1]` (final names TBD), with CLI flags overriding config. Disabled by default.
- [ ] **UD-3 — Verifier/PoI service extraction.** Refactor `src/poi/main.cpp` into reusable service/library code; fix legacy registration to use current PoP challenge/signature flow; expose start/stop/status lifecycle.
- [ ] **UD-4 — Verifier embed in `phantomxd`.** When enabled, start verifier subsystem inside daemon lifecycle; graceful shutdown; status visible via RPC.
- [~] **UD-5 — Pool service integration (partial).** `phantomxd --pool` provides embedded pool ledger/state + RPC/status integration. Default is `ledger_only` (honest). Transitional `managed_external` lets `phantomxd` supervise an external coordinator command (e.g. `poi-pool`) and expose coordinator status. **Official coordinator logic remains external `poi-pool` until full in-daemon coordinator is implemented and E2E-tested.** Full in-daemon scope (stratum/worker/dashboard, Core bridge, settlement/finality wiring) remains.
- [x] **UD-6 — Build/deploy/docs migration.** Removed standalone `phantomx-pool` and `phantomx-poi` binaries from CMake/install/tests/CI; docs updated to point to `phantomxd` embedded subsystems.

### Proposed config surface (draft)

```ini
# Subsystem enablement
pool.enabled=0
verifier.enabled=0

# Pool service (draft; scope depends on UD-5)
pool.listen=0.0.0.0:8750
pool.api_listen=127.0.0.1:8751

# Verifier / PoI worker (draft)
verifier.mode=verifier
verifier.rpc=http://127.0.0.1:8332
verifier.token=
verifier.domain=
verifier.bandwidth_mb=100
verifier.interval_seconds=10
```

### Acceptance criteria (planning -> implementation)

- One `phantomxd` process can run node only, node+verifier, node+pool, or node+pool+verifier based on config/flags.
- `phantomx-cli` can manage/query all exposed functions through `phantomxd` RPC.
- Enabling a subsystem has clear, observable behavior; no silent stub behavior.
- Standalone `phantomx-poi`/`phantomx-pool` deprecation is documented with migration steps.

## Phase 1 — Architecture & Audit
- [x] Baseline build/test run recorded (12/12 PASS in build/dev at audit time).
- [x] Storage code remnants removed/disabled (VerifierType storage/both, PoolRole storage, KeyRole storage, storage role mapping).
- [x] Major storage-subsystem references removed/patched in code/docs; remaining historical diagram/text cleanup completed in P0.
- [x] Tokenomics decision finalized: master plan is 90% PoI contributors / 10% verifiers, no pool subsidy category. Code/docs/config/tests reconciled.
- [x] Created/refreshed: VERIFIER_PROTOCOL, AGGREGATOR_PROTOCOL, THREAT_MODEL, ROADMAP, architecture audit report; updated ARCHITECTURE/CONSENSUS/PROOF_OF_INTERNET/TOKENOMICS/KNOWN_LIMITATIONS partially.

## Phase 2 — Core Foundation
- [x] Canonical serialization/types/amount/fixed-point/hash/crypto interfaces (existing + added `common/amount.hpp`, `common/chain_params.hpp`).
- [x] Block/header/tx/outpoint/address/chain params/genesis/error/logging present.
- [x] Deterministic hash/serialization tests passing (ctest 12/12).

## Phase 3 — UTXO & Transactions
- [x] UTXO/mempool/tx validation/tx_builder/p2pk ed25519 signing present; regtest_e2e + unit tests pass.
- [ ] Dust rule and full tx-size/fee policy documentation still need explicit final spec.

## Phase 4 — Chainstate DB
- [x] SQLite chain DB with TransactionGuard atomic apply/disconnect, undo, recovery, snapshot/verify present.
- [x] AssumeUTXO-style checkpoints are compiled into chain parameters, loaded automatically, and verified by nine unit tests covering replay, tampering, pending validation, resync, built-in descriptors, disabled descriptors, and network mismatch.
- [ ] Full PoI+Verifier finality-aware reorg prevention and deeper crash-consistency/property tests still needed.

## Phase 5 — P2P & Sync
- [x] Network/P2P modules and genesis/mainnet/testnet/regtest params exist; network tests pass.
- [x] Built-in seed nodes and bounded peer discovery from ADDR messages are compiled into chain parameters; six chain-parameter tests cover seed normalization, ports, and invalid ports.
- [x] P2P shutdown race fixed: peer threads are joined under the same lock that owns them, and zombie joins cannot escape the maintenance thread; network tests pass 20/20 consecutive runs.
- [ ] Full multi-node regtest sync, hardened peer scoring/ban/rate-limit/malformed-message protection need deeper adversarial tests.

## Phase 6 — PoI Engine
- [x] PoI modules exist (identity/measurement/challenge/evidence/scoring/anti_sybil/simulator); unit/anti-sybil tests pass.
- [x] Verified PoI Power comes only from fresh pool-observed/Core-attested measurements; declared capacity remains configuration-only across Qt, pool, gateway, and browser views.
- [x] Token-free v2 worker protocol and pool-side Core session bridge are live; workers never receive Core RPC credentials and the pool heartbeats Core only after certificate verification.
- [ ] Stronger anti-Sybil/collusion defenses remain; PoI measurement is not Sybil-resistant by itself.

## Phase 7 — Verifier Network
- [x] Verifier registry/assignment/service foundation exists; verifier tests pass.
- [x] D14 evidence covers PoP-verified registration, signed attestation, 12,500 PHX eligibility from height 8000 with one bootstrap verifier before activation, one-node identity binding, and quorum derivation.
- [ ] Authenticated worker delivery, production dispute/slashing governance, and full rotation/failure-recovery operations remain outside the local harness.

## Phase 8 — Aggregator Engine
- [x] Aggregator module: attestation collection, duplicate/conflict/quorum checks, certificate build/sign/verify, certificate store/lookup, dispute open/resolve, assignment register/get/rotate.
- [x] Persistence: file state + SQLite DB index (`aggregator.db`, cert_hash PK, assignment/subject indexes, full cert+attestations). Daemon loads/saves.
- [x] RPC wiring: aggregator_register/list/set_status, submitattestation, buildcertificate, getaggregation, getcertificate, verifycertificate (stored cert full verify + signature-only fallback), dispute/assignment RPCs.
- [x] Unit tests including SQLite roundtrip (`tests/unit/test_aggregator.cpp`).
- [x] D14 live evidence covers canonical certificate selection, conflicting/tampered/fake certificate rejection, pool-side full certificate verification, and deterministic I5 best-per-pool recheck before each Core heartbeat.
- [ ] Production arbitration/slashing governance remains blocked on governance/design.

## Phase 9 — PoI+Verifier Consensus & Finality
- [x] PoI+Verifier foundation: vote/QC verify, equivocation detection, finalize, timeout/view change, verifier rotation.
- [x] Hardening: lock/unlock by view, precommit-vs-lock rejection, finalize lock/locked_view, save/load persistence including equivocations+votes, durable_path auto-persist, pacemaker hooks (backoff timeout/tick).
- [x] Fuzz/chaos unit tests: invalid vote fuzz, timeout/view chaos (executed in ctest).
- [x] BFT is finalization-only for pool-authorized candidates; `bft_propose` rejects self-proposal, and D14 live evidence binds each block to snapshot, certificate, QC, attested reward address, and finalized tuple.
- [x] Vote/QC WAL append and best-effort replay are present, with checkpoint resync covered by unit tests.
- [ ] Remaining: full pacemaker network round sync, crash-safe WAL replay as the primary recovery source (snapshot remains primary), unbiased production randomness, complete slashing/governance enforcement, full BftEngine<->P2PNode daemon wiring, and full Byzantine/partition/long-running cluster suite.

## Phase 10 — Rewards & Epoch Settlement
- [x] Reward split aligned to 90/10 (no pool) in code/config/tests; deterministic overflow-safe integer math, halving, claim Merkle/ClaimRegistry present.
- [x] Snapshot-based contribution-weighted settlement is implemented with deterministic integer atoms, duplicate-payout prevention across restarts, and honest failed-payout accounting that keeps atoms pending without inventing a txid.
- [ ] Full on-chain epoch settlement and persistent claim nullifiers remain; worker payouts are pool-ledger accounting and require a funded wallet controlling the pool reward address.

## Phase 11 — RPC & CLI
- [x] `phantomxd`/`phantomx-cli` exist; RPC server, auth token, basic rate limit, node handlers present; smoke tests pass.
- [x] RPC token generation, RBAC roles/allowlists, per-method audit log, request/time limits, and safe P2P shutdown hardening are present and covered by smoke/network tests.
- [ ] Full required RPC method coverage and stronger production authorization policy remain; RPC documentation covers current method groups but not every proposed method.
- [ ] **Planned (UD-1):** `phantomx-cli` becomes a pure HTTP JSON-RPC client to `phantomxd` so all daemon-exposed node/pool/verifier functions are callable from one CLI. See "Planned Amendment — Unified Daemon Subsystems".

## Phase 12 — Wallet/Pool
- [x] Wallet/Qt/pool foundations exist in repo.
- [x] WS-5 through WS-10 are implemented in the local harness: pool-side Core bridge, explorer honesty, coinbase script decoding, live contribution rate, and network aggregate rate/target.
- [ ] Full secure key handling and mobile light wallet production flows remain: "Android and iOS are possible, but they have not been implemented yet. If there is no wallet on Android, the terminal can still be used."
- [ ] **Planned (`phantomx-wallet` CLI completion):** `apps/phantomx-wallet/main.cpp` is currently foundation-only. `create` works locally; `import`, `backup`, `restore`, `lock`, `unlock`, `balance`, `send`, `receive`, and `history` still need full implementation and node RPC integration. Planned work includes keystore encryption/password lock, secure backup/restore/import flows, RPC-backed balance/send/receive/history, clear error handling, and tests.
- [ ] **Planned (Qt RPC console & diagnostics parity):** Add Qt options/menus for advanced panels, including a **Console** for direct RPC calls, **Network/Peers** diagnostics, and other operational popup/panel tools. Goal: Qt reaches practical parity with daemon operations where appropriate, while remaining more complete as a desktop control surface. RPC console must enforce auth, redact secrets from logs, clearly label dangerous methods, and show raw request/response only when safe.
- [ ] **Planned (Qt first-run/key backup popup):** On first setup or first wallet open after loading, show a secure popup/flow prompting the user to back up private key / seed / key hex material as applicable. Apply the same secure backup/export UX to other relevant Qt key-management actions. Secrets must never be sent to RPC/server; require explicit user confirmation, backup verification guidance, and clear warnings.
- [ ] **Planned (Qt config editor & Verifier keystore setup):** Add a Settings option to edit node/Qt config (`.conf`/related settings) directly with validation, backup-before-save, and clear restart/apply warnings. Add a new **Verifier** tab (similar to PoI) to generate/regenerate a verifier keystore/wallet for running a verifier. The flow must let the user choose the keystore save location, and on completion display a full summary: created wallet/address, relevant key identifiers/public info (never expose secrets by default), keystore path, and required PHX eligibility/stake amount for verifier operation based on current network policy. Include secure export/backup guidance and explicit confirmation before overwriting existing keystore material.
- [~] **Planned (UD-2/UD-5):** `phantomxd` now supports embedded verifier/pool subsystem flags and status. **Verifier is embedded; pool coordinator remains external (`poi-pool`) until UD-5 full implementation.** Legacy `phantomx-pool`/`phantomx-poi` binaries are kept as deprecated transition wrappers after migration criteria pass.

## Phase 13 — Regtest Multi-node
- [x] Regtest config and E2E integration test exist; basic regtest flow passes.
- [x] Added foundation scripts: `scripts/start-regtest.sh`, `stop-regtest.sh`, `reset-regtest.sh`, `check-regtest.sh`, `create-regtest-wallet.sh`, `send-regtest-transaction.sh` (syntax checked).
- [x] D14 live regtest evidence records two pools (2 vs 4 workers), four PoP-verified verifiers, two aggregators, four BFT operators, six attested blocks, deterministic cross-pool allocation, correct coinbase binding, and no PHX spent for verification.
- [x] Propagation and finality acceptance is documented through height 2000 with compiled checkpoints, finalized indexer display, and owner-confirmed testnet READY; public exposure remains a separate deployment gate.

## Phase 14 — Security & Testnet Release
- [x] Initial security/threat docs created (`THREAT_MODEL.md`, `SECURITY.md`); test baseline passing.
- [x] Executed testnet evidence, operator guides, monitoring, fuzz/chaos unit tests, CI build/test fixes, and owner-confirmed TESTNET GO / VPS UNFROZEN / READY are recorded in `~/Music/Pengembangan/docs-phantomx/reports/` and `~/Music/Pengembangan/docs-phantomx/CHANGELOG_ACTIONS.md`.
- [ ] External independent audit, full partition/Byzantine/collusion cluster tests, release packaging, and long-running public testnet evidence remain. Mainnet remains NO-GO.
