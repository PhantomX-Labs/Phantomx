# Decentralized Pools and Verifiers (Design)

Status: design proposal (regtest-first). This document supersedes earlier pool-only notes that assumed fixed verifier pubkeys in chainparams or pool allowlists in config.

## 1. Principle

PhantomX is a public chain with no permanent privileged consensus role for any party (including the owner). Anyone may operate a **pool** or a **verifier** by posting a PHX bond. The bond makes open participation safe (anti-sybil and slashable misbehavior).

The on-chain state is the only source of truth for:
- active pool registry
- active verifier registry
- verifier committee selection
- block attestation validity
- pool/worker reward authorization

No config file, local allowlist, admin key, kill switch, or RPC may change consensus rules.

## 2. Terms

- **Bootstrap verifier**: genesis verifier identity compiled in chainparams/genesis. Valid only during bootstrap/transition as defined below. No bond.
- **Public verifier**: verifier registered on-chain with a bond.
- **Committee**: deterministic verifier subset selected for an epoch.
- **Pool**: registered block producer/aggregator that collects PoI worker contributions and requests block attestation.
- **Worker**: PoI device identified by an Ed25519 key (and anti-sybil signals).

## 3. Chainparams (consensus)

All values are in chainparams (not local config):

| Param | Meaning | Testnet/mainnet | Regtest (fast test) |
|---|---|---:|---:|
| `BOOTSTRAP_END_HEIGHT` | first height where public verifier registration opens | 8000 | 80 (configurable) |
| `MIN_PUBLIC_VERIFIERS` | public verifiers required before bootstrap can retire | owner decision (recommend 7) | 3 |
| `BOOTSTRAP_HARD_CUTOFF_HEIGHT` | bootstrap verifiers permanently disabled at/after this height | owner decision (recommend 12000) | 120 |
| `VERIFIER_MIN_BOND_ATOMS` | minimum verifier bond | TBD (recommend >= 10000 PHX) | small |
| `POOL_MIN_BOND_ATOMS` | minimum pool bond | TBD | small |
| `VERIFIER_UNBONDING_BLOCKS` | unbonding delay | TBD | small |
| `POOL_UNBONDING_BLOCKS` | unbonding delay | TBD | small |
| `VERIFIER_COMMITTEE_SIZE` | committee size | 7 (example) | 4-7 |
| `VERIFIER_MAX_BOND_WEIGHT_CAP` | cap per verifier for committee weighting | TBD | TBD |
| `POOL_MAX_SLOT_SHARE_PPM` | max slot share per pool | 700000 (70%) | 700000 |
| `EPOCH_LENGTH_BLOCKS` | epoch length | TBD | small |

Notes:
- `MIN_PUBLIC_VERIFIERS` and `BOOTSTRAP_HARD_CUTOFF_HEIGHT` must be finalized before testnet activation.
- Regtest uses small values so phase transitions are testable quickly.

## 4. Phase A: Bootstrap (height 1 .. BOOTSTRAP_END_HEIGHT-1)

Purpose: allow the chain to start safely before there is a public verifier set.

Rules:
- Block attestation is produced by the bootstrap verifier identity/identities present in genesis/chainparams.
- **No verifier bond** is required for bootstrap verifiers.
- `VerifierRegister` is **rejected** before `BOOTSTRAP_END_HEIGHT`.
- Pools are permissionless from activation (see Pool section): a pool can register during bootstrap if pool registration is active, but block attestation is still performed by bootstrap verifier(s).
- Bootstrap verifier reward (10% subsidy share) is paid to the bootstrap reward address declared in chainparams/genesis. This amount is visible in chain accounting for transparency.

Misbehavior:
- Bootstrap verifier has no bond to slash.
- If a bootstrap verifier double-signs (same height, different block binding), evidence can be submitted; the bootstrap verifier identity is permanently disabled on-chain and recorded.

Why no bond in bootstrap:
- bootstrap is a temporary liveness bridge, not an earned privileged role.
- the chain must still be able to produce blocks before public verifier market exists.

## 5. Phase B: Public verifier registration (height >= BOOTSTRAP_END_HEIGHT)

### 5.1 Registration

New transaction types (consensus/state):
- `VerifierRegister`: `{verifier_pubkey_ed25519, reward_address, bond_amount, nonce/owner_auth}`
- `VerifierExit`: `{verifier_pubkey_ed25519, nonce/owner_auth}`
- (optional) `VerifierIncreaseBond`

Validation:
- `height >= BOOTSTRAP_END_HEIGHT`
- valid Ed25519 pubkey
- bond >= `VERIFIER_MIN_BOND_ATOMS`
- bond output locked by consensus rules
- no duplicate active verifier pubkey

Effects:
- verifier becomes `pending`/`active` according to activation delay (deterministic, e.g. next epoch)
- bond is locked while active and during unbonding

### 5.2 Committee selection (deterministic)

For each epoch `e`:
- source set: active public verifiers with valid bond at epoch snapshot.
- seed: `H(epoch_seed_domain | epoch | prev_block_hash_at_epoch_start)`.
- selection: deterministic weighted sampling by effective bond weight.
- effective weight: `min(bond, VERIFIER_MAX_BOND_WEIGHT_CAP)`.
- committee size: `VERIFIER_COMMITTEE_SIZE` (or available active count, but below minimum means bootstrap/transition rules apply).

Properties:
- same chain state => same committee on every node.
- no local file/config can alter committee.
- weight cap prevents a single large verifier from dominating every committee.

### 5.3 Threshold

- required signatures: `> 2/3` of committee members (`floor(2*committee_size/3)+1`).
- signatures are Ed25519 over the PHXATT1 signing message.
- PHXATT1 must bind: network, height, prev_hash, merkle_noncoinbase_root, pool_id, pool_reward_address, slot/epoch, attested_weight, worker_contribution_root, certificate/evidence refs, bits.

## 6. Transition: bootstrap -> public

This is the critical liveness/safety handoff.

### 6.1 Normal transition

- At `BOOTSTRAP_END_HEIGHT`, public registration opens.
- Bootstrap verifier remains accepted until **both** are true:
  - `public_active_verifiers >= MIN_PUBLIC_VERIFIERS`, and
  - transition grace condition is satisfied (e.g. first epoch after minimum reached).
- Then bootstrap verifier is automatically retired (no signature accepted as bootstrap authority).

### 6.2 Hard cutoff (safety against permanent bootstrap dependency)

- At `BOOTSTRAP_HARD_CUTOFF_HEIGHT`, bootstrap verifier authority ends permanently, even if public verifier count is below minimum.
- After hard cutoff, only public verifier committee signatures are valid.

Risk (must be documented):
- if public verifier participation is insufficient at hard cutoff, block production may stall until enough public verifiers register and form a committee.

Mitigations:
- set hard cutoff far enough after bootstrap end (owner decision).
- publish runbook and one-command VPS setup (`docs/RUN_YOUR_OWN_VERIFIER.md`, script).
- expose `listverifiers`/health metrics so operators can see readiness before cutoff.
- regtest/testnet rehearsals before mainnet.

### 6.3 Post-retirement

- retired bootstrap identity has no special consensus rights.
- it may register as a normal public verifier only by posting bond like anyone else.

## 7. Liveness / view change

If selected committee cannot reach quorum for a slot:
- timeout triggers deterministic fallback selection for the same height.
- fallback candidate set is derived from the same epoch state (next committee slice / standby set), deterministic on all nodes.
- only one valid block per height may be committed.
- anti double-sign state is keyed by height across all pools and all verifier roles.

This prevents a dead committee from freezing the chain while preserving one-block-per-height safety.

## 8. Slashing / evidence

### 8.1 Public verifier double-sign

Evidence tx can be submitted by anyone:
- contains two conflicting signatures by same verifier pubkey for same height (different block binding) and required context.
- node validates signatures and conflict.

On valid evidence:
- conflicting block/signature set is rejected for canonical selection.
- verifier bond is slashed by chainparams amount/rate.
- verifier is removed/jailed.
- reporter receives a reward share from slashed bond (deterministic).

### 8.2 Bootstrap verifier double-sign

- no bond slash.
- verifier is disabled permanently by on-chain state and recorded as evidence.

## 9. Pool permissionless registration

### 9.1 Transactions

- `PoolRegister`: `{pool_pubkey_ed25519, pool_reward_address, endpoint_optional, name_optional, bond}`
- `PoolUpdate`: mutable metadata fields signed by pool key
- `PoolExit`: signed by pool key

Rules:
- bond >= `POOL_MIN_BOND_ATOMS`
- pool reward address must be valid
- unique active pool_pubkey
- unbond after exit + waiting period

Registry is derived from chain state (`listpools` RPC/CLI).

### 9.2 Pool request authentication (bypass prevention)

Verifiers/signers only accept block-sign requests when:
- request is signed by an active registered `pool_pubkey`;
- `pool_id` resolves to an active on-chain pool;
- `pool_reward_address` matches registered pool reward address (or an allowed registered update);
- request binds `height`, `prev_hash`, `worker_contribution_root`, `attested_weight`, `snapshot leaves`, `nonce`, `expiry`;
- nonce is unused and not expired (anti-replay).

Node-direct requests (`mine_one`/`generatetoaddress`) without a valid pool signature are rejected.
After activation, `generatetoaddress`/`generateblock` is disabled except regtest with `PHX_POOL_ONLY_TEST_HOOKS=1`.

### 9.3 PHXATT1 binding

PHXATT1 (and therefore consensus validity) must bind:
- `pool_id`
- `pool_reward_address`
- `worker_contribution_root`
- `attested_weight`
- existing block binding fields

Consensus enforces:
- pool is active on-chain
- coinbase pays pool reward address
- signatures are from valid committee/bootstrap authority for the phase
- slot owner/fallback rules (Section 10)

## 10. Slot allocation across pools

- epoch snapshot computes each pool's eligible `total_P_live` from valid worker snapshots.
- slot ownership is deterministic and proportional to total P_live.
- floor: every eligible active pool gets minimum scheduling chance (configurable chainparam).
- cap: max 70% (`POOL_MAX_SLOT_SHARE_PPM`) per pool.
- fallback: if slot owner does not produce a valid signed block within timeout window, next deterministic candidate may produce the block.
- only one block per height is accepted.

This keeps multiple pools active while preventing one pool from capturing all heights.

## 11. Worker evidence and anti-fraud

- worker heartbeat is signed by worker Ed25519 key and includes `pool_id`, timestamp, nonce/challenge response.
- snapshot leaf includes worker id/pubkey hash, reward address, P_live_milli, and heartbeat evidence reference/signature hash.
- one worker pubkey counted in only one pool per epoch.
- subnet cap (/24 IPv4, /64 IPv6) applies globally across pools.
- verifier checks:
  - merkle root and total from leaves
  - worker signatures/evidence references (or sampled full verification)
  - bounds (`P_live <= P_display`, `P_live <= max_reasonable`, freshness window)
  - no duplicate worker across pool snapshots for same epoch

Residual risk:
- independent committee spot-checks can only sample reachable workers in real time; therefore evidence must be signed and auditable so fraud can be proven/slashed later.

## 12. No central point

- `listpools` / `listverifiers` / committee info comes from chain/RPC derived from chain state.
- no central pool list in config.
- no admin key / kill switch / consensus-changing RPC.
- pool local website admin controls only local operator actions.
- stratum disabled by default.
- no paid services required; each role can run on 1 VPS.

## 13. Regtest acceptance tests (minimum)

Bootstrap/transition:
- before bootstrap end: bootstrap-signed block valid; `VerifierRegister` rejected.
- at/after bootstrap end: `VerifierRegister` with bond accepted; without bond rejected.
- public verifiers >= `MIN_PUBLIC_VERIFIERS`: bootstrap retires automatically; bootstrap-only signature insufficient.
- hard cutoff reached: bootstrap retires even if public verifiers insufficient (behavior recorded).

Pools:
- pool registers while chain runs -> receives slot in next epoch without restart.
- pool without bond / invalid pool signature / wrong pool identity / replay -> rejected.

Workers/fraud:
- worker in 2 pools -> counted once / rejected.
- leaf without worker signature or fake weight -> rejected.

Height ownership:
- two pools same height -> only one signed/accepted.
- block outside assigned/fallback slot -> rejected.

Slashing/liveness:
- public verifier double-sign evidence tx -> bond slashed + verifier removed.
- bootstrap double-sign evidence -> verifier disabled.
- 1/3 committee down -> chain continues; >1/3 down -> view change then continue.

## 14. Migration notes (current code)

Current implementation conflicts (must be migrated in phases):
- fixed 3-of-4 verifier pubkeys in chainparams (`src/consensus/pool_only.cpp`) -> replace with chain-state verifier registry + committee selection.
- no on-chain pool registry / no `pool_id` in PHXATT1 -> add pool tx types and bind pool identity in attestation.
- signer accepts node-driven requests without pool auth -> require pool-signed requests.
- `generatetoaddress` can drive signing path -> disable after activation except regtest test-hook mode.
- no verifier/pool bond txs, no slashing tx/evidence path, no view-change committee fallback.
- anti-sybil caps currently local to pool DB -> add global cross-pool worker uniqueness checks.

Migration is regtest-gated first; testnet/mainnet remain disabled until all required E2E/regtest criteria pass.
