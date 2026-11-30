# PhantomX Architecture

> **NOTE (retired standalone consensus path):** PhantomX block finality uses a BFT finalization stamp for pool-authorized candidates backed by verifier attestations. Older standalone PoI+Verifier wording is historical and must not be used to reintroduce that path.

> **Scope note:** The storage network, storage marketplace, storage fees, and storage rewards were removed from the initial scope. This document describes the current PoI mining and finalization architecture, not the earlier storage plan.

## 1. Architecture Overview

PhantomX (PHX) is an independent Layer 1 blockchain with these active subsystems:

1. **UTXO ledger** — deterministic value transfer, validation, persistence, and RPC access.
2. **PoI contribution network** — measures real internet contribution through pool-observed bandwidth samples, freshness checks, signed evidence, and independent verifier attestations.
3. **Verifier, aggregator, and BFT finalization path** — verifiers attest to PoI evidence, aggregators build certificates, and BFT validators stamp pool-authorized candidate blocks with finality.

Workers never receive Core RPC credentials. ESP32, ESP8266-class boards, the Python CLI, the browser dashboard, and the gateway know only `POOL_DOMAIN`. The pool is the only component that calls Core to register participants and refresh live sessions.

```mermaid
flowchart TB
    subgraph Clients["Clients and dashboards"]
        CLI["Native CLI"]
        QT["Qt Desktop"]
        WEB["Browser dashboard"]
        GW["Gateway dashboard"]
        ESP["ESP32 / ESP8266-class miner"]
    end

    subgraph Pool["Token-free pool layer"]
        POOL["PoI Pool Coordinator"]
        DASH["Pool dashboard and API Explorer"]
    end

    subgraph Core["PhantomX Core network"]
        FN["Full Node / block candidate authority"]
        VER["PoI Verifier"]
        AGG["Aggregator"]
        BFT["BFT validators / operators"]
        RPC["Authenticated Core RPC"]
    end

    subgraph Data["Persistence"]
        BDB[("Block / finality DB")]
        UDB[("UTXO / state DB")]
        PDB[("PoI evidence / score DB")]
    end

    CLI --> POOL
    QT --> POOL
    WEB --> POOL
    GW --> POOL
    ESP --> POOL
    POOL --> DASH
    POOL -->|"register / submit / offline"| RPC
    RPC --> FN
    FN --> VER
    VER --> AGG
    AGG --> BFT
    BFT -->|"finalization stamp"| FN
    FN --> BDB
    FN --> UDB
    VER --> PDB
```

## 2. Design Principles

- **Deterministic consensus:** integer arithmetic in `phx_atom`; no floating point in consensus decisions.
- **Evidence-based PoI:** no measurement is accepted without a fresh, signed, independently verified observation.
- **Pool-side Core bridge:** workers never call Core RPC and never hold Core credentials.
- **No local block authority:** no daemon timer, RPC generation call, BFT self-proposal, persisted local PoI state, or genesis/seed retry may create a block.
- **BFT is finalization-only:** BFT stamps pool-authorized candidates; it does not create blocks, set PoI scores, or choose payouts.
- **PoI is not Sybil resistance:** identity/rate limits, operator caps, and validator-set policy are required; PoI alone does not determine quorum.
- **No storage scope:** no storage mining, storage marketplace, storage fee, or storage reward in consensus.
- **Security claims require tests:** no untested security claim is considered complete.

## 3. Identity and Key Model

| Identity | Purpose | Key / identifier | Rules |
|---|---|---|---|
| Node identity | P2P authentication and node messages | Ed25519 or secp256k1 node key | Never shared; rotate with node record update |
| Wallet key | Spend UTXO and sign transactions | BIP32/BIP39-derived spend keys, transparent UTXO | Never exposed through RPC, logs, or UI telemetry |
| BFT validator / operator key | Finalization votes and quorum certificates | Protocol-specified validator/operator key | Separate from wallet; equivocation evidence is bound to this key |
| PoI verifier identity | Sign challenge assignments and verification attestations | Ed25519/BLS verifier key | Registered; cannot self-verify the pool or contributor that owns the evidence |
| Aggregator identity | Build verifiable certificates from attestations | Aggregator key | Cannot invent a verification result |
| Pool coordinator identity | Register participants, submit evidence, maintain pool ledger | Pool identity and local daemon↔pool transport secret | The transport secret is not a worker credential and never grants block authority |
| Worker identity | Token-free pool identity | `pool_id/address.workername` | Self-declared name/address; canonical ID is `pool_id/address.workername`; bare `address.workername` is legacy Qt behavior only |

**Rules:**

- IP address is never the sole identity.
- Every role may have a payout wallet address, but role keys must be distinct.
- All signed evidence includes a domain separation tag, chain/network ID, timestamp/slot/nonce, and signer identity.
- Local harnesses may use `PHANTOMX_POI_ALLOW_UNSIGNED_IDENTITY=1`; public pools must use signed wallet claims or `verification.core_identity_seed_hex` / `PHX_CORE_IDENTITY_SEED_HEX`.

## 4. Ledger and Tokenomics

### 4.1 Units

- Token: **PHX**
- Decimals: **8**
- Smallest unit: **phx_atom** (`1 PHX = 100,000,000 phx_atom`)
- All consensus and state values use integer `uint64`/checked 128-bit intermediate arithmetic.

### 4.2 Address Format

PhantomX user-facing addresses use the **`PhantomX`** prefix.

| Item | Value | Notes |
|---|---|---|
| Address brand prefix | `PhantomX` | Product/user-facing brand; canonical encoded address strings use bech32m HRP |
| Canonical HRP | `phantomx` (mainnet), `tphx` (testnet), `rphx` (regtest) | Bech32m HRP is lowercase in canonical form |
| Address scope | Wallet receive/payment addresses | Role identities may use separate encoded forms, but user-facing payout/receive addresses use this scheme |
| Encoding | bech32m (foundation/proposed) | Version byte + payload, 8-to-5 bit conversion, bech32m checksum; final mainnet lock still requires ADR/test vectors sign-off |
| Validation | Deterministic | Invalid HRP, charset, checksum, version, payload, or network must be rejected before signing/broadcast |
| Privacy/safety | No key material in address | Address is derived from public key/script hash; private keys are never exposed |

**Canonical example:** `phantomx1qqqqsyqcyq5rqwzqfpg9scrgwpugpzysnazx7fn`

### 4.3 Supply and Emission

- Initial block reward: **25 PHX** = `2,500,000,000 phx_atom`
- Halving interval: **2,100,000 blocks**
- Target block time: **60 seconds**
- Premine: **0**
- Theoretical max supply: **105,000,000 PHX** = `10,500,000,000,000,000 phx_atom`

Block subsidy by height `h` (0-based or 1-based must be fixed in genesis spec; recommendation: height 1 first mined block):

```text
era = floor((h - 1) / 2_100_000)
subsidy = 2_500_000_000 >> era   (in phx_atom)
if era >= 64 or subsidy == 0: subsidy = 0
```

### 4.4 Block Subsidy Allocation

For each block subsidy `S`:

| Recipient class | Share | Amount |
|---|---:|---|
| PoI contributors | 90% | `S - verifier_atoms` |
| Verifier operators | 10% | `floor(S * 10000 / 100000)` |

There is no pool operator subsidy category; pool fees are a separate off-chain arrangement paid out of the PoI contributor share.

Mainnet verifier eligibility requires **20,000 PHX** from height **8000**. Before that height, exactly one bootstrap verifier address is used and needs no threshold. The threshold is an **eligibility condition, not a verification fee**: no PHX is transferred, burned, or spent to attest, aggregate, or finalize. Any outgoing PHX from a verifier eligibility address revokes eligibility.

**Rounding rule:** integer division in phx_atom via overflow-safe `bps_share()`; the verifier share is floored and the remainder goes to PoI contributors. This keeps the total exact. Consensus tests must cover remainder cases and large epoch totals above the 64-bit multiplication overflow threshold.

### 4.5 Out-of-Scope Fee Models

There are no storage fees, storage-provider payouts, storage emission, or storage reward categories in consensus. A future fee or product category needs a new tokenomics decision and ADR.

## 5. PoI Architecture

### 5.1 Goal

PoI measures useful internet contribution for eligibility and contribution scoring. It is **not** Sybil-resistant and must be combined with verifier rules, identity/rate limits, and validator-set policies.

### 5.2 Metrics and Weights

| Metric | Weight | Evidence |
|---|---:|---|
| Bandwidth | 30% | Pool-observed challenge data transfer, throughput/volume proof, signed receipts |
| Uptime | 25% | Scheduled liveness challenges over windows, signed probe results |
| Latency | 20% | RTT challenge-response with nonce/timestamp bounds |
| Relay | 25% | Relayed message delivery proofs, third-party acknowledgements, anti-loop checks |

Total score: `0..100`, fixed-point integer calculation (for example, basis points internally).

```text
score_bp = bw_bp*30 + up_bp*25 + lat_bp*20 + relay_bp*25
score = clamp(score_bp / 10000, 0, 100)
```

`PoI Power` is shown only when it comes from a fresh pool-observed, Core-attested measurement. `Current Effort` is shown only when it comes from finalized pool blocks. Otherwise the dashboard value is `Not Available`.

### 5.3 PoI Evidence Requirements

All measurements require:

- **Challenge-response:** an unpredictable challenge with nonce and deadline.
- **Signed evidence:** the contributor signs the response; the verifier signs the observation/attestation.
- **Freshness:** timestamp/slot window; stale evidence is rejected.
- **Independent verification:** no single pool or contributor self-attests the final score.
- **Core-attested session state:** the pool refreshes the Core participant on register and on submit only after `ensureCertificate()` succeeds.

### 5.4 Token-Free Worker Flow

```mermaid
sequenceDiagram
    participant W as Worker / dashboard / gateway
    participant P as PoI Pool Coordinator
    participant C as Core participant
    participant V as PoI Verifier
    participant A as Aggregator
    participant B as BFT validators

    W->>P: /api/poi/register with pool identity
    P->>C: register / refresh participant identity
    C-->>P: participant status
    W->>P: /api/speedtest/* pool-observed measurement
    W->>P: /api/poi/submit with signed evidence
    P->>P: ensureCertificate()
    P->>C: poi_session_heartbeat after certificate succeeds
    C-->>P: authorized session status
    P->>V: assignment / verification request
    V-->>A: signed attestation
    A-->>B: aggregation certificate
    B-->>P: finalization stamp for authorized candidate
```

Workers never receive Core RPC credentials. The legacy `getpoiinfo.epoch="1"` field is display-only; `pool_session_epoch` and the certificate/share epoch are authoritative for freshness and reward logic.

### 5.5 Anti-Abuse Controls

- Pools cannot self-verify contributions.
- Verifiers are assigned/rotated and rate-limited by policy.
- Evidence must include network path diversity where possible; IP is metadata, not identity.
- Duplicate nonce/replay/equivocation is rejected with evidence.
- Score caps per identity/window and anomaly detection are policy inputs; consensus uses deterministic rules only.
- `AntiSybilRegistry` is a foundation component, not a production runtime guarantee.

## 6. Finality Architecture

PhantomX uses a finality stamp on a block candidate first authorized by a running PoI pool session. This is not Proof of Space, VDF/PoT, or Nakamoto-only probabilistic finality, and it does not reintroduce the retired standalone PoI+Verifier consensus path.

- **Block candidate:** produced and authorized through the pool/Core path; BFT does not create it.
- **Verifier attestation:** independently validates assigned PoI evidence and candidate data.
- **Aggregator certificate:** collects valid attestations without inventing results.
- **BFT finalization stamp:** validators/operators apply a quorum certificate to the pool-authorized candidate.
- **Quorum:** strictly more than 2/3 of active validator voting power; canonical testnet config uses `quorum_rule=gt_2_3`.
- **Voting power:** assigned by the BFT validator set/voting-power policy; it is not based on account count or PoI score.
- **Conflict handling:** self-attestation, conflicting certificates for `(epoch, snapshot_id)`, duplicate registrations, and wrong reward/config/fake evidence are rejected.
- **Recovery:** nodes resync from finalized checkpoints/QCs; replay must reproduce the same UTXO root and consensus metadata.

## 7. Node Roles and Responsibilities

| Role | Responsibilities | Key inputs | Outputs |
|---|---|---|---|
| Full Node | Validate blocks/tx, relay P2P, maintain UTXO/finality state | Blocks, tx, QCs, evidence commitments | Validated chain state and RPC |
| BFT validator / operator | Vote and finalize pool-authorized candidates | Eligible validator set, candidate block, certificate | Votes and quorum certificates |
| PoI Verifier | Issue challenges, verify responses, cross-verify, sign attestations | Contributor evidence, schedules, randomness | Signed PoI attestations |
| Aggregator | Collect verifier attestations, build verifiable certificates | Verifier attestations and assignments | Aggregation certificates and dispute records |
| Pool Coordinator | Register workers, observe measurements, maintain ledger | Contributor evidence and pool policy | Pool reports and payout instructions; cannot self-verify |
| Worker client | Submit PoI evidence through the pool only | `POOL_DOMAIN` and local worker identity | Accepted/rejected submissions and dashboard status |

## 8. Module and Interface Boundaries

### 8.1 Internal Modules (C++ Core)

- `core/types`: canonical serialization, hashes, IDs, units.
- `core/utxo`: UTXO set, transaction validation, coin selection helpers.
- `core/consensus`: finality/QC verification and fork-choice/finality rules.
- `core/poi`: challenge protocol, evidence verification, scoring.
- `core/p2p`: peer discovery, gossip, request/response.
- `core/rpc`: authenticated/public APIs.
- `core/persistence`: DB adapters, migrations, snapshots.

### 8.2 Public Interfaces

- **CLI:** node operations, wallet, verifier, pool, diagnostics.
- **Qt Desktop:** wallet, node status, and PoI registration/share flow.
- **Browser and gateway dashboards:** pool-observed PoI measurements, live Serial-compatible worker state, and API Explorer.
- **ESP32/ESP8266-class miner:** one sketch, direct Wi-Fi credentials, one `POOL_DOMAIN`, simple TLS with automatic CA bundle.
- **Mobile:** possible but not implemented; Android can use the terminal fallback.

### 8.3 Token-Free Pool API v2

- `POST /api/poi/register`
- `POST /api/poi/submit`
- `POST /api/poi/offline`
- `GET /api/poi/worker`
- `GET /api/poi/info`

`GET /api/explorer` and `GET /api/docs` expose the live API contract; JSON clients can force the JSON form with `?format=json`.

## 9. Observability and Auditability

- Every consensus decision must be reproducible from block data, evidence commitments, and deterministic rules.
- PoI attestations and certificates must have signed evidence references.
- Metrics: block time, finality latency, fork/reorg count, PoI verification pass rate, accepted/rejected submissions, and payout failure reasons.
- Failed `sendmany` payouts are recorded as `failed` with the real RPC reason; atoms stay pending and no transaction id is invented.
- The audit log is currently in-memory; append-only persistent tamper-evident storage remains open work.

## 10. Scope Boundaries

- **Current status:** TESTNET **GO / READY**, VPS **UNFROZEN**, deployment **READY** per owner statement; public exposure is a separate deployment gate; mainnet remains **NO-GO**.
- **Implemented foundation:** UTXO ledger, PoI measurement flow, pool-side Core bridge, verifier attestation, aggregator certificate, and BFT finalization stamp in the local harness.
- **Not in initial scope:** storage network, storage marketplace, bridge, smart-contract VM, and storage rewards.
- **Not yet production-complete:** independent failure domains, signed public identity, public eligibility enforcement, audited key handling, full adversarial cluster evidence, and long-running testnet soak before any mainnet decision.
