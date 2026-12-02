# PHANTOMX_RC2_OWNER_DECISIONS

## Status
BLOCKED_PENDING_OWNER_DECISION - NO CONSENSUS CHANGE IMPLEMENTED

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

| ID | Decision | Options | Technical recommendation (non-final) | Consequences | Migration impact | Security impact | Backward compat | Approval |
|---|---|---|---|---|---|---|---|---|
| D01 | Fork-choice rule | H1 / H2 / H3 | H2 if PoW-work security intended; H3 only with explicit spec; H1 only if explicitly accepted | Determines reorg security model | H2/H3 likely schema/protocol migration; H1 minimal schema | H1 weak on work; H2 standard PoW; H3 depends on spec | All break old no-reorg nodes | PENDING_OWNER_APPROVAL |
| D02 | Deterministic tie-break | lower tip hash / other deterministic rule | Lower tip hash (big-endian), deterministic; no first-seen | Prevents split-brain on equal candidates | None beyond code | Deterministic consensus required | N/A | PENDING_OWNER_APPROVAL |
| D03 | Normal max reorg depth | integer N / policy | Conservative bounded N; reject deeper by default | Limits undo/recovery/DoS | Undo retention policy | Deep reorg risk vs availability | N/A | PENDING_OWNER_APPROVAL |
| D04 | Finality authority | PoI / BFT / checkpoint / hybrid / none-yet | Must be explicit and enforced in consensus; metadata-only insufficient | Defines non-reorgable boundary | May require enforcement/migration | Finality confusion = safety risk | N/A | PENDING_OWNER_APPROVAL |
| D05 | Reorg-below-finality policy | reject / fail-closed / emergency-only | Reject normal; fail-closed on inconsistency; emergency only owner-approved procedure | Protects finalized state | None | Critical safety | N/A | PENDING_OWNER_APPROVAL |
| D06 | Emergency deep-reorg procedure | none / manual owner-approved resync / signed emergency | None by default; manual owner-approved recovery/resync with evidence if exceptional | Operational recovery path | Possible resync/reindex | High risk if abused | N/A | PENDING_OWNER_APPROVAL |
| D07 | Chainwork/schema migration (if H2) | approve / reject / defer | Approve with backup, version gate, regtest snapshot test, staged rollout | Enables H2 | Required for H2 | Migration bug risk | Old DBs need migration | PENDING_OWNER_APPROVAL |
| D08 | H3 protocol spec reference (if H3) | spec ref / not available | Not available from inspected code; must provide spec before H3 | Enables H3 | depends | Underspecified H3 unsafe | depends | PENDING_OWNER_APPROVAL |
| D09 | Stake min-confirmations/finality alignment | values/policy | min_confirmations and/or require_finality >= safe margin beyond max reorg depth/finality policy | Protects economic actions | Config/policy update | Stale stake acceptance risk | N/A | PENDING_OWNER_APPROVAL |
| D10 | Mixed-version rollout/compatibility | upgrade window / protocol version gate / network partition | Controlled upgrade window, version gate, no mixed consensus-critical versions | Prevents split-brain | Deployment coordination | Consensus split risk | Old nodes incompatible | PENDING_OWNER_APPROVAL |

## Finality enforcement proposal (for decision, not implemented)
- Reorg not crossing finalized block: allowed only if all other checks pass.
- Reorg conflicting with finalized block: reject; log/audit; fail-closed if local finality state inconsistent.
- Finality RPC unavailable: stake verifier fails closed when `require_finality=true`; chain reorg engine must not treat missing finality as unfinalized-allow-all.
- Conflicting finality metadata: fail closed, require operator investigation/recovery.
- Resync when finality available: preserve finalized boundary unless explicit approved recovery procedure.
- Emergency recovery: never normal path; owner-approved, audited, backup-first.

## Approval record
- All decisions: **PENDING_OWNER_APPROVAL**.
- Approver: ____________________ Date: __________ Signature/record: __________
