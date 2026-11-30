# Live D14 Regtest Evidence

Recorded at `2026-11-29T13:45:20Z`. Machine-readable result: [`evidence.json`](evidence.json). Reproducer: [`run_evidence.py`](run_evidence.py) with helpers in this directory.

> **Current status (2026-11-30):** This file is historical evidence for the
> 2026-11-29 isolated runs, not the current live harness. Current verification
> uses PhantomX Core regtest at `http://127.0.0.1:18740` with
> `PHANTOMX_POI_MASTER_CONF=/tmp/opencode/phx-live-poi/poi-master.conf`, the
> MiningPool process at `http://127.0.0.1:3000` with
> `POOL_CONFIG=/tmp/opencode/phx-live-poi/pool.yaml`, and the gateway at
> `http://127.0.0.1:8080/`. See `docs/CURRENT_STATUS.md`.

## Safety and scope

- The primary regtest chain `/tmp/opencode/phantomx-poi-verify/chain.db` was **not used**. It remained at height `0`, hash `849ec5b41b3b7597c5e7e429c17826524498fb91b63c65f705a07f13477e8180`, with one genesis block.
- No `phantomxd` process was left running. The pre-existing user-owned MiningPool process (PID `821361`, parent `systemd --user` PID `8005`) was not killed or modified.
- All live block production happened in isolated Core data directories, ports, RPC tokens, log paths, and two isolated MiningPool copies under `/tmp/opencode/d14-live-evidence-checked`.
- `/root/.phantomx/testnet` is absent. Core unit tests now force a disposable `PHANTOMX_DATADIR`, so rerunning them does not recreate `~/.phantomx/testnet` or alter `~/.phantomx/regtest`.
- The live coinbase fixture uses `verifier.eligibility_enforcement=false` because the genesis bootstrap verifier public key has no known seed/secret in this workspace. A second, I6-enforcing Core process on its own ports/DB proves the pre-`8000` eligibility gate; chain-backed spend revocation and the `8000` threshold transition are proved by the deterministic Core unit tests listed below. No bootstrap secret was invented or substituted.

## Commands

```bash
# From the PhantomX repository
cmake --build build -j4
./build/tests/phantomx_unit_tests
cd ../MiningPool && npm test
cd ../Phantomx
python3 docs/evidence/live/run_evidence.py
```

The reproducer starts and stops only its own processes. It requires ports `18881`, `18882`, `18891`, `18892`, `3301`, `3302`, `33330`, and `33331` to be free. Generated fixture secrets and runtime logs are written under `/tmp/opencode/d14-live-evidence-checked`, never into the repository; only `evidence.json` is saved here.

## Recorded gates

| Gate | Result |
| --- | --- |
| Two live pools | Pool A `d14-pool-a.test` with 2 workers / 60 attested shares; Pool B `d14-pool-b.test` with 4 workers / 240 attested shares |
| Public verifiers | 4 registered PoP-verified verifiers, all `online` in `verifier_list` |
| Public aggregators | 2 registered and activated aggregators; `aggregator_list` reported 2 certificates at capture time |
| Public BFT operators | 4 distinct validators registered through `bft_add_validator`, 10 voting power each; 3-of-4 quorum from unit evidence; `bft_propose` rejected with “BFT finalizes pool-authorized candidates only” |
| Bootstrap / I6 | Enforcing Core: bootstrap address `rphx1qjsfcq6echu2jynn8gcf6p7qqe2dwvm8phu0jv0wmvyevxl59wf3syfm63e`, activation height `8000`, threshold `2000000000000` atoms, bootstrap quorum `1`; a random generated verifier registration was rejected before `8000` |
| 1 PHX spend revocation | Unit evidence: `spent_atoms=1000000000000`, eligibility revoked while the qualifying UTXO remained verified |
| Duplicate node rejection | `verifier node pubkey already bound to another address` |
| Conflicting certificates | Low-weight certificate (2 verifiers) rejected: `conflicting certificate is not canonical for this epoch and snapshot`; canonical 4-verifier certificate restored the session |
| Fake attestation | Rejected: `invalid attestation signature` |
| Wrong config reward | Rejected: `pool reward address does not match verifier-attested certificate` |
| Soft cap / no stall | Unit evidence: `0.70`, 10,000/10,000 slots assigned over 100 epochs; live evidence: 6 consecutive blocks produced |
| No session, no production | `produce_attested_block` returned `no live verifier-attested pool session` before the first heartbeat |
| No PHX spent | 0 non-coinbase transactions across the live chain |
| Coinbase binding | All 6 coinbases paid the verifier-attested pool reward script; none paid the deliberately wrong `reward.pool_poi_address` |

## Live blocks

| Height | Pool | Block hash | Attested reward address | Verifier votes | Shares | Slot |
| ---: | --- | --- | --- | ---: | ---: | ---: |
| 1 | A | `2569c1a04ec946d8c61712abc2d53c1b2260e7f008c124519f1f755386f1e22a` | `rphx1qftclykmpc88qf6tpk25uwuq25euhg2a4ahhdaafat3g64we3xmvsxggfgh` | 4 | 60 | 1 |
| 2 | B | `24dc6a3e84061f5885c06ee6bfc30b9fc7bccb3a28542b387677b228af494551` | `rphx1qudzce32vg09fdxduhe686jqu2ralpluu6z8s3dn3ekdj9gaal3dqs4wj6v` | 2 | 240 | 2 |
| 3 | A | `65a99db1cb8987d148301cfc6bc3c0453bb391899e6749c53ac39bdb8e77d44a` | `rphx1qftclykmpc88qf6tpk25uwuq25euhg2a4ahhdaafat3g64we3xmvsxggfgh` | 4 | 60 | 3 |
| 4 | A | `189386f0d79676a8b26afefe722a20d56499668f90ec4598aed06ef77eea94e0` | `rphx1qftclykmpc88qf6tpk25uwuq25euhg2a4ahhdaafat3g64we3xmvsxggfgh` | 4 | 60 | 4 |
| 5 | B | `5aa6457399e411439e6976f888a6e40bf6683539c6789822f3e67092c8d48359` | `rphx1qudzce32vg09fdxduhe686jqu2ralpluu6z8s3dn3ekdj9gaal3dqs4wj6v` | 2 | 240 | 5 |
| 6 | B | `3b0b63d82a1b1a0f1e5e60bbe5ad9213c9d1a046956b9ea7d901999bfff86138` | `rphx1qudzce32vg09fdxduhe686jqu2ralpluu6z8s3dn3ekdj9gaal3dqs4wj6v` | 2 | 240 | 6 |

Every block has a `poi_block_binding_<hash>` record containing `pool_id`, `certificate_hash`/`certificate_id`, `snapshot_id`, `verifier_votes`, `attested_shares`, `slot_index`, and `allocation_version=1`. The informational `getblocktemplate` response reports `reward_address_source=verifier_attested_certificate` and never exposes the legacy config reward address as the coinbase destination.

## Core unit evidence

`./build/tests/phantomx_unit_tests` recorded `185 passed, 0 failed, 185 total`, including:

```text
D14 EVIDENCE two pools: pool_a_slots=36 pool_b_slots=64 workers=2_vs_4 shares=60_vs_240
D14 EVIDENCE public BFT operators=4 quorum_votes=3 phx_spent=0
D14 EVIDENCE bootstrap_height=7999 activation_height=8000 eligibility_atoms=2000000000000 outgoing_phx_revokes=true
D14 EVIDENCE bootstrap quorum=1 certificate accepted with one eligible verifier
D14 EVIDENCE coinbase pays attested=... config_address_ignored=rphx1wrongconfigaddress
D14 EVIDENCE conflicting/tampered/fake certificates rejected
D14 EVIDENCE soft cap=0.70 no_stall=true slots_over_100_epochs=10000
D14 EVIDENCE no live attested session: production gates closed
D14 EVIDENCE 1 PHX spend revokes verifier: spent_atoms=1000000000000 ...
D14 EVIDENCE expired certificate rejected: aggregator certificate expired
D14 EVIDENCE non-canonical certificate rejected: low_weight=2 canonical_weight=3
D14 EVIDENCE self-attestation rejected: verifier may not attest its own pool
D14 EVIDENCE duplicate node/address binding rejected
```

The nine checkpoint tests cover valid descriptor replay, tampered block hash,
wrong UTXO commitment, wrong cumulative transaction count, pending validation,
full resync after a corrected descriptor, the built-in chainparams descriptor,
an explicitly disabled descriptor, and network mismatch rejection.

Mainnet chain-parameter seeds are now compiled into `phantomxd`:
`explorer.phantomx.biz.id:8742`, `pool.phantomx.biz.id:8742`, and
`node.phantomx.biz.id:8742`. Nodes dial these automatically without `addnode`,
then dial a bounded set of peers learned from `ADDR` messages to form a mesh.
Seeds are local trusted chain parameters and are never accepted from a peer.
Six new chain-parameter tests cover the built-in seed set, empty
testnet/regtest seeds, URL/IPv6 host normalization, explicit/default port
parsing, invalid-port rejection, and canonical port values. Local config,
`--seednode`, and `--connect` overrides remain available.

`MiningPool npm test` recorded `failed=0`, including the tokenless worker protocol test.

## Isolated 2-second regtest

At the owner's request, the old user testnet directory `/root/.phantomx/testnet` was removed in full. A separate accelerated regtest now runs from `/tmp/opencode/phantomx-fast-regtest/core`, with `metrics.target_block_interval_seconds=2`, `metrics.min_block_interval_ms=2000`, and `metrics.max_block_interval_ms=2000`; `getpoiinfo` confirms `blocktime_base_ms=2000` and `target_block_interval_ms=2000`. It uses its own RPC (`18901`/`18902`), pool API (`3311`), stratum (`33341`), and verifier-attested session, and does not touch the genesis-primary chain or the pre-existing user-owned MiningPool process.

The Explorer stack from `/home/ubuntu/Documents/GitHub/explorer` is pointed at this regtest Core RPC and the isolated pool API:

- Frontend: `http://127.0.0.1:5173/`
- Backend API/WS: `http://127.0.0.1:8787` (`/api/v1`, `/ws`)
- Indexer DB: `/tmp/opencode/phantomx-fast-regtest/explorer-indexer.db`, polled every `1000 ms`
- Final dashboard/payment capture `2026-11-29T15:09:30Z`: height `210`, hash `25788930e714aa0325a34db4c6efa0d14f83487681fd3bfc5601303725ded060`, certificate `392c48ca9f69e48bb3575cf9144622fc5a2d3c195c938579cc5cfda805897824`, `index_lag=0`
- Verified `verifiers_online=1`, `verifiers_total=1`, `required_verifier_quorum=1`, `finality_quorum=1`, `pool_session_authorized=true`, reward source `verifier_attested_certificate`
- Coinbase inspection across all 210 produced blocks: all coinbases paid the verifier-attested pool reward script, none paid the deliberately wrong `reward.pool_poi_address`, and every block binding reported `verifier_votes=1` with `reward_address_source=verifier_attested_certificate`
- The only non-coinbase transactions are real worker payout batches. No PHX was sent, burned, or paid to attest, certify, or finalize anything.

The accelerated fixture now follows the bootstrap rule exactly: one registered verifier and quorum `1`. Core's `submitattestation` and `buildcertificate` RPCs derive quorum from `poi_required_quorum(...)` instead of a hardcoded `2`, and the pool certificate/finality floors follow `verification.min_quorum`. The orchestrator heartbeats the pool session and submits **real verifier signatures** over each new Core block; Core verifies those signatures and marks the block finalized at quorum `1`. The orchestrator never creates blocks, builds certificates, invents finality, or spends PHX. `finality_status=pending_attestation` on the newest tip is normal for the next block awaiting its signature; the finalized height advances every cycle. Live I6 eligibility enforcement remains disabled in this fixture because the genesis bootstrap secret is unavailable; the enforcing Core process and deterministic unit tests cover the pre-`8000` eligibility gate, spend revocation, and the `8000` threshold transition.

Four real fixes were required for the live dashboard and menu path, all reflected in `evidence.json` → `dashboard_features.live_payment_and_menu_evidence.source_fixes`:

1. Core `getcertificate` returned a literal C++ string instead of a JSON hash array. Fixed and verified through `GET /api/v1/aggregators` and the aggregator detail route.
2. Core `getnewaddress` used the default regtest datadir while `sendmany` uses `wallet_keystore_path(network)`. Fixed so an isolated `PHANTOMX_DATADIR` wallet can actually sign payouts.
3. MiningPool `/api/realtime/status` read `state.chain.height`, which does not exist; it now reads `state.network.height`.
4. MiningPool payout accounting excluded Core's `pool_session_reward_address`, which is the worker's ledger payout identity. It now excludes `pool_session_pool_reward_address`, the coinbase destination, so matured worker rewards are paid instead of being permanently withheld.

Additionally, Core unit tests now force a disposable `PHANTOMX_DATADIR`, so the test suite no longer recreates `/root/.phantomx/testnet` or touches `/root/.phantomx/regtest`.

## Dashboard feature evidence

The owner-observed dashboard snapshot is recorded in `evidence.json` → `dashboard_features`. It was the **primary genesis chain**, deliberately still at `Block Height 0` / `Finality: genesis height 0`, with `PoI Difficulty 1.000000` labelled “Core pacing ratio; not a PoW hash target”, `Nodes connected 0`, `/PhantomX:0.1.0(regtest)`, `Block reward 2500000000 atoms`, `Last block found 332d ago`, `Net share / Price / PoI Power / Current Effort / TTF: Not Available`, `Miners 1`, `Workers 1 / 0 online / offline`, `Blocks 24h 0`, the 10-minute one-`sendmany` payout schedule with 6-conf fee `0.001`, and `Health: online (PoI API / RPC)`.

Those labels and notes are rendered by `MiningPool/web/app/page.tsx` from `GET /api/status` and `GET /api/payout/status`. The accelerated fixture reports the same fields with its own live height, advancing finalized height, `verifiers_online=1`, quorum `1`, and `Health: online`. `Price` stays `Not Available` because no Coingecko feed is configured; no price claim is made.

Live payment and menu verification at the final capture:

| Feature | Endpoint / page | Result |
| --- | --- | --- |
| Blocks table | `http://127.0.0.1:3311/blocks` → `/api/blocks` | HTTP 200; `total=203`; newest recorded block finalized with real binding and reward atoms |
| Payments table | `http://127.0.0.1:3311/payments` → `/api/payments` | HTTP 200; `total=3`, first batch txid `6960433a801901651cf247f293273cbc42989b475bf810184bf3dd6531b56f35`, confirmed on-chain with 6 confirmations |
| Payout schedule | `/api/payout/status` | HTTP 200; batched `sendmany`, 10-minute interval, 6-conf fee tier `0.001`, maturity `100` confirmations |
| Realtime status | `/api/realtime/status` | HTTP 200; chain height follows Core tip after the `state.network.height` fix |
| PoI worker/verifier panels | `/api/poi/info`, `/api/poi/stats`, `/api/poi/workers` | HTTP 200 |
| Aggregator menu | `http://127.0.0.1:5173/#/aggregators` → `/api/v1/aggregators` | HTTP 200; `items=1`, `certificates=1`; detail route also HTTP 200 |
| PoI menu | `http://127.0.0.1:5173/#/poi` → `/api/v1/poi/stats`, `/api/v1/poi/network` | HTTP 200; one online verifier, quorum `1`, live finalized height |
| Verifier menu | `/api/v1/verifiers` | HTTP 200; one PoP-verified online verifier |
| Proof/contributor menus | `/api/v1/poi/proofs`, `/api/v1/poi/contributors` | HTTP 200 with explicit `not_available`; no unverified claims are displayed |

`GET /api/v1/status` reports `blocks/transactions/addresses/utxos/mempool/supply/rewards/realtime` as `available`, with PoI/verifier/aggregator/consensus at `partial` because the Core RPCs intentionally fail closed where unverified data would otherwise be guessed. All dashboard HTML pages (`/`, `/blocks`, `/payments`) returned HTTP 200. The payout path spends only matured, verifier-finalized coinbase UTXOs from the isolated wallet; it is settlement, not verification payment.


## Final isolated regtest to height 2000

The isolated core-only runner completed at `2026-11-29T18:11:40Z` with regtest genesis
`d74c0fbcfd2adeb9111456da4dbc3591f11b3359d6868e4140406e482a3d7634`. It stops at the
first observed height at or above the `2000` target; with a fixed 2-second block
interval that observation was height `2001`, tip
`5c1eab0506f4bc722b598f1d5d7d32dc9d180226c466df9c7aaf275c72ee1ef6`. The canonical
block at checkpoint height `2000` was
`3034928805eb1dbd3c3bac3ab875e395e3da7b10e679acccb8c29a71e36234f8`. One registered
verifier and quorum `1` produced and attested every block through height `2001`.
The session certificate was `07605f4cad57712c89434fd01563fe34264d422901bb89402f639b7e29a80ef3`; the coinbase destination came from
that verifier-signed certificate, and the deliberately wrong
`reward.pool_poi_address` value was never used. The process restarted
`2` time(s) with the same chain database before the one-hour
aggregate certificate lifetime expired; each restart rebuilt a fresh
verifier-attested certificate from the same registered keys. No consensus rule
or certificate lifetime was changed.

| Checkpoint | Block hash | UTXO commitment | Cumulative transactions |
| ---: | --- | --- | ---: |
| 110 | `4bb4d223c868260e23c7d883383c5071ef2d53ee2e57fc7ce30d2cd24a6660e5` | `8692ec3d7b19dd9a5c6b97fa55285d9bd74377a520b225c9841b69db8a1316a5` | 111 |
| 200 | `2b4d74e31e361bab5e0020fffc9f5b1dcee723902a3984f681493716cdc4dff4` | `785c3b6af12d9579b0fd283a76bbf157183a2533db94e97830f8bb40359d1f2b` | 201 |
| 2000 | `3034928805eb1dbd3c3bac3ab875e395e3da7b10e679acccb8c29a71e36234f8` | `552293a78b7e90f35458a739b6d14df446317ea34ca58760a0af20f70bf8d33a` | 2001 |

The descriptor is compiled into [`src/network/chainparams.cpp`](../../../src/network/chainparams.cpp) as
`default_checkpoints(Network::kRegtest)`. A rebuilt daemon loads it at startup from chainparams; no
checkpoint file or `assumeutxo.*` config key is required. The old
`config/checkpoint-regtest.json` file was removed after migration.

`phantomx-checkpoint --verify-builtin /tmp/opencode/phantomx-fast-regtest/core/chain.db regtest`
replayed the built-in descriptor from genesis with `state=validated` and
`resync_required=false`. A temporary daemon started from a **copy** of that database logged
`checkpoint_chainparams_loaded network=regtest count=3 height=2000`, and its RPC reported
`assumeutxo_enabled=true`, `assumeutxo_state=validated`, `assumeutxo_height=2000`, and
`resync_required=false`.

A mismatch of block hash, cumulative transaction count, `chainTxData` rows, or
the deterministic UTXO commitment sets persistent `resync_required`, restores
genesis, blocks local production and transaction admission, and accepts only
contiguous genesis-sourced blocks. The flag clears only after a full replay
revalidates every checkpoint. Wallet/Qt forces a full wallet scan and shows the
resync warning until then. Checkpoints are never exchanged over P2P. Mainnet
and testnet have empty built-in descriptors and remain unchecked.

Compiled mainnet chain-parameter seeds for automatic node connection are
`explorer.phantomx.biz.id:8742`, `pool.phantomx.biz.id:8742`, and
`node.phantomx.biz.id:8742`. They are trusted local defaults; peers cannot
supply or override them. Discovery dials at most four learned addresses per
maintenance tick with a 30-second retry cooldown.

## Poi-pool Core RPC readability check

The GitHub-linked pool repository is `/home/ubuntu/Documents/GitHub/poi-pool`.
Its source was aligned with `MiningPool`, then hardened so PhantomX Core data is
read with named JSON-RPC parameters instead of positional arrays that Core
silently ignores. A temporary read-only daemon was started from a **copy** of
the final regtest database on `127.0.0.1:18911`; the original chain database and
the owner-owned pool process PID `821361` were not modified or restarted.

Using the current `poi-pool` modules, the monitor successfully read
`getblockchaininfo`, `getblockcount`, `getbestblockhash`, `getmininginfo`,
`getnetworkinfo`, `getfinalityinfo`, `getpoiinfo`, `getcheckpointstatus`,
`verifycheckpoints`, `verifier_list`, `aggregator_list`, `getcertificate`,
`getblock`, `getblockreward`, and `getpoiblockbinding`. The resulting pool state
reported:

```json
{"rpc":{"ok":true,"success_count":8,"failure_count":0,"endpoint":"http://127.0.0.1:18911"}}
```

and network state reported `height=2001`, `synced=true`, `network=regtest`,
`finality_status=finalized`, `finalized_height=2001`, and
`checkpoint_resync_required=false`. The Admin Panel RPC test returned
`ok=true`, `chain=regtest`, `blocks=2001`, and the real best block hash. Failed
probes now produce `rpc.ok=false` with the endpoint error in `lastError`, so the
dashboard no longer reports a healthy daemon when the configured endpoint is
refusing connections.

The production endpoint is still selected by `PHX_RPC_URL` / the Admin Panel
coin RPC. No production daemon was started and no live pool process was
restarted.
