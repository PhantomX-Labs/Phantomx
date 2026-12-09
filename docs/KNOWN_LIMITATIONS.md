# PhantomX Known Limitations

> **NOTE (retired standalone consensus path):** PhantomX block finality uses a BFT finalization stamp for pool-authorized candidates backed by verifier attestation. Older standalone PoI+Verifier wording in this document is historical and must not be used to reintroduce that path.


## Status

This document lists known limitations as of the current foundation state. It is not exhaustive. Absence from this list does not imply readiness.

## Build / Verification

- Local compile and tests were executed after the latest fixes: full `ctest` 11/11 PASS, unit suite 186 passed / 0 failed, and network suite 20/20 consecutive PASS.
- Windows `unsetenv` and Linux ARM64 P2P shutdown-race failures were fixed and verified. The remaining macOS artifact-upload timeout is an infrastructure issue, not a code defect.
- Reproducible builds are not configured or proven.
- Cross-platform packaging and signing are not complete.

## Consensus / PoI / Verifier / BFT

- The PoI-verifier/aggregator/BFT finalization implementation is a foundation, not fully production-hardened. 2026-11-25 hardening passes: (1) equivocation auto-slash, slashed-validator rejection, WAL v3 persistence for slashed/equivocation evidence (v1/v2 load-compatible). (2) Pacemaker with armed progress, exponential backoff, timeout cap, view-advance on timeout. (3) Commit-reveal randomness beacon with reveal deadline + `enforce_randomness_deadline` reveal-or-slash foundation; **still not unbiased production VRF** (last-revealer bias mitigated by deadline/slash, not eliminated). (4) Governance/slashing records with penalty atoms, appeal/resolve, settlement accounting (`settle_slashing`, total/unsettled penalty atoms); **engine-level accounting hook, not full on-chain economic enforcement/settlement tx execution**. (5) Formal/model artifacts: `~/Music/Pengembangan/docs-phantomx/formal/bft_safety.tla` and executable bounded checker `tools/model_check_bft.py` (passes). (6) Adversarial cluster script `scripts/adversarial-bft-cluster.sh` added; smoke run in current dirty tree hit E2E RPC/script mismatch (`bft_local_pubkey` method not found) so long-running independent cluster evidence is **not yet produced here**. Remaining for production claim: TLC/Apalache or equivalent mechanically checked proof, independent security audit, successful long-running multi-node adversarial/partition/Byzantine cluster evidence, production VRF/randomness, and full on-chain slashing settlement economics. **Mainnet NO-GO**.
- PoI is not Sybil-resistant; anti-Sybil controls are heuristic/policy foundation.
- Verifier/operator cap enforcement needs consensus/governance integration and monitoring.

## P2P / Network

- P2P is a foundation (thread-per-peer, simple sync, basic rate limits/replay cache).
- No full transport encryption/authentication for peer channels.
- Eclipse/DoS resistance needs adversarial testing and hardening.
- Persistent replay/ban state and addrman hardening incomplete.

## Storage (out of scope)

- The storage subsystem was removed from the initial scope. There is no storage mining, storage marketplace, storage fee, or storage reward in consensus.
- Remaining storage wording in historical architecture/changelog entries is provenance only and must not be treated as active design.

## Rewards / Tokenomics

- Reward settlement is foundation; persistent claim nullifiers/on-chain settlement integration incomplete.
- Unclaimed reward policy (burn/carry/treasury/expiry) must be explicitly finalized.
- Category with no eligible participants is not redistributed by foundation logic; governance rule required.
- Supply/reward invariants need formal proof and multi-node consensus integration tests.

## Wallet / Keys

- Keystore is foundation; encrypted at-rest keystore, OS secure enclave/keychain integration, memory hygiene, and backup hardening incomplete.
- Desktop Qt wallet has a working PoI registration/share/measurement flow in the local regtest harness; production wallet backup UX remains incomplete.
- Mobile wallets are skeletons only; no production secure storage/networking/UX flows implemented.
- Seed/private key handling requires security audit before any production release.

## RPC / CLI / APIs

- Core PoI RPC, pool measurement attestation, and verifier/session reads are wired for the live regtest verification; production hardening and independent audit remain incomplete.
- RPC transport security (TLS, hardened bind/auth, secret management) not complete.
- Audit log is in-memory; needs append-only persistent tamper-evident storage.
- Rate limiting is simple in-memory window; needs production gateway/distributed controls.


## Pool

- The live harness uses a SQLite-backed pool ledger with audit records; public hardening, settlement audit, and withdrawal protections remain open.
- API/WebSocket server, strong auth, rate limiting, withdrawal protections, and evidence validation integration incomplete.

## Security / Operations

- No independent third-party security audit completed.
- No public testnet stability evidence.
- No incident response/runbook/monitoring/alerting package proven.
- No verified backup/restore drills for node, wallet, indexer, or chain metadata.
- Mainnet release criteria are not met. Current decision: **NO-GO**.