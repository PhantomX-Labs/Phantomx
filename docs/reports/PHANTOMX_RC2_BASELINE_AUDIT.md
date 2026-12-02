# PHANTOMX_RC2_BASELINE_AUDIT

## Status
DESIGN_COMPLETE (audit) / RC2 implementation NOT_IMPLEMENTED

## Baseline
- PhantomX: `9bdae91` (Develop), clean at audit start.
- phantomx-security-services: `973542c` (encryption).
- RC1 fix: `043f342` mine_one broadcast. Validated.
- Controlled reorg: NOT PASSED. Root cause: no chain reorg/fork-choice.

## Inspected components

### Chain DB (`include/phantomx/blockchain/chain.hpp`, `src/blockchain/chain.cpp`)
- SQLite schema: `metadata`, `blocks(hash,height,prev_hash,timestamp,header_blob,block_blob,active)`, `utxos(txid,vout,amount,coinbase,height,script_pubkey)`, `tx_index(txid,block_hash,tx_index)`, `undo(block_hash,undo_blob)`, snapshots, verifier_challenges.
- `BlockIndexEntry`: hash, prev_hash, height, timestamp, has_block_data, active. **No chainwork/accumulated work field.**
- `write_block`: stores block, active=0, idempotent.
- `apply_block_internal`: validates, requires `prev_hash == tip.hash && height == tip.height+1` (or genesis). Builds undo, DB tx: write block if missing, mark active, spend inputs, add outputs, tx_index, store undo, update tip metadata, commit. **Tip-only extension.**
- `disconnect_block(hash, allow_finalized=false)`: tip-only. Refuses if resync_required, not tip, or finalized. Reads undo blob, DB tx: delete outputs, restore spent UTXOs, delete tx_index, set active=0, update tip to prev, commit. **Foundation exists, but only tip disconnect.**
- `validate_block`: requires block extends current tip (bad_prev_hash/bad_height), coinbase rules, merkle, tx basic validation. **Contextual validation tied to current tip.**
- Checkpoint/resync: `resync_required` metadata blocks normal operation; mismatch triggers reset-to-genesis flow.
- Finality metadata: `finalized_height/finalized_hash` set in PoI flow (node_handlers). disconnect_block checks finalized_height.
- `mu_` is recursive_mutex.

### P2P (`src/network/node.cpp`)
- kBlock: deserializes, checks `resync_allows_block`, `seen_or_mark`, `write_block`, applies only if extends current tip, relays inv/block. **No fork candidate, no reorg trigger.**
- handle_headers: sends all active hashes 0..tip (simple). handle_headers response requests missing blocks via getdata. **No fork detection.**
- handle_inv/getdata: standard.
- RC1 fix: `mine_one` broadcasts mined block. Validated.

### Mempool
- `mempool_.add` validates against UTXO set; `remove` by txid; `clear` on resync. No reorg reconciliation hook visible in chain disconnect path.

### RPC/mining (`src/rpc/node_handlers.cpp`)
- generatetoaddress/generateblock/produce_attested_block mine via `mine_one`. mine_one now broadcasts (RC1).
- PoI finality metadata maintained in node_handlers.

### Stake verifier (`phantomx-security-services/crates/stake-verifier/src/main.rs`)
- `phantomx-rpc` backend: getblockchaininfo/gettransaction/getblockhash/getfinalityinfo/gettxout. Checks canonical blockhash at height, confirmations, unspent, amount/script/vout, double-assignment, reorg observation by re-query hash mismatch. Fail-closed on RPC unavailable/lag. **Relies on Core RPC canonical view.**

## Gaps for RC2
1. **Fork-choice rule undefined in code** - no chainwork; tip-only. Need explicit consensus decision.
2. **No reorg engine** - no connect/disconnect branch orchestration, no candidate selection.
3. **Validation is tip-contextual** - validate_block rejects blocks not extending tip; fork validation needs context-aware validation.
4. **P2P fork sync missing** - no fork block download/apply beyond tip extension; headers sync sends active chain only.
5. **Mempool reconciliation missing** on disconnect/connect.
6. **Crash recovery for mid-reorg absent** - no reorg journal.
7. **Atomicity across disconnect/connect not guaranteed** as single DB tx today.
8. **Stake verifier** needs canonical-inclusion checks after reorg; existing observation helps but end-to-end depends on chain reorg.

## Risk
Reorg is consensus-critical. Incorrect implementation can corrupt UTXO state, accept invalid chains, or cause split-brain. Requires design sign-off before code.
