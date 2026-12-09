# Current Verification Status (2026-11-30)

This is the authoritative status summary for the current PhantomX PoI worker
verification. Older reports that say `TESTNET NO-GO`, `VPS FROZEN`, or
`NOT READY` are point-in-time evidence from before 2026-11-27 and are retained
as history; they are superseded by the owner decision recorded in
`~/Music/Pengembangan/docs-phantomx/reports/PHANTOMX_TESTNET_READINESS_EXECUTION_REPORT.md` section Y.1.

## Release decisions

| Scope | Current decision |
|---|---|
| Mainnet | **NO-GO** |
| Testnet | **GO / READY** (owner-confirmed 2026-11-30). VPS is **UNFROZEN**; deployment is **READY**. |
| Public-facing testnet status | **READY** per owner status. Public exposure remains a separate deployment gate and is not a mainnet readiness claim. |
| Local regtest PoI verification | Last verified at 11:11 UTC; harness ports were not listening at 12:37 UTC. Commands below are the last verified local configuration, not a public exposure claim. |

## Last verified local harness

At 2026-11-30 12:37 UTC, no harness ports (`3000`, `3333`, `8080`, `18740`, `18742`, `5174`, `18750`) were listening. The entries below are the last verified local configuration and evidence snapshot, not a claim that the services are currently running.

- PhantomX Core regtest RPC: `http://127.0.0.1:18740`. Core must be started with
  `PHANTOMX_POI_MASTER_CONF=/tmp/opencode/phx-live-poi/poi-master.conf`.
  The isolated harness additionally sets `PHANTOMX_ADMIN_TOKEN` and
  `PHANTOMX_POI_ALLOW_UNSIGNED_IDENTITY=1` so the pool can refresh a Core
  participant without a wallet private key. Neither variable is a public
  deployment setting.
- MiningPool: `node /home/ubuntu/Documents/GitHub/MiningPool/bin/pool.js start --foreground`
  with `POOL_CONFIG=/tmp/opencode/phx-live-poi/pool.yaml`, dashboard at
  `http://127.0.0.1:3000`.
- Gateway dashboard: `http://127.0.0.1:8080/`.
- `speedtest.allow_private_clients: true` is enabled only in this local harness.
  Public pools must keep it `false`.
- Gateway and direct browser workers run the pool-observed `/api/speedtest/*`
  chain every 150000 ms, paced over 1.2 s with 64 × 1 MiB uploads, inside Core's
  180-second sample TTL.

## Runtime gates and residual scope

| Item | Current handling |
|---|---|
| Worker-side `poi_session_heartbeat` | Not used. ESP32, CLI, browser, and gateway clients know only `POOL_DOMAIN`. MiningPool refreshes the Core participant on `/api/poi/register` and sends `poi_session_heartbeat` on `/api/poi/submit` only after `ensureCertificate()` succeeds. Submit responses expose `core_participant`/`core_session` status. |
| Core `clear_poi_session()` on a failed heartbeat | Core source is unchanged. The pool never probes unverified evidence; a non-running participant or failed liveness refresh prevents the heartbeat call entirely. The global-clear behavior remains a Core-level residual risk for any future invalid heartbeat. |
| `verifier.eligibility_enforcement=false` | Present only in the local `poi-master.conf`. Public testnet and public pools must enable verifier eligibility enforcement; it is not a readiness waiver. |
| `POOL_TLS_VERIFY=False` | Removed from the live gateway launcher. Gateway source keeps `POOL_TLS_VERIFY = True`; loopback `127.0.0.1:3000` uses HTTP, while non-loopback pools use HTTPS with verification. Disabling verification is never a public setting. |
| `getpoiinfo.epoch="1"` vs wall-clock session epoch | `epoch` is a legacy display field. Authoritative values are `pool_session_epoch` and the certificate/share epoch (currently wall-clock-derived). Dashboards must use those fields; they must not use `epoch` for freshness or reward logic. |
| Private `allow_private_clients: true` | Local harness only. Both pool config loaders refuse to start when that flag is combined with a non-loopback `dashboard.host` or `stratum.host`. Public pools must keep it `false`. |
| Public pool bind | Implemented and unit-tested in both pools: a non-loopback bind requires a valid 32-byte Ed25519 Core identity seed, operator-managed verifier/aggregator keys, and a non-default session secret. Library defaults are loopback-only; public exposure is still a separate deployment gate awaiting the owner's 2-VPS evidence. |

## Observed at the latest check

Snapshot: 2026-11-30 11:11 UTC. Values change with each accepted pool-observed
measurement; the important stable facts are `verified`, `active_workers=1`, and
a live authorized Core pool session.

- Pool `/api/status`: `mode=proof_of_internet`, `poi_measurement_status=verified`,
  `poi_power_display=26.424 MiB/s` (recent accepted samples are 26 MiB/s),
  `poi_active_workers=1` (gateway worker).
- Gateway speedtest: `accepted`; the pool counts the bytes, and Core accepted the
  attestation when that sample was submitted.
- Core `getpoiinfo`: `status=running`, `pool_session_authorized=true`,
  `pool_session_epoch=2993395`, `poi_power_display=26.424 MiB/s`,
  `measurement_status=pool_verified`. The pool-side Core session bridge keeps
  both pool and Core views fresh instead of letting the Core-side sample age out.
- Pool-side Core bridge: `/api/poi/register` returned
  `core_participant.status=running`; `/api/poi/submit` returned
  `verification.status=verified`, `core_participant.status=running`, and
  `core_session.status=authorized`. The participant identity mode is explicitly
  `unsigned_local_harness` and is not a public deployment setting.
- API Explorer: `GET /api/explorer` and browser requests to `GET /api/docs` now
  return a self-contained rendered HTML template built from the running pool's
  contract. The Getting Started link uses a plain anchor so it performs a real
  backend navigation instead of a Next.js client-side 404. JSON clients keep the
  unchanged `/api/docs` contract and can force it with `?format=json`.
- Failed payouts: the local regtest wallet has zero spendable balance, so
  `sendmany` is rejected with `insufficient funds`. The pool keeps those atoms
  pending, records a real `failed` attempt with the RPC reason, and the Payments
  page merges the audit row with its payment row instead of showing the same
  attempt twice. No transaction id is invented for a failed batch.
- Auto block producer: finalized blocks continue to be accepted (latest observed
  height `205`) with two accepted attestations. The former evidence-mismatch
  retries are gone after binding the heartbeat to the deterministic certificate
  share and recomputing Core's I5 canonical choice on every attempt.
- Qt wallet proof run: `startpoi ok=true`, `pool_register`, pool speedtest
  `matched`, `poi_session_heartbeat ok=true`, `pool_session_authorized`, with
  8 shares / 253 units at the last full check. The run was stopped after
  verification and the temporary key/config changes were restored. Audit:
  `/home/ubuntu/.phantomx/regtest/wallet/audit.md`.
- Qt `21 MiB` is declared capacity/configuration only. Verified PoI Power is the
  pool-observed, Core-attested `min(download, upload)` rate.
- The `Last Finalized Block` column was removed from the PoI worker table in
  `MiningPool` and `poi-pool`; the pool APIs still expose the underlying block
  fields for other consumers.

## Code integrity

- No PhantomX blockchain consensus, chain, validation, or mining code was changed
  for the PoI worker work. `git diff -- src consensus chain validation mining` is
  empty in `/home/ubuntu/Documents/GitHub/Phantomx`.
- Modified non-documentation files are limited to `.github/workflows/ci.yml`
  (artifact wording), `apps/phantomx-qt/CMakeLists.txt` (Windows GUI subsystem),
  and `apps/phantomx-qt/WalletService.cpp` (share guard before speedtest).
  Documentation files were updated to carry the current status; no
  blockchain/consensus source was touched.
- Restored files are byte-identical to their backups:
  - `/home/ubuntu/.phantomx/regtest/wallet/wallet.keystore`
  - `/home/ubuntu/.phantomx/testnet/qt-wallet.ini`
  - `/home/ubuntu/.phantomx/testnet/phantomx.conf`
  - `/home/ubuntu/.phantomx/regtest/qt-wallet.ini` is absent.
- `MiningPool` and `poi-pool` changes are pool-side API, dashboard/speedtest, and
  documentation changes. They are not PhantomX consensus code.
- Git state: HEAD `5c13f81` on branch `encryption` contains the earlier documentation cleanup, roadmap refresh, README link, and CI/test fixes. The current uncommitted working tree contains documentation-only edits from the owner-statement translation and this consistency pass. No consensus, chain, validation, or mining source is modified in the current working tree. Other repositories remain uncommitted where noted.

## Related documents

- Owner testnet GO: `~/Music/Pengembangan/docs-phantomx/reports/PHANTOMX_TESTNET_READINESS_EXECUTION_REPORT.md` §Y and owner confirmation §Y.1
- Deployment status: `deploy/testnet/README.md`
- Local harness residual checks: `~/Music/Pengembangan/docs-phantomx/evidence/local-harness-residual-checks.md`
- Public exposure gate: `~/Music/Pengembangan/docs-phantomx/evidence/public-exposure-gate.md`
- Owner 2-VPS evidence template: `~/Music/Pengembangan/docs-phantomx/evidence/owner-2vps-test-template.md`
- D14 activation gap review: `~/Music/Pengembangan/docs-phantomx/evidence/d14-activation-gap-review.md`
- Worker/PoI operational notes: `ESP32-Miner/docs/TROUBLESHOOTING.md`,
  `MiningPool/README.md`, `poi-pool/README.md`
