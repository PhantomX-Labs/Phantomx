# PhantomX workspace update summary (English)

This summary covers the uncommitted work across the four repositories used in the current local verification harness: `MiningPool`, `explorer`, `ESP32-Miner`, and `Phantomx`. No blockchain consensus, chain, validation, mining, or Core source was changed. No commits or pushes were made.

## Current status and provenance

- Status: **TESTNET GO**, VPS **UNFROZEN**, deployment **READY** (owner-confirmed on 2026-11-30). Mainnet remains **NO-GO**. Public exposure is a separate deployment gate.
- Owner confirmation, preserved verbatim: `testnet sudah go vps sudah tidak frozen dan sudah ready`
- Owner platform correction, preserved verbatim: `android dan ios bisa hanya saja belum di impelementasikan, kalau android tidak ada wallet masih bisa lewat terminal`
- No signed owner artifact was supplied; provenance is the verbatim chat quote recorded in `docs/CHANGELOG_ACTIONS.md`.

## MiningPool (`/home/ubuntu/Documents/GitHub/MiningPool`)

- Token-free worker protocol v2 endpoints remain the only client-facing API: `/api/poi/register`, `/submit`, `/offline`, `/worker`, and `/info`. Workers never receive Core RPC credentials.
- The pool now owns the Core liveness bridge. `/api/poi/register` refreshes the Core participant; `/api/poi/submit` calls `startpoi` and then `poi_session_heartbeat` only after the pool's own certificate verification succeeds. Submit responses expose `core_participant` and `core_session`.
- Added optional `verification.core_identity_seed_hex` / `PHX_CORE_IDENTITY_SEED_HEX` for a real Ed25519 Core identity bound to the reward address. The isolated harness uses Core's explicit `PHANTOMX_POI_ALLOW_UNSIGNED_IDENTITY=1`; public pools must not enable it.
- Config loading rejects `speedtest.allow_private_clients: true` (or `PHX_SPEEDTEST_ALLOW_PRIVATE=true`) when `dashboard.host` or `stratum.host` is not loopback. This flag is a local-harness-only exception.
- TLS verification stays enabled by default for non-loopback pools. The temporary live launcher override `POOL_TLS_VERIFY=False` was removed; loopback traffic uses HTTP.
- Added a server-rendered API Explorer at `GET /api/explorer`, generated from the live `/api/docs` OpenAPI object. Browser requests to `/api/docs` that accept HTML receive the same template; `?format=json` forces JSON for clients.
- The Getting Started "API Explorer" and "API Reference (JSON)" links use plain anchors, removing the Next.js client-side navigation that produced a 404.
- Dashboard honesty is unchanged: `PoI Power` comes only from fresh pool-observed/Core-attested measurements, and `Current Effort` only from finalized pool blocks. Declared capacity is configuration only.
- Runtime secrets, generated state, logs, and snapshots were restricted and excluded via `.gitignore`.

## Explorer (`/home/ubuntu/Documents/GitHub/explorer`)

- The blockchain explorer's **API** navigation item now redirects to a real rendered template at `api-explorer.html` instead of relying on a client fetch that could 404.
- The legacy SPA route `#/api` also redirects to the same template.
- `api-explorer.html` prefers the live `/api/docs` contract and falls back to `api-snapshot.json`, which was generated from the same backend source. The endpoint table still renders when the live API is unavailable or not proxied.
- `explorer/docs/EXPLORER_FRONTEND.md` documents the new route and fallback. The frontend build copies both the template and the snapshot into `dist`.

## ESP32-Miner (`/home/ubuntu/Documents/GitHub/ESP32-Miner`)

- One Arduino sketch supports ESP32, ESP32-C3, ESP32-S3, ESP32-C6/H2, LOLIN32, and ESP8266-class boards. Wi-Fi credentials are set directly in the sketch; no external Arduino library is required.
- A single `POOL_DOMAIN` determines host, port, and TLS mode. Loopback defaults to HTTP/3000; non-loopback defaults to HTTPS/443 with verification and automatic CA-bundle use when the core provides it. No PEM file is needed in the main sketch.
- NTP defaults to `time.google.com` and `time.cloudflare.com`, with an optional `NTP_SERVER_3`. `pool.ntp.org` is not a default.
- The terminal CLI, browser dashboard, and router/NAS gateway share the token-free v2 protocol. The gateway and browser run the pool's real `/api/speedtest/*` chain so verified PoI Power comes only from pool-counted bytes.
- Dashboard fields are honest: `PoI Power` is shown only for a fresh verified pool/Core sample, and `Current Effort` only from finalized pool blocks. Otherwise both read `Not Available`.
- Clients only know `POOL_DOMAIN`; the pool, not the worker, refreshes the Core session and sends the heartbeat.
- `SUMMARY.md` remains an English-only description of the miner project, including the verbatim owner correction above.

## Phantomx documentation (`/home/ubuntu/Documents/GitHub/Phantomx`)

- `docs/CURRENT_STATUS.md` records the authoritative status, runtime gates, and the latest observed live snapshot.
- `docs/CHANGELOG_ACTIONS.md` records every action with time, reason, files, and verification, including the API Explorer fix and the pool-side Core session bridge.
- Legacy `TV_*` and private-testnet reports carry the current-status banner so older NO-GO/FROZEN evidence is clearly superseded.
- Residual items are documented honestly rather than silently waived: Core's global `clear_poi_session()` remains unchanged, `verifier.eligibility_enforcement=false` is local-harness-only, and `getpoiinfo.epoch="1"` is a legacy display field while `pool_session_epoch` is authoritative.
- No Phantomx source under `src`, `consensus`, `chain`, `validation`, `mining`, or `include` was modified.

## Verification evidence

- `npm test` passed in both `MiningPool` and `poi-pool`, including the updated API-docs contract test.
- `next build` passed for both pool web apps; `npm run check` and `npm run build` passed for the explorer frontend.
- `python3 -m py_compile` passed for the gateway, terminal client, and temporary harness launchers; the browser inline JavaScript passed `node --check`.
- Live pool HTTP checks: `/api/explorer` and HTML-accepting `/api/docs` returned `200 text/html`; default `/api/docs` and `/api/docs?format=json` returned `200 application/json`; `/getting-started` contained plain anchors for both API links.
- Core `getpoiinfo`: `status=running`, `pool_session_authorized=true`, `measurement_status=pool_verified`. Pool submit returned `core_participant.status=running` and `core_session.status=authorized`.
- Gateway remained `registered` with verified PoI Power. The auto producer continued through finalized block 177 with `accepted / accepted` attestations.
- `git diff --check` is clean in `Phantomx`, `MiningPool`, `poi-pool`, `ESP32-Miner`, and `explorer`. Staged file count is 0 in all five repositories. No commits or pushes were made.

## Remaining gates

- Public exposure is a separate deployment gate. Mainnet remains NO-GO.
- Public pools must keep verifier eligibility enforcement enabled and must not use the unsigned local identity switch or private-client speed-test exception.
- The public VPS explorer domain returned HTTP 502 from its proxy during probing. That is a deployment/proxy gate separate from the source-level API Explorer fix described above.
