# PHANTOMX_RC2_OWNER_DECISIONS

## Status
PARTIALLY_APPROVED - OWNER DECISIONS RECORDED (D04 needs explicit clarification). NO CONSENSUS CHANGE IMPLEMENTED.

## Purpose
Consolidate RC2 audit/analysis into owner-approvable consensus decisions. No decision is APPROVED without explicit owner approval.

## Source-backed baseline
- Tip-only chain: `apply_block_internal` requires `prev_hash==tip && height==tip+1`; `validate_block` current-tip contextual (`src/blockchain/chain.cpp`).
- `BlockIndexEntry` has no chainwork (`include/phantomx/blockchain/chain.hpp`).
- `disconnect_block` tip-only, undo-backed; refuses `tip.height <= finalized_height` metadata unless `allow_finalized=true`.
- P2P applies only tip-extending kBlock; handle_get_headers sends active 0..tip; no fork reorg (`src/network/node.cpp`).
- Finality: metadata/in-memory reporting; `getfinalityinfo` reports PoI/BFT metadata; apply path does not enforce finality as fork-choice guard. Stake verifier can require finality via `getfinalityinfo` and fails closed.
- RC1 mine broadcast fixed (`043f342`). Controlled reorg NOT_RUN/previously failed.

## H1/H2/H3 specification options (for decision only)

### H1 - Height-based fork-choice (PROPOSAL)
- **Selection:** Valid candidate chain with greatest height wins.
- **Exact tie-break (proposal):** If heights equal, prefer chain whose tip hash is numerically lower (big-endian uint256 compare). First-seen is forbidden (non-deterministic).
- **Invalid candidate rejection:** Any block failing context-aware validation (PoW, merkle, coinbase, tx, timestamp, prev/height, finality boundary, max depth) rejected; candidate not considered.
- **Finality interaction:** Candidate cannot disconnect blocks at/below finalized boundary; conflicting finalized fork rejected.
- **Security assumptions:** Assumes height correlates with security/work; unsafe if difficulty/work varies. Acceptable only if protocol explicitly accepts this.
- **Migration:** No chainwork schema migration; but reorg engine + context-aware validation + P2P fork sync required. Mixed-version split-brain risk.
- **Owner protocol decision required:** confirm H1 acceptable for PhantomX consensus model.

### H2 - Cumulative chainwork fork-choice (PROPOSAL)
- **Selection:** Valid candidate chain with greatest cumulative chainwork wins.
- **Work calculation (proposal, requires protocol confirmation):** `target = compact_to_target(bits)`; `work = floor(2^256 / (target + 1))` for valid target; block invalid if target zero/overflow/PoW fail. Cumulative `chainwork_n = chainwork_{n-1} + work_n`.
- **Integer width/overflow:** Use 256-bit unsigned for work and cumulative work, or bounded bigint with explicit overflow rejection. Overflow in stored chainwork must fail closed.
- **Serialization:** 32-byte big-endian fixed-width for comparison/storage (proposal); alternative canonical varint/bigint with deterministic compare - owner to approve.
- **Historical backfill:** Migrate by replay/index from genesis to tip computing chainwork; verify active tip ancestry; resumable/progress-logged; backup before migration.
- **Exact tie-break (proposal):** equal chainwork -> lower tip hash (big-endian). First-seen forbidden.
- **Migration/rollback:** schema version gate; one-way migration unless explicit downgrade export planned; backup+restore rollback; mixed-version nodes incompatible during rollout.
- **Owner protocol decision required:** confirm work formula matches PhantomX consensus; approve encoding and migration window.

### H3 - PoI/BFT/finality hybrid fork-choice (PROPOSAL SKELETON - INCOMPLETE)
- **Selection:** OWNER_PROTOCOL_DECISION_REQUIRED. Must define authoritative rule among PoI attestations, BFT QCs/finality certificates, checkpoints, and/or PoW chainwork.
- **Quorum/certificate validation:** BFT QC/finality cert structures exist in code (`consensus::FinalityCertificate`, BFT vote/QC paths), but canonical fork-choice authority is not fully specified. OWNER_PROTOCOL_DECISION_REQUIRED for quorum, validator weight, certificate semantics, equivocation handling.
- **Equivocation behavior:** OWNER_PROTOCOL_DECISION_REQUIRED.
- **Finality conflict resolution:** OWNER_PROTOCOL_DECISION_REQUIRED. Must define behavior for conflicting finalized hashes/heights/metadata.
- **Chainwork interaction:** OWNER_PROTOCOL_DECISION_REQUIRED.
- **Exact tie-break:** deterministic rule required; OWNER_PROTOCOL_DECISION_REQUIRED.
- **Recovery behavior:** fail-closed on conflicting finality; OWNER_PROTOCOL_DECISION_REQUIRED.
- **Do not implement H3 until protocol spec is approved.**

## Decision matrix

| ID | Decision | Selected value | Recommendation | Consequences | Migration impact | Security impact | Backward compat | Approval |
|---|---|---|---|---|---|---|---|---|
| D01 | Fork-choice rule | **H2 (cumulative chainwork)** | Standard PoW-work security; requires chainwork schema/migration | Enables H2 reorg design path | Schema/migration/reindex required | Better than H1 for work security | Mixed-version split-brain risk | **APPROVED (owner, 2026-12-03)** |
| D02 | Deterministic tie-break | **lower_tip_hash_big_endian** | Deterministic; no first-seen | Prevents split-brain | None beyond code | Required for deterministic consensus | N/A | **APPROVED (owner, 2026-12-03)** |
| D03 | Normal max reorg depth | **100; on_exceed=reject_and_alert** | Conservative bounded depth | Limits undo/recovery/DoS; deep fork requires manual procedure | Undo retention >=100+safety | Bounds reorg attack/resource cost | N/A | **APPROVED (owner, 2026-12-03)** |
| D04 | Finality authority | **hybrid_poi_bft_metadata_until_enforced** *(owner text included "atau pilih yang tepat" - explicit confirmation required)* | Must be clarified and enforced in consensus | Defines finalized boundary | May require enforcement work | Ambiguity is a safety risk | N/A | **PENDING_CLARIFICATION** |
| D05 | Reorg-below-finality policy | **reject** | Protects finalized state | Rejects conflicting reorg | None | Critical safety | N/A | **APPROVED (owner, 2026-12-03)** |
| D06 | Emergency deep-reorg procedure | **manual_owner_approved_resync_with_backup_and_audit** | Not normal path; audited | Operational recovery only by approval | Possible resync/reindex | High risk if abused; controlled | N/A | **APPROVED (owner, 2026-12-03)** |
| D07 | Chainwork/schema migration (if H2) | **approve_with_backup_regtest_snapshot_staged_rollout** | Backup, version gate, regtest snapshot, staged rollout | Enables H2 | Required for H2 | Migration bug risk; mitigated by staged rollout | Old DBs need migration | **APPROVED (owner, 2026-12-03)** |
| D08 | H3 protocol spec reference (if H3) | **not_applicable** (H2 selected) | N/A for H2 | H3 not selected | N/A | N/A | N/A | **APPROVED (owner, 2026-12-03)** |
| D09 | Stake min-confirmations/finality alignment | **min_confirmations=20; require_finality=true; margin>=D03** | Aligns with D03 depth | Stake policy/config update | Config update | Reduces stale/reorg stake risk | N/A | **APPROVED (owner, 2026-12-03)** |
| D10 | Mixed-version rollout/compatibility | **controlled_upgrade_window_version_gate_no_mixed_consensus_nodes** | Prevents split-brain | Deployment coordination | Version gate/rollout | Reduces consensus split risk | Old nodes incompatible during transition | **APPROVED (owner, 2026-12-03)** |

## Finality enforcement proposal (for decision, not implemented)
- Reorg not crossing finalized block: allowed only if all other checks pass.
- Reorg conflicting with finalized block: reject; log/audit; fail-closed if local finality state inconsistent.
- Finality RPC unavailable: stake verifier fails closed when `require_finality=true`; chain reorg engine must not treat missing finality as unfinalized-allow-all.
- Conflicting finality metadata: fail closed, require operator investigation/recovery.
- Resync when finality available: preserve finalized boundary unless explicit approved recovery procedure.
- Emergency recovery: never normal path; owner-approved, audited, backup-first.

## Approval record
- D01,D02,D03,D05,D06,D07,D08,D09,D10: **APPROVED by owner (2026-12-03, chat confirmation)**.
- D04: **PENDING_CLARIFICATION** - owner message included "hybrid_poi_bft_metadata_until_enforced (atau pilih yang tepat)"; explicit final value required.
- Phase 2 remains blocked until D04 clarified and recorded as APPROVED.
