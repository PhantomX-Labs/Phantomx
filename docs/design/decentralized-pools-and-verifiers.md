# Decentralized Pools and Verifiers (Design, v7)

Status: design proposal (regtest-first). Supersedes v6 draft and all earlier fixed-verifier / config-allowlist decisions.

## 1. Principle

PhantomX is a public chain with no permanent privileged consensus role for any party (including the owner). Anyone may operate a **pool** or a **verifier**. The on-chain state is the only source of truth. No admin key, kill switch, or RPC/config may change consensus rules.

## 2. Chainparams (per network; regtest may use small values)

| Param | Testnet/mainnet | Regtest (example) | Notes |
|---|---:|---:|---|
| `BOOTSTRAP_END_HEIGHT` | 8000 | 80 | Public verifier registration opens here |
| `MIN_PUBLIC_VERIFIERS` | 7 | 3 | Target for full public committee |
| `VERIFIER_BOND` | 12,500 PHX (exact) | 1 PHX | Exact amount, no top-up/partial withdraw |
| `POOL_BOND` | 0 before 8000, 500 PHX from 8000 | 0 / 1 PHX | Pool bootstrap-friendly |
| `POOL_BOND_TOPUP_GRACE` | 1000 blocks after 8000 | 20 | Pool registered without bond must top up |
| `UNBONDING_PERIOD` | 7 days by block time (mainnet 10080, testnet 60480) | 200 | Bond locked during unbonding |
| `COMMITTEE_SIZE` | 7 seats | 4 | Always fixed seats |
| `COMMITTEE_QUORUM` | 5-of-7 | 3-of-4 | >2/3 |
| `SLASH_DOUBLE_SIGN_PCT` | 100% | 100% | Reporter gets 10% |
| `SLOT_CAP_POOL_PPM` | 700000 (70%) | 700000 | Max pool slot share |
| `INCENTIVE_RELEASE_RATE_PPM` | testnet 1, mainnet 6 (half-life ~80d) | 10000 | From verifier incentive pool balance; integer ppm, remainder stays in pool |

All values are chainparams, not hardcoded.

## 3. Phase A: Bootstrap (height 1 .. BOOTSTRAP_END_HEIGHT-1)

- Blocks are attested by bootstrap verifier identity(s) from genesis/chainparams. **No bond**.
- Public verifier registration is rejected before `BOOTSTRAP_END_HEIGHT`.
- Verifier reward (10% subsidy) is paid to bootstrap payout address.
- Pools may register without bond so the chain can start.
- Bootstrap double-sign evidence => bootstrap identity is disabled/removed (no bond to slash).

## 4. Public Verifiers (height >= BOOTSTRAP_END_HEIGHT)

### 4.1 Registration

`VerifierRegister { verifier_pubkey_ed25519, bond_address, payout_address }` + bond exactly `VERIFIER_BOND`.
- Bond must be exact (not less, not more as a partial registration rule; tx carries exact amount).
- No top-up, no partial withdraw.
- `VerifierExit` => bond returned after `UNBONDING_PERIOD`.
- No maximum verifier count (must support 1000+ efficiently with indexed state).
- All verifiers have equal weight.
- Same IP may run many verifiers on different ports; each requires its own 12,500 PHX bond.

Verifier config (operator): `bond_address + payout_address + port`. Ed25519 key generated locally by setup script (chmod 600). Wallet private key is never stored in verifier config.

### 4.2 Committee (7 seats, replacement seats)

The committee always has 7 seats (chainparam). From `BOOTSTRAP_END_HEIGHT` onward:
- fill seats with active public verifiers first;
- fill remaining empty seats with bootstrap verifier seats.

Examples:
- 0 public => 7 bootstrap
- 3 public => 3 public + 4 bootstrap
- 7+ public => 7 public + 0 bootstrap (bootstrap retires automatically)

If public verifiers drop below 7 (exit/slash), empty seats are filled by bootstrap again so the chain does not stall. This is deterministic from chain state per epoch/height and must be recorded as an explorer-visible event.

No hard cutoff. (Replaces v6 hard cutoff.)

### 4.3 Deterministic "shuffle without repetition" (committee)

Per cycle, all active public verifiers are deterministically shuffled using seed derived from block hash(es). Each verifier sits in committee exactly once per cycle. New verifiers join next cycle.

Cycle length (public side) = number of active public verifiers. Selection index is derived from cycle position and height/epoch; result is computable from chain state only.

Bootstrap seats are used only for remaining seats not filled by public verifiers.

### 4.4 Liveness / view change

If committee does not reach quorum within timeout window:
- view change to deterministic backup committee for same height.
- backup selection is deterministic from same chain state.
- only one block per height is accepted.

### 4.5 Slashing

Anyone may submit double-sign evidence tx:
- evidence proves same verifier pubkey signed two different block bindings for same height.
- on valid evidence: 100% bond slashed, verifier exited/jailed, reporter receives 10% of slashed bond.
- slashed verifier must register again with a new bond.

Bootstrap double-sign: no bond; bootstrap identity is disabled/removed and event recorded.

## 5. Verifier reward (one verifier per block)

- Each block pays the full verifier subsidy (10% block subsidy) to **exactly 1 verifier**.
- Recipient is selected by deterministic "shuffle without repetition" over active public verifiers; each verifier receives exactly once per cycle.
- Recipient must participate in block signature/quorum for that block. If not, reward moves to the next eligible signer in deterministic order.
- Reward is paid to `payout_address`; bond balance remains exactly 12,500.
- If the selected seat/turn belongs to bootstrap (height >= 8000 case where bootstrap fills seat/turn) the reward goes to **VERIFIER INCENTIVE POOL**.

Accounting must be deterministic and supply-consistent.

## 6. Verifier Incentive Pool

- Consensus-locked balance, deterministically computed from chain state.
- No private key, no RPC/config withdrawal path.
- Each block releases `INCENTIVE_RELEASE_RATE` of current pool balance and adds it to the public verifier reward recipient for that block.
- Explorer shows balance and release history.
- Total supply accounting remains consistent.

Anti-gaming option (implement only if easy; otherwise document as option): verifier exiting before UNBONDING completes forfeits unreleased bonus.

## 7. Pool permissionless

### 7.1 Registration

`PoolRegister { pool_pubkey_ed25519, pool_reward_address, endpoint_optional, name_optional }`, `PoolUpdate`, `PoolExit`.
- `POOL_BOND` = 0 during bootstrap (<8000).
- from 8000, bond required is 500 PHX.
- pools registered without bond must top up within `POOL_BOND_TOPUP_GRACE` after 8000; otherwise no slot eligibility.
- exit returns bond after UNBONDING.

Registry is deterministic from chain state. `listpools`/`registerpool`/`updatepool`/`exitpool` CLI+RPC. Explorer shows pools.

### 7.2 Pool auth / bypass prevention

Verifier/signer signs only requests signed by an active registered `pool_pubkey` containing:
`pool_id, pool_reward_address, height, prev_hash, worker_contribution_root, attested_weight, leaves_hash, nonce, expiry`.

Rules:
- pool must be active and bond-eligible.
- nonce+expiry prevent replay.
- node-direct request without pool signature is rejected.
- after activation, `generatetoaddress`/`generateblock` disabled except regtest + `PHX_POOL_ONLY_TEST_HOOKS=1`.
- bootstrap config allowlist is temporary migration only; remove after on-chain registry is active.

### 7.3 PHXATT1

PHXATT1 binds: `pool_id`, `pool_reward_address`, `worker_contribution_root`, `attested_weight`, height/prev/merkle/epoch/slot/cert/evidence/bits.
Coinbase must pay the bound pool reward address.

## 8. Worker anti-fraud

- worker heartbeat signed by worker Ed25519 key and includes `pool_id`.
- snapshot leaf includes worker signature/evidence reference.
- 1 worker pubkey counted in only 1 pool per epoch.
- subnet cap /24 IPv4 and /64 IPv6 applies globally across pools.
- verifier checks root/total from leaves + worker signature + reasonable bounds (`P_live <= ~115`).
- independent committee spot-checks sample reachable workers; residual risk recorded.
- proven pool fraud => report tx => pool suspended + bond slashed.

PoI power v3 remains: P_display/P_peak/P_current/P_live, CPU boost max 15%.

## 9. Pool slot allocation

- canonical deterministic allocation proportional to pool total P_live (previous epoch), floor + 70% cap.
- deterministic fallback if slot owner does not produce block in time.
- only one block per height across all pools.

## 10. No central point

- clients use `listpools`/`listverifiers` from chain.
- no hardcoded pool/verifier lists.
- stratum disabled by default.
- web admin is local operator-only.
- no paid services; 1 VPS per role.

## 11. Risks (must be recorded)

- One operator can run many verifiers on one VPS => centralization risk; only bond cost limits it.
- 7 * 12,500 = 87,500 PHX (~44% of supply around block 8000 on mainnet schedule) may slow transition to full public committee; replacement seats prevent chain halt.
- Bootstrap may fill seats again if public verifiers exit/slash.

## 12. Migration conflicts (current code vs v7)

- Fixed 3-of-4 verifier pubkeys in chainparams (`src/consensus/pool_only.cpp`) conflicts with dynamic committee/registry.
- No on-chain verifier/pool register/exit/bond/slash txs or state.
- PHXATT1 missing `pool_id`.
- Signer has bootstrap allowlist pool-auth (step 1 done) but not on-chain pool registry verification.
- No verifier incentive pool accounting.
- No 1-verifier-per-block reward rotation / signer-must-sign-recipient rule.
- No global cross-pool worker uniqueness enforcement.
- No on-chain slot allocation enforcement across multiple pools.
- generatetoaddress/generateblock now gated (step 1 done) but pool path still not full on-chain-registered.

## 13. Required regtest tests (v7)

- Before BOOTSTRAP_END: bootstrap block valid; VerifierRegister rejected.
- At/after BOOTSTRAP_END: VerifierRegister bond != 12,500 rejected; exact 12,500 accepted.
- 0 public verifiers => 7 bootstrap seats; bootstrap-seat reward goes to incentive pool.
- 3 public => 3 public + 4 bootstrap. 7 public => 0 bootstrap; bootstrap signature rejected.
- 1 public exit/slash => seat returns to bootstrap; chain continues.
- 1000 verifiers: each sits in committee exactly once per cycle and receives reward exactly once per cycle; selection time and state size recorded.
- Reward recipient fails to sign => reward moves per rule.
- Reward to payout_address; bond remains 12,500.
- 3 verifiers on one IP different ports => all valid.
- Incentive pool: releases only to public recipient; no RPC/config withdrawal; supply consistent.
- Pool: no bond after grace => no slot; top-up => eligible. Missing/invalid signature, wrong pool identity, replay => rejected. New pool gets next epoch slot without restart.
- Worker in 2 pools => counted once. Leaf without signature / fake weight => rejected.
- 2 pools same height => only one signed. Out-of-slot block => rejected.
- Public double-sign => bond slashed + exit. Bootstrap double-sign => disabled.
- >1/3 committee down => view change then continue.

## v7.2 incentive pool fix (2026-12-06)

Problem: a sink output that can never be spent would burn PHX (not owner decision).

Chosen design: **(a) accounting-state + coinbase release** (simplest/safe with current codebase).
- `incentive_pool_balance_atoms` is deterministic chain state (metadata), updated on connect and restored on disconnect/reorg via per-block undo snapshot.
- Credits: 90% of slashed bond is credited to balance. The slash tx pays 10% to reporter and includes a zero-value audit marker (`0x03`/OP_RETURN); the 90% is NOT output as a value-bearing UTXO (prevents double counting). Bootstrap-seat verifier reward (>= BOOTSTRAP_END) will be credited when v7.2 reward-mode switch is active.
- Release: `release = floor(balance * RATE_PPM / 1_000_000)` per block, integer, remainder stays in pool. Release is added to coinbase payout for the public verifier recipient of that block's turn only. If recipient is a bootstrap seat: no release that block.
- Coinbase must include exact release amount when release > 0; over/under => invalid block (to be enforced at v7.2 reward-mode switch).
- `0x03` marker outputs are audit markers and never spendable by normal txs. Release is by consensus accounting + coinbase rule, not by spending marker UTXOs.
- Supply invariant: no PHX created/lost; total supply remains cumulative subsidy.

Alternative considered: (b) spendable sink UTXO only by coinbase. Rejected for now because coinbase-with-input breaks existing assumptions and is riskier.

Status: balance accounting + release formula implemented/tested; coinbase release enforcement/debit pending v7.2 reward-mode switch.

## v7.3 reward flow (owner decision 2026-12-06)
- Coinbase per block: 10% to verifier turn recipient (v7 rule: one verifier/block; bootstrap-seat turn at >=8000 credits VERIFIER INCENTIVE POOL, not bootstrap). 90% to `pool_reward_address` of the slot-winning pool (from PHXATT1).
- Coinbase outputs locked by MATURITY 100 blocks (consensus, existing).
- After maturity, pool operator distributes 90% to miners/workers by `P_live` share from the block snapshot (pool layer, not consensus). Distribution uses `worker_contribution_root` in PHXATT1 for public verification.
- Operator fee: configured by operator (default 0%), declared in PoolRegister/PoolUpdate, shown in listpools + website. Worker payout = (90% - fee) * P_live share.
- Payout only for canonical + mature + finalized blocks; orphan blocks not paid (existing guard).
- Website: show per-block maturity (x/100), distributable amount, worker shares; after payment show payout txid.

## v7.4 verifier (owner decision 2026-12-06, replaces verifier bond-lock)
- Verifier bond is NOT locked. Bond = 12,500 PHX balance at verifier-owned address.
- Active while verifier address has never sent PHX out since registration. Any outgoing tx => verifier becomes NON-ACTIVE in that block (consensus, deterministic, reorg-safe). Incoming PHX does not change status.
- Stop verifying by sending PHX out from verifier address. No Exit/Withdraw tx, no unbonding.
- Payout address is independent.
- Re-register: new VerifierRegister tx with exact 12,500 PHX balance at verifier address.
- Slashing: double-sign proof tx. If bond still present => slash 100% (10% reporter, 90% incentive pool). If bond moved => pubkey permanently BLACKLISTED (cannot re-register), recorded in explorer.
- Committee/reward turn selects only ACTIVE verifiers at epoch start; inactive mid-epoch removed and replaced.
- Pool keeps bond-lock model.
