# PHANTOMX_CHAINWORK_MIGRATION_ANALYSIS

## Status
ANALYSIS_ONLY - NO MIGRATION EXECUTED. Relevant only if H2 (cumulative chainwork) selected.

## Baseline
- `BlockIndexEntry` has no chainwork (`include/phantomx/blockchain/chain.hpp`).
- `blocks` table schema has no chainwork column (`src/blockchain/chain.cpp` init_schema).
- PoW has `compact_to_target`/`check_proof_of_work` (`src/consensus/pow.cpp`), but no accumulated work calculation in chain DB.
- No chainwork-based fork-choice.

## If H2 selected

### 1. Schema changes
- Add chainwork field to block index storage. Options:
  - `blocks.chainwork BLOB/TEXT NOT NULL` (256-bit/BigInt serialized)
  - or separate `block_index` table/metadata.
- Add index if selecting best tip by chainwork (careful: work comparison in SQL is nontrivial; may keep in-memory best tip or store comparable encoding).
- Add migration version metadata.

### 2. BlockIndexEntry changes
- Extend `BlockIndexEntry` with `chainwork` (fixed 32-byte or bigint type).
- Update read/write/index queries.

### 3. Work calculation
- Define exact work formula from block bits/target. Common: `work = 2^256 / (target+1)` or equivalent integer arithmetic. Must be deterministic, overflow-safe, and consensus-specified.
- Genesis chainwork = genesis work. Each block: `chainwork = parent_chainwork + block_work`.

### 4. Historical backfill / reindex
- On migration, compute chainwork for all known blocks in parent-before-child order from genesis.
- For large chains, reindex can be slow; provide progress logging, resumability, and backup/rollback.
- Validate that computed chain matches existing active tip ancestry.

### 5. Backward compatibility
- Old binaries will not understand new schema field/semantics. DB migration is one-way unless explicit downgrade path provided.
- New binaries should detect old schema version and either migrate or refuse with clear error.

### 6. Mixed-version nodes
- **High risk.** Nodes using H1/height/no-reorg and nodes using H2 chainwork will diverge on fork-choice. During rollout, all consensus-participating nodes must be upgraded in controlled window, or network must be partitioned by version/protocol.
- P2P messages may need versioning if chainwork/header fields exchanged.

### 7. Validation changes
- Context-aware validation must compute/verify expected chainwork for candidate. Do not trust peer-supplied chainwork without recomputation.
- Fork-choice compares cumulative chainwork of fully validated candidates.

### 8. Operational risks
- Migration bug -> wrong best chain.
- Inconsistent backfill on corrupted DB -> fail closed.
- Downtime during reindex.
- Backup required before migration.

## Recommendation (non-final)
- Do not run migration now. If H2 chosen, prepare migration plan, backup, test on regtest snapshot, add schema version gate, and staged rollout.
- Consider storing chainwork in canonical 32-byte big-endian encoding for deterministic comparison.

## Owner decisions required
1. Select H2 or not.
2. Exact work formula and encoding.
3. Migration window/rollout plan.
4. Downgrade/compatibility policy.
5. Accept reindex downtime/resource cost.
