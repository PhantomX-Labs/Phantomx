# Public Exposure Gate (P2)

**Time (UTC):** 2026-11-30T12:45:53Z  
**Decision:** public exposure remains a separate deployment gate. Mainnet remains **NO-GO**. Owner status TESTNET **GO / READY** and VPS **UNFROZEN** are not claims of public readiness or consensus safety.

This document records preparation and read-only probes only. No proxy, DNS, service, key, or production configuration was changed in P2.

## Current probes

| Target | Result |
|---|---|
| `pool.phantomx.biz.id` DNS | No answer; HTTPS request timed out after 12 seconds during resolution. |
| `explorer.phantomx.biz.id` DNS | Resolved to Cloudflare addresses. |
| `https://explorer.phantomx.biz.id/api/docs` | `502`, `text/plain`; body was `error code: 502`. |
| Local harness ports | No listeners at `3000`, `3333`, `8080`, `18740`, `18742`, `5174`, `18750`. |
| `phantomx-vps-p2p-tunnel.service` | `inactive` but still `enabled`; it may return after reboot. Disable only on owner decision. |

## Required decisions before public exposure

1. **Failure domains:** decide whether the accepted 2-VPS topology is allowed for public exposure with documented limitations, or whether four independent failure domains are required. The canonical testnet config uses 4 validators and `quorum_rule=gt_2_3`; quorum/finality rules must not be weakened.
2. **Canonical config:** `config/testnet-bft-canonical.json` is the deployment config. Decide whether to rename, remove, or keep `config/testnet.json` as explicitly legacy/non-canonical.
3. **Reward funding:** decide whether to fund the wallet controlling `rphx1qftclykmpc88qf6tpk25uwuq25euhg2a4ahhdaafat3g64we3xmvsxggfgh` or select a reward address already present in the Core keystore. Until then, `sendmany` remains rejected with `insufficient funds` and atoms remain pending.
4. **Identity:** choose signed wallet claims or `verification.core_identity_seed_hex` / `PHX_CORE_IDENTITY_SEED_HEX` for public pools. `PHANTOMX_POI_ALLOW_UNSIGNED_IDENTITY=1` is local-harness-only.
5. **Operations:** decide whether to disable the enabled p2p tunnel service permanently.
6. **Resource/TLS/clock profile:** confirm production TLS, CA verification, resource limits, and clock-skew settings for ESP32, thin clients, gateway, and browser workers.

## Mandatory configuration gates

| Gate | Required public value |
|---|---|
| `speedtest.allow_private_clients` | `false`; implemented: config loader refuses a non-loopback bind when enabled. |
| Verifier eligibility | `verifier.eligibility_enforcement=true`; local `false` is not a readiness waiver. Core config remains an operator gate. |
| Identity | implemented: non-loopback binds require a valid 32-byte Ed25519 Core identity seed; no unsigned local mode. |
| TLS | HTTPS for non-loopback `POOL_DOMAIN`; CA verification enabled; no PEM in the main sketch. |
| Core RPC | read-only pool access where possible; admin RPC not exposed through nginx/gateway. |
| Secrets | implemented in code: public binds require verifier/aggregator keys and a non-default session secret; repository/secret hygiene and rotation remain operator gates. |
| Monitoring | alerting, incident runbook, backup/restore drill, and audit-log persistence proven. |
| Dashboard honesty | PoI Power only from fresh pool-observed/Core-attested values; Current Effort only from finalized pool blocks; no `Last Finalized Block` worker column. |

## Owner-supplied evidence

The owner will run the independent 2-VPS test and supply its results in [`owner-2vps-test-template.md`](owner-2vps-test-template.md). That evidence is required before the public-exposure gate can be reconsidered. Code-level guards implemented on 2026-11-30 do not replace that test or authorize public exposure.

## Repair work blocked by the decisions above

- Fix proxying so `https://explorer.phantomx.biz.id/api/docs` serves the live API contract instead of `502`.
- Establish valid DNS/HTTPS for `pool.phantomx.biz.id`.
- Confirm nginx/gateway do not expose Core admin RPC or pool admin endpoints.
- Enable public eligibility enforcement and signed identity only after keys and reward address are chosen.
- Prove backup/restore, monitoring, and incident response on the real public topology.

## Gate status

| Item | Status |
|---|---|
| P2 preparation checklist | Complete |
| Pool public-bind config guards | Implemented and unit-tested in both pools |
| Owner 2-VPS test and evidence | Pending owner results |
| Owner failure-domain decision | Open |
| DNS/proxy repair | Open |
| Production identity and keys | Open |
| Eligibility enforcement in public config | Open |
| Reward-address funding | Open |
| Monitoring/backup/incident proof | Open |
| Public exposure | **Not authorized** |
| Mainnet | **NO-GO** |
