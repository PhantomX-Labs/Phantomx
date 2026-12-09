# PhantomX Consensus

> **NOTE (retired standalone consensus path):** PhantomX block finality uses a BFT finalization stamp for a pool-authorized candidate backed by verifier attestations. Older standalone PoI+Verifier wording is historical and must not be used to reintroduce that path.

This document describes the finalization path for blocks already authorized by a running PoI pool session. It does not define a standalone PoI+Verifier consensus path and does not make BFT a block producer.

## Overview

PhantomX combines deterministic UTXO validation with a finalization stamp:

- **PoI** measures contribution and supplies reward-accounting inputs. It is not Sybil resistance by itself.
- **Verifiers** independently validate assigned PoI evidence and candidate data, then sign attestations.
- **Aggregators** collect valid attestations into certificates without inventing results.
- **BFT validators/operators** apply a quorum finalization stamp to a pool-authorized candidate.

Finalized blocks must not be replaced by a chain that only has a higher PoI score or higher non-finalized weight. Storage contribution is out of scope and never grants voting power.

## Verifier Set and Voting Power

- The active validator set is defined per epoch as `VS_e = {v1, ..., vn}`.
- Each validator has: `validator_pubkey`, `operator_pubkey`, `voting_power`, and `active`.
- `total_voting_power(VS_e) = Σ voting_power(vi)` for active validators.
- Voting power is integer, policy-assigned, auditable, and **not** based on account count, PoI score, or storage.
- Operator and validator caps may limit concentration: `max_operator_voting_power` and `max_validator_voting_power`.
- Verifier eligibility follows protocol policy: verified identity, active/not banned/suspended, no conflict of interest, and liveness/response requirements.
- Mainnet verifier eligibility requires **12,500 PHX** from height **8000**; before that height, one bootstrap verifier is used without a threshold. The threshold is eligibility, not a fee.

## Candidate Authorization

A block candidate must first be authorized by a live, attested pool session:

- No daemon timer, RPC generation call, BFT self-proposal, persisted local PoI state, or genesis/seed retry may create a block.
- The pool calls Core only through its own bridge after `ensureCertificate()` succeeds.
- The candidate binds height, parent hash, block hash, pool reward address, attestation/certificate reference, and timestamp.
- BFT does not choose the reward address, set PoI scores, or create the candidate.

## Attestation and Certificate

Verifier assignment must be deterministic and auditable:

- Input: epoch/assignment seed, subject/evidence hash, eligible verifier set, and policy parameters.
- Output: selected verifier IDs, assignment ID, expiry, and quorum threshold.
- Production randomness must be unbiased and committed before use; the foundation uses deterministic hash ranking for auditability.

Verification steps:

1. Create a challenge/assignment with network ID, epoch, assignment ID, subject ID, nonce, expiry, and payload hash.
2. Deliver the assignment with authenticated transport, retries, and receipts.
3. Check subject match, freshness, nonce replay, signature, format, simulator flag, and policy bounds.
4. Sign the result with domain separation, for example `PHX/verifier/attestation/v1`.
5. Let the aggregator collect valid independent attestations.
6. Record conflicts and apply dispute/quorum policy.

A verifier must not attest to evidence owned by its own identity or a conflicting operator identity. Duplicate verifier identities, replayed nonce/evidence, expired assignments, and simulator evidence are rejected.

## BFT Finalization

The finalization state machine uses quorum certificates over the pool-authorized candidate.

### Quorum

Quorum requires strictly more than 2/3 of total active voting power:

```text
signed_power * 3 > total_voting_power * 2
```

Equivalent integer threshold: `floor(2*total/3) + 1`.

### Quorum Certificate (QC)

A QC is a set of valid, unique, same-phase/same-epoch/same-view/same-height/same-block votes whose summed voting power satisfies quorum.

- **Prevote QC**: quorum of prevotes.
- **Precommit QC**: quorum of precommits.

QC verification rejects duplicates, invalid signatures, unknown/inactive validators, mismatched vote fields, or insufficient power.

### Finality Certificate

A finality certificate contains a valid Precommit QC for `(height, block_hash)`. A block is finalized when a valid finality certificate is observed. Finalized state must be persisted before finality is acknowledged externally.

### Timeout and View Change

- Each view has a timeout; on timeout, validators move to `view+1`.
- View change may be triggered by timeout, invalid candidate, or failure to form QC.
- Safety requires validators not to precommit conflicting candidates that violate lock/finality rules.
- The foundation simplifies pending-vote handling; production must retain equivocation evidence.

### Equivocation

Equivocation is a validator signing two different votes for the same `(validator, phase, epoch, view)`.

- Conflicting vote hashes are detected and recorded with validator, phase, epoch, view, hashes, and signatures.
- The conflicting vote is rejected.
- Slashing/suspension response follows governance policy; full automated enforcement remains open work.

## Recovery

- On restart, a node reloads finalized certificates, verifier set, epoch/view/lock state, and equivocation evidence.
- A node must not finalize below or conflicting with persisted finality.
- If local state is behind, the node syncs blocks and QCs before participating again.
- Replay must reproduce the same UTXO root and consensus metadata.

## Safety and Liveness Assumptions

- **Safety:** Byzantine voting power is less than 1/3 of total active voting power, and quorum verification is correct.
- **Liveness:** partial synchrony, eventual message delivery, and more than 2/3 honest active voting power are available.
- **Network partition:** finality may stall; conflicting finalized blocks must not occur.
- **PoI integrity:** measurement validity depends on freshness, independent verification, and verifier diversity; PoI alone is not Sybil-resistant.

## Current Limitations

- Finality stamping is bound to pool-authorized candidates in the local harness; full production daemon/P2P wiring remains open work.
- Pacemaker, leader failure aggregation, candidate gossip, and persisted vote storage are not production-complete.
- Full Byzantine/partition/long-running cluster evidence is required before any mainnet decision.
- Randomness hardening, slashing/governance enforcement, and adversarial property tests remain open work.
- Mainnet remains **NO-GO** until testnet validation is complete and the owner makes an explicit decision.
