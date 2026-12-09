# PhantomX Tokenomics

## Token Parameters

| Parameter | Value |
|---|---|
| Symbol | PHX |
| Decimals | 8 |
| Atom unit | `phx_atom` (`1 PHX = 100,000,000 phx_atom`) |
| Initial block reward | 25 PHX (`2,500,000,000` atoms) |
| Halving interval | 2,100,000 blocks |
| Target block time | 60 seconds |
| Maximum theoretical supply | 105,000,000 PHX (`10,500,000,000,000,000` atoms) |
| Premine | 0 |

### Per-network parameter overrides

The table above is mainnet. Testnet differs only in target block time; regtest
is an accelerated fixture with its own emission curve:

| Network | Target block time | Halving interval | Maximum theoretical supply | Verifier eligibility threshold | Eligibility activation |
|---|---:|---:|---:|---:|---:|
| Mainnet | 60 seconds | 2,100,000 blocks | 105,000,000 PHX | 12,500 PHX | height 8000 |
| Testnet | 10 seconds | 2,100,000 blocks | 105,000,000 PHX | 12,500 PHX | height 8000 |
| Regtest | 2 seconds | 40 blocks | 2,000 PHX | 20 PHX | height 8 |

Regtest genesis was regenerated with the owner-requested current epoch timestamp
`1795965844` (`2026-11-29T15:24:04Z`). Its coinbase/merkle root is unchanged,
but its block hash is now
`d74c0fbcfd2adeb9111456da4dbc3591f11b3359d6868e4140406e482a3d7634`.
Mainnet and testnet genesis identities are unchanged.

## Emission Schedule

- Block subsidy at height `h`: `initial_reward >> halvings`, where `halvings = floor(h / 2,100,000)`.
- When right shift yields 0, subsidy is 0.
- Total minted is capped at the theoretical maximum supply.
- Consensus/economic calculations use integer `phx_atom` arithmetic only; no floating point in consensus decisions.

## Block Subsidy Distribution

Block subsidy is distributed as:

| Recipient | Share |
|---|---:|
| PoI contributors | 90% |
| Verifier operators | 10% |

There is no pool operator share of the block subsidy. Pool operators may charge
workers a separate off-chain fee taken from the PoI contributor share.

There are no storage fees, storage-provider payouts, or storage emission in consensus. Storage is out of scope; any future fee category requires a new tokenomics decision.

## Settlement Model

Rewards are settled by epoch:

1. **Epoch snapshot** - capture epoch boundaries, participants, and work units.
2. **Score aggregation** - aggregate PoI contribution scores/units.
3. **Verifier work aggregation** - aggregate verified work units.
4. **Reward calculation** - deterministic integer split 90/10, proportional by work units.
5. **Reward commitment** - build canonical Merkle commitment/root.
6. **Claim validation** - verify Merkle proof, epoch, recipient, amount, category.
7. **Double claim prevention** - claim registry rejects repeated claim key.
8. **Unclaimed reward handling** - unclaimed entries remain claimable by policy window; expired/unclaimed handling must be defined by governance/consensus policy (not auto-minted elsewhere).

## Determinism Rules

- All nodes must compute identical results from identical epoch inputs.
- Participants are canonicalized: zero-id/zero-work removed, sorted by ID, duplicates merged.
- Category split uses integer arithmetic: verifier share is floored, PoI contributors receive the remainder to preserve the total.
- Proportional distribution uses integer floor; remainder assigned deterministically to first canonical participant in category.
- Reward entries are canonically sorted before Merkle commitment.

## Security / Accounting Invariants

- No negative or overflowed reward amounts.
- Total distributed + deterministic remainder handling must equal epoch subsidy.
- No double claim for same `(epoch, recipient, category)`.
- Invalid/tampered claims must be rejected.
- No storage fee payment exists in block subsidy accounting or reward settlement.

## Implementation

- `include/phantomx/rewards/rewards.hpp`
- `src/rewards/rewards.cpp`
- `tests/unit/test_rewards.cpp`
- `docs/REWARD_DISTRIBUTION.md`
