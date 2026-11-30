# Current Verification Status (2026-11-30)

This is the authoritative status summary for the current PhantomX PoI worker
verification. Older reports that say `TESTNET NO-GO`, `VPS FROZEN`, or
`NOT READY` are point-in-time evidence from before 2026-11-27 and are retained
as history; they are superseded by the owner decision recorded in
`docs/reports/PHANTOMX_TESTNET_READINESS_EXECUTION_REPORT.md` section Y.

## Release decisions

| Scope | Current decision |
|---|---|
| Mainnet | **NO-GO** |
| Testnet | **GO / READY** (owner-confirmed 2026-11-30). VPS is **UNFROZEN**; deployment is **READY**. |
| Public-facing testnet status | **READY** per owner status. Public exposure remains a separate deployment gate and is not a mainnet readiness claim. |
| Local regtest PoI verification | Live harness is running for verification only. It is not a public exposure claim. |

## Live harness

- PhantomX Core regtest RPC: `http://127.0.0.1:18740`. Core must be started with
  `PHANTOMX_POI_MASTER_CONF=/tmp/opencode/phx-live-poi/poi-master.conf`.
- MiningPool: `node /home/ubuntu/Documents/GitHub/MiningPool/bin/pool.js start --foreground`
  with `POOL_CONFIG=/tmp/opencode/phx-live-poi/pool.yaml`, dashboard at
  `http://127.0.0.1:3000`.
- Gateway dashboard: `http://127.0.0.1:8080/`.
- `speedtest.allow_private_clients: true` is enabled only in this local harness.
  Public pools must keep it `false`.
- Gateway and direct browser workers run the pool-observed `/api/speedtest/*`
  chain every 150000 ms, paced over 1.2 s with 64 × 1 MiB uploads, inside Core's
  180-second sample TTL.

## Observed at the latest check

Snapshot: 2026-11-30 08:58 UTC. Values change with each accepted pool-observed
measurement; the important stable facts are `verified` and `active_workers=1`.

- Pool `/api/status`: `mode=proof_of_internet`, `poi_measurement_status=verified`,
  `poi_power_display=26.251 MiB/s` (recent accepted samples were 25–26 MiB/s),
  `poi_active_workers=1` (gateway worker).
- Gateway speedtest: `accepted`; the pool counts the bytes, and Core accepted the
  attestation when that sample was submitted.
- Core `getpoiinfo`: `status=running`, but the Core-side session/sample has aged
  out in this snapshot: `pool_session_authorized=false`,
  `measurement_status=not_available`,
  `measurement_reason="No active worker has a fresh pool-verified throughput sample."`
  The pool-side measurement stays fresh; an active worker session must refresh
  the Core-side attestation before `getpoiinfo` reports a fresh value again.
- Auto block producer: finalized blocks continue to be accepted (latest observed
  height `115`) with two accepted attestations. Occasional retries occur with
  `aggregator certificate evidence does not match pool session evidence` or
  canonical candidate mismatches before a successful attempt.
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
- Nothing has been committed or pushed.

## Related documents

- Owner testnet GO: `docs/reports/PHANTOMX_TESTNET_READINESS_EXECUTION_REPORT.md` §Y
- Deployment status: `deploy/testnet/README.md`
- Worker/PoI operational notes: `ESP32-Miner/docs/TROUBLESHOOTING.md`,
  `MiningPool/README.md`, `poi-pool/README.md`
