# PHANTOMX_REORG_DEPTH_ANALYSIS

## Status
ANALYSIS_ONLY - NO FINAL DEPTH SET. Owner decision required.

## Context
- `disconnect_block`/undo exists but tip-only. No reorg engine yet.
- Undo record stores spent outputs per disconnected block (`BlockUndoData.spent`, `src/blockchain/chain.cpp` encode/decode). Stored in `undo` table as blob per block hash.
- Reorg depth = number of blocks disconnected from old branch to common ancestor.

## Impact analysis

### 1. Undo storage
- **Per block:** proportional to number of non-coinbase inputs in block (each stores txid,vout,amount,coinbase,height,script_pubkey).
- **Total:** `sum(undo_size(block_i))` for retained depth. Worst case large blocks * many inputs * depth.
- **Retention:** must keep undo at least max reorg depth (and any finalized/safety margin as decided). Pruning below max depth can make deep reorg unrecoverable -> must fail closed.
- **Current schema:** `undo(block_hash PRIMARY KEY, undo_blob BLOB NOT NULL)` - adequate if retained.

### 2. Resource requirements
- **CPU:** validate new branch blocks + disconnect/connect DB updates + mempool revalidation. Linear in reorg depth + new branch tx count.
- **Disk I/O:** SQLite txs, undo reads/writes, UTXO/tx_index updates. Large reorg can be heavy.
- **Memory:** block/undo objects, mempool revalidation sets; should stream/bound.
- **Locking:** chain mu_ is recursive_mutex; long reorg can block RPC/consensus-sensitive operations. Need reorg lock strategy and fail-closed/read-only mode.

### 3. Recovery time
- Proportional to depth and block size. Crash mid-reorg without journal can corrupt perceived state; with journal, recovery must replay/rollback deterministically. Deep reorg increases recovery window.

### 4. Mempool effects
- Disconnected txs may return to mempool only after revalidation. New-branch confirmed txs removed. Conflicts/double-spends evicted. Large reorg can cause mempool churn and fee/priority changes.

### 5. Stake confirmation requirements
- Stake verifier should require confirmations/finality beyond plausible reorg depth. If reorg depth can exceed confirmation policy, stale-valid risk increases.
- Current stake verifier has `min_confirmations`, `require_finality`, tip lag checks; these should be aligned with approved max reorg depth/finality policy.

### 6. Finality safety
- Reorg must never cross finalized boundary. Finality enforcement is currently limited (see finality audit). Max reorg depth should be <= distance protected by finality/checkpoint policy, or explicitly bounded with fail-closed behavior.

## Trade-offs

| Depth | Pros | Cons |
|---:|---|---|
| Small (e.g. 6-100) | Fast recovery, bounded undo, lower DoS surface | Cannot recover from deep legitimate fork (should be rare; may require manual intervention/resync) |
| Medium (e.g. 100-1000) | Handles larger forks | More disk/CPU/recovery time; larger DoS window |
| Large/unbounded | Theoretical flexibility | Dangerous: resource exhaustion, long freeze, high attack surface; unacceptable for production default |

## Technical recommendation (non-final)
- Define a **conservative protocol max reorg depth** and enforce it in reorg engine. Reject deeper candidates with clear error/log; require operator-approved resync/recovery procedure if truly needed.
- Align stake confirmation/finality requirements so economically relevant actions require depth/finality beyond normal reorg window.
- Keep undo for at least max reorg depth + safety margin.
- Implement reorg journal and fail-closed recovery before enabling deep reorg.
- **Do not set final value without owner decision.** Owner must choose value based on protocol finality, block time, operational tolerance, and threat model.

## Owner decisions required
1. Max reorg depth (normal).
2. Whether emergency deep-reorg procedure exists and how authorized.
3. Undo retention policy.
4. Confirmation/finality requirements for stake/economic actions.
5. Behavior on exceeding max depth: reject only vs fail-closed resync-required.
