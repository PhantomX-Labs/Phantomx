# PHANTOMX_FORK_CHOICE_COMPARISON

## Status
ANALYSIS_ONLY - NO CONSENSUS CHANGE. RC2 remains `BLOCKED_PENDING_OWNER_DECISION`.

## Baseline (source-backed)
- Chain tip extension only: `ChainDatabase::apply_block_internal` requires `prev_hash == tip.hash && height == tip.height+1` (`src/blockchain/chain.cpp`).
- `validate_block` is current-tip contextual (rejects `bad_prev_hash`, `bad_height` against current tip).
- `BlockIndexEntry` has `hash,prev_hash,height,timestamp,has_block_data,active`; **no chainwork** (`include/phantomx/blockchain/chain.hpp`).
- `disconnect_block` exists, tip-only, undo-backed; refuses disconnect at/below `finalized_height` metadata unless `allow_finalized=true`.
- P2P kBlock stores block and applies only when extending current tip; handle_get_headers advertises active 0..tip; no fork candidate/reorg trigger (`src/network/node.cpp`).
- PoW helper exists: `check_proof_of_work`, `compact_to_target` (`src/consensus/pow.cpp`), but no accumulated chainwork in chain state.

## H1 — Height-based fork-choice

### Rule
Canonical chain = valid chain with greatest height. Tie-break must be deterministic (owner decision; e.g., lower tip hash or first-seen - **first-seen is NOT deterministic across nodes**, so deterministic hash tie-break required).

### Database / BlockIndexEntry
- Minimal schema change: optional `chainwork` not required. May add `is_best`/active already exists.
- Need candidate tip tracking or compute by walking.
- Undo table already exists.

### Block validation
- Must refactor `validate_block` to validate against parent block/context, not only current tip.
- Still need full PoW, merkle, coinbase, tx validity, timestamp/height rules relative to parent.

### P2P
- Need locator-based headers/getheaders, fork block download, orphan/parent handling, candidate comparison.
- Must not trust announced height alone; download and validate.

### Reorg complexity
- Moderate: disconnect old tip chain to ancestor, connect new branch. Uses existing undo/disconnect foundation.

### Backward compatibility / migration
- No chainwork migration. But consensus behavior changes (reorgs become possible). Older nodes that never reorg may diverge/fail to follow best chain.
- Mixed-version network: high split-brain risk.

### Consensus attack surface
- **Major:** attacker can create longer-height chain with minimal work if difficulty low/fixed or if bits not comparable; height-only is unsafe when work differs.
- Vulnerable to low-difficulty long fork if any difficulty variation exists.

### DoS implications
- Peers can advertise tall invalid chains; node must bound header/block download and validate before reorg.

### Finality interaction
- Must never reorg below finalized boundary. Finality currently metadata/in-memory (see finality audit).

### Test requirements
- Fork validation, equal-height tie, invalid longer chain, max depth, finality boundary, crash recovery, mempool reconciliation.

### Risks for existing nodes
- Nodes without reorg code will stay on old tip and fork permanently.

## H2 — Cumulative chainwork fork-choice

### Rule
Canonical chain = valid chain with highest cumulative proof-of-work. Deterministic tie-break required (e.g., lower tip hash; must be specified).

### Database / BlockIndexEntry
- Add `chainwork` (256-bit or big integer blob/text) to blocks/index metadata.
- Migration/reindex required to compute historical chainwork from genesis.
- Indexes for best tip selection by chainwork.

### Block validation
- Same context-aware refactor as H1.
- Work per block derived from `compact_bits`/target; define exact formula and overflow handling.

### P2P
- Same fork sync needs as H1. Headers should carry enough info to compare candidates or node computes after download.
- Avoid trusting peer-claimed work without validation.

### Reorg complexity
- Moderate-high: same engine as H1 plus chainwork maintenance, migration, reindex.

### Backward compatibility / migration
- **Schema migration required.** Old DBs need chainwork backfill.
- Mixed-version nodes: incompatible fork-choice; split-brain risk.

### Consensus attack surface
- Better than H1 for PoW security: attacker needs more cumulative work, not just height.
- Still needs bounds, checkpoint/finality policy, and valid-block-only rule.

### DoS implications
- Work calculation cheap; header/block spam still bounded by validation/download limits.

### Finality interaction
- Same: finality boundary must cap reorg.

### Test requirements
- Work comparison, equal-work tie, invalid high-work chain, overflow/encoding, migration/reindex, reorg, crash recovery.

### Risks for existing nodes
- Without migration, cannot compare work; must upgrade.

## H3 — PoI/BFT/finality hybrid fork-choice

### Rule
Protocol-specific combination of PoI/BFT/finality and possibly PoW/height/work. **Not fully specified in inspected code for chain selection.** BFT/PoI finality signals exist, but canonical fork-choice rule is not explicit.

### Database / BlockIndexEntry
- Likely needs finality state, BFT QC/finality cert linkage, PoI attestation/finality indexes, possibly chainwork/score. Schema impact depends on spec.

### Block validation
- Must enforce finality/BFT/PoI rules in consensus validation, not only metadata reporting.

### P2P
- Need fork sync plus finality/cert propagation rules; prevent equivocation/finality rollback.

### Reorg complexity
- High. Must respect finality, validator/quorum rules, and PoI/BFT state.

### Backward compatibility / migration
- High risk; depends on protocol version. Mixed-version nodes likely incompatible.

### Consensus attack surface
- Depends on BFT/PoI assumptions, validator set, quorum, finality enforcement. Can be strong if enforced; dangerous if metadata-only.

### DoS implications
- Additional cert/attestation validation and storage costs; must bound.

### Finality interaction
- Central. Finality must be consensus-enforced.

### Test requirements
- BFT/PoI finality enforcement, conflicting certs, equivocation, finalized-chain reorg rejection, hybrid fork-choice, recovery.

### Risks for existing nodes
- Highest if spec changes or enforcement added.

## Recommendation (technical, non-final)
- **Do not select H1/H2/H3 without owner/protocol decision.**
- If PhantomX is intended as PoW-like for block production, **H2** is generally safer than H1, but requires chainwork schema/migration and explicit work formula.
- If PhantomX consensus is PoI/BFT/finality-authoritative, **H3** may be required, but only with explicit protocol spec and consensus-enforced finality. Current code shows PoI/BFT finality signals but not a clear canonical fork-choice engine.
- Short-term: document decision, then implement only approved rule. No consensus change now.

## Owner decisions required
1. H1/H2/H3 selection.
2. Deterministic tie-break.
3. Max reorg depth.
4. Finality boundary and enforcement semantics.
5. Migration/reindex acceptance (especially for H2/H3).
6. Mixed-version rollout policy.
