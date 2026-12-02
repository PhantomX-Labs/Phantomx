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
- RC1 fixed: `mine_one` now broadcasts mined blocks (`PhantomX@043f342`). Live propagation verified.
- RC2 blocking: `ChainDatabase::apply_block_internal` only extends tip; no fork reorg/reorganize. Controlled fork attempt (VPS regtest, 2026-12-02, backup `*-1796222777.tgz`): node0 mined 7A `2630615f...5e48` with tx `13df2b19...9f8c` (vout0,2500000000) - stake `VALID,true,conf 1,height 7`. Node1 mined 7B `2b69c6fa...680e`,8B (height 8). After reconnect: node0 stayed h7/263061..., node1 h8/2b69c6..., tx conf remained 1 on node0. No convergence/reorg/stale invalidation observed.
- **Result: NOT COMPLETED.** Reorg detection in verifier exists (blockhash mismatch on re-observation) but end-to-end reorg invalidation cannot be validated until chain reorg is implemented. See `PHANTOMX_REORG_VALIDATION_REPORT.md`.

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


## 2026-12-03 Stake reorg invalidation (VPS regtest) - PASS

- Chain: N0/N1 regtest, RC2 `6606680`.
- Stake: tx_ref `84f3fbd040057202b9a84ed667fe614fbac35cd94dea344cfc2022b922c2e5c6`, vout 0, amount 2500000000, script `0120e844b390783a3ac8f4d7f64ac68bdc1985c61207ad5f2c96d8690a3525a888e9`, block `260cd5f83b7fc6fab5989490f8557e636377bd02873c5fabb3039cfc01bf898a` h10.
- Pre-reorg: `POST /v1/stake/verify` -> **VALID, authoritative=true, canonical, confirmations=1, reorg=no_reorg_observed**.
- Reorg: N1 isolated mined 2 blocks to h11 `5e199ceaf919d4fa80adeb45dedc425370ac4a0c4353332d3409fa5401e299c4`; reconnect caused N0 reorg to h11.
- Post-reorg re-query: **INVALID, authoritative=true, reason="stake tx_ref not found on chain"**, tx_inclusion not_found.

**Result: PASS** for end-to-end stake reorg invalidation on controlled regtest reorg.


## 2026-12-03 Core anti-sybil stake ownership binding enforcement - PASS

- Binary deployed: local build (includes `77050b1`) to VPS `/usr/local/bin/phantomxd`, nodes restarted healthy h11.
- Config test: `anti_sybil.require_stake_ownership_binding=true` on N0 regtest.

| Case | Result |
|---|---|
| `anti_sybil_set_stake` with valid bind (valid Ed25519 sig, owner pubkey controls P2PK script, unspent outpoint) | PASS - `status=recorded` |
| Same flow with bad signature, strict binding required | PASS - rejected `stake_bind_invalid: invalid_stake_bind_signature` |
| Same flow with spent/unknown outpoint, strict binding required | PASS - rejected `stake_bind_revoked: stake_outpoint_spent_or_unknown` |

Cleanup: test UTXO removed, test config line removed, N0 restarted healthy.
