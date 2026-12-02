# PHANTOMX_CHAIN_REORG_DESIGN

## Status
DESIGN_COMPLETE - **NOT IMPLEMENTED**. Consensus decision required before fork-choice implementation.

## 0. Scope
Design for RC2: deterministic, safe, crash-recoverable chain reorganization. This doc does not authorize consensus-rule changes without owner approval.

## 1. Current observed behavior (from code)
- `apply_block_internal` accepts only tip-extending blocks (`prev_hash==tip`, `height==tip+1`).
- `disconnect_block` exists, tip-only, undo-backed, refuses finalized blocks.
- `BlockIndexEntry` has no chainwork. No fork-choice logic. No reorg engine.
- `validate_block` is contextual to current tip.
- P2P applies only tip-extending kBlock; headers sync advertises active chain 0..tip.
- Mempool has no reorg reconciliation.
- Finality metadata (`finalized_height/finalized_hash`) exists in metadata; PoI finality managed by node handlers.

## 2. Consensus decision required (BLOCKING)

### A1. Canonical chain selection rule
**Current protocol has no explicit fork-choice rule in code.** The node only extends its current tip.

Before implementation, owner/protocol decision required:

| Option | Rule | Pros | Cons / Risks |
|---|---|---|---|
| H1 Height-only | Higher height wins; tie-break lower block hash (deterministic) | Simple; matches regtest fixed-difficulty | Unsafe if difficulty varies; not PoW-work-secure |
| H2 Cumulative work (recommended for PoW) | Higher cumulative chainwork wins; tie-break deterministic (e.g., lower tip hash or first-seen - must pick deterministic) | Standard PoW security | Requires adding chainwork to block index/schema/migration; define work from bits |
| H3 Finality-weighted hybrid | PoW/BFT/finality-aware as per protocol spec | Matches intended PhantomX PoI/BFT model | Requires explicit protocol spec; more complex |

**Design cannot safely assume H1/H2/H3.** Implementer must obtain explicit decision. For regtest fixed-bits PoW, H1 and H2 are equivalent if bits constant, but schema for chainwork is still preferable.

**Required decision record:** chosen rule, tie-break, max reorg depth, finality boundary, invalid-candidate handling.

## 3. Proposed target design (conditional on approved fork-choice)

### A2. Reorganization boundaries
- **Common ancestor**: highest active block on both old canonical and candidate branch.
- **Old branch**: active blocks from tip down to (but not including) ancestor.
- **New branch**: stored candidate blocks from ancestor+1 up to candidate tip.
- **Max reorg depth**: configurable, default conservative (e.g. 100 regtest / protocol-defined mainnet). Must reject deeper reorg unless explicit override policy allows (not for production default).
- **Finality**: never disconnect blocks at or below `finalized_height` unless protocol explicitly allows and with owner-approved emergency procedure. Default: reject.
- **Missing ancestor/undo**: fail closed, no partial state exposed.

### A3. Invariants
1. Only fully validated blocks can enter candidate consideration.
2. One canonical active chain at any time.
3. UTXO set == result of applying canonical chain in order.
4. tx_index == canonical chain txs.
5. Mempool contains no tx conflicting with canonical UTXO; reorg-reintroduced txs revalidated.
6. Restart deterministic: same DB -> same canonical tip/state.
7. Finalized blocks not disconnected by normal reorg.
8. Reorg never accepts invalid tx/block.
9. No RPC serves "valid" state during incomplete reorg recovery.

## 4. State changes / reversible data

### Current undo coverage
`BlockUndoData` stores spent UTXOs per block. disconnect_block restores spent, deletes created outputs, removes tx_index, marks block inactive, updates tip. This covers core UTXO+tx_index+tip.

### Required audit
Before implementation, audit all apply-time side effects:
- UTXO create/spend - covered.
- tx_index - covered.
- block active flag/tip - covered.
- metadata affected by apply? (finalized_height is set by PoI flow; must not be rolled back incorrectly).
- mempool - handled separately by reconciliation.
- any auxiliary indexes (account/balance/POI derived state) - inspect.
- undo records themselves - retained.

### Undo requirements
- Write undo in same DB tx as apply (already done).
- Verify undo block hash/height match.
- Disconnect applies undo once; mark/guard against duplicate.
- Missing/corrupt undo -> fail closed, set reorg recovery error, do not serve inconsistent state.
- Keep undo until retention policy allows; for reorg safety keep at least max reorg depth.

## 5. Reorganization engine

### Flow
1. **Receive/store candidate block** - `write_block` only, no apply.
2. **Validate candidate block** - context-aware validation against candidate parent state, not current tip unless extending tip.
3. **Determine candidate best tip** - per approved fork-choice.
4. **If candidate better than current tip and complete from ancestor**:
   - build reorg plan (ancestor, old branch list tip->ancestor+1, new branch list ancestor+1->candidate).
   - check finality boundary, max depth, undo availability.
   - acquire reorg lock (single reorg at a time).
   - write recovery journal: `reorg_started`, plan, stage.
5. **Disconnect old branch** tip-downward, one block at a time, each in DB tx / journaled.
6. **Connect new branch** ancestor-upward, full validation, each in DB tx / journaled.
7. **Update canonical tip/indexes**.
8. **Mempool reconciliation**.
9. **Commit/clear journal**.
10. **Emit events/logs**.

### Atomicity
SQLite can do one DB transaction, but disconnect/connect loop over many blocks is large. Preferred: per-block DB tx + recovery journal in metadata/table. On crash, recovery reads journal and completes/rolls back deterministically. While journal active, node enters fail-closed/read-only mode for consensus-sensitive RPCs.

### Failure handling
- Any validation failure in new branch -> abort reorg, reconnect old branch (if already disconnected) or keep old tip. If cannot restore, fail closed.
- Missing undo/corrupt DB -> fail closed, require operator recovery.
- Never expose partial state as canonical.

## 6. P2P fork sync

- Keep RC1 broadcast fix.
- Headers sync should include locator-based headers (not just active 0..tip) to discover forks. Current handle_get_headers sends active chain hashes only - insufficient for fork discovery.
- kBlock: store valid block; if it extends known best candidate and candidate beats tip, trigger reorg evaluation. Do not apply blindly.
- Request missing parents for fork candidates (orphan handling with limits).
- Validate full candidate chain before reorg.
- Rate-limit/size-limit fork candidates to prevent DoS.
- Structured logs: `fork_candidate_received`, `reorg_started`, `reorg_disconnect_block`, `reorg_connect_block`, `reorg_committed`, `reorg_aborted`.

## 7. Mempool reconciliation
On reorg commit:
1. Collect txs from disconnected blocks (excluding coinbase) in disconnect order.
2. Remove txs confirmed in new branch.
3. Re-add disconnected txs if still valid against new UTXO set, respecting dependencies/fees/conflicts.
4. Evict invalid/conflicting txs.
5. Keep mempool consistent across restart.

## 8. Crash recovery
Add `reorg_journal` metadata/table with stages: planned, disconnecting(i), connecting(i), mempool_reconciling, committed/aborted. On startup/recover_after_crash:
- detect active journal
- validate DB consistency
- resume or rollback deterministically
- if cannot guarantee consistency: set fail-closed resync_required/reorg_recovery_failed state, block consensus-sensitive RPCs.

Crash injection points required per Task F.

## 9. Stake verifier canonical integration
- Verifier must confirm tx inclusion in canonical block at height with matching blockhash; recheck on re-query.
- On reorg, previously VALID stake tied to orphaned block must become INVALID/non-valid when queried.
- If recovery in progress / chain inconsistent / RPC unavailable -> BLOCKED_BY_EXTERNAL_DEPENDENCY or fail-closed, not VALID.
- Do not keep stale VALID in cache across canonical change without revalidation.
- Audit all stake status transitions.

## 10. Tests required
Unit: undo encode/decode, disconnect/connect single/multi, UTXO restore, tx_index rollback, fork-choice, validation context.
Integration: P2P fork download, reorg convergence, mempool reconciliation, stake invalidation.
Crash: injection at every stage.
Regtest: controlled A/B reorg acceptance with stake invalidation and verifier restart.

## 11. Risks / blockers
- **Consensus decision missing**: fork-choice rule (height vs work vs hybrid), tie-break, max depth, finality policy. BLOCKING.
- **Chainwork not stored**: H2 requires schema/migration.
- **Tip-contextual validation**: validate_block currently rejects non-tip-extending blocks; must refactor for candidate validation.
- **DB atomicity**: multi-block reorg needs journal/recovery.
- **Existing checkpoint/resync/finality behavior** must be preserved.
- **Mainnet NO-GO**.

## 12. Implementation order (after decision)
1. Consensus design approval.
2. Undo/reversible state audit + tests.
3. Context-aware block validation + chainwork/index if approved.
4. Reorg engine + recovery journal.
5. P2P fork sync.
6. Mempool reconciliation.
7. Stake verifier canonical integration.
8. Crash injection + regtest acceptance.
