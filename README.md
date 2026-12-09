# PhantomX

> BFT is a finalization stamp only: PoI work is measured and attested, then BFT marks the result final. Do not add independent validator consensus or block production.

PhantomX is an independent Layer 1 blockchain with a transparent UTXO ledger, bech32m addresses, deterministic contribution-weighted rewards, and a BFT finalization stamp over Proof of Internet (PoI) attestations. This README describes the blockchain protocol only; operational services and dashboards are documented separately and are not part of this protocol overview.

Repository: [github.com/PhantomX-Labs/Phantomx](https://github.com/PhantomX-Labs/Phantomx).

## Summary

PhantomX (PHX) is a C++20 Layer 1 blockchain with a 60-second target block time, 8-decimal accounting, zero premine, and a 105,000,000 PHX maximum theoretical supply. Block production is fail-closed: a block is canonical only with PoI evidence, independent verifier attestations, an aggregator certificate, and a BFT finalization stamp.

The protocol separates contribution measurement, verification, aggregation, finalization, settlement, and wallet operations. PoI affects contribution scoring and participation eligibility. PoI alone is **not** Sybil-resistant and does **not** decide verifier admission or quorum policy.

Block subsidy is split **90% to PoI contributors** and **10% to verifier operators**. There is no operator subsidy category in the block subsidy. Rewards are defined at the protocol level as coinbase outputs and deterministic epoch settlement commitments.

On mainnet, verifier eligibility requires a **12,500 PHX** threshold from block height **8000**. Before that height, exactly one bootstrap verifier address is used and needs no threshold. The 12,500 PHX is an **eligibility condition, not a verification fee**: no PHX is transferred, burned, or spent to attest, aggregate, or finalize. Any outgoing PHX from a verifier eligibility address revokes eligibility.

All natural-language documentation and UI text are English-only. On this branch the node runs **regtest only**: testnet and mainnet are disabled in code, and mainnet remains **NO-GO**. The owner's testnet deployment decision is tracked in `docs/CURRENT_STATUS.md`.

## Core Features

- Independent Layer 1 blockchain with transparent UTXO accounting
- Fail-closed block production from PoI evidence and verifier attestations
- Pool-authorized block candidates: no timer, RPC call, or BFT self-proposal can create a block
- Verifier-signed pool allocation commitment (certificate, evidence, attested weight)
- Proof of Internet (PoI) contribution scoring and participation eligibility
- Independent verifier attestation and aggregator certificate protocol
- BFT finalization-only stamp over attested blocks (strictly more than 2/3 voting power)
- Deterministic 90/10 contribution-weighted reward settlement
- Mainnet verifier eligibility threshold: **12,500 PHX from height 8000** (not a fee)
- Zero premine; 105,000,000 PHX maximum theoretical supply; 8 decimals
- Initial block reward 25 PHX; halving interval 2,100,000 blocks
- Bech32m address format
- JSON-RPC and P2P networking
- C++20 Core node, CLI, and wallet/keystore foundation
- SQLite-backed chain and wallet data
- No storage mining, storage marketplace, bridge, or smart-contract VM in the initial scope

## Architecture

PhantomX separates contribution measurement, verification, aggregation, finalization, settlement, and wallet operations. PoI affects contribution scoring and participation eligibility; it does not independently provide Sybil resistance or determine verifier attestation/quorum policy.

Reward distribution (block subsidy):

- 90% PoI contributors
- 10% verifier operators

Mainnet verifier eligibility:

- Activation height: `8000`.
- Threshold: `12,500 PHX` per verifier identity.
- Before height `8000`: one bootstrap verifier address, no PHX threshold, and zero outgoing PHX from that address.
- From height `8000`: the open verifier registry requires the threshold and one node identity per verifier.
- The threshold is not spent for verification; it only gates eligibility. Aggregators and BFT operators have no PHX requirement.

Initial block reward: 25 PHX. Halving interval: 2,100,000 blocks. Target mainnet block time: 60 seconds.

## Build

Requirements: C++20 compiler, CMake 3.20+, libsodium, SQLite3, libcurl, and Jansson.

```bash
cmake -S . -B build -DPHANTOMX_BUILD_TESTS=ON
cmake --build build -j$(nproc)
ctest --test-dir build --output-on-failure
```

See `docs/BUILDING.md` for platform-specific instructions.

## Project Status

Active development on the **Consensus** branch. The consensus path is pool-authorized and BFT-finalized, and the branch is **regtest-only**: testnet and mainnet are disabled in code, and mainnet remains **NO-GO**. The owner's testnet deployment decision is tracked in `docs/CURRENT_STATUS.md`. Local Core builds/tests and end-to-end checks are green in the current working tree. Public production/mainnet deployment is not complete: the target host still needs proxy repair, public Core endpoints, production secrets and independent verifier keys, plus completed audits and adversarial testing before any security claim. Public exposure is a separate deployment gate.

## Documentation

All documentation is written in **English**. Keep new and updated docs in English; see `docs/DEVELOPMENT.md` for the project-wide writing rule.

- `docs/ARCHITECTURE.md` — system architecture
- `docs/CONSENSUS.md` — consensus design
- `docs/PROOF_OF_INTERNET.md` — PoI model
- `docs/VERIFIER_PROTOCOL.md` — verifier protocol
- `docs/AGGREGATOR_PROTOCOL.md` — aggregator protocol
- `docs/TOKENOMICS.md` — supply, rewards, and eligibility threshold
- `docs/THREAT_MODEL.md` — threat model
- `docs/ROADMAP.md` — development roadmap

## License

This project is licensed under the [MIT License](LICENSE). Forks and redistributions must include the copyright and license notice.

## Consensus (current branch)

This branch implements the pool-authorized consensus path (`src/consensus/pool_only.cpp`) with a BFT finalization stamp (`src/consensus/bft.cpp`). The node is **regtest-only**: testnet and mainnet are disabled in code (`src/common/paths.cpp`). See `docs/CONSENSUS.md` for the design.

Block production:

- A block candidate is valid only when authorized by a live, attested PoI pool session. No daemon timer, RPC generation call, persisted local PoI state, or BFT self-proposal can create a block.
- `submitblock` is gated on the pool session at every height.
- Pool-only blocks require a verifier-signed pool allocation commitment (certificate, evidence, and attested weight); the pool id is derived from the attested allocation.
- The bootstrap verifier identity is provisioned automatically at node startup.
- Independent verifiers attest to measured PoI evidence; an aggregator certificate collects the attestations.

Finalization:

- BFT is a **finalization stamp only**, never a block producer or reward-address chooser.
- Quorum requires strictly more than 2/3 of total active voting power: `signed_power * 3 > total_voting_power * 2`.
- A finality certificate contains a valid Precommit QC for `(height, block_hash)`. Finalized state is persisted before finality is acknowledged externally.
- Equivocating votes are detected and rejected; finalized, lock, and view state are reloaded on restart.

Activation:

- Pool-only consensus is **disabled by default** on all networks.
- Regtest verifier eligibility uses **20 PHX from height 8** (mainnet/testnet: 12,500 PHX from height 8000).
- Regtest testing enables pool-only consensus with environment overrides: `PHX_POOL_ONLY_REGTEST_ENABLED=1`, `PHX_POOL_ONLY_REGTEST_ACTIVATION_HEIGHT=<height>`, and `PHX_POOL_ONLY_REGTEST_VERIFIER_PUBKEYS=<hex,...>` (4 Ed25519 verifier keys, 3-of-4 threshold).
- Testnet and mainnet activation remain disabled in code until the owner approves deployment.

## Local dev (Consensus branch)

- Run guides: `docs/RUN_YOUR_OWN_POOL.md`, `docs/RUN_YOUR_OWN_VERIFIER.md`
- Setup scripts: `scripts/setup_pool_instance.sh`, `scripts/setup_verifier_instance.sh`
- E2E: `scripts/run-e2e.sh` (includes pool integration + reorg/invalid-block checks)
- Checklist: `checklist.md`
