# PhantomX Pool Protocol

## Overview

PhantomX pool manages PoI contributors, verifier workers, and aggregator operations under a pool operator. One operator may hold multiple roles, but identity, evidence, and accounting for each role **must be separated**.

This is a foundation/protocol specification with initial ledger/service implementation. Full production API/WebSocket/dashboard/UI requires additional runtime services.

## Roles

| Role | Description | Reward Source |
|---|---|---|
| Pool operator | Runs pool service, registers workers, manages accounting | No protocol subsidy; optional off-chain fee from the PoI contributor share |
| PoI worker | Contributes internet/PoI work | 90% PoI contributor block subsidy share, proportional to validated contribution |
| Verifier worker | Performs verification tasks | 10% verifier block subsidy share for valid, independent tasks only |
| Storage provider | Stores data for clients | User storage fees/contracts, **not** block reward |
| Storage client | Purchases/uses storage | Pays storage fees |

## Role Separation Rules

- Separate identities/keys per role context where applicable.
- Evidence and accounting are role-scoped (`role`, `epoch`, `evidence_hash`, `units`).
- A verifier operator cannot receive verifier reward for self-verification or non-independent tasks.
- A pool operator contributing internet receives contributor share only based on actual validated contribution.
- Storage provider payments come from storage contracts/settlement, not block subsidy.

## Pool Features (Foundation)

| Feature | Status | Notes |
|---|---|---|
| Worker registration | Implemented foundation + token-free wire profile | `PoolLedger::register_worker`, unique pool-scoped worker ID, operator ID, role; workers supply no token |
| Authentication | Worker path is token-free (approved D2/D10) | Pool-local rate limits and challenge/duplicate checks bound abuse; verifier attestation is the consensus trust anchor. Operator secrets are never worker credentials. |
| Contribution submission | Implemented foundation | `submit_share` with role/worker validation |
| Evidence validation | Partial | Requires evidence hash; full cryptographic validation integrates PoI/verifier evidence modules |
| Verifier task management | Protocol/foundation | Task assignment should reuse verifier assignment/service with independence checks |
| Storage provider registration | Protocol/foundation | Register as `kStorageProvider`; storage capacity/lease uses storage modules |
| Storage assignment | Protocol/foundation | Uses storage node registry/lease/replication modules |
| Share accounting | Implemented foundation | Epoch/role/work-unit share records, canonical aggregation |
| Reward estimation | Implemented foundation | Integer floor estimate by role/category atoms |
| Payout | Implemented foundation | Payout records with duplicate payout prevention |
| Worker dashboard | Implemented foundation | Worker share units, estimated reward, paid atoms |
| Pool dashboard | Implemented foundation | Workers, active workers, total shares, total paid atoms |
| API | Protocol defined | REST/JSON endpoints recommended; not full runtime server in this foundation |
| WebSocket | Protocol defined | Event stream for share/payout/task updates; not full runtime server in this foundation |

## Suggested API / WebSocket (Protocol)

### Worker API (token-free, protocol version 2)

- `POST /api/poi/register` - `protocol_version=2`, `pool_domain`, `worker_name`, `address`, optional declared capacity/meta; no token.
- `POST /api/poi/submit` - `protocol_version=2`, `worker_id`, `epoch`, `units`, `evidence_hash_hex`, score components; no token.
- `POST /api/poi/offline` - idempotent stop keyed only by `worker_id`.
- `GET /api/poi/worker?worker_id=` - worker status and rolling rates.
- `GET /api/poi/info` - protocol version, pool identity, reward split, network status.

Admin/dashboard APIs remain authenticated separately. `POST /v1/workers/auth` and worker auth tokens are not part of the token-free profile.

### WebSocket

- `worker.registered`
- `share.accepted`
- `share.rejected`
- `task.assigned`
- `reward.estimated`
- `payout.recorded`

All worker endpoints must enforce input validation, request-size caps, challenge freshness, duplicate/nullifier checks, rate limiting, and audit logging. Admin endpoints additionally enforce authentication and authorization. No worker token, keystore, or signing key is required.

## Reward Rules

- Pool does not receive a protocol block-subsidy share; any pool fee is a separate off-chain agreement paid from the PoI contributor share.
- Verifier operator earns verifier share only for valid, independent verification tasks.
- Contributor earns PoI share based on actual validated contribution.
- Storage provider is paid from storage contracts/fees; no block reward emission for storage.

## Security Controls

| Control | Foundation | Production Requirement |
|---|---|---|
| No self-verification | Role/evidence separation policy | Enforce with verifier assignment conflict checks and signed evidence |
| No duplicate shares | Same worker+epoch+role+evidence rejected | Persist in DB, include evidence nullifier/index |
| No fake workers | Pool-scoped idempotent registration | Server-issued challenge, per-IP/per-address limits, verifier attestation; fake workers earn nothing |
| No duplicate payout | Payout key `(worker,epoch,category)` | Persisted ledger, on-chain settlement/nullifier |
| Rate limiting | Pool-local defaults | API/WS gateway rate limits; see implementation spec I3 |
| API authentication | Worker path intentionally token-free | Admin APIs use authentication; TLS required outside loopback/regtest |
| Withdrawal protection | Not implemented in core | Withdrawal limits, approvals, delays, on-chain settlement checks |
| Accounting audit trail | In-memory records | Append-only DB/log, signed events, exportable audits |

## Files

- `include/phantomx/pool/pool.hpp`
- `src/pool/pool.cpp`
- `apps/phantomx-pool/main.cpp`
- `tests/unit/test_pool.cpp`
- `docs/POOL_PROTOCOL.md`
