# PHANTOMX_RC2_PHASE2_READINESS

## Status
DECISION_GATE_CLEARED / IMPLEMENTATION_NOT_STARTED - D01-D10 owner-approved 2026-12-03. Phase 2 still requires design/readiness checklist completion before code changes.

## Gate rule
Phase 2 (consensus/fork-choice/reorg implementation) MUST NOT start until all required decisions are explicitly owner-approved and recorded.

## Checklist

### Consensus decisions
- [x] D01 Fork-choice rule: **H2** approved (owner, 2026-12-03).
- [x] D02 Deterministic tie-break: **lower_tip_hash_big_endian** approved (owner, 2026-12-03).
- [x] D03 Normal max reorg depth: **100; on_exceed=reject_and_alert** approved (owner, 2026-12-03).
- [x] D04 Finality authority: **existing_poi_bft_finality_metadata_advisory; enforcement=reject_reorg_at_or_below_finalized_height_metadata_per_D05; no_new_finality_feature_until_RC2_consensus_enforcement_implemented** approved (owner, 2026-12-03).
- [x] D05 Reorg-below-finality policy: **reject** approved (owner, 2026-12-03).
- [x] D06 Emergency deep-reorg: **manual_owner_approved_resync_with_backup_and_audit** approved (owner, 2026-12-03).
- [x] D07 Chainwork/schema migration (H2): **approve_with_backup_regtest_snapshot_staged_rollout** approved (owner, 2026-12-03).
- [x] D08 H3 spec reference: **not_applicable** (H2 selected) approved (owner, 2026-12-03).
- [x] D09 Stake alignment: **min_confirmations=20; require_finality=true; margin>=D03** approved (owner, 2026-12-03).
- [x] D10 Mixed-version rollout: **controlled_upgrade_window_version_gate_no_mixed_consensus_nodes** approved (owner, 2026-12-03).

### Design/readiness
- [ ] PHANTOMX_CHAIN_REORG_DESIGN.md reviewed against approved decisions.
- [ ] BlockIndexEntry/schema changes specified (if any).
- [ ] Context-aware validation design complete.
- [ ] Undo coverage audit complete for all state transitions.
- [ ] Reorg journal/crash-recovery design complete.
- [ ] P2P locator/fork-sync design complete.
- [ ] Mempool reconciliation design complete.
- [ ] Stake verifier canonical-inclusion/finality behavior specified.

### Operational safety
- [ ] Backup/rollback plan for regtest/VPS.
- [ ] DB migration/reindex plan approved if needed.
- [ ] Test plan includes unit/integration/crash/controlled regtest.
- [ ] No mainnet deployment planned.
- [ ] Fail-closed behavior for inconsistent finality/reorg recovery defined.

## Current readiness
- Phase 1 audit/design docs: COMPLETE.
- Analysis docs (H1/H2/H3, finality, depth, migration): COMPLETE.
- Owner decisions: **10/10 approved (2026-12-03)**.
- Code implementation: **NOT_STARTED**.
- Controlled reorg acceptance: **NOT_RUN**.
- Stake reorg invalidation: **NOT_RUN**.

## Exit criteria to start Phase 2
All D01-D10 approved (D04 clarified), readiness checklist reviewed, and backup/rollback plan documented. Until then, remain blocked.
