# PhantomX

> BFT is a finalization stamp only: PoI work is measured and attested, then BFT marks the result final. Do not add independent validator consensus or block production.

Independent Layer 1 blockchain where pool-authorized Proof of Internet (PoI) work is measured by the pool, attested by independent verifiers, stamped final by BFT, and settled through deterministic contribution-weighted rewards. The repository includes the Core node, MiningPool, Qt wallet, and a factual block explorer.

## Summary

PhantomX (PHX) is a C++20 Layer 1 blockchain with a transparent UTXO ledger, 60-second target blocks, bech32m addresses, 8-decimal PHX accounting, zero premine, and a 105,000,000 PHX maximum supply. Production block creation is fail-closed: a block is produced only from a live, authorized pool session with verified contribution evidence, verifier attestations, an aggregator certificate, and a BFT finalization stamp. Local and daemon-only production paths are disabled.

PoI measurement is pool-observed and MAC-authenticated. Work submissions and heartbeats may run every 60 seconds, but verified pool-observed samples refresh every 150 seconds and are treated as fresh for 180 seconds. Live PoI Power is the sum of `min(download, upload)` across online workers with fresh verified samples, displayed in binary units. Declared capacity is configuration-only and is never live throughput or PoI Power; `PoI Threshold` is `not_available`, and cumulative counters remain internal/Qt accounting rather than public live speed. Workers unseen for more than five minutes disappear from public rosters and counts, but they remain in accounting for already-earned rewards.

Rewards are 90% to PoI contributors and 10% to verifiers, with no pool subsidy. The verifier share is paid directly by the Core coinbase; the pool broadcasts one batched `sendmany` per 10-minute cycle for matured contributor rewards after 100 confirmations. Fee targets 2/4/6 change broadcast priority only. Payment history distinguishes successful on-chain payments from failed audit attempts; malformed reward addresses never enter a batch.

The explorer reads only official Core RPC and the indexer DB derived from it. It renders Core-verified PoI/latency fields, finality binding, observable transaction attribution, and explicit `not_available` reasons instead of fabricated values. All natural-language documentation and UI text are English-only. The owner-confirmed testnet deployment is **READY**. Public production/mainnet rollout still requires host/proxy repair, public service endpoints, production secrets, and replacement of development verifier/aggregator keys. Public exposure is a separate deployment gate; see `docs/CURRENT_STATUS.md`.

## Core Features

- Independent Layer 1 blockchain
- Fail-closed, pool-authorized production block creation
- Pool-observed Proof of Internet (PoI) measurement and attestation
- Verifier and Aggregator protocol
- BFT finalization-only stamp over PoI + Verifier attested blocks
- Transparent UTXO transaction model
- Native C++20 node and CLI foundation
- Qt desktop wallet foundation
- JSON-RPC and P2P networking
- SQLite-backed chain and wallet data
- Bech32m address format
- PHX token: 8 decimals, zero premine, 105,000,000 PHX maximum theoretical supply
- Contribution-weighted 90/10 rewards with batched contributor payouts
- Factual explorer with Core-verified PoI overlay and indexer-backed data
- No storage mining, storage marketplace, bridge, or smart-contract VM in the initial scope

## Architecture

PhantomX separates contribution measurement, verification, aggregation, consensus, settlement, and wallet operations. PoI affects contribution scoring and participation eligibility; it does not independently provide Sybil resistance or determine verifier attestation/quorum policy.

Reward distribution (master plan):

- 90% PoI Contributor
- 10% Verifier

There is no pool operator subsidy category. Pools may charge workers a separate off-chain fee out of the PoI contributor share.

Initial block reward: 25 PHX. Halving interval: 2,100,000 blocks.

## Build

Requirements: C++20 compiler, CMake 3.20+, libsodium, SQLite3, libcurl, and Jansson.

```bash
cmake -S . -B build -DPHANTOMX_BUILD_TESTS=ON
cmake --build build -j$(nproc)
ctest --test-dir build --output-on-failure
```

See `docs/BUILDING.md` for platform-specific instructions.

## Project Status

Active development. Owner-confirmed status is TESTNET **GO / READY**, VPS **UNFROZEN**, deployment **READY**; mainnet remains **NO-GO**. Local Core, MiningPool, explorer, and Qt builds/tests and end-to-end checks are green in the current working tree. Public production/mainnet deployment is not complete: the target host still needs proxy repair, public Core/pool endpoints, production secrets and independent verifier keys, plus completed audits and adversarial testing before any security claim. See `docs/CURRENT_STATUS.md`.

## Documentation

All documentation is written in **English**. Keep new and updated docs in English; see `docs/DEVELOPMENT.md` for the project-wide writing rule.

- `docs/ARCHITECTURE.md` — system architecture
- `docs/CONSENSUS.md` — consensus design
- `docs/PROOF_OF_INTERNET.md` — PoI model
- `docs/VERIFIER_PROTOCOL.md` — verifier protocol
- `docs/AGGREGATOR_PROTOCOL.md` — aggregator protocol
- `docs/TOKENOMICS.md` — supply and rewards
- `docs/THREAT_MODEL.md` — threat model
- `docs/ROADMAP.md` — development roadmap

## License

See `SECURITY.md` and repository files for current security and licensing information.
