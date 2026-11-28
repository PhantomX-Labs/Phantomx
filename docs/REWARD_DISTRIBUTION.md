# PhantomX Reward Distribution

## Purpose

This document defines the deterministic reward distribution mechanism for PHX block subsidy.

## Inputs

Per epoch snapshot:

- `epoch`, `start_height`, `end_height`
- `total_subsidy_atoms` (sum of block subsidies in epoch, integer atoms)
- PoI contributor work units
- Verifier operator work units

All work units must be deterministically derived from validated evidence/consensus records.

## Category Split

Total subsidy is split by integer basis points (master plan, no pool category):

- PoI contributors: `90,000 / 100,000`
- Verifier operators: `10,000 / 100,000`

Calculation:

- `verifier_atoms = floor(total * 10000 / 100000)`
- `poi_atoms = total - verifier_atoms`

All multiplication uses the overflow-safe `mul_div_u64()` / `bps_share()` helpers
(`__uint128_t`, `_umul128`/`_udiv128` on MSVC, or a portable 128-bit fallback),
so large epoch totals cannot wrap the 64-bit atom counter. PoI receives the
remainder, so the sum always equals the total subsidy with no floating point and
no lost atoms.

## Pool Coinbase Destinations

For pool-authorized production, `poi-master.conf` controls both on-chain reward
outputs:

- `reward.pool_poi_address=<address>` receives the `90%` contributor share of
  every authorized block. The pool pays registered contributors later from its
  own 10-minute `sendmany` batch, after the configured pool fee. A worker's
  session reward address is only the pool-ledger payout identity; it is never
  the coinbase recipient.
- `reward.verifier_address=<address>` restricts the chain-paid `10%` verifier
  share to one owner-controlled address.
- `reward.verifier_addresses=<addr1>,<addr2>,...` is the rolling allowlist. Only
  addresses that are registered in the daemon and have a fresh verifier
  heartbeat are eligible. An offline verifier receives no reward and consumes
  no rolling slot.
- `reward.verifier_rolling=true|false` enables or disables rotation. It defaults
  to true when more than one address is configured.

Example rolling configuration with four owner verifiers:

```conf
reward.pool_poi_address=tphx1qpool...
reward.verifier_addresses=tphx1qverifier1,...,tphx1qverifier2,...,tphx1qverifier3,...,tphx1qverifier4,...
reward.verifier_rolling=true
```

With four online verifiers, block 1 pays verifier 1, block 2 pays verifier 2,
block 3 pays verifier 3, block 4 pays verifier 4, and block 5 pays verifier 1
again. If verifier 2 stops its node and loses its heartbeat, the online set
becomes `[verifier1, verifier3, verifier4]` and block 2 pays verifier 3; the
rotation continues over the verifiers that are actually running.

If verifier addresses are configured but none is online, block production fails
closed: the daemon refuses to mint a block rather than silently paying the `10%`
verifier share to the contributor pool. The pool must not fabricate or replay an
attestation to force a payout.

## Proportional Distribution

For each category:

1. Canonicalize participants: remove zero id/work, sort by id bytes, merge duplicate IDs by summing work units.
2. Compute `total_work`.
3. For each participant in canonical order: `amount = floor(category_atoms * work_units / total_work)`.
4. Assign any rounding remainder to the first canonical participant in that category to preserve exact total.

If a category has no eligible participants, its atoms are **unclaimed by policy** and must be handled by explicit governance/consensus rule (e.g., carry forward, burn, or treasury) - the foundation does not silently reassign to other categories.

## Reward Commitment

Reward commitment includes:

- epoch
- total reward atoms
- Merkle root
- canonical reward entries (or off-chain storage with proofs)

Each leaf hash is domain-separated: `SHA-256d("PHX/reward/leaf/v1" || recipient_id || amount_atoms || category_bytes)`.

The Merkle root allows efficient claim proofs. An alternative settlement transaction model can carry the same commitment on-chain; Merkle claims are preferred for large participant sets.

## Claim Validation

A claim is valid if:

1. Claim epoch matches commitment epoch.
2. Leaf hash for `(recipient_id, amount_atoms, category)` is included in Merkle proof against commitment root.
3. Claim has not been previously claimed (`double claim prevention`).
4. Amount is non-zero and within commitment rules.

## Double Claim Prevention

Claim registry key: `epoch:recipient_hex:category`.

- First valid claim marks key as claimed.
- Any second claim with same key is rejected.

Production should persist claim registry in chainstate/DB and include claim nullifiers in settlement state transitions.

## Unclaimed Rewards

- Unclaimed rewards remain associated with the commitment until policy expiry/finalization.
- Expiry/reassignment/burn policy must be explicit and versioned; default foundation behavior: no automatic reassignment.
- Unclaimed rewards must never create extra emission.

## Halving and Supply Tests

Required test coverage:

- Block before halving
- Block exactly at halving
- Block after halving
- Repeated halving
- Reward rounding
- Large epoch totals above the 64-bit multiplication overflow threshold
- No pool category emitted
- Zero reward
- Maximum supply cap
- Invalid reward claim / double claim prevention

## Implementation

- `include/phantomx/rewards/rewards.hpp`
- `src/rewards/rewards.cpp`
- `tests/unit/test_rewards.cpp`
