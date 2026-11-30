# Local Harness Residual Checks (P1)

**Time (UTC):** 2026-11-30T12:44:36Z  
**Scope:** static configuration/code checks and repeatable test runs. Core source was not changed. Mainnet remains **NO-GO**.

## Runtime state

At 2026-11-30 12:37 UTC, no local harness ports were listening: `3000`, `3333`, `8080`, `18740`, `18742`, `5174`, `18750`. The earlier 11:11 UTC snapshot in `docs/CURRENT_STATUS.md` remains historical evidence; it is not a claim that the harness is currently running. Live runtime recheck is therefore deferred until P2/public-exposure decisions and harness restart are authorized.

## Checks completed

| Item | Result |
|---|---|
| Private speed-test clients | `lib/config.js` defaults `allow_private_clients: false` and throws if it is combined with a non-loopback `dashboard.host` or `stratum.host`. The local harness config enables it only on `127.0.0.1`. Public pools must keep it `false`. |
| Worker Core credentials | Workers know only `POOL_DOMAIN`. MiningPool is the only component calling Core `register`/`submit`/heartbeat paths. No worker receives Core RPC credentials. |
| Identity mode | Local pool config has no signing seed, so its mode is `unsigned_local_harness`. `.env.example` and pool docs require signed wallet claims or `verification.core_identity_seed_hex` / `PHX_CORE_IDENTITY_SEED_HEX` for public pools; `PHANTOMX_POI_ALLOW_UNSIGNED_IDENTITY` is local-only. |
| Verifier eligibility | Local `poi-master.conf` has `verifier.eligibility_enforcement=false`. No production/public config was changed. Public testnet and pools must enable enforcement. |
| Heartbeat gating | Pool refresh/heartbeat is tied to a successful `ensureCertificate()` result and accepted share evidence; unverified evidence is not probed. This reduces exposure to the residual Core `clear_poi_session()` behavior but does not remove the Core-level risk. |
| Authoritative epoch | `getpoiinfo.epoch="1"` is documented as legacy/display-only. `pool_session_epoch` and the certificate/share epoch are authoritative for freshness and reward logic. |
| PoI Power | Dashboards show verified pool-observed, Core-attested throughput only; stale/unavailable measurements render `Not Available`. Declared capacity and client-reported Mbps never feed PoI Power. |
| Current Effort | Derived only from finalized pool blocks; pending/unfinalized candidates are not used. |
| Worker table honesty | The `Last Finalized Block` worker column remains absent in both pool frontends. Pool APIs may still expose underlying block fields to non-worker consumers. |
| Payout honesty | Failed `sendmany` remains `failed` with the real RPC reason, atoms stay pending, and no txid is invented. Funding the reward-address wallet remains a separate P2/P7 item. |

## Test runs

| Repository | Command | Result |
|---|---|---|
| `MiningPool` | `npm test` | All suites passed, `failed=0`; includes tokenless protocol, certificate, finality, speedtest, payout, API docs, and UI honesty guards. |
| `poi-pool` | `npm test` | All suites passed, `failed=0`; same guard set. |
| `explorer/backend` | `npm test` | 20 test files, 125 tests passed; includes declared-capability never becoming PoI Power, stale verification fails closed, and live `/api/docs`. |

## Residual Core test case (not yet executed)

**Objective:** prove that one failed or invalid heartbeat cannot globally clear an unrelated authorized Core participant session.

**Preconditions:**

- Isolated regtest Core with the unchanged `clear_poi_session()` behavior.
- Two authorized pool worker sessions, A and B, with distinct identities.
- Pool certificate valid for A; B has its own valid certificate/session.
- Admin access limited to the local harness.

**Steps:**

1. Start Core with `PHANTOMX_POI_MASTER_CONF` pointing to the local `poi-master.conf`.
2. Register and certify A and B; confirm both are `running`/`authorized`.
3. Submit one valid certified sample for A; record both session states.
4. Inject one invalid heartbeat for A (bad session token, expired epoch, or non-certificate-bound evidence).
5. Read Core `getpoiinfo` for A and B, plus the pool's `core_participant` and `core_session` fields.

**Expected:** A's invalid heartbeat is rejected; B remains `running`/`authorized`; no global session clear occurs.

**Failure result:** if B is cleared or deauthorized, the implementation fails this residual check and requires a Core-level fix. The pool-side mitigation must not be reported as a complete fix.

**Current status:** not executed. Harness services are not listening and Core source was intentionally left unchanged in P1.

## Conclusion

Static P1 checks and all available test suites pass. Live residual verification and public deployment checks remain open. Proceeding to P2 requires owner decisions on 2-VPS failure domains, public DNS/proxy repair, reward-address funding, and production identity keys.
