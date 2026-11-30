<!-- CURRENT-STATUS-2026-11-30 -->
> **CURRENT STATUS (2026-11-30):** TESTNET **GO / READY**, VPS **UNFROZEN**, deployment **READY** (owner-confirmed). This D14 gate applies only to consensus-visible Core activation, not to the owner-confirmed testnet deployment status. Mainnet remains **NO-GO**. Public exposure is a separate deployment gate. See `docs/CURRENT_STATUS.md`.

# Mining-Path Consensus Change — Approved Plan with Gated Implementation Spec

## Status

**Policy decisions D1–D23 are approved or closed. Implementation may proceed only for non-consensus surfaces listed here. Consensus-visible Core activation and mainnet rollout remain blocked until the D14 evidence gate passes. This gate does not change the owner-confirmed TESTNET GO / READY deployment status.**

- Raised by owner on 2026-11-29: a significant change to the mining-path consensus is expected.
- Owner supplied the requirements on 2026-11-29; they are recorded below. Decisions D1–D23 are **approved or closed**; exact implementation constants are fixed in I1–I7, and the remaining work is evidence and gated implementation.
- Requirement 3 originally included a solo mode. On 2026-11-29 the owner decided **solo pool / solo mining is out of scope and must not be implemented**. The plan now covers pool mode only.
- On 2026-11-29 the owner accepted the risk of a worker declaring someone else's payout address: spending that reward requires the recipient's keystore, and there is no direct gain for the miner. This closes the address-ownership proof question (C3) but not worker-abuse controls (C1/C2).
- Owner also requires a **multi-pool model**: more pools are better, third parties may run their own PoI pools, and a Qt user switches pools by changing only the pool domain (still no auth token). Verifiers, aggregators, and BFT operators are now public, not owner-operated.
- On 2026-11-29 the owner rejected an owner-controlled pool registry: pool creation must be permissionless. Block allocation should favor pools with more verified shares but still give smaller pools a real chance, with a smaller block share than large pools. This policy is consensus-visible and needs formal parameters.
- On 2026-11-29 the owner chose the automatic option: the coinbase contributor share is paid to the pool address carried in the verifier-attested candidate, with no manual reward-address config. A pool operator only needs to run the pool.
- On 2026-11-29 the owner changed the verifier decision: verifiers are to be **open to the public**, not owner-only.
- Before implementation, the owner requires a test with two different pools: one pool with 2 workers and one pool with 4 workers, with public verifiers enabled.
- On 2026-11-29 the owner approved D13 conditionally: public verifier rules are accepted provided normal operation holds with no bugs and no incorrect coinbase payment, and approved D14 as the pre-implementation test gate.
- On 2026-11-29 the owner also opened the **aggregator** and, later, the **BFT operators** to the public; BFT remains finalization-only.
- On 2026-11-29 the owner chose an **open registry** for public verifier eligibility (D16), deduplicated by a mandatory 20,000 PHX eligibility threshold and one node identity per verifier (D17).
- On 2026-11-29 the owner chose the same-height conflict rule: if two blocks exist at the same height, the candidate from the **higher verified contribution** pool wins. This case is expected to be rare.
- On 2026-11-29 the owner added a verifier eligibility threshold: **20,000 PHX** is mandatory to register as a verifier. Any send of even 1 PHX from that verifier's eligibility output makes the address ineligible; the minimum stays 20,000 PHX.
- On 2026-11-29 the owner rejected premine. Verifier eligibility-threshold requirements activate at **height 8000**; before that, only one bootstrap verifier address exists, needs no PHX threshold, and must never send PHX. The bootstrap verifier can accumulate 20,000 PHX from its 10% share by height 8000 (8,000 × 2.5 PHX).
- On 2026-11-29 the owner made BFT operators public (D15), and required one verifier to run on exactly one node/VPS (one verifier identity per node identity).
- On 2026-11-29 the owner clarified: verifier, aggregator, and BFT do **not** spend, transfer, or need PHX in order to perform verification. PHX is not a verification fee. The 20,000 PHX is only a verifier eligibility threshold; aggregators and BFT operators have no PHX requirement.
- On 2026-11-29 the owner approved **D19–D22**: any outgoing PHX from a verifier revokes eligibility; an exit/cooldown/penalty path exists; one verifier binds to one node/VPS; BFT is public, finalization-only, with identity/quorum/equivocation rules.
- On 2026-11-29 the owner approved **D23** with a stricter rule: the bootstrap verifier address must **never send PHX**, and the wallet/keystore that will act as verifier must be generated and secured **before the chain starts from genesis**. No PHX is premined; genesis binds the verifier address/node key as an identity parameter only (private key material is never placed in the genesis file).
- On 2026-11-29 the owner approved **D1–D5, D7, D8, D10, and D11** following the recommended designs. D10 is explicitly approved for Qt integration: Qt must use the pool-scoped worker ID.
- On 2026-11-29 the owner set the overall acceptance criterion: the blockchain must run normally with no bugs, no sudden stall in block production, and no fake verification; all work must follow the recorded plan.
- Requirement 3 asks for Qt PoI page changes; D10/D11 approve the domain-only, token-free Qt implementation. Qt source/QML changes are allowed under this spec but do not authorize consensus activation.
- Source changes are limited to the token-free client/pool surfaces and deterministic tests until D14 evidence passes. Consensus-visible Core activation and reward-binding changes remain gated; they do not block the owner-confirmed testnet deployment status.

## Current Baseline (do not restate from deprecated docs)

- BFT is a **finalization stamp only**. It does not create blocks, elect independent validators, or run a separate consensus path.
- Block creation is fail-closed and requires a live, authorized pool session: worker registration, current-epoch accepted contribution snapshot, verifier attestation, aggregator certificate, BFT/QC finality stamp, and a bound reward address.
- Local autoproduce, daemon-only production state, RPC block generation, BFT self-proposal, genesis/seed retry as production authority, and wallet-derived reward fallback are prohibited.
- Reward binding is `90% PoI contributors / 10% verifiers`, no pool subsidy, derived from verified contribution — not block count.
- Finality evidence binds `(block_hash, height, epoch, snapshot_id, session_id)`; propagation/indexer evidence is required before a block is displayed as final.
- `docs/CONSENSUS.md` contains deprecated PoI+Verifier wording. It is historical only and must not be used as a basis for this change.
- Controlling reference: `docs/ROADMAP.md` → `Master Plan Amendment — Pool-Authorized PoI Production (2026-11-27)`, invariants 1–14 and workstreams WS-0..WS-11.

## Owner Requirements Recorded (2026-11-29)

1. **Credential-free contribution.** Mining should not require a wallet keystore or a pool auth token. The only worker-supplied identity fields should be a worker name and a payout address.
2. **Internet-native thin miners.** Mining must work from a terminal or an ESP32-class IoT device with only an internet connection. The chain is designed to be mined over the internet, so a full node, local wallet keystore, and desktop Qt client must not be prerequisites for contributing work.
3. **One minimal config surface, including in Qt.** Pool mode (shared PoI) uses only pool domain + worker name + payout address. This must work identically in Qt, terminal, and IoT clients. The Qt PoI page keeps mining with those fields only; no mode selector and no solo option.
   - **Owner decision (2026-11-29):** solo pool / solo mining is dropped. No solo config, no solo production path, and no solo UI option are to be implemented.
4. **Permissionless multiple pools.** Anyone may operate a PoI pool without owner authorization or a registry. More pools are considered better. In Qt, switching pools is only a matter of changing the pool domain; no auth token is involved.
5. **Fair block allocation across pools.** Pools with more verified shares should win more blocks, but small pools must still win blocks; their block percentage must be smaller than that of large pools and not simply equal to the large pool's total-share ratio. Round-robin-style fairness is requested; exact parameters are fixed in I5.
6. **Automatic pool contributor reward address.** The 90% contributor coinbase share goes to the pool address carried in the verifier-attested candidate. No manual reward-address config is required; a pool operator only runs the pool. That pool then redistributes the share to its own mining workers.
7. **Public verifiers.** Verifier operation is open to the public with a 20,000 PHX eligibility threshold and one node identity. The earlier owner-only verifier model is superseded.
8. **Required pre-implementation evidence.** Test two pools — one with 2 workers, one with 4 workers — using public verifiers, public aggregators, and public BFT operators, with no bugs and no incorrect coinbase payment, before any code change is accepted.
9. **Public aggregator.** Aggregator operation is open to the public, alongside public verifiers.
10. **Verifier eligibility threshold of 20,000 PHX.** A verifier address must hold 20,000 PHX to be eligible; sending even 1 PHX from that address removes eligibility. This is an eligibility condition, not a payment for verification.
11. **No premine; phased eligibility-threshold activation.** Before height 8000 there is exactly one bootstrap verifier address with no PHX threshold requirement. That address must never send PHX. From height 8000 onward, verifier eligibility requires the 20,000 PHX eligibility threshold, funded from accumulated verifier rewards, and the open registry becomes active.
15. **Genesis verifier provisioning.** Before the chain starts, the owner must generate and secure the wallet/keystore intended as the bootstrap verifier and fix its verifier address and node key in the genesis configuration. This is an identity parameter, not a premine; no private key is published in genesis.
12. **One verifier per node/VPS.** A verifier identity is bound to exactly one running node/VPS identity; duplicate node use or duplicate verifier registration is rejected.
13. **Public BFT operators.** BFT finalization operators are public (D15), while BFT remains finalization-only and never a block producer.
14. **No PHX cost for verification work.** Attestation, aggregation, and finalization consume no PHX and require no PHX from aggregators or BFT operators. Only verifier eligibility uses the 20,000 PHX threshold.

**Owner rationale on payout identity (2026-11-29):** a third party cannot benefit from naming someone else's address, because claiming/spending the reward requires that wallet's keystore. No proof of address control is required from the worker. This is a risk acceptance for address misbinding, not a claim that worker identity is authenticated.

The same simple config model applies to all pool-mining devices. Requirements 1–3 do not remove verifier attestation, aggregator certification, BFT finalization stamping, or reward settlement. Roadmap invariant 4 and WS-1 remain intact: no local autoproduce, daemon-only production, RPC block generation, or BFT self-proposal.

## Constraint Conflicts to Resolve Before Design

| # | Conflict | Current rule/evidence | Decision needed |
|---|---|---|---|
| C1 | Worker name + address are self-declared and require no secret | Roadmap invariants 1, 5, 9 and WS-0 require a live authorized session and a bound reward address; `docs/POOL_PROTOCOL.md` requires registration/auth and Sybil controls | **Partly closed (owner decision 2026-11-29):** no proof of address control is required. Still open: define worker/session uniqueness without a token. Existing Qt convention derives worker ID as `address.workername` (`docs/CHANGELOG_ACTIONS.md`); confirm whether that remains the canonical identity. |
| C2 | Removing the pool auth token from the worker path | `docs/POOL_PROTOCOL.md`: hash token foundation, strong auth/TLS/rate limit required in production; `docs/security/PHANTOMX_POOL_ACCOUNTING_AUDIT.md`: no ownership proof at submit time | **Risk partly accepted (2026-11-29):** impersonation for payout has no direct gain for the attacker. Still open: duplicate/replayed submissions and Sybil amplification need server-side controls; rate limits alone are not identity but can bound abuse. Define what replaces token-based session authority. |
| C3 | Address as payout binding without proof of control | Roadmap invariants 5, 6, 9: coinbase pays the accepted session's reward address and maps one-to-one to a snapshot | **CLOSED (owner decision 2026-11-29):** any declared payout address is accepted; no proof of keystore/address control. Rationale: only the keystore holder can spend the reward, so naming another address does not benefit the miner. Residual non-theft risk (third party inflating another address's apparent contribution, griefing, or false attribution) is accepted for now and should be monitored in accounting/audit reports. |
| C4 | Fail-closed production | Roadmap invariant 3 / WS-0: no session, token, attestation, certificate, QC, or valid reward address means zero blocks | Decide what "no auth token" means for the fail-closed gate: the pool may still hold session/authority state internally, but the worker no longer presents a token. Do not weaken to best-effort production. |
| C5 | Thin miner cannot be a block producer | Roadmap invariant 4 / WS-1: local autoproduce, daemon-only state, RPC generation, BFT self-proposal, and fallback production are prohibited | Confirm that terminal/ESP32 clients only register, submit work, and read status; block creation remains on the authorized Core/pool path. |
| C6 | ESP32-class resource and network limits | PoI measurement is pool-observed, sampled, and freshness-bounded; docs currently describe Qt/pool dashboard flows | Define a minimal wire protocol: small JSON, short request bodies, no client-side signing library requirement, TLS feasibility on device, bounded retries, clock/skew handling, and per-device/per-IP rate limits. |
| C7 | What "internet mining" measures | PoI is contribution over internet connectivity; declared capacity is not measured throughput; `PoI Threshold` is `not_available` | Specify whether an ESP32's measured download/upload counts normally, is weighted differently, or is capped; avoid presenting declared capacity as live speed. |
| C8 | ~~Verifier/aggregator/BFT path unchanged or changed~~ | **RESOLVED (2026-11-29):** roles remain attestation → certificate → finalization, but verifiers, aggregators, and BFT operators become public. | Role/function is unchanged (attestation, certification, finalization-only BFT); operator admission and trust model are changed. Public identity/quorum/certificate rules are recorded in C20/C21/C25. No PHX is required to perform any of these roles. |
| C9 | ~~Solo mode reintroduces an independent production path~~ | **CLOSED (owner decision 2026-11-29): solo pool / solo mining is out of scope.** Invariant 4 / WS-1 is preserved. | No solo authority model, no daemon producer, no solo production path. |
| C10 | ~~Solo reward binding without a pool domain~~ | **CLOSED (owner decision 2026-11-29).** Pool-mode reward binding remains unchanged. | No solo payout/split decision needed. |
| C11 | Qt currently has token-based pool config | `apps/phantomx-qt/qml/pages/PoiPage.qml` has domain, pool URL, worker name, and pool token fields; `WalletService.cpp` uses identity-bound `startpoi` / `stoppoi` and pool session state | Decide exact UI/state behavior for pool mode without token: remove/disable the token field, keep worker name/address/domain, and clear stale session state on Stop/config change. No mode switching and no fallback path. |
| C12 | One config model across Qt, terminal, and IoT | Requirement 3: same simple fields on every pool-mining device | Define canonical config keys: worker name, payout address, pool domain. A pool token must never be required. |
| C13 | ~~Solo success expectations and honesty~~ | **CLOSED (owner decision 2026-11-29).** | No solo status/warning design. Existing honesty rules for pool mode continue to apply. |
| C14 | Permissionless pools remove the owner registry | Core currently has one `poolPoiRewardAddress` and one operator shared secret (`src/rpc/node_handlers.cpp`); `docs/REWARD_DISTRIBUTION.md` documents one `reward.pool_poi_address` | Replace registry with self-declared pool identity and reward address carried inside the candidate/snapshot and covered by verifier attestation + aggregator certificate. Core validates address format and evidence, not pool authorization. Any pool may set its own contributor reward address; unattested pools get no blocks. |
| C15 | Block allocation across permissionless pools | Roadmap invariant 2 is one candidate per snapshot; many pools mean many snapshots | Normal slots use deterministic sublinear weighted round-robin: more verified shares → more blocks, small pools still get slots, big pool's block ratio below its exact share ratio. If two candidates still appear at the same height, the one with higher attested contribution wins; tie-break by canonical `pool_id`/`certificate_id`. Expected rare. This is consensus-visible and needs versioned parameters. |
| C16 | ~~Decentralization goal vs owner-only verifiers~~ | **SUPERSEDED (2026-11-29): verifiers are now public.** | No owner-only verifier assumption. Public verifier identity, anti-Sybil, quorum, and reward eligibility must be designed instead. |
| C17 | Qt switches pools by domain only | Current Qt caches worker ID, session, rate state, and pool URL; `stopPoi()` sends `/api/poi/offline` on worker/pool URL change | Domain change must revoke old session and clear cached state before enrolling with the new pool; no cross-pool token or state reuse. Worker ID should be scoped by pool to avoid attribution collisions. |
| C18 | Network metrics across many pools | Roadmap WS-10 requires Network Contribution Rate/Target from all active miners | Aggregate across all pools with attested snapshots in the epoch, not one pool/domain. Do not present one pool's rate as network rate. |
| C19 | ~~Pool reward address: config or automatic~~ | **CLOSED (2026-11-29): automatic from verifier-attested candidate.** No manual operator config for the coinbase destination. | Core reads `pool_poi_reward_address` from the attested snapshot/candidate; legacy `reward.pool_poi_address` is not used in this pool mode. Worker payout addresses remain pool-ledger identities, not coinbase outputs. |
| C20 | Public verifiers need identity/quorum rules | Current verifier allowlist/rotation is owner-configured; `docs/PROOF_OF_INTERNET.md` requires independent attestation and forbids self-verification | **D16/D17 resolved (2026-11-29): open registry with a 20,000 PHX eligibility threshold**, one verifier per address/node. No PHX is spent for verification. Any spend from the eligibility address revokes status. D13 conditional acceptance still applies. |
| C21 | Public aggregator needs certificate trust rules | Aggregator certificate is currently owner-controlled; opening it removes that trust anchor | Use the public aggregator protocol above: certificate is a bundle of verifier attestations, verified by Core against eligible verifiers and exact snapshot hash; one canonical certificate per `(epoch, snapshot_id)` by deterministic tie-break; no self-attestation. |
| C22 | Eligibility-threshold activation must be phased without premine | `README.md` states zero premine; a 20,000 PHX eligibility threshold cannot exist at genesis | Consensus height gate: `verifier_eligibility_activation_height = 8000` (owner proposal, D18 closed as no premine). Before it, one bootstrap verifier address, no PHX threshold. At/after it, threshold required and open registry active. Bootstrap verifier must have accumulated 20,000 PHX from 10% rewards by then. |
| C23 | "Send 1 PHX revokes verifier" needs an enforceable rule | In a transparent UTXO chain, a balance is not an eligibility proof; wallet coin selection could spend any UTXO | Enforce the 20,000 PHX as a dedicated eligibility output/UTXO, not a verification fee. D19 approved: any outgoing PHX from any UTXO of the verifier address revokes eligibility immediately; bootstrap verifier never sends PHX. No PHX is consumed by attestation/certification/finalization. |
| C24 | One verifier per node/VPS | IP address can change and NAT can share one IP | Bind verifier identity to a node identity pubkey; registration and heartbeat must be signed by that node key. Reject a second verifier registration for the same node key or the same verifier address. |
| C25 | Public BFT needs its own admission rule | D15 makes BFT public, but BFT finalization trust must not become arbitrary | Define BFT operator identity/node binding, view/vote domain separation, quorum, and equivocation evidence. No PHX is required for BFT finalization. BFT remains finalization-only and cannot create blocks or payout destinations. |
| C26 | Verifier reward depends on active eligibility | 10% verifier share currently uses configured allowlist/heartbeat | Only addresses with an active 20,000 PHX eligibility threshold, one node identity, and fresh attestation heartbeat are eligible for the 10% share. Offline, revoked-threshold, or duplicate-node verifiers receive zero and consume no slot. No PHX is spent to earn or claim the share. |

## Impact Map (Provisional)

- MiningPool (runtime in the sibling repository `MiningPool`): current endpoints are `/api/poi/register`, `/api/poi/submit`, `/api/poi/offline`, `/api/poi/info|stats|workers|worker`, plus `/api/speedtest/*`; token-free enrollment, per-pool worker/session state, rate limits, abuse controls, snapshot/reward binding.
- Core node: unchanged production authority; continues fail-closed candidate creation. No registry and no manual reward config; reads the self-declared pool reward address from the verifier-attested candidate, and applies deterministic cross-pool allocation (C14/C15/C19). No solo/RPC block-generation path.
- Qt wallet: no longer the only mining entry point; PoI page keeps pool-only fields (worker name, payout address, pool domain), no token field, no mode selector, no solo option. Changing the domain revokes the old session and enrolls with the new pool (C17).
- Verifier / aggregator / BFT: verifier is one bootstrap address until height 8000, then public with a 20,000 PHX eligibility threshold and one node identity. The bootstrap verifier never sends PHX; its wallet/keystore is provisioned before genesis, with address/node key in genesis config and no premine (D23). Aggregators and BFT operators are public and require no PHX. BFT remains finalization-only (C20/C21/C22/C25/P26). Verifiers earn the 10% share only while eligible.
- Genesis configuration: new consensus-visible identity parameter for the bootstrap verifier address and node key. No PHX allocation at genesis; no private key material is published.
- Explorer/indexer: honest display of contribution rate, finality evidence, and worker identity/address; network metrics aggregate across all pools with attested snapshots (C18), without implying token-based authentication.
- Docs/protocol: `docs/POOL_PROTOCOL.md`, `docs/PROOF_OF_INTERNET.md`, `docs/ROADMAP.md` master plan amendment, `docs/REWARD_DISTRIBUTION.md`, and any new thin-miner wire spec must be reconciled before implementation.

## Proposed Design — Flexible Pool Mining Access (Plan Draft)

### Current implementation facts used

- Runtime MiningPool lives in the sibling repository `MiningPool`; Phantomx only documents the protocol foundation. Its PoI API is `/api/poi/register|submit|offline|info|stats|workers|worker` and `/api/speedtest/*`.
- Qt currently auto-generates a UUID pool token when the token field is blank (`WalletService.cpp`), sends `auth_token` on registration, and derives worker ID as `address.workername`.
- Core derives the session token from `poolSharedSecret|workerId|epoch|evidenceHash` and `poi_session_heartbeat` requires an exact match; measurement bytes are MAC'd by the pool and attested to Core.
- Core currently has one `poolPoiRewardAddress` for the contributor coinbase share and owner-configured verifier addresses; worker reward address is only a pool-ledger payout identity.
- Pool-observed measurement values (`value_source == "pool_observed"`, `download_proof_verified`) are the only accepted live PoI inputs; wallet-supplied Mbps/RTT/capacity are informational only.

### Goals and non-goals

Goals:
- One minimal worker config on every client: `pool_domain`, `worker_name`, `payout_address`.
- No wallet keystore, no pool auth token, and no signing key on Qt, terminal, or IoT miners.
- Qt mining remains available and uses the same config as other clients; switching pools in Qt requires changing only `pool_domain`.

Non-goals (explicitly unchanged):
- No solo mining, no RPC block generation, no local autoproduce, no BFT self-proposal.
- No change to the role of verifier attestation, aggregator certification, BFT finalization stamping, or propagation/indexing, but verifier participation becomes public and must get new identity/quorum rules.
- No change to the `90/10` contributor/verifier split, coinbase mechanism (attested pool contributor address + public verifier allocation), snapshot accounting, or payout batching.
- No change to PoI evidence rules: self-reported samples are never final without verifier attestation.

### Config surface

| Field | Required for | Meaning | Notes |
|---|---|---|---|
| `pool_domain` | pool mode | Host (and optional port) of the MiningPool API | This is the **only** field a Qt user changes to switch pools. Derives HTTP endpoints; HTTPS required outside loopback/regtest. Any pool may be used; validity comes from verifier-attested evidence, not owner authorization. |
| `worker_name` | pool mode | Human-chosen label, scoped to payout address and pool | Canonical worker ID is `pool_id/address.workername`, extending the existing Qt `address.workername` convention for multi-pool. |
| `payout_address` | pool mode | Valid PHX address recorded in pool ledger as payout identity | Never a coinbase recipient; only the keystore holder can spend the later batch payment |
| `pool_poi_reward_address` | automatic, not a worker config | Destination of the 90% contributor coinbase share, then redistributed by the pool to its workers | Carried in the verifier-attested candidate; no manual operator config. A pool operator only runs the pool. This is not a worker credential. |

No `pool_token`, keystore path, private key, or RPC secret is exposed to the miner. Operator-level secrets between the Core daemon and the pool are a separate configuration concern and are not worker credentials.

### Flow

1. **Enroll:** client sends `worker_name`, `payout_address`, `role=poi`, `client_type`, `protocol_version` to the pool. Server validates the address, canonicalizes `worker_id = pool_id/address.workername`, and returns an idempotent worker record plus the current epoch/challenge parameters. No secret is returned. The pool derives `pool_id` from its own domain/public key; the client never sends a token.
2. **Measure:** pool issues a challenge nonce with expiry and measurement target. Client performs the supported internet work (download/upload sample, uptime heartbeat, relay receipt where applicable) and keeps the payload small for ESP32-class devices.
3. **Submit:** client posts the challenge ID, worker ID/name/address, epoch, timestamp, and measured sample. Server enforces freshness, duplicate nullifier, per-worker/per-address/per-IP bounds, and evidence format before accepting. Verifier attestation remains mandatory before the sample counts toward a snapshot.
4. **Session:** liveness is server-side, keyed by `worker_id`, derived from accepted shares/heartbeats. An explicit stop is idempotent; Qt clears cached rates/session on Stop or config change. No client token is needed to start or stop.
5. **Snapshot and block:** unchanged pool-authorized state machine. One accepted epoch snapshot → verifier attestation → aggregator certificate → one Core candidate → BFT stamp → peer propagation → indexer → explorer.
6. **Settlement:** unchanged in shape. Coinbase pays the selected pool contributor address from the attested candidate and the public verifier allocation; contributor rewards are batched by each pool to its accepted ledger payout addresses after maturity. Worker never signs a claim.

### Multi-pool model

- Any party may run a pool; no owner authorization or registry. A pool is a contribution aggregator, not a verifier and not an independent block producer.
- Pool identity is self-declared but bound to evidence: `pool_id` is derived from the pool's canonical endpoint/public key and its contributor reward address. The reward address is carried in the candidate/snapshot and must be covered by verifier attestation and aggregator certificate. Core validates format and evidence, not membership.
- Because there is no registry, the pool-to-Core shared secret/MAC cannot be a global owner secret. Replace it with verifier attestation as the trust anchor: Core accepts a pool candidate only when public verifiers attest the exact `(pool_id, reward_address, epoch, snapshot_id)` tuple. No pool self-verification.
- Verifiers, aggregators, and BFT operators are public (owner decision 2026-11-29). Verifiers need a 20,000 PHX eligibility threshold and one node identity (C20); aggregator certificates need identity and conflict rules (C21); BFT operators need identity/quorum/equivocation rules and remain finalization-only (C25).
- Coinbase contributor share goes to the `pool_poi_reward_address` carried in the verifier-attested candidate; no manual config (C19). The worker's payout address remains that pool's ledger payout identity. The pool pays its workers from its own 90% share after maturity.
- Exact worker identity is scoped per pool: `pool_id/address.workername`. The same worker name/address in two pools is two separate ledger identities and is reported separately.
- Cross-pool block allocation is deterministic, sublinear weighted round-robin (C15): more attested shares → more blocks; smaller pools still get slots; a large pool's block ratio is below its exact share ratio. If two candidates appear at the same height, the higher-attested-contribution candidate wins (rare case). Exact constants are consensus-visible and must be approved/versioned.
- Candidate rule shape (parameters fixed in I5; live regtest evidence still required):

```text
S_i = verifier-attested contribution shares of pool i in epoch
eligible: S_i >= min_verified_shares
w_i = sqrt(S_i) + small_floor          # concave: big pool wins more, but below its exact S_i ratio
cap_i = min(w_i, max_pool_slot_fraction * epoch_slots)   # soft fairness target, never a production stop
slots = largest_remainder(w_i / Σw, epoch_slots) with cap applied
if every eligible pool is capped: redistribute remaining slots by weight
proposer(height) = canonical hash order over pools with remaining slots, seeded by (epoch, height)
```

- The cap is a **soft** fairness target. All `epoch_slots` must always be assigned; a cap must never leave an epoch with unassigned slots and stall block production.
- The floor must be tied to verified contribution, not pool count, so splitting a pool into fake pools cannot farm extra guaranteed slots.
- Network Contribution Rate/Target aggregate all pools whose snapshots are attested in the epoch; a single pool's dashboard only shows that pool's workers.

### Verifier eligibility threshold and registration model (plan draft)

- **Eligibility threshold:** exactly `20,000 PHX` per verifier identity, versioned as a consensus parameter. This is not a fee: no PHX is transferred, burned, or paid to perform verification.
- **Activation height:** `verifier_eligibility_activation_height = 8000`, versioned as a consensus parameter. No premine is created.
- **Genesis provisioning (D23):** before chain start, the owner generates and secures the bootstrap verifier wallet/keystore and fixes its verifier address and node pubkey in genesis config. Genesis contains identity only — no premined PHX and no private key material.
- **Phase 0 (height < 8000):** exactly one bootstrap verifier address, no PHX requirement, and **zero outgoing PHX from that address at any time**. It receives the verifier 10% share: `25 PHX × 10% = 2.5 PHX/block`, so 8,000 blocks accumulate 20,000 PHX before activation. Public pool/aggregator/BFT roles may operate, but verifier eligibility is restricted to this one address.
- **Phase 1 (height >= 8000):** the 20,000 PHX eligibility threshold becomes mandatory. The bootstrap address must still hold the threshold to remain eligible; the open verifier registry activates; new verifiers join only by meeting the threshold and binding one node identity.
- **Failure mode:** if any PHX ever leaves the bootstrap address, its verifier eligibility is revoked permanently. Its balance at height 8000 must be at least 20,000 PHX; otherwise no verifier is eligible and production fails closed until an eligible verifier exists.
- **Eligibility output:** registration references a dedicated PHX output/commitment proving the threshold. Eligibility checks that output, not a generic balance that can be reduced unnoticed.
- **Spend revocation (D19):** any outgoing PHX from a verifier address — including a 1 PHX transfer, and regardless of which UTXO is used — revokes verifier eligibility immediately. For the bootstrap verifier this applies at every height, before and after activation.
- **Exit path (D20 approved in principle):** an explicit exit with cooldown and any penalty conditions is approved; exact numeric parameters must be written into the spec before activation. The bootstrap verifier address is exempt from spending and therefore cannot use the exit path without permanent loss of eligibility.
- **One verifier = one node:** the registry binds `(verifier_address, node_pubkey, eligibility_utxo)`. Heartbeats and attestations are signed by `node_pubkey`. Re-registering the same address with a different node, or the same node with another address, is rejected.
- **Reward eligibility:** only active eligible verifiers with fresh heartbeats receive the 10% verifier share; inactive, revoked-threshold, or duplicate-node entries receive zero.
- **Aggregator and BFT:** neither requires PHX to operate. Aggregators bundle attestations; BFT operators finalize. BFT remains finalization-only and cannot create blocks, choose reward addresses, or mint coins.

### Public aggregator protocol (plan draft)

An aggregator is only a **bundler/notary** of verifier attestations. It has no authority to invent contribution, change a reward address, or create a block.

1. **Snapshot:** a pool publishes `S = (epoch, pool_id, pool_poi_reward_address, worker_contribution_root, units, window)` and `snapshot_id = SHA256d(canonical(S))`. Changing any field changes `snapshot_id`.
2. **Verifier attestation:** a public verifier independently checks the evidence and signs `Sig_v(PHX/verifier/attest/v1 || S || epoch || snapshot_id)`. Attestations are bound to the exact snapshot; no generic "this pool is good" claim is accepted.
3. **Certificate:** any public aggregator collects valid attestations and publishes `C = (snapshot_id, S_hash, epoch, attestation_set, aggregator_pubkey, aggregator_sig)`. Domain: `PHX/aggregator/certificate/v1`. The aggregator signature only proves "I bundled these attestations", not that the evidence is true.
4. **Core validation:** each attestation signature must verify against an eligible public verifier for that epoch, quorum must be met, the aggregator signature must verify, and every field in `C` must match the candidate's `(pool_id, reward_address, epoch, snapshot_id)`. Any mismatch rejects the block.
5. **No conflicting certificates:** at most one canonical certificate per `(epoch, snapshot_id)` is accepted. If several valid certificates exist, choose by deterministic rule: highest valid unique verifier weight, then lowest `certificate_id` as tie-break. Non-canonical certificates are ignored and logged as conflict evidence.
6. **No conflicting blocks:** the deterministic cross-pool allocation rule chooses the eligible pool for a height. A candidate is accepted only if it carries the canonical certificate and matches the chosen `(height, pool_id, snapshot_id)`. If two valid candidates still appear at the same height, the candidate with higher attested contribution wins; ties break by canonical `pool_id`/`certificate_id`. This fork-choice rule is expected to be rarely used.
7. **No self-claim:** an aggregator must not count its own verifier identity toward quorum for its own pool's snapshot; verifier attestations must come from independent eligible verifiers.

Verifier admission is now an open registry with a 20,000 PHX eligibility threshold and one node identity per verifier; see the verifier eligibility threshold model above. Aggregator certificates are valid only when built from attestations of those eligible verifiers.

### Protocol shape for thin clients

- HTTPS JSON only; small fixed request/response schemas; no client-side signing library requirement.
- Endpoints: enroll, challenge/status, share submit, heartbeat, stop, worker status. Map to the existing `MiningPool` surface: `/api/poi/register`, `/api/poi/submit`, `/api/poi/offline`, `/api/poi/info|stats|workers|worker`, and `/api/speedtest/*`. Do not invent a parallel service.
- Every request carries `protocol_version`; server rejects unsupported versions with a clear error.
- TLS is mandatory outside loopback/regtest. ESP32 deployment needs a documented CA bundle/fingerprint pinning strategy; no plaintext fallback on public networks.
- Timestamps are server-skew-tolerant within a bounded window; challenge nonce and TTL prevent replay.

### Component changes (design level)

- MiningPool: token-free enroll/submit/offline; current handlers forward `worker_id`, `operator_id`, `auth_token`, `role`, `worker_name`, `address`, capacity; remove the worker-supplied token, derive worker/session authority from accepted evidence and the pool's own internal state, keep server-side session/rate limits, duplicate/nullifier store, per-device limits, and unchanged verifier/aggregator interfaces.
- Core daemon: no new production authority. Currently `poi_session_heartbeat` requires an exact token derived from `poolSharedSecret|workerId|epoch|evidenceHash`; redesign so Core derives the expected session token itself and trusts verifier attestation instead of a global shared secret. Keep all fail-closed gates and add permissionless pool candidate validation plus deterministic allocation (C14/C15). Public miner endpoints must never expose block creation RPCs.
- Qt PoI page: remove the auto-generated UUID token path (`WalletService.cpp` currently generates one when blank), keep pool domain/worker name/address only, stop sending `auth_token`, send `/api/poi/offline` and clear cached worker/session/rates on domain change or Stop, show pool contribution status honestly.
- Terminal/IoT client: thin HTTP client implementing enroll/challenge/submit/heartbeat/stop; no node, wallet, or keystore.
- Explorer/indexer: unchanged finality evidence requirements; may display worker name/payout identity from pool-derived data without implying authentication.

## Implementation Specification — Exact Constants (Gated)

These values close the remaining "TBD" items in D2/D3/D5/D7/D8/D10/D20. They are the only values allowed in implementation and tests. Any change to the consensus-visible values (`worker_protocol`, `snapshot`, `allocation`, `verifier`, `bft`) requires a new owner decision and a version bump.

### I1 — Worker protocol and compatibility (D2)

| Constant | Value | Scope |
|---|---|---|
| `worker_protocol_current_version` | `2` | All new Qt/terminal/IoT clients and all worker endpoints |
| `worker_protocol_min_version` | `1` | Legacy compatibility only |
| `legacy_token_cutover_height` | `8000` | Same height as verifier eligibility activation |
| `legacy_token_policy` | v1 token fields are ignored below height 8000; rejected at height >= 8000. v2 requests containing `auth_token`/`authToken` are always rejected. | Pool-local, not consensus |
| `worker_request_max_bytes` | `16384` | `/api/poi/register`, `/api/poi/submit`, `/api/poi/offline`, `/api/poi/capacity` |
| `speedtest_finish_max_bytes` | `32768` | `/api/speedtest/session`, `/api/speedtest/finish` |
| `max_clock_skew_ms` | `300000` | Server-rejected client timestamps outside +/-5 minutes |
| `challenge_ttl_ms` | `120000` | Server-issued challenge nonce expiry |
| `retry_policy` | At most 3 retries with 1s/2s/4s backoff; 8s per-request timeout | Thin clients |

Core height is the cutover clock. If the pool cannot query Core height, legacy v1 requests remain accepted for compatibility; the pool must log the missing-height condition. New clients never send a token and never fall back to a token.

### I2 — Canonical identity and address rules (D10)

- `pool_domain` is the only user-configurable pool field. It canonicalizes to lowercase `host:port` (default ports: 443 for HTTPS, 80 for HTTP; loopback defaults to port 3000 and HTTP). Public non-loopback domains must use HTTPS.
- `pool_id = first_8_bytes(SHA256d(UTF8("PHX/pool/id/v1|" + canonical_pool_domain)))` encoded as 16 lowercase hex characters.
- `worker_id = pool_id + "/" + payout_address + "." + worker_name`.
- `worker_name` must match `^[A-Za-z0-9._-]{1,64}$`. Qt normalizes invalid characters to `-` and truncates to 64; the pool rejects non-conforming names.
- `payout_address` is self-declared. The pool validates only Bech32-like shape: `^(phantomx|tphx|rphx)1[02-9ac-hj-np-z]{25,90}$`, lowercase only. Test fixtures that intentionally use non-address labels are limited to unit tests and never enter coinbase.
- The same `payout_address`/`worker_name` in two pools produces two distinct worker identities and two pool ledgers.

### I3 — Pool-local anti-abuse limits (D3)

These are operator-configurable in `config/pool.yaml` under `worker_protocol`/`limits`. They bound resource use only; they are not worker authentication and do not affect consensus accounting.

| Limit | Default |
|---|---|
| `register_per_ip_per_hour` | 60 |
| `submit_per_ip_per_hour` | 600 |
| `offline_per_ip_per_hour` | 120 |
| `challenge_per_ip_per_hour` | 120 |
| `workers_per_payout_address_per_epoch` | 16 |
| `workers_per_ipv4_24_per_epoch` | 256 |
| `min_share_interval_seconds` | 50 |
| `nullifier_retention_epochs` | 4 |
| `max_request_body_bytes` | 16384 |

A rejected rate-limited request must not consume a contribution slot. Only pool-observed, verifier-attested shares count toward snapshots.

### I4 — Snapshot/certificate canonical encoding (D7)

- Canonical snapshot `S` is UTF-8 JSON with keys sorted lexicographically and no insignificant whitespace:
  `{"epoch":<uint64>,"pool_id":"<hex16>","pool_poi_reward_address":"<address>","units":<uint64>,"window":{"from":<uint64>,"to":<uint64>},"worker_contribution_root":"<hex64>"}`.
- `snapshot_id = first_32_bytes(SHA256d(canonical_json_bytes(S)))` encoded as 64 lowercase hex characters.
- Verifier signature domain: `PHX/verifier/attest/v1 || epoch || snapshot_id || canonical_json_bytes(S)`.
- Aggregator signature domain: `PHX/aggregator/certificate/v1 || epoch || snapshot_id || ordered_attestation_hashes`.
- Certificate ID is `first_32_bytes(SHA256d(canonical_json_bytes(C)))` where `C` keys are also lexicographically sorted.
- One canonical certificate per `(epoch, snapshot_id)`; conflicts resolve by highest count of distinct eligible verifier attestations, then lowest `certificate_id`.
- A reward-address change requires a new attested snapshot. Legacy `reward.pool_poi_address` is not read in this mode.

### I5 — Cross-pool allocation constants (D8)

| Constant | Value |
|---|---|
| `allocation_version` | `1` |
| `epoch_slots` | `100` |
| `min_verified_shares` | `1` |
| `allocation_floor` | `2.0` |
| `max_pool_slot_fraction` | `0.70` |
| `proposer_hash` | FNV-1a 64 over UTF-8 `epoch|height|pool_id|slot`, tie-break by lexicographically lowest `pool_id` |
| `same_height_conflict` | Higher `attested_shares` wins; tie by lexicographically lowest `pool_id`, then lowest `certificate_id` |

Algorithm: `w_i = sqrt(S_i) + 2.0`; largest-remainder apportionment of 100 slots; soft cap at 70 slots per pool. The cap is never a stop condition: all 100 slots must be assigned, with leftover slots redistributed by weight if every pool is capped. With 60 vs 240 attested shares, weights are about 9.75 and 17.49, producing 36/64 slots; the 4-worker pool wins more blocks but 64% is below its 80% exact share ratio, and the 2-worker pool still wins 36%.

### I6 — Verifier, BFT, and exit constants (D20–D23)

| Constant | Value |
|---|---|
| `verifier_eligibility_threshold_atoms` | `2000000000000` (20,000 PHX at 100,000 atoms/PHX) |
| `verifier_eligibility_activation_height` | `8000` |
| `bootstrap_verifier_address` | Genesis identity parameter; fixed before genesis |
| `bootstrap_verifier_node_pubkey` | Genesis identity parameter; fixed before genesis |
| `bootstrap_outgoing_phx_allowed` | `false` at every height |
| `verifier_attestation_min_quorum` | `2` distinct eligible verifiers from height 8000; bootstrap-only quorum of 1 below 8000 |
| `verifier_heartbeat_max_age_ms` | `180000` |
| `verifier_exit_cooldown_blocks` | `2016` |
| `verifier_exit_penalty_percent` | `10` percent of pending verifier rewards withheld to treasury, never burned |
| `bft_quorum_fraction` | `2/3 + 1` of registered public BFT identities |
| `bft_equivocation_slashing` | None (no PHX bond); equivocating identity is removed permanently |

No PHX is transferred, burned, or paid for attestation, aggregation, or BFT finalization. The 10% verifier coinbase share is an eligibility reward only.

### I7 — Gate status

Implemented and unit-tested now: token-free Qt/pool wire shape, domain-only Qt configuration, canonical worker/pool IDs, deterministic allocation simulation, and anti-abuse limit constants. Evidence: `docs/evidence/tokenless-worker-protocol.md` and `docs/evidence/two_pool_allocation.md`.

Recorded D14 evidence now covers the two independent pools (2 vs 4 workers), public verifier/aggregator/BFT operators, bootstrap-to-height-8000 behavior, negative tests (1 PHX spend, duplicate node, conflicting certificates, fake attestation, wrong coinbase, soft-cap/no-stall), and Core candidate/reward-address binding in `docs/evidence/live/README.md`. This is isolated regtest evidence, not a public testnet result. Consensus activation still requires owner review of that evidence and real testnet validation with no bugs, no stalls, no fake verification, and no incorrect coinbase payment.

## Problems Raised by This Design and Proposed Solutions

| # | Problem | Why it matters | Proposed solution | Status |
|---|---|---|---|---|
| P1 | Worker identity is self-declared | No secret means anyone can claim a name; duplicate names can corrupt audit attribution | Canonical `worker_id = pool_id/address.workername`, idempotent enrollment, audit log of `(worker_id, pool_id, address, client_type, protocol_version)`. Owner accepted the risk that a third party names another address; that party cannot spend the reward. | Closed by D10; implemented in Qt/pool wire shape |
| P2 | Sybil / fake workers can amplify apparent contribution | `PROOF_OF_INTERNET.md` states PoI is not Sybil-resistant by itself | Server-side issuance quotas per IP/subnet/address, per-epoch caps, duplicate-worker detection, and independent verifier attestation. Fake workers without verified work receive no reward; caps bound resource abuse. | Closed by D3; numeric limits fixed in I3 |
| P3 | Replayed or duplicated shares | Could double-count contribution and payouts | Server-issued challenge nonce with TTL, nullifier key `(worker_id, epoch, challenge_id)`, bounded timestamp skew, persisted duplicate checks. | Design proposal |
| P4 | Payout address declared without proof of control | Misdirected rewards, false attribution | Owner accepted this risk (C3). Validate address format only. Coinbase remains pool/verifier addresses; worker address is pool-ledger payout identity; claim still requires keystore. Monitor misattribution in audit reports. | Accepted by owner; monitoring to be defined |
| P5 | Removing worker token must not weaken Core fail-closed gates | WS-0/WS-3 require live authorized session, attestation, certificate, QC, and propagation before final display | Split credentials: no worker token; keep operator-level daemon↔pool secret, server-side session state, and all existing gates. Public miner API stays read/submit-only; no block-production RPC exposure. | Design proposal |
| P6 | ESP32 and terminal resource limits | TLS, JSON size, clock accuracy, and retries differ from Qt | Minimal fixed schemas, body/response caps, documented CA/fingerprint pinning, bounded retry/backoff, server-skew tolerance, no client signing, optional relay/uptime-only mode where bandwidth measurement is impractical. | Closed by D5; numeric profile fixed in I1 |
| P7 | Qt stale session on Stop/config change | Cached authorization or worker ID could survive a config change | Idempotent stop, clear cached rates/worker ID/session on Stop and on any config change, server expiry of session, no fallback path. Solo mode removed, so no mode-switch state machine. | Design proposal |
| P8 | Measurement honesty for small devices | Declared capacity is not live speed; cumulative counters must not be shown as rate | Keep rolling-window live rate separate from cumulative accounting; label `PoI Contribution Rate` / `Network Contribution Rate` / `Network Contribution Target`; `PoI Threshold` remains `not_available` where not measured. | Existing rule; apply to new clients |
| P9 | Legacy clients still send a pool token | Abrupt break would stop existing Qt users | Versioned protocol (`protocol_version`); legacy token field is ignored for version 1 below the cutover and rejected afterwards. New clients never send a token. | Closed by D2; cutover fixed in I1 |
| P10 | Public endpoint abuse / DoS | Token removal makes enroll/submit endpoints open to the internet | Body-size caps, per-IP/per-address rate limits, challenge issuance quota, anomaly logs, no heavy server work before format/freshness checks. | Design proposal |
| P11 | Permissionless pool has no pre-shared secret with Core | Core currently trusts a global `poolSharedSecret` MAC and one `poolPoiRewardAddress` | Move trust anchor to public verifier attestation: pool self-declares reward address, but it is covered by verifier signatures and aggregator certificate. Core validates evidence, not pool membership. | Design proposal |
| P12 | Fair-but-weighted allocation needs exact consensus rules | Owner wants big pools to win more, small pools still to win, but big pool's ratio below exact share ratio | Deterministic sublinear weighted round-robin: concave weight plus bounded minimum slot, largest-remainder tie-break, cap one pool's slot ratio, hash-order per height. Same-height conflict resolves to higher attested contribution, then canonical hash tie-break. Simulate before fixing constants. | Design proposal; consensus-visible |
| P13 | Pool Sybil / slot farming without a registry | A per-pool minimum slot can be farmed by splitting into many fake pools | Base weight on verifier-attested contribution/worker identities, not pool count. Apply minimum verified-contribution threshold for eligibility and cap total minimum slots; splitting labels does not create new attested shares. | Design proposal; parameter decision needed |
| P14 | Qt domain switch can leak old session state | Current Qt caches worker ID, rate fields, and session; changing pool URL already triggers `/api/poi/offline`, but token/session cache remains | On domain change: offline old pool, clear worker ID/session/rates, enroll fresh with new domain; identity scoped as `pool_id/address.workername`. | Design proposal |
| P15 | Network metrics become multi-pool | WS-10 requires network-wide rate/target | Aggregate rate/target across all pools with attested snapshots in the epoch; per-pool dashboards stay per-pool; explorer must not equate one pool with the network. | Design proposal |
| P16 | ~~Permissionless pools vs owner-only verifiers~~ | **SUPERSEDED (2026-11-29): public verifiers approved.** | Closed; replaced by P17–P19. | Closed |
| P17 | Automatic reward address must be bound to evidence | Without config, a pool could change its coinbase destination between snapshots | `pool_poi_reward_address` is part of the candidate covered by verifier attestation and aggregator certificate; Core uses that exact value. Any change requires a new attested snapshot. Legacy config is ignored in this mode. | Closed by owner decision (automatic); binding rule is design proposal |
| P18 | Public verifiers can be Sybils or attest their own pool | Old owner allowlist is gone; `PROOF_OF_INTERNET.md` forbids self-verification | Open registry deduplicated by 20,000 PHX eligibility threshold + one node identity; one identity one vote, deterministic epoch verifier set, quorum, conflict-of-interest rule excluding a verifier from its own pool's evidence. No PHX is spent for verification. | D13/D16/D17/D21 resolved; gate values fixed in I6 |
| P19 | Required two-pool test must be reproducible | Owner requires 2 workers vs 4 workers with public verifiers before implementation | Regtest scenario: two independent pools, 2 and 4 workers, public verifiers and public aggregators, attested snapshots, deterministic allocation over many epochs. Evidence: block counts, reward attribution, no conflicting candidates, correct coinbase payment, honest metrics. | Approved (D14); add to acceptance plan |
| P20 | Public aggregator can issue conflicting certificates | Certificate is no longer owner-controlled | Bundle-only certificate, signature verification, exact snapshot-hash binding, one canonical certificate per `(epoch, snapshot_id)` with deterministic tie-break, and no self-attestation. | Design proposal |
| P21 | 20,000 PHX eligibility threshold cannot exist at genesis without premine | Zero-premine is a documented product rule | Phase the threshold at height 8000; single bootstrap verifier before it, funded by 8,000 × 2.5 PHX = 20,000 PHX from the 10% verifier share. Bootstrap verifier never sends PHX; wallet/keystore is provisioned before genesis with address/node key in config, no premine, no private key in genesis. | Closed by owner decisions D18/D19/D20/D23 |
| P22 | "Send 1 PHX" must be mechanically enforceable | Balance-based checks can be bypassed by spending other UTXOs or coin selection | Dedicated eligibility UTXO/commitment; any outgoing PHX from any UTXO of the verifier address revokes; explicit exit with cooldown/penalty. Bootstrap verifier must never send PHX. | D19/D20/D23 approved; numeric exit parameters fixed in I6 |
| P23 | One verifier per node is hard to prove by IP | NAT/IP changes and multiple VPS behind one IP | Bind to node identity pubkey, not IP; signed heartbeat; reject duplicate node key or verifier address. | Design proposal |
| P24 | Public BFT can equivocate | Public finalization operators can sign conflicting votes | Node identity, view/round domain separation, equivocation evidence, quorum, and public BFT finalization-only restriction. | Design proposal; D15 closed as public |
| P25 | Verifier reward accounting changes | 10% share currently follows configured allowlist/heartbeat | Reward only to active eligible verifiers with fresh heartbeat and unique node identity; revoked-threshold/offline/duplicate gets zero. | Design proposal |
| P26 | PHX requirement could be misread as a verification fee | Owner clarified no PHX is needed to verify/certify/finalize | Document explicitly: no PHX transfer, burn, or payment for attestation/aggregation/BFT. The 20,000 PHX is only a verifier eligibility threshold; aggregators and BFT operators have no PHX requirement. | Closed by owner clarification; terminology updated |

## Decisions Requested Before Implementation

- **D1:** ~~Confirm `worker_id = address.workername` as the canonical pool identity.~~ **CLOSED (2026-11-29): superseded by D10.** Canonical ID is `pool_id/address.workername`; the bare `address.workername` form is legacy Qt behavior only.
- **D2:** **APPROVED AS RECOMMENDED (2026-11-29):** versioned compatibility window. New clients omit `auth_token`; legacy token fields are ignored during the window and rejected after cutover. Exact cutover height is fixed in I1.
- **D3:** **APPROVED AS RECOMMENDED (2026-11-29):** pool-local configurable anti-abuse limits with safe defaults; consensus applies only to attested contribution rules. Numeric limits are fixed in I3.
- **D4:** **APPROVED AS RECOMMENDED (2026-11-29):** no single global owner secret. A per-pool local daemon↔pool secret is allowed for transport/session protection only, never as worker credential or block authority. Consensus authority comes from verifier attestation + certificate.
- **D5:** **APPROVED AS RECOMMENDED (2026-11-29):** HTTPS JSON, small fixed schemas, challenge/TTL, bounded skew, no signing/keystore/node; device profile and numeric body caps fixed after prototype. `PoI Threshold` stays `not_available` where unmeasured.
- **D6:** **RESOLVED (2026-11-29):** the roles of verifier attestation, aggregator certificate, and BFT stamping are unchanged; their operators become public. Reward split stays 90/10; coinbase contributor address is now taken from the attested candidate. No PHX is required for attestation/certification/finalization.
- **D7:** **APPROVED AS RECOMMENDED (2026-11-29):** no owner registry; self-declared pool identity/reward address; `snapshot_id = SHA256d(canonical(S))`; domain-separated verifier/aggregator signatures; one certificate per `(epoch, snapshot_id)`; reward-address change requires a new attested snapshot. Canonical encoding is fixed in I4.
- **D8:** **APPROVED AS RECOMMENDED (2026-11-29):** concave-weighted round-robin (`sqrt(shares) + floor`, cap, largest remainder, hash order), same-height conflict to higher attested contribution. Consensus-visible constants must still be simulated in the 2-pool regtest before activation.
- **D9:** ~~Owner-only verifier/aggregator/BFT question~~ **CLOSED (2026-11-29): verifiers, aggregators, and BFT operators are public.** BFT stays finalization-only; no PHX is required for these roles.
- **D12:** ~~Reward address source~~ **CLOSED (2026-11-29): automatic from verifier-attested candidate; no manual pool reward config.**
- **D13:** **APPROVED CONDITIONALLY (2026-11-29):** public verifier rules accepted provided normal operation holds, no bugs, and no incorrect coinbase payment. These become hard gates in the acceptance test.
- **D14:** **APPROVED (2026-11-29):** 2-pool / 2-vs-4-worker / public-verifier / public-aggregator test is the pre-implementation gate.
- **D15:** **CLOSED (2026-11-29): BFT operators are public**, finalization-only.
- **D16:** **CLOSED (2026-11-29): open verifier registry.** Anyone may register; entries are public and deduplicated; epoch verifier set selected deterministically; one identity gets one vote.
- **D17:** **CLOSED (2026-11-29):** deduplication is by a **20,000 PHX eligibility threshold** (not a verification fee) + one node identity per verifier.
- **D18:** **CLOSED (2026-11-29): no premine.** The 20,000 PHX eligibility threshold activates at height 8000 with one bootstrap verifier address until then.
- **D19:** **APPROVED (2026-11-29):** any outgoing PHX from a verifier address — including 1 PHX and from any UTXO — revokes eligibility immediately.
- **D20:** **APPROVED IN PRINCIPLE (2026-11-29):** an explicit exit path with cooldown and any penalty conditions exists. Exact numeric parameters still need to be written into the spec before activation.
- **D21:** **APPROVED (2026-11-29):** one verifier binds to exactly one node/VPS via node identity; duplicate node or duplicate verifier registration is rejected.
- **D22:** **APPROVED (2026-11-29):** BFT operators are public with identity/quorum/equivocation rules; BFT remains finalization-only and never a block producer. No PHX is required.
- **D23:** **APPROVED (2026-11-29):** the bootstrap verifier address must never send PHX. Before the chain starts from genesis, the owner must generate and secure the verifier wallet/keystore and fix its address/node key in the genesis configuration. No premine; no private key material in the genesis file.
- **D10:** **APPROVED (2026-11-29), explicit Qt integration requested.** Canonical worker ID is `pool_id/address.workername`; Qt must use this form. The same name/address in two pools is two identities.
- **D11:** **APPROVED AS RECOMMENDED (2026-11-29):** on Qt domain change, offline old pool, clear cached worker ID/session/rates, then enroll fresh. Failed offline still clears local state; server expiry handles the old session.

## Decision Detail (Retained Rationale; D1–D23 Approved or Closed)

The wording below records the original proposal and risk analysis. It is not an open decision list: approvals are recorded above and exact constants are fixed in I1–I7.

### D1 — Canonical worker identity (superseded by D10)
- **Current behavior:** Qt derives `worker_id = address.workername`. No pool scope exists in the legacy convention.
- **Why it changed:** multi-pool means the same address and worker name can exist in two pools. An unscoped ID collides in the pool ledger, audit log, duplicate checks, and session lookup.
- **Current status:** superseded by D10. No separate approval is needed if D10 is approved; otherwise the two decisions would contradict each other.
- **Owner action:** approve D10 and treat D1 as closed.

### D2 — Legacy Qt pool-token cutover
- **Current behavior:** `WalletService.cpp` auto-generates a UUID token when the field is blank and sends `auth_token` on `/api/poi/register`; the runtime MiningPool forwards/derives token state.
- **Decision needed:** immediate cutover, or a versioned compatibility window where legacy clients are tolerated but the token is never required.
- **Recommended shape:** every enroll carries `protocol_version`. New clients omit `auth_token`. During a defined window the pool accepts the legacy field but ignores it; after the cutover height/date it rejects the field. There is no silent fallback to token-based identity.
- **Risk if wrong:** abrupt cutover breaks existing Qt users; an open-ended window keeps a misleading credential surface alive.
- **Owner input:** immediate vs window, window length/cutover height, and whether legacy Qt must be updated before activation.

### D3 — Server-side anti-abuse limits
- **Current behavior:** no worker token means enroll/submit are public endpoints. `docs/POOL_PROTOCOL.md` still expects auth/rate-limit/Sybil controls.
- **Decision needed:** challenge issuance quota, per-epoch unit cap, per-IP/subnet/address/worker request rates, max body size, duplicate/nullifier retention, and whether the policy is an operator-configurable file or fixed constants.
- **Recommended shape:** pool-local configurable defaults with sane limits; consensus only for attested contribution rules; verifier attestation remains the final gate; anomalies logged. Rate limits bound resource abuse but do not prove identity.
- **Risk if wrong:** open endpoints can be flooded or used to inflate apparent work before attestation.
- **Owner input:** numeric limits, who may change them, and whether cross-pool abuse sharing is allowed.

### D4 — Daemon↔pool transport secret after permissionless pools
- **Current behavior:** Core derives session token from `poolSharedSecret|workerId|epoch|evidenceHash` and requires an exact match on heartbeat; there is one global owner secret and one `poolPoiRewardAddress`.
- **Conflict:** a single global owner secret is incompatible with permissionless pools and no registry.
- **Options:** (a) keep the global secret — rejected; (b) allow a per-pool local secret between a pool and its own Core instance for transport/session protection only; (c) rely solely on verifier attestation for consensus authority.
- **Recommended shape:** (b) + (c). The local secret is never a worker credential and never grants block authority; Core accepts a candidate only with valid attestations/certificate. Public miner endpoints must not expose production RPCs.
- **Owner input:** confirm per-pool local secrets are allowed, plus rotation/compromise handling.

### D5 — ESP32/thin-device profile
- **Current behavior:** no terminal/IoT miner code exists. Measurement is pool-observed and MAC'd; wallet-supplied Mbps/RTT/capacity are informational only.
- **Decision needed:** HTTPS CA bundle vs fingerprint pinning; which PoI components count (download/upload sample, uptime heartbeat, relay receipt); declared-capacity handling; maximum request size; clock-skew window; retry/backoff; `protocol_version`.
- **Recommended shape:** HTTPS JSON only, small fixed schemas, server-issued challenge with TTL, bounded timestamp skew, no client signing, no keystore, no node. `PoI Threshold` stays `not_available` where unmeasured. Prototype first, then fix numeric body caps.
- **Risk if wrong:** device cannot complete TLS, or small-device samples are presented as equivalent to measured full-client throughput.
- **Owner input:** approve device class, measurement weighting/caps, and whether uptime/relay-only mode is allowed.

### D7 — Permissionless pool candidate format
- **Already approved:** no owner registry; self-declared pool identity/reward address; no manual reward config; attestation is the trust anchor.
- **Decision still needed:** exact field set and canonical encoding. Proposed snapshot `S = (epoch, pool_id, pool_poi_reward_address, worker_contribution_root, units, window)`, `snapshot_id = SHA256d(canonical(S))`; candidate binds `epoch`, `snapshot_id`, attestations, and certificate. `pool_id` derives from the pool's canonical endpoint/public key.
- **Required details:** canonical JSON or CBOR encoding, address-format validation, domain-separated signature strings (`PHX/verifier/attest/v1`, `PHX/aggregator/certificate/v1`), reward-address change rule (new attested snapshot), and one certificate per `(epoch, snapshot_id)`.
- **Risk if wrong:** ambiguous identity, replay, or a reward address not covered by attestation.
- **Owner input:** approve field list, encoding, and whether endpoint or pubkey is primary `pool_id` identity.

### D8 — Allocation algorithm and constants
- **Owner requirement:** pools with more verified shares win more blocks; small pools still win blocks; a large pool's block ratio must be below its exact share ratio; same-height conflict goes to higher attested contribution.
- **Current proposal:** `S_i = attested shares`; `eligible = S_i >= min_verified_shares`; `w_i = sqrt(S_i) + small_floor`; `cap_i = min(w_i, max_pool_slot_fraction × epoch_slots)`; `slots = largest_remainder(w_i/Σw, epoch_slots)` with cap; proposer order by hash seeded with `(epoch, height)`.
- **Constants to fix before activation:** `epoch_slots`, `min_verified_shares`, floor size, `max_pool_slot_fraction`, hash/tie-break canonicalization, unit-count definition, activation height/version, and conflict-rule activation.
- **Evidence gate:** regtest with two pools (2 vs 4 workers) over many epochs: 4-worker pool wins more blocks but its block ratio is lower than its exact share ratio; 2-worker pool still wins blocks; no conflicting finalizations; correct coinbase. A soft cap must never stall production — if no eligible pool remains under cap, leftover slots are redistributed by weight. Simulate before fixing constants.
- **Owner input:** approve algorithm family and final numeric constants after simulation. This is consensus-visible.

### D10 — Worker identity scoped per pool
- **Current behavior:** Qt uses `address.workername`; no pool scope.
- **Proposal:** canonical worker ID is `pool_id/address.workername`. The same name and address in two pools are two separate ledger identities and are reported separately.
- **Fixed in I2:** canonical separator, address normalization, worker-name length/charset, and pool-ID derivation. Idempotent enrollment is keyed by the full canonical ID; explorer display may shorten to `pool_domain/worker_name` only for presentation.
- **Risk if wrong:** cross-pool attribution collisions, duplicate payout confusion, stale session reuse.
- **Owner input:** approve D10; this closes D1.

### D11 — Qt domain-switch session revocation
- **Current behavior:** Qt caches worker ID, rate fields, and session. Changing the pool URL already triggers `/api/poi/offline`, but token/session cache can remain.
- **Required behavior:** on domain change, offline the old pool, clear cached worker ID/session/rates, then enroll fresh with the new domain. No token or session state crosses pools.
- **Implemented behavior:** automatic re-enroll while mining is enabled; idempotent Stop; old-pool offline uses the previous derived URL; a failed offline still clears local session state and server expiry handles the old session.
- **Risk if wrong:** stale rate/session data is displayed, or the old pool keeps counting a worker that has moved.
- **Owner input:** approve the switch behavior and the failed-offline fallback.

## Required Pre-Implementation Test (Owner Requirement 2026-11-29)

Before any implementation is accepted:

- Two independent pools must be run simultaneously.
- Pool A has **2 workers**; Pool B has **4 workers**.
- Verifiers, aggregators, and BFT operators are **public** in this test.
- Genesis: the bootstrap verifier wallet/keystore is prepared and secured before launch; its verifier address and node key are fixed in genesis config. No PHX is premined and no private key is in the genesis file.
- Heights < 8000: one bootstrap verifier address, no PHX requirement, and zero outgoing PHX from it. At/after 8000: verifiers hold the 20,000 PHX eligibility threshold; a dedicated negative test sends 1 PHX and confirms immediate loss of verifier eligibility.
- Duplicate registration of the same verifier address on a second node/VPS is rejected.
- Both pools submit attested epoch snapshots through the same deterministic allocation rule.
- Run enough epochs/blocks to measure distribution, not just one block.

Evidence to capture:
- Block count per pool: Pool B should receive more blocks than Pool A, but its block ratio must be lower than its exact share ratio; Pool A must still receive blocks.
- Every block maps to exactly one `(pool_id, pool_poi_reward_address, epoch, snapshot_id, verifier attestations, certificate)` tuple.
- No two candidates from the two pools finalize at the same height. If a same-height conflict is injected in the test, the higher-attested-contribution candidate wins and the lower one is rejected.
- Coinbase contributor share goes only to the selected pool's reward address; each pool redistributes to its own workers by ledger batching.
- Public verifier attestations are counted with identity/quorum rules; self-attestation by a verifier for its own pool is rejected.
- Public aggregator certificates are accepted only when bound to independent verifier attestations; conflicting certificates for the same `(epoch, snapshot_id)` are rejected.
- Heights < 8000: exactly one verifier address, no PHX threshold, zero outgoing PHX from it, and its accumulated 10% share reaches 20,000 PHX at height 8000.
- At height 8000: eligibility-threshold activation is enforced; insufficient balance or an unregistered second verifier fails closed.
- No PHX is transferred or consumed by verifier attestation, aggregator certification, or BFT finalization in any test case.
- Hard gate: no bugs and no incorrect coinbase payment; any wrong destination blocks acceptance.
- Explorer/indexer shows per-pool and network metrics honestly; one pool's rate is not presented as network rate.
- Logs: enroll, share accepted/rejected, verifier attestation accepted/rejected, certificate accepted, candidate allocated, finality stamp applied, payout batch.

## Implementation Checklist (status)

- Problem statement, scope boundary, invariant impact, protocol surface, component impact, adversarial review, evidence plan, and rollout/migration are recorded above. Consensus-visible items remain gated until D14 evidence passes; the owner-confirmed testnet deployment status is separate.

1. **Problem statement:** what exactly fails or must change in the mining path, with reproducible evidence.
2. **Scope boundary:** which of session authority, candidate creation, attestation, aggregation, finality binding, reward settlement, propagation/indexing, or metrics is affected. Pool mode only; solo mode is out of scope by owner decision.
3. **Invariant impact:** list each of the 14 roadmap invariants as preserved, amended, or removed, with owner decision for any amendment.
4. **Protocol surface:** new/changed messages, canonical encoding, domain separation, versioning, and activation gate; include the public thin-miner HTTP wire spec for terminal/ESP32 clients; regtest-first, no implicit mainnet activation.
5. **Component impact:** Core node, MiningPool, verifier, aggregator, Qt wallet, RPC, explorer/indexer, config, and persistent state/recovery.
6. **Adversarial review:** unauthorized production, replay/duplicate snapshots, equivocation, partition/liveness, reward misbinding, restart/catch-up consistency.
7. **Evidence plan:** deterministic unit tests, integration/regtest scenarios, logs, and acceptance gates equivalent to WS-8.
8. **Rollout/migration:** compatibility with existing blocks/state, rollback path, operator coordination, and explicit go/no-go decision.

## Open Questions for Owner

- All decisions D1–D23 are approved or closed, and exact parameters are fixed in I1–I7. This is an amendment to the 2026-11-27 master plan; invariant 4 / WS-1 is preserved because solo is dropped.
- The isolated D14 two-pool regtest and negative-test evidence is recorded in `docs/evidence/live/README.md`. Consensus-visible Core activation still requires owner review plus real public testnet validation; this remains separate from the owner-confirmed testnet deployment status.
- Owner acceptance gate: no bugs, no block-production stall, no fake verification, no incorrect coinbase payment, and behavior must match this plan.

## Out of Scope

- Consensus activation flags, mainnet rollout, consensus-visible public testnet rollout, and any consensus-visible change before the D14 evidence gate passes. The owner-confirmed testnet deployment is outside this consensus-activation gate.
- Solo pool / solo mining, including any RPC-daemon production path, solo Qt option, or solo config.
- Reintroducing independent validator consensus, BFT block production, or the retired PoI+Verifier path.
- Any reward-split or supply change without a separate approved decision record.

## Owner-Requested Parameter Amendments (2026-11-29)

These amendments are scoped as follows:

- **Mainnet:** unchanged. All consensus values, genesis identity, reward curve,
  verifier threshold, activation height, and 60-second target remain as before.
- **Testnet:** only the target block time changes from 60 seconds to 10 seconds.
  Emission, genesis, verifier threshold, activation height, and all other
  parameters stay identical to mainnet.
- **Regtest:** accelerated fixture only. Target block time is 2 seconds, reward
  remains 25 PHX with a 90/10 contributor/verifier split, halving occurs every
  40 blocks, theoretical supply cap is 2,000 PHX, verifier eligibility threshold
  is 20 PHX (`2,000,000,000` atoms), and eligibility activates at height 8.
- **Regtest genesis:** regenerated with current epoch timestamp `1795965844`
  (`2026-11-29T15:24:04Z`). Coinbase transaction and merkle root are unchanged;
  block hash becomes
  `d74c0fbcfd2adeb9111456da4dbc3591f11b3359d6868e4140406e482a3d7634`.
  Existing primary-chain files are not overwritten; only fresh isolated
  regtest fixtures use the new genesis.

## AssumeUTXO-Style Checkpoint Sample

A checkpoint descriptor mirrors the Bitcoin Core `m_assumeutxo_data` shape:

The descriptor generated from the isolated regtest replay to height `2000` is compiled into [`src/network/chainparams.cpp`](../../src/network/chainparams.cpp) as `default_checkpoints(Network::kRegtest)`. The daemon loads it at startup exactly like seeds and genesis; no local config file is required:

```json
{
  "network": "regtest",
  "checkpoints": [
    {
      "height": 110,
      "hash_serialized": "8692ec3d7b19dd9a5c6b97fa55285d9bd74377a520b225c9841b69db8a1316a5",
      "m_chain_tx_count": 111,
      "blockhash": "4bb4d223c868260e23c7d883383c5071ef2d53ee2e57fc7ce30d2cd24a6660e5"
    },
    {
      "height": 200,
      "hash_serialized": "785c3b6af12d9579b0fd283a76bbf157183a2533db94e97830f8bb40359d1f2b",
      "m_chain_tx_count": 201,
      "blockhash": "2b4d74e31e361bab5e0020fffc9f5b1dcee723902a3984f681493716cdc4dff4"
    },
    {
      "height": 2000,
      "hash_serialized": "552293a78b7e90f35458a739b6d14df446317ea34ca58760a0af20f70bf8d33a",
      "m_chain_tx_count": 2001,
      "blockhash": "3034928805eb1dbd3c3bac3ab875e395e3da7b10e679acccb8c29a71e36234f8"
    }
  ],
  "chainTxData": [
    {
      "height": 110,
      "timestamp": 1795972052,
      "tx_count": 111,
      "tx_rate": 64.36855670103093
    },
    {
      "height": 200,
      "timestamp": 1795972233,
      "tx_count": 201,
      "tx_rate": 113.25716074503052
    },
    {
      "height": 2000,
      "timestamp": 1795975896,
      "tx_count": 2001,
      "tx_rate": 716.6335057699961
    }
  ]
}
```

Rules:

- `hash_serialized` is computed by deterministic replay from genesis to the
  checkpoint height and hashing the canonical sorted UTXO set. It is not the
  current-tip UTXO hash.
- `m_chain_tx_count` is the cumulative count of all transactions from genesis
  through the checkpoint height, inclusive.
- `chainTxData` records the height, block timestamp, cumulative transaction
  count, and average transaction rate for each sampled height.
- Validation compares the canonical block hash, cumulative transaction count,
  and UTXO commitment. Any mismatch sets persistent `resync_required` state and
  forces a full resync from genesis. The flag survives restarts until replay
  from genesis passes every checkpoint; Wallet/Qt forces a full wallet scan and
  does not present the local chain as validated.
- Checkpoints are built into the binary and enabled automatically for the
  network whose chainparams contains them. Regtest uses this compiled
  descriptor; a rebuilt daemon carries it. Mainnet and testnet return empty
  descriptors and remain unchecked. A fresh regtest chain that does not replay
  the canonical history is forced into full resync rather than being silently
  treated as valid.

Implementation notes:

- Descriptor JSON contains `network`, `checkpoints[]`, and `chainTxData[]`.
  The daemon calls `default_checkpoints(network)` and applies it directly;
  `assumeutxo.enabled` and `assumeutxo.file` config keys are no longer used.
  Descriptor updates are made in `src/network/chainparams.cpp` and reach every
  rebuilt daemon.
- `phantomx-checkpoint <chain.db> <network> <height...>` regenerates a
  descriptor from a verified chain by replaying from genesis;
  `phantomx-checkpoint --verify-builtin <chain.db> [network]` rechecks the
  built-in chainparams descriptor through the same replay path.
  `phantomx-checkpoint --verify <chain.db> <descriptor.json>` remains available
  for ad hoc descriptors only.
- `getcheckpointstatus` and `verifycheckpoints` expose verification state;
  `getblockchaininfo` exposes the persistent `resync_required` flag.
- When a mismatch is detected, the node clears applied blocks/UTXO state,
  restores genesis, sets `resync_required=true`, refuses local production and
  transaction admission, and accepts only P2P blocks that extend the rebuilt
  genesis tip. The wallet/Qt dashboard forces a full scan and shows a resync
  warning until replay revalidates every checkpoint and clears the flag.
