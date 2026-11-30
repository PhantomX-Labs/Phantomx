# GitHub upload and description text (English)

All text below is ready to paste into GitHub. Nothing has been committed or pushed.

## 1. Repository "About" descriptions

### MiningPool

```text
PhantomX Proof-of-Internet mining pool: token-free v2 worker API, pool-observed Core-attested PoI Power, verifier/BFT finality, payouts, and a live rendered API Explorer.
```

### explorer

```text
Read-only PhantomX blockchain explorer backed by Core RPC and the indexer: blocks, transactions, PoI, verifiers, aggregators, network analytics, and a rendered API Explorer template.
```

### ESP32-Miner

```text
PoI worker frontends for PhantomX pools: ESP32/ESP8266 sketch, Python CLI, browser dashboard, and router/NAS gateway. Token-free v2 API, NTP, bandwidth tests, TLS; local work only, not verifier-attested evidence.
```

### Phantomx

```text
PhantomX Core with PoI and verifier-attested consensus. Regtest testnet GO, VPS unfrozen, deployment READY; mainnet NO-GO. Documentation records provenance, runtime gates, and local harness verification.
```

## 2. Suggested commit messages (one per repository)

### MiningPool

```text
feat: add rendered API Explorer and pool-side Core session bridge

- Serve a server-rendered API Explorer at /api/explorer from the live /api/docs contract.
- Return the same HTML for Accept: text/html on /api/docs; ?format=json forces JSON.
- Refresh the Core participant on register and heartbeat only after certificate verification on submit.
- Reject private-client speed tests when bound to a non-loopback host.
- Remove the live launcher TLS verification override and document public policy.
```

### explorer

```text
feat(explorer): render API explorer template with live contract fallback

- Point the API navigation item and legacy #/api route to api-explorer.html.
- Render endpoints from live /api/docs with a bundled snapshot fallback.
- Document the redirect and fallback in EXPLORER_FRONTEND.md.
```

### ESP32-Miner

```text
docs: clarify PoI worker scope and English summary

- Keep SUMMARY.md English-only with the verbatim owner platform correction.
- Clarify that the pool owns Core session refresh and heartbeat.
- State that clients need only POOL_DOMAIN and never receive Core RPC credentials.
```

### Phantomx

```text
docs: add cross-repo update summary and GitHub upload text

- Record authoritative TESTNET GO / VPS UNFROZEN / READY status and provenance.
- Add the pool-side Core bridge, API Explorer, and explorer redirect to the action log.
- Document residual gates: global clear_poi_session, harness verifier policy, legacy epoch field, and separate public exposure.
- Add UPDATE_SUMMARY.md and GITHUB_UPLOAD_TEXT.md. No Core source changed.
```

## 3. Pull request / upload description (paste once per repository, or use as a combined release note)

```markdown
## Summary

This update completes the local verification harness and makes the HTTP API discoverable from the dashboards instead of returning a client-side 404. Pool, explorer, ESP32/miner, and core documentation now describe the same honest PoI semantics and runtime gates.

Status: TESTNET GO / VPS UNFROZEN / deployment READY (owner-confirmed). Mainnet NO-GO. Public exposure is a separate deployment gate.

## Changes by repository

### MiningPool
- Added a server-rendered API Explorer at `GET /api/explorer`, generated from the running `/api/docs` OpenAPI object. Browser requests to `/api/docs` that accept HTML receive the same template; `?format=json` forces JSON.
- Replaced the Next.js client link with plain anchors so the Getting Started API links perform a real backend navigation instead of a client-side 404.
- Moved Core liveness into the pool: `/api/poi/register` refreshes the participant and `/api/poi/submit` calls `poi_session_heartbeat` only after certificate verification. Responses expose `core_participant` and `core_session`.
- Added optional `verification.core_identity_seed_hex` / `PHX_CORE_IDENTITY_SEED_HEX` for public deployments. The local harness uses `PHANTOMX_POI_ALLOW_UNSIGNED_IDENTITY=1` only in isolation.
- Config loading rejects private-client speed tests combined with a non-loopback bind address. TLS verification stays enabled for non-loopback pools.
- PoI Power remains pool-observed/Core-attested only; declared capacity is configuration only.

### explorer
- The blockchain explorer API menu now redirects to `api-explorer.html`, a real rendered template.
- The legacy `#/api` route performs the same redirect.
- The template prefers live `/api/docs` and falls back to `api-snapshot.json` generated from the same backend source, so endpoints still render when the API is unavailable.

### ESP32-Miner
- Single Arduino sketch for ESP32-family and ESP8266 boards, Wi-Fi credentials in the sketch, one `POOL_DOMAIN`, NTP via Google/Cloudflare with optional third server, and automatic TLS CA bundle without a PEM file.
- Gateway and browser run the real pool-observed speed-test chain; dashboards show PoI Power and Current Effort only when authoritative and fresh.
- Workers know only `POOL_DOMAIN`; the pool owns Core session refresh and heartbeat.
- `SUMMARY.md` remains English-only and preserves the owner correction verbatim.

### Phantomx
- Documentation records owner-confirmed status, provenance quotes, runtime gates, and the latest live snapshot.
- Residual risks are stated honestly: Core's global `clear_poi_session()` is unchanged, verifier enforcement is `false` only in the local harness, and `getpoiinfo.epoch="1"` is legacy while `pool_session_epoch` is authoritative.
- No blockchain consensus, chain, validation, mining, or Core source was changed.

## Verification

- `npm test` passed in `MiningPool` and `poi-pool`, including the API-docs contract test.
- `next build` passed for both pool web apps; explorer `check` and `build` passed.
- Live HTTP: `/api/explorer` and HTML-accepting `/api/docs` returned `200 text/html`; default `/api/docs` and `?format=json` returned `200 application/json`.
- Core session authorized, gateway registered, auto producer reached finalized block 177 with `accepted / accepted` attestations.
- `git diff --check` clean in all five repositories; staged count 0; no commits or pushes were made by the assistant.

## Notes

- Verbatim owner status quote: `testnet sudah go vps sudah tidak frozen dan sudah ready`
- Verbatim owner platform correction: `android dan ios bisa hanya saja belum di impelementasikan, kalau android tidak ada wallet masih bisa lewat terminal`
- Public pools must keep verifier eligibility enforcement enabled, must not use the unsigned identity switch, and must not enable private-client speed tests.
- The public VPS explorer domain returned HTTP 502 from its proxy during probing; that is a deployment/proxy gate separate from the source fix.
```

## 4. Short changelog line

```text
Complete the local PoI harness with a rendered pool/explorer API Explorer, pool-side Core session bridge, private-client and TLS guards, honest dashboards, and English cross-repo documentation. Status: TESTNET GO / VPS UNFROZEN / READY; mainnet NO-GO.
```
