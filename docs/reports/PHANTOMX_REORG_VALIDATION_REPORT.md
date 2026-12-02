# PHANTOMX_REORG_VALIDATION_REPORT

## Status: NOT COMPLETED (chain reorg unsupported; P2P broadcast bug fixed)

## Problem
Phase 7 controlled fork test failed to converge: nodes stayed on divergent forks despite TCP connectivity. Task 1 required repair of actual cause and controlled reorg acceptance test.

## Root causes

### RC1 - Mine RPC did not broadcast blocks (FIXED)
- `generatetoaddress`/`generateblock`/`mine_one` in `src/rpc/node_handlers.cpp` applied mined blocks but did not call `P2PNode::broadcast_block`. Live propagation never happened; only header sync on reconnect worked.
- Evidence: with debug logs, node1 mined block but emitted no `p2p_block_broadcast`; node0 received nothing. After fix, node1 emitted `mine_one_broadcast has_p2p=true` and `p2p_block_broadcast`, node0 received/wrote/applied.
- Fix: `if (p2p) (void)p2p->broadcast_block(block);` in `mine_one` before return.
- Commit: `043f342` (PhantomX).

### RC2 - Chain has no fork reorganization support (BLOCKING)
- `ChainDatabase::apply_block_internal` (`src/blockchain/chain.cpp`) accepts only blocks extending current tip (`prev_hash == tip.hash && height == tip.height+1`). Non-tip-extending fork blocks are not applied; there is no disconnect/reconnect/reorganize path.
- P2P `handle_headers`/`handle_inv` request missing blocks, but `kBlock` handler only applies tip extensions. Fork blocks can be written but never become active.
- Evidence (VPS regtest, 2026-12-02): common ancestor height 6. Node1 stopped; node0 mined block 7A `2630615fbc9b1ddb7a1cb48231a445f6f612f1c205315601871dd881ba145e48`, tx `13df2b1927472361d3905b1745d1245c43be172f14bfec79e6c510e95d189f8c` vout0 2500000000. Stake verifier: `VALID,true,conf 1,height 7`. Node0 stopped; node1 started and mined 2 blocks -> height 8, block 7B `2b69c6fa0b93164d28c7be9cf59c5654041701d923ca2fdc519b99f0e4b3680e`. Node0 restarted; after 10s: node0 height 7 hash 263061...; node1 height 8 hash 2b69c6... at height 7; tx still confirmations=1 on node0. No convergence. No stale-VALID invalidation observed because chain never reorged.

## Tests/commands
- `cmake --build build -j4 --target phantomxd` PASS
- `ctest --test-dir build --output-on-failure` 9/9 PASS
- VPS commands: backup/restore regtest data dirs, generatetoaddress, getblock/gettransaction/getblockcount/getblockhash, stake verifier /v1/stake/verify over mTLS.

## Runtime evidence
- Before fix: node1 mine -> node0 count unchanged, no p2p_block_broadcast log.
- After fix: node1 `{"event":"mine_one_broadcast","height":12,"has_p2p":true}`, `{"event":"p2p_block_broadcast","height":12,"peers":1}`; node0 `p2p_block_recv/written/applied height 12`.
- Reorg attempt: divergent tips persisted; tx confirmations remained 1 on stale branch.

## Remaining limitations / blockers
- **Chain reorg not implemented.** Required for controlled reorg acceptance: fork choice, block disconnect/undo, UTXO rollback, mempool reorg, P2P fork block download/application, stale decision invalidation.
- Stake verifier reorg-detection is observation-based (blockhash mismatch on re-observation returns INVALID) but cannot be end-to-end validated until chain can reorg.
- Spent-output on-chain adversarial spend not executed.
- Ownership cryptographic binding not implemented (model decision required).

## Security note
Fix is narrow (broadcast only). No P2P security weakening. Chain reorg requires careful consensus design/review before implementation.


## 2026-12-03 RC2 controlled reorg acceptance (PASS)

- Code: `6606680` H2 chainwork fork-choice/reorg engine (D01-D10), deployed to VPS regtest nodes.
- VPS backup: `/var/backups/phantomx/rc2-predeploy-1796233542.tgz`.
- Nodes: phantomxd-regtest/regtest1 (18740/18741), regtest config, same RPC token.

### Scenario
1. Both at h7 `5bfcb1b4b527de02cc979253133ca87e1727f4492417c01e78dee9e82ffb060b`.
2. Stopped N1. Mined A on N0 -> h8 `4357a380c7e7620b85c5e10028953a9464bb2b11c58ab41ac1602d63982a0c70`.
3. Started N1 isolated (no connect, PHANTOMX_POI_MASTER_CONF set). N1 stayed h7.
4. Mined 2 on N1 -> B h9 `52aab329dec60bc9a9311b8a30dfa9df11384771f3ec589720fdd3586f8eb36a`.
5. Stopped N1, restarted N1 with service (connect 127.0.0.1:18750). Waited 12s.

### Result: PASS
- N0 final: h9 `52aab329dec60bc9a9311b8a30dfa9df11384771f3ec589720fdd3586f8eb36a`
- N1 final: h9 `52aab329dec60bc9a9311b8a30dfa9df11384771f3ec589720fdd3586f8eb36a`
- N0 log: `{"event":"rc2_reorg_attempt","depth":1,"fork_height":7,"old_tip":"4357a380c7e7620b85c5e10028953a9464bb2b11c58ab41ac1602d63982a0c70","new_tip":"52aab329dec60bc9a9311b8a30dfa9df11384771f3ec589720fdd3586f8eb36a"}`
- N0 log: `{"event":"rc2_reorg_committed","depth":1,"fork_height":7,"disconnected":1,"connected":2}`

### Remaining for full RC2 closure
- Stake reorg invalidation end-to-end: NOT_RUN in this test.
- Crash recovery during reorg: unit/logic covered by journal+fail-closed, not crash-injected.
- Deeper adversarial reorg (max depth boundary, finalized boundary, invalid fork): unit tests pass; VPS adversarial run limited.
- Mempool reconciliation on reorg: implemented in P2P path; not explicitly asserted in this test.
- Public testnet/multi-node adversarial: NOT_RUN.
