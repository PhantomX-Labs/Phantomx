# PHANTOMX_STAKE_SECURITY_REPORT

## Scope
Blocker A / Phase 4 - authoritative stake verification hardening; Phase 7 adversarial validation.

## Implemented
- `phantomx-security-services` stake-verifier `phantomx-rpc` backend (`9070449`, hardened `a9c2db0`, file lock/archive hooks `973542c`).
- Chain checks: `getblockchaininfo`, `gettransaction`, `getblockhash(height)`, `getfinalityinfo`, `gettxout`.
- Output verification: required `vout`, tx decode, output amount == request amount, amount >= required_min, optional `expected_script_pubkey_hex` match, unspent check via `gettxout` (default required), double-assignment protection keyed by `tx_ref:vout` with persisted state file.
- State safety: added local `flock` around stake-state load/save (`973542c`). **Not distributed-consistent**; multi-instance shared DB/consensus required for true distributed consistency.
- Fail-closed: RPC unavailable, missing/invalid tx, missing tx_hex, decode failure, missing vout, vout out of range, amount mismatch, script mismatch, spent/missing utxo when required, double assignment to different identity, reorg observation on re-query, insufficient confirmations, tip lag, finality unavailable when required, expired stake, state persistence failure.

## Changed files
- `phantomx-security-services/crates/common/src/stake.rs` - optional `vout`, `expected_script_pubkey_hex`, `require_unspent`.
- `phantomx-security-services/crates/stake-verifier/src/main.rs` - tx decode, output/script/unspent/double-assignment checks, persisted assignment state, flock.
- `phantomx-security-services/crates/stake-verifier/Cargo.toml` - rustls, libc.
- `phantomx-security-services/Cargo.toml` - tokio process feature.

## Test evidence (VPS regtest, 2026-12-02)
Tx: coinbase block 1 `379f61af141abd152d6e71aa764440ce57781dd5a1172dbbc6816957bfaafb57`, vout 0, amount 2500000000, script `0120731bf5e28284a0f5492cbddae3664af10697e19a50e0c8b2af5b3bc19d92d4c4`, gettxout found/unspent.

| Case | Result |
|---|---|
| Valid confirmed stake (vout/script/unspent) | VALID, authoritative=true |
| Wrong vout | INVALID, authoritative=true |
| Wrong amount | INVALID, authoritative=true |
| Wrong script_pubkey | INVALID, authoritative=true |
| Missing vout | INVALID, authoritative=true |
| Double assignment different identity | INVALID, authoritative=true |
| Same identity replay | VALID, authoritative=true (idempotent) |
| Concurrent claims (5 parallel) | 1 VALID, 4 INVALID double-assignment |
| Restart recovery | assignment persisted; different identity still rejected |
| Unknown tx_ref | INVALID, authoritative=true |
| Expired | INVALID, authoritative=true |
| Amount below min | INVALID, authoritative=true |
| Insufficient confirmations | INVALID, authoritative=true |
| RPC unavailable | BLOCKED_BY_EXTERNAL_DEPENDENCY, authoritative=false |
| Tip lag | BLOCKED_BY_EXTERNAL_DEPENDENCY, authoritative=false |

## Phase 7 adversarial tests
### Task 1 - Controlled reorg (NOT COMPLETED)
- Attempted on VPS regtest 2026-12-02. Backed up regtest data dirs (`/var/backups/phantomx/*-1796222777.tgz`), stopped peers, mined block 7 on node0 containing coinbase tx `13df2b1927472361d3905b1745d1245c43be172f14bfec79e6c510e95d189f8c` (vout0, 2500000000, script `012073...d4c4`); verifier returned `VALID,true,conf 1,height 7`. Mined 2 blocks on node1 (after enabling regtest blockgen env) to height 8. Restarted node0; nodes showed conn=1 but remained on divergent tips (node0 height 7 hash `5a9b28fa...`, node1 height 8 hash at height 7 `0b49f5da...`). P2P logs showed `read header failed`; no chain convergence/reorg observed. Test data restored from backup.
- **Result: NOT COMPLETED / BLOCKED by regtest P2P convergence behavior in this environment.** No claim that stale VALID survives or is invalidated by real reorg. Reorg-detection code path exists (blockhash mismatch on re-observation returns INVALID authoritative=true) but needs controlled fork/reorg evidence.

### Task 2 - Spent output adversarial (PARTIALLY TESTED)
- `gettxout` unspent check implemented and verified for unspent output (`found=true`). RPC unavailable/blocked behavior verified. Actual spend transaction, concurrent verification during spend, and post-spend restart not executed (no spend/wallet flow exercised in this session). 
- **Not complete.**

### Task 3 - Ownership/identity binding (NOT IMPLEMENTED - needs economic model)
- Inspected `src/poi/verifier_eligibility.cpp` and `src/poi/anti_sybil/*`: ownership uses script_pubkey/address binding and anti-sybil ownership proof/signatures. Stake-verifier currently verifies output amount/script/unspent and marks ownership as `request_consistent_with_verified_output`; it does **not** cryptographically prove requester controls stake script_pubkey/private key.
- **No ownership semantics invented.** If protocol requires challenge-signature binding, implement: challenge generation/expiry/replay protection/signature verification/identity binding/audit recording. BLOCKED pending economic-model decision.

### Task 4 - Multi-instance state safety (PARTIALLY HARDENED)
- Added local flock around stake-state read/write. Single-process mutex already present. Not tested: multi-process concurrent assignment, partial write corruption beyond atomic rename, storage unavailable, corrupted state recovery beyond default-empty. 
- **Cannot claim distributed consistency from local file lock.** Shared DB/transactional store required for multi-instance deployment.

## Remaining risks / gaps
- No controlled on-chain reorg adversarial pass.
- No actual spent-output adversarial pass.
- Ownership binding not cryptographically proven to stake script owner.
- State file is local; no distributed consensus/HA store.
- Public testnet/mainnet chain/indexer validation not done.

## Status
INTEGRATION_TESTED (regtest). **NOT PRODUCTION_READY.**
