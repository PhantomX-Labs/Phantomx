# PHANTOMX_TESTNET_CONSENSUS_RISK_REGISTER

## Status
ACTIVE - REQUIRED DISCLOSURE FOR ANY PUBLIC TESTNET

## Context
- RC2 fork-choice/reorg: DESIGN_COMPLETE / BLOCKED_PENDING_OWNER_DECISION / NOT IMPLEMENTED.
- RC1 live mine broadcast: fixed (`043f342`).
- Controlled reorg acceptance: NOT_RUN (prior attempt failed; chain has no reorg support).
- Stake reorg invalidation: NOT_VALIDATED.

## Risks

| ID | Risk | Severity | Current control | Residual | Required disclosure/action |
|---|---|---:|---|---|---|
| CR-01 | Chain cannot reorganize to heavier/better fork; nodes may diverge on fork | High | Regtest single-operator control; no public testnet yet | High on public testnet | Label testnet experimental; document divergence procedure; limit validators/nodes initially |
| CR-02 | Stake verifier may return VALID for tx on stale/orphaned branch if chain reorg occurs after RC2 implemented or in edge cases not tested | High | Verifier checks canonical hash at query time, unspent, confirmations; fail-closed on RPC issues | High until RC2+end-to-end invalidation validated | Do not claim stake reorg-safe; require confirmations/finality policy; block high-value economic assumptions |
| CR-03 | Forked blocks may be stored but not applied as canonical; operators may misinterpret node state | Medium | Logs/RPC show tip; no auto reorg | Medium | Runbook for divergence detection and manual recovery |
| CR-04 | External testers may assume production-grade consensus/finality | High | None yet | High | Prominent testnet warning banner/docs; ToS/terms for testnet |
| CR-05 | Mempool/tx index inconsistencies after future reorg implementation | Medium | No reorg yet | Medium | RC2 must include mempool reconciliation and crash recovery tests before claiming safe |
| CR-06 | Finality metadata is not full consensus enforcement | High | disconnect_block checks finalized_height metadata; verifier require_finality optional | High | Do not treat metadata as complete finality; document limits |

## Testnet operating constraints (recommended until RC2 validated)
- Treat as **experimental controlled testnet**, not production.
- Limit initial validator/node operators to trusted/registered participants.
- No real economic value; test tokens only.
- Require conservative confirmations for any testnet faucet/reward flows.
- Publish chain divergence runbook and incident contact.
- Monitor tip divergence, peer isolation, block production stalls.
- Do not enable public stake/economic flows that claim reorg safety.

## Exit criteria for removing CR-01/CR-02 experimental label
- RC2 fork-choice/reorg implemented per approved owner decisions.
- Crash recovery tests pass.
- Controlled A/B reorg acceptance PASS with evidence.
- Stake verifier reorg invalidation PASS, restart stale-cache invalidation PASS.
- Public testnet reorg/divergence drills PASS.
