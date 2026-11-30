# Owner 2-VPS Test Evidence Template

**Status:** PENDING_OWNER  
**Template created (UTC):** 2026-11-30T12:57:19Z  
**Scope:** owner-run public-style testnet validation on two VPS hosts. This template records evidence only. It does not authorize public exposure, consensus activation, or mainnet.

The owner will run the 2-VPS test independently and replace every `PENDING_OWNER` value with observed results. Do not copy values from isolated regtest evidence into this template.

## 1. Test identity

| Field | Owner value |
|---|---|
| Start time (UTC) | PENDING_OWNER |
| End time (UTC) | PENDING_OWNER |
| Network | PENDING_OWNER (testnet chain name) |
| Core version / commit | PENDING_OWNER |
| Pool versions / commits | PENDING_OWNER (`MiningPool`, `poi-pool`) |
| Explorer/gateway versions | PENDING_OWNER |
| Owner sign-off | PENDING_OWNER |

## 2. Topology

| Role | Count | VPS placement | Failure domain | Owner value |
|---|---:|---|---|---|
| Core validator / BFT identity | 4 | 2 VPS | 2 physical hosts | PENDING_OWNER |
| Verifier | 4 | 2 VPS | 2 physical hosts | PENDING_OWNER |
| Aggregator | 2 | 2 VPS | 2 physical hosts | PENDING_OWNER |
| Pool | 2 | 2 VPS | 2 physical hosts | PENDING_OWNER |
| Explorer / API | 1+ | PENDING_OWNER | PENDING_OWNER | PENDING_OWNER |

Record the accepted risk of four logical validators sharing two physical hosts. Do not weaken quorum rules to compensate.

## 3. Preconditions to record

| Gate | Required | Observed |
|---|---|---|
| Core identity | Signed claim or identity seed bound to reward address; no `PHANTOMX_POI_ALLOW_UNSIGNED_IDENTITY` | PENDING_OWNER |
| Pool public bind | Valid Core identity seed, operator session secret, verifier/aggregator keys, `allow_private_clients=false` | PENDING_OWNER |
| Verifier eligibility | `verifier.eligibility_enforcement=true` | PENDING_OWNER |
| TLS | HTTPS for non-loopback `POOL_DOMAIN`; CA verification enabled | PENDING_OWNER |
| Reward address | Funded wallet or explicit choice of keystore-owned address | PENDING_OWNER |
| DNS/proxy | Pool DNS resolves; explorer `/api/docs` serves live contract, not 502 | PENDING_OWNER |
| Monitoring | Alerts, logs, backup/restore drill, incident runbook | PENDING_OWNER |

## 4. Run matrix

| Check | Method | Expected | Observed | Evidence link |
|---|---|---|---|---|
| Two pools mine continuously | Poll `/api/status` over soak window | No stall; honest `Not Available` when data is stale | PENDING_OWNER | PENDING_OWNER |
| Worker registration | `/api/poi/register` on both pools | Core participant authorized; no worker Core credentials | PENDING_OWNER | PENDING_OWNER |
| Verified share submission | `/api/poi/submit` on both pools | Heartbeat only after certificate verification | PENDING_OWNER | PENDING_OWNER |
| PoI Power provenance | Pool/explorer/gateway/browser dashboards | Fresh pool-observed/Core-attested only; stale values fail closed | PENDING_OWNER | PENDING_OWNER |
| Current Effort provenance | Pool dashboard/API | Finalized pool blocks only | PENDING_OWNER | PENDING_OWNER |
| Worker table | Pool dashboards | No `Last Finalized Block` worker column | PENDING_OWNER | PENDING_OWNER |
| Private probe rejection | Submit loopback/private speed-test client | Rejected on public pools | PENDING_OWNER | PENDING_OWNER |
| Eligibility enforcement | Spend/revoke eligibility | Revoked verifier cannot attest | PENDING_OWNER | PENDING_OWNER |
| Coinbase binding | Inspect finalized blocks | Pool reward script from attestation is paid; wrong config address is not | PENDING_OWNER | PENDING_OWNER |
| Payout honesty | Trigger or inspect failed `sendmany` | Failed stays failed; atoms pending; no invented txid | PENDING_OWNER | PENDING_OWNER |
| VPS loss | Stop one VPS | No finalized conflicting block; documented recovery behavior | PENDING_OWNER | PENDING_OWNER |
| Soak duration | Continuous run | PENDING_OWNER (owner selects window) | PENDING_OWNER | PENDING_OWNER |

## 5. Evidence artifacts

Attach or reference, with secrets redacted:

- Commands used and UTC timestamps.
- Config hashes or non-secret config excerpts. Never paste seeds, RPC passwords, wallet keys, or admin tokens.
- Core and pool logs covering registration, attestation, finalization, failures, and recovery.
- Block hashes/heights and reward scripts for coinbase checks.
- Dashboard/API outputs proving PoI Power, Current Effort, and fail-closed behavior.
- Owner interpretation of any failure, fix, and retest result.

## 6. Acceptance statement

The owner must explicitly record:

- [ ] No block-production stall during the selected soak window.
- [ ] No fake verification or unverified PoI Power.
- [ ] No incorrect coinbase payment.
- [ ] No unauthorized public exposure of admin RPC or pool admin endpoints.
- [ ] Public exposure gate separately accepted or rejected.
- [ ] Consensus activation accepted or rejected.
- [ ] Mainnet decision explicitly deferred until the owner confirms testnet evidence is complete.

**Owner conclusion:** PENDING_OWNER

**Public exposure:** NOT AUTHORIZED until this template is completed and the owner records a separate decision.

**Mainnet:** NO-GO.
