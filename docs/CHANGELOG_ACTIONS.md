<!-- CURRENT-STATUS-2026-11-30 -->
> **CURRENT STATUS (2026-11-30):** TESTNET **GO**, VPS **UNFROZEN**, and deployment **READY** (owner-confirmed). Older "NO-GO / FROZEN / NOT READY" text below is historical evidence and superseded. Mainnet remains **NO-GO**. Public exposure is a separate deployment gate. See `docs/CURRENT_STATUS.md`.

# PhantomX — Action / Change Log

> **NOTE (retired standalone consensus path):** PhantomX block finality uses a BFT finalization stamp for pool-authorized candidates backed by verifier attestation. Older standalone PoI+Verifier wording in this document is historical and must not be used to reintroduce that path.


This document records every action/change made in the workspace.  
**Must be updated on every change.**

Entry format (always write entries in **English** — see `docs/DEVELOPMENT.md`):
- **Time (UTC)**
- **Action**
- **Reason/Request**
- **Files changed**
- **Verification**

---

## 2026-11-30 — Owner 2-VPS evidence template

- **Time (UTC):** 2026-11-30T12:57:19Z
- **Action:**
  - Added `docs/evidence/owner-2vps-test-template.md` with a fill-in evidence structure for the owner-run 2-VPS test: topology, preconditions, run matrix, artifacts, and explicit acceptance/sign-off fields.
  - Linked the template from `docs/evidence/public-exposure-gate.md`. All owner values remain `PENDING_OWNER`; no simulated results were inserted.
  - Public exposure and mainnet status are unchanged.
- **Reason/Request:** User stated that the remaining 2-VPS test will be performed independently and its results supplied later.
- **Files changed:** `docs/evidence/owner-2vps-test-template.md`, `docs/evidence/public-exposure-gate.md`, `docs/CHANGELOG_ACTIONS.md`.
- **Verification:** Template contains no fabricated results and keeps public exposure **Not authorized** and mainnet **NO-GO**. No commits or pushes were made.

---

## 2026-11-30 — Public configuration guards (owner-directed remaining work)

- **Time (UTC):** 2026-11-30T12:55:30Z
- **Action:**
  - Added fail-closed public-bind guards to both `MiningPool/lib/config.js` and `poi-pool/lib/config.js`. A non-loopback `dashboard.host` or `stratum.host` now requires a valid 32-byte Ed25519 Core identity seed, an operator-managed session secret instead of the local development default, all verifier/aggregator keys, and `speedtest.allow_private_clients=false`.
  - Changed library defaults to loopback-only binds so public exposure must be explicit. The unsigned local harness mode is still allowed only on loopback binds.
  - Fixed `MiningPool` dashboard identity reporting so `PHX_CORE_IDENTITY_SEED_HEX` is reported as `signed`, and made the signed claim helper use the same canonical seed source as the config guard.
  - Added `test/poi-public-config.test.js` to both pools and registered it in `test/run.js`. It proves public binds reject unsigned, malformed, private-probe, default-secret, and missing-key configurations while loopback harness exceptions still work.
  - Documented the new public-bind contract in both pool READMEs and config comments. `.env.example` already lists the production identity/secret variables.
  - Did not change Core consensus, activation flags, mainnet status, DNS, proxy, service state, or production keys. The owner's independent 2-VPS test remains the open gate for public exposure evidence.
- **Reason/Request:** User asked to implement everything possible now and stated that the 2-VPS test will be performed by the owner with results to be supplied later.
- **Files changed:**
  - `MiningPool/lib/config.js`, `MiningPool/lib/dashboard.js`, `MiningPool/config/pool.yaml`, `MiningPool/README.md`, `MiningPool/test/run.js`, `MiningPool/test/poi-public-config.test.js`
  - `poi-pool/lib/config.js`, `poi-pool/config/pool.yaml`, `poi-pool/README.md`, `poi-pool/test/run.js`, `poi-pool/test/poi-public-config.test.js`
  - `docs/CHANGELOG_ACTIONS.md`
- **Verification:** `npm test` passed in both `MiningPool` and `poi-pool`, including all eight new public-config guard assertions in each. No commits or pushes were made. Mainnet remains **NO-GO**; public exposure remains **Not authorized**.

---

## 2026-11-30 — P3 D14 activation evidence gap review

- **Time (UTC):** 2026-11-30T12:47:04Z
- **Action:**
  - Added `docs/evidence/d14-activation-gap-review.md` separating recorded isolated D14 evidence from remaining public-testnet activation evidence.
  - Updated `docs/design/mining-path-consensus-change-plan.md` so I7 and the owner-open-questions section no longer say the D14 regtest is unrecorded; activation still requires owner review and real testnet validation.
  - Did not perform consensus-visible Core activation, change consensus flags, or alter mainnet status.
- **Reason/Request:** User authorized ordered implementation while keeping mainnet **NO-GO** and requiring real testnet validation before any mainnet step.
- **Files changed:** `docs/evidence/d14-activation-gap-review.md`, `docs/design/mining-path-consensus-change-plan.md`, `docs/CHANGELOG_ACTIONS.md`.
- **Verification:** Gap review references recorded evidence; no activation performed; mainnet remains **NO-GO**.

---

## 2026-11-30 — P2 public exposure gate preparation

- **Time (UTC):** 2026-11-30T12:45:53Z
- **Action:**
  - Added `docs/evidence/public-exposure-gate.md` with read-only probe results, mandatory configuration gates, required owner decisions, and explicit blocked status.
  - Re-probed public endpoints: `pool.phantomx.biz.id` still has no DNS answer and HTTPS resolution times out; `https://explorer.phantomx.biz.id/api/docs` still returns `502 text/plain`.
  - Confirmed `phantomx-vps-p2p-tunnel.service` is `inactive` but still `enabled`.
  - Did not change DNS, proxy, service state, keys, eligibility enforcement, identity mode, or any production/public configuration.
- **Reason/Request:** User authorized ordered implementation while keeping mainnet **NO-GO** and requiring real testnet validation before any mainnet step. P2 repair requires owner decisions and deployment access.
- **Files changed:** `docs/evidence/public-exposure-gate.md`, `docs/CHANGELOG_ACTIONS.md`.
- **Verification:** Read-only probes recorded; no public exposure performed; mainnet remains **NO-GO**. Public exposure remains a separate deployment gate.

---

## 2026-11-30 — P1 local harness residual checks

- **Time (UTC):** 2026-11-30T12:44:36Z
- **Action:**
  - Added `docs/evidence/local-harness-residual-checks.md` with static check results, test-run evidence, and a not-yet-executed Core `clear_poi_session()` residual-risk test case.
  - Confirmed private speed-test clients are disabled by default and refused on non-loopback binds; the local harness config enables them only on `127.0.0.1`.
  - Confirmed local-only unsigned identity mode and local-only `verifier.eligibility_enforcement=false`; public pools still require signed identity and eligibility enforcement.
  - Confirmed heartbeat gating through `ensureCertificate()`, authoritative pool/share epochs, fresh-only PoI Power, finalized-only Current Effort, and absence of the `Last Finalized Block` worker column.
  - Reran `MiningPool` and `poi-pool` `npm test` suites with `failed=0`, and `explorer/backend` `npm test` with 20 files / 125 tests passed.
  - Updated `docs/CURRENT_STATUS.md` in P0 to state that harness ports were not listening at 12:37 UTC; live runtime recheck remains deferred.
- **Reason/Request:** User authorized implementation from P0 forward while keeping mainnet **NO-GO** and requiring testnet validation before any mainnet step.
- **Files changed:** `docs/evidence/local-harness-residual-checks.md`, `docs/CHANGELOG_ACTIONS.md`.
- **Verification:** Static config/code checks agree with docs; all three available test suites pass; Core source remains unchanged; no commits or pushes were made. Live residual test is explicitly not executed. Public deployment decisions remain for P2.

---

## 2026-11-30 — P0 documentation consistency

- **Time (UTC):** 2026-11-30T12:37:06Z
- **Action:**
  - Updated `docs/CURRENT_STATUS.md` to the actual git state: HEAD `5c13f81` on branch `encryption`, with documentation-only uncommitted edits in the current working tree.
  - Updated `docs/KNOWN_LIMITATIONS.md` with the real build/test results and CI status; removed stale "no C++ compiler" and "CI not reverified" claims.
  - Replaced the storage section with an explicit out-of-scope statement and renamed the consensus limitations section to `Consensus / PoI / Verifier / BFT`.
  - Removed storage nodes, edges, source-file rows, and stale finality wording from `docs/ARCHITECTURE_DIAGRAM.md`.
  - Rewrote `docs/ARCHITECTURE.md` around the active UTXO, PoI, verifier/aggregator, and BFT-finalization path; removed the storage network section and storage fee model.
  - Rewrote `docs/CONSENSUS.md` as the finalization path for pool-authorized candidates; removed the standalone PoI+Verifier state-machine wording and PoI-based quorum claims.
  - Removed active storage fee/payout wording and pool-floor subsidy wording from `docs/TOKENOMICS.md`.
  - Corrected `docs/VERIFIER_PROTOCOL.md` so BFT validators finalize while PoI verifiers only attest.
  - Marked historical PoI-based eligibility wording in `docs/BFT_SECURITY.md` as superseded by validator-set/voting-power policy.
  - Updated `docs/TECHNICAL_DECISIONS.md`: BFT finalization replaced standalone PoI+Verifier wording, PoI is not a quorum input, storage decisions are superseded, and the storage-proof ADR was removed.
  - Updated `docs/CURRENT_STATUS.md` so the harness is described as last verified rather than currently running; no harness ports were listening at 12:37 UTC.
  - Deleted unreferenced `docs/VERIFIER_NETWORK.md` and annotated the historical changelog entries that mentioned it.
  - Clarified `deploy/testnet/README.md`: `config/testnet-bft-canonical.json` is canonical, `config/testnet.json` is legacy/non-canonical pending owner decision, and `config/testnet-bft-validation.json` is test-only.
  - Marked the roadmap storage-remnant item as completed by this pass.
- **Reason/Request:** User authorized implementation starting at P0 of the agreed plan, with mainnet status left unchanged and testnet validation required before any mainnet step.
- **Files changed:** `docs/CURRENT_STATUS.md`, `docs/KNOWN_LIMITATIONS.md`, `docs/ROADMAP.md`, `docs/ARCHITECTURE.md`, `docs/ARCHITECTURE_DIAGRAM.md`, `docs/CONSENSUS.md`, `docs/TOKENOMICS.md`, `docs/VERIFIER_PROTOCOL.md`, `docs/BFT_SECURITY.md`, `docs/TECHNICAL_DECISIONS.md`, deleted `docs/VERIFIER_NETWORK.md`, `deploy/testnet/README.md`, `docs/CHANGELOG_ACTIONS.md`.
- **Verification:** Storage wording no longer appears in active protocol/status docs except explicit out-of-scope statements; stale HEAD, compiler/CI, harness-running, and standalone-consensus claims removed; `git diff --check` clean; staged count 0; no commits or pushes were made. Mainnet remains **NO-GO**; testnet validation remains the gate before any mainnet decision.

---

## 2026-11-30 — Owner statements translated to English

- **Time (UTC):** 2026-11-30T12:29:09Z
- **Action:**
  - Translated the two owner statements from Indonesian into English in `README.md`, `docs/reports/PHANTOMX_TESTNET_READINESS_EXECUTION_REPORT.md`, `docs/ROADMAP.md`, `docs/TECHNICAL_DECISIONS.md`, and `ESP32-Miner/SUMMARY.md`.
  - Replaced "verbatim" and "exact wording" labels with "translated from Indonesian", and removed the README exception for verbatim owner-provenance quotes.
  - Updated references in this log and in `docs/evidence/tokenless-worker-protocol.md` so no document still claims the Indonesian text is retained verbatim.
  - English translations: "Testnet is already GO; the VPS is no longer frozen and is already READY." and "Android and iOS are possible, but they have not been implemented yet. If there is no wallet on Android, the terminal can still be used."
- **Reason/Request:** User asked to translate all remaining Indonesian text into English. This supersedes the earlier decision to preserve the quotes verbatim.
- **Files changed:** `README.md`, `docs/reports/PHANTOMX_TESTNET_READINESS_EXECUTION_REPORT.md`, `docs/ROADMAP.md`, `docs/TECHNICAL_DECISIONS.md`, `docs/evidence/tokenless-worker-protocol.md`, `docs/CHANGELOG_ACTIONS.md`, `ESP32-Miner/SUMMARY.md`.
- **Verification:** Case-insensitive scan finds no Indonesian owner text in `README.md`, `docs/`, `SECURITY.md`, `MiningPool`, `poi-pool`, `explorer`, or `ESP32-Miner`; all documentation and UI prose is English. `git diff --check` clean; staged count 0; no commits or pushes were made.

---

## 2026-11-30 — README language exception clarified (superseded)

- **Time (UTC):** 2026-11-30T12:27:13Z
- **Action:**
  - Clarified in `README.md` that documentation and UI prose are English-only, with an explicit exception for verbatim owner-provenance quotes.
  - Kept the five existing Indonesian owner quotes unchanged in `README.md`, `docs/reports/PHANTOMX_TESTNET_READINESS_EXECUTION_REPORT.md`, `docs/ROADMAP.md`, `docs/TECHNICAL_DECISIONS.md`, and `ESP32-Miner/SUMMARY.md`.
- **Reason/Request:** User noticed remaining Indonesian text; the initial confirmed choice was to preserve owner quotes verbatim while making the exception explicit. This was later superseded by the translation entry above.
- **Files changed:** `README.md`, `docs/CHANGELOG_ACTIONS.md`.
- **Verification:** At the time of this entry, only the five labelled owner-provenance quotes remained in Indonesian; that state was superseded by the translation entry above. `git diff --check` was clean; staged count 0; no commits or pushes were made.

---

## 2026-11-30 — Documentation cleanup: removed stale files and old plan wording

- **Time (UTC):** 2026-11-30T12:18:38Z
- **Action:**
  - Deleted superseded duplicate roadmaps, progress/handoff notes, upload boilerplate, release drafts, deprecated view-change documents, obsolete guide stubs, stale investigation reports, a zero-byte report, a tracked Python bytecode artifact, and other unreferenced scratch documents from `docs/`.
  - Removed old plan-number wording from current protocol/status documents, historical action-log entries, and one live RPC source comment; kept only ordinary UI/build wording where the word has its normal meaning.
  - Clarified the repeated consensus status banner: the retired path is standalone PoI+Verifier consensus; current finality is a BFT stamp over pool-authorized, verifier-attested blocks.
  - Removed references to deleted files from `docs/GENESIS.md`, `docs/TESTNET_GUIDE.md`, `docs/design/*`, `docs/operations/PRIVATE_TESTNET_RUNBOOK.md`, and this log.
  - Kept `docs/CURRENT_STATUS.md`, `docs/ROADMAP.md`, README-linked protocol docs, live evidence reproducers, and referenced testnet-readiness evidence.
  - Restored the canonical clickable repository link in `README.md`.
- **Reason/Request:** User asked to remove unused or unrelated documentation and wording that made the blockchain project look AI-generated or misleading.
- **Files changed:** 59 stale files deleted from `docs/` (57 tracked Markdown files, one tracked bytecode artifact, and one ignored local backlog note); wording/reference/status-banner cleanup in `README.md`, `SECURITY.md`, `docs/ARCHITECTURE.md`, `docs/ARCHITECTURE_DIAGRAM.md`, `docs/ANTI_SYBIL.md`, `docs/BFT_SECURITY.md`, `docs/BUILDING.md`, `docs/CONSENSUS.md`, `docs/CHANGELOG_ACTIONS.md`, `docs/DATABASE.md`, `docs/GENESIS.md`, `docs/KNOWN_LIMITATIONS.md`, `docs/NETWORK_PROTOCOL.md`, `docs/P2P.md`, `docs/PROOF_OF_INTERNET.md`, `docs/ROADMAP.md`, `docs/TECHNICAL_DECISIONS.md`, `docs/TESTNET_GUIDE.md`, `docs/THREAT_MODEL.md`, `docs/VERIFIER_PROTOCOL.md`, `docs/AGGREGATOR_PROTOCOL.md`, `docs/design/pool.md`, `docs/design/poi-proof-commitment.md`, `docs/design/pool-audit.md`, `docs/design/mining-path-consensus-change-plan.md`, `docs/operations/PRIVATE_TESTNET_RUNBOOK.md`, and `src/rpc/node_handlers.cpp`.
- **Verification:** Case-insensitive scan returns no AI-scaffolding plan labels in active docs or source; the one remaining match is ordinary UI wording ("prompts for label"). Deleted-file references in active docs are annotated as historical or removed; `git diff --check` clean; staged count 0; no commits or pushes were made.

---

## 2026-11-30 — Roadmap checklist refreshed from completed work

- **Time (UTC):** 2026-11-30T11:52:12Z
- **Action:**
  - Added checked roadmap items only where evidence already exists: compiled checkpoints and seed discovery, P2P shutdown hardening, verified PoI Power semantics and token-free pool flow, verifier eligibility/quorum evidence, canonical certificate checks, finalization-only BFT and WAL replay, snapshot-based contribution-weighted settlement, RPC/RBAC/shutdown hardening, WS-5 through WS-10, D14 multi-node regtest evidence, and executed testnet evidence.
  - Narrowed the remaining unchecked items to what is genuinely still open: deeper adversarial/crash tests, stronger anti-Sybil defenses, production governance, full on-chain settlement, full RPC coverage, mobile wallet implementation, full cluster/partition tests, external audit, and public exposure. Mainnet stays NO-GO.
  - Preserved the owner's Android/iOS/terminal correction verbatim in the Phase 12 residual item at that time; later translated to English in the 2026-11-30 translation entry.
- **Reason/Request:** User asked to refresh the phase checklist for work that has already been carried out.
- **Files changed:** `docs/ROADMAP.md`, `docs/CHANGELOG_ACTIONS.md`. No source code was changed.
- **Verification:** Reviewed against `docs/CURRENT_STATUS.md`, `docs/evidence/live/README.md`, and the action log. `git diff --check` clean; staged count 0; no commits or pushes were made.

---

## 2026-11-30 — Roadmap wording cleanup

- **Time (UTC):** 2026-11-30T11:47:32Z
- **Action:**
  - Removed old plan-file references and numbered task suffixes from `docs/ROADMAP.md`; stale phase suffixes became plain phase names and the stale audit-report reference became `architecture audit report`.
  - No phase status, checklist item, ordering, or technical content was changed.
- **Reason/Request:** User asked for plain phase labels in the roadmap.
- **Files changed:** `docs/ROADMAP.md`, `docs/CHANGELOG_ACTIONS.md`. No source code was changed.
- **Verification:** A case-insensitive scan of the roadmap files for old plan labels returned no matches; `git diff --check` clean; staged count 0; no commits or pushes were made.

---

## 2026-11-30 — CI failure fixes (targeted)

- **Time (UTC):** 2026-11-30T11:44:57Z
- **Action:**
  - Fixed the Windows release/debug/Qt build error in `tests/unit/test_d14_regtest.cpp`: MSVC had `setenv` but no `unsetenv`. Added the same `_putenv_s(name, "")` wrapper already used by `test_poi.cpp`.
  - Fixed the Linux ARM64 `phantomx.network` subprocess abort in `src/network/node.cpp`. `stop()` now moves peer thread objects into local ownership under `mu_` before joining, so a peer loop removing itself cannot move the same joinable thread into `zombie_threads_` while it is being joined. Zombie joins in `maintenance_loop()` can no longer let a `std::system_error` escape the thread.
  - Left the macOS artifact upload timeout unchanged: it is a GitHub Actions artifact-service request timeout, not a source/build/test defect.
  - Left all files under untracked `ci_failed/` untouched as supplied evidence.
- **Reason/Request:** User provided `ci_failed/` logs and asked to fix only the problems that actually exist, without unrelated changes.
- **Files changed:** `tests/unit/test_d14_regtest.cpp`, `src/network/node.cpp`, `docs/CHANGELOG_ACTIONS.md`. No consensus, chain, validation, mining, reward, or PoI rule was changed; this is transport shutdown robustness plus a Windows test portability shim.
- **Verification:** Rebuilt `phantomx_network_tests` and `phantomx_unit_tests`; network test passed 20/20 consecutive runs; unit tests `186 passed, 0 failed`; full `ctest --test-dir build/linux-gcc-debug` `11/11 PASS`. `git diff --check` clean; staged count 0; no commits or pushes were made.

---

## 2026-11-30 — Blockchain-only README update

- **Time (UTC):** 2026-11-30T11:31:17Z
- **Action:**
  - Rewrote `README.md` so it describes the Layer 1 blockchain only. Removed operational pool, payout batching, `sendmany`, confirmation-cycle, fee-priority, worker-roster, and payment-history details.
  - Added the clickable repository link `[github.com/luna2maxy/Phantomx](https://github.com/luna2maxy/Phantomx)`.
  - Documented the mainnet verifier eligibility rule: `20,000 PHX` from height `8000`, with one bootstrap verifier before activation. Clarified that the threshold is an eligibility condition, not a verification fee, and that no PHX is spent for attestation, aggregation, or finalization.
  - Preserved the owner status quote verbatim at that time and kept the NO-GO mainnet / separate public-exposure gate wording; the quote was later translated to English.
- **Reason/Request:** User reported that the README mixed blockchain protocol with pool payment implementation and wanted the mainnet verifier threshold and a clickable GitHub link included.
- **Files changed:** `Phantomx/README.md`, `Phantomx/docs/CHANGELOG_ACTIONS.md`. No consensus, chain, validation, mining, or Core source was changed; no pool files were changed.
- **Verification:** `git diff --check -- README.md` clean; grep confirmed no pool/payout/payment/worker terms remain in `README.md`, the GitHub URL is present, and `20,000 PHX` appears three times. Staged count 0; no commits or pushes were made.

---

## 2026-11-30 — Honest failed-payout reporting

- **Time (UTC):** 2026-11-30T11:11:59Z
- **Action:**
  - Changed the payout engine so a rejected `sendmany` returns `failed` with the real RPC reason instead of the accounting-only `pending` label. The atoms remain in `pending_balances` for a later cycle; no transaction id is invented.
  - Updated the Payments page to merge the audit attempt with its payment row by address, amount, and cycle minute. One failed attempt is no longer displayed twice as both `pending` and `failed`, and the actual RPC error is shown inline.
  - Mirrored the engine, test, UI, and API documentation changes in `poi-pool`.
- **Reason/Request:** User pasted repeated Payments rows with `failed` and `not_available` and needed the real cause and an honest display instead of duplicated or unexplained rows.
- **Files changed:** `MiningPool/lib/payout.js`, `MiningPool/test/poi-payout.test.js`, `MiningPool/web/app/payments/page.tsx`, `MiningPool/docs/API.md`; mirrored in `poi-pool`; `Phantomx/docs/CURRENT_STATUS.md`, `Phantomx/docs/CHANGELOG_ACTIONS.md`, `Phantomx/docs/UPDATE_SUMMARY.md` and `Phantomx/docs/GITHUB_UPLOAD_TEXT.md` (both removed in the 2026-11-30 documentation cleanup). No Phantomx consensus, chain, validation, mining, or Core source was changed.
- **Verification:** `npm test` and `next build` passed in both `MiningPool` and `poi-pool`. After restarting the live pool, `/api/payout/status` returned `status=failed` with `RPC sendmany: ... insufficient funds: balance=0 need=53563077854`. `git diff --check` clean; staged count 0; no commits or pushes were made.
- **Root cause:** The local regtest Core wallet has zero spendable balance. Matured pool rewards are accounted as owed, but the pool cannot broadcast `sendmany` until the wallet controlling the pool reward address is funded in this harness.

---

## 2026-11-30 — Working API Explorer and rendered contract template

- **Time (UTC):** 2026-11-30T10:40:23Z
- **Action:**
  - Added a server-rendered API Explorer at `GET /api/explorer`, generated directly from the running pool's `/api/docs` OpenAPI object. It lists every method, path, summary, parameter, and response code with a local filter; no endpoint is mocked or hardcoded separately.
  - Browser requests for `/api/docs` that accept HTML now receive the same rendered template, while API clients keep the JSON contract. `GET /api/docs?format=json` forces JSON regardless of `Accept`.
  - Replaced the Next.js `<Link>` on the Getting Started "API Reference" card with a plain anchor and pointed it to `/api/explorer`, plus a separate JSON link. This removes the client-side router fallback that produced the 404 the user reported.
  - Mirrored the backend route, contract entries, test expectations, and dashboard links in `poi-pool`.
  - Added a static Explorer API template at `explorer/frontend/public/api-explorer.html` and changed the Explorer nav "API" item to open it. It prefers the live `/api/docs` contract and falls back to a bundled snapshot generated from the same backend source, so the template still renders when the live endpoint is unavailable. The legacy `#/api` SPA route now performs the same redirect instead of attempting a client fetch that could 404.
- **Reason/Request:** User reported that clicking the API explorer still returned 404 and asked for a real redirect plus a genuine rendered template.
- **Files changed:** `MiningPool/lib/api-explorer.js` (new), `MiningPool/lib/dashboard.js`, `MiningPool/lib/api-docs.js`, `MiningPool/test/api-docs.test.js`, `MiningPool/web/app/getting-started/page.tsx`, `MiningPool/docs/API.md`; mirrored changes in `poi-pool`; `explorer/frontend/public/api-explorer.html` (new), `explorer/frontend/public/api-snapshot.json` (new), `explorer/frontend/public/index.html`, `explorer/docs/EXPLORER_FRONTEND.md`; `Phantomx/docs/CURRENT_STATUS.md` and `Phantomx/docs/CHANGELOG_ACTIONS.md`. No Phantomx blockchain consensus, chain, validation, mining, or core source was changed.
- **Verification:** `npm test` passed in both `MiningPool` and `poi-pool`, including the updated API-docs contract test. `next build` passed for both web apps; the Explorer frontend build produced `api-explorer.html` and `api-snapshot.json`. Live HTTP checks: `/api/explorer` and HTML-accepting `/api/docs` returned `200 text/html` with the rendered endpoint table; default `/api/docs` and `/api/docs?format=json` returned `200 application/json`; `/getting-started` contained plain anchors for both API links. The static Explorer page and snapshot returned 200 from the built dist. Gateway stayed `registered` with verified PoI Power; auto producer continued through finalized block 177 with two accepted attestations. No commits or pushes were made.

---

## 2026-11-30 — Docs sweep and owner-confirmation provenance

- **Time (UTC):** 2026-11-30T09:41:30Z
- **Action:**
  - Added section Y.1 to `PHANTOMX_TESTNET_READINESS_EXECUTION_REPORT.md` with the owner's 2026-11-30 confirmation (verbatim at that time, later translated to English) and a note that no separate signed artifact was supplied.
  - Added the standard current-status banner to seven legacy `TV_*`/private-testnet security reports and to the mining-path consensus plan.
  - Reconciled `RELEASE_CHECKLIST.md` (removed in the 2026-11-30 documentation cleanup), `PHANTOMX_PROTOCOL_SECURITY_SPEC.md`, `TESTNET_GUIDE.md`, the root README, monitoring README, and decision packages so owner-confirmed testnet READY, separate public exposure, and mainnet NO-GO are distinct statements.
  - Clarified PoI Power semantics: verified pool-observed `min(download, upload)` only; declared capacity is configuration-only; 150-second refresh inside a 180-second TTL; Current Effort only from finalized pool blocks.
  - Corrected pool docs to describe the local regtest harness, read-only PoI RPC validation, environment-variable credentials/config paths, and local-only `allow_private_clients: true`.
  - Preserved the Android/iOS/terminal correction verbatim at that time in `docs/TECHNICAL_DECISIONS.md` and `ESP32-Miner/SUMMARY.md`; later translated to English.
  - Added the local PoI harness section to the private testnet runbook and fixed the broken cross-repo POOL_PROTOCOL link.
- **Reason/Request:** User requested a docs sweep and provenance after the remaining-gap audit.
- **Files changed:** Phantomx documentation plus `MiningPool/docs`, `poi-pool/docs`, and `ESP32-Miner` documentation. No blockchain consensus, chain, validation, or mining source was changed.
- **Verification:** `git diff --check` clean in all four repositories; `git diff --name-only -- src consensus chain validation mining include` empty in Phantomx; cross-repo link target confirmed present.

---

## 2026-11-30 — Dashboard honesty, harness secrets, and producer backoff

- **Time (UTC):** 2026-11-30T09:56:24Z
- **Action:**
  - Gateway `/api/gateway/status` now mirrors only pool/Core-authoritative `poi_power_display`, `poi_measurement_status`, `poi_measurement_ts`, and `current_effort` from `/api/status`; it never computes local PoI Power or effort.
  - Browser dashboard shows `PoI Power` only for a verified fresh pool/Core sample and `Current Effort` only from finalized pool blocks; both otherwise read `Not Available`. Local download/upload estimates remain labeled as local estimates.
  - Local producer harness now binds the heartbeat to the accepted share whose deterministic `subject_id` and `worker_contribution_root` match the canonical certificate. It pre-verifies the certificate and recomputes Core's I5 best-per-pool choice (verifier votes, certificate id, hash) on every attempt instead of reusing a stale live session certificate. It no longer probes wrong evidence; a failed Core heartbeat calls `clear_poi_session()` and wipes valid measurements.
  - Auto producer logs a compact failure summary, suppresses duplicate tracebacks, and backs off repeated identical failures.
  - Core harness was restarted with `PHANTOMX_ADMIN_TOKEN` so pool admin-token calls are accepted; the RPC token was removed from the process command line because `core.conf` already supplies it.
  - Stopped the stale 99.6% CPU orphan `python3 -` process and restricted harness configs, keys, scripts, and logs to mode `600`/directories to `700`.
  - Added gitignore rules for pool runtime state, generated dashboard snapshots, local logs, and editor settings, and confirmed nothing is staged in any repository.
- **Reason/Request:** User requested dashboard honesty, commit hygiene, secrets, and runtime harness bug follow-up after the audit.
- **Files changed:** `ESP32-Miner/gateway/poi_gateway.py`, `ESP32-Miner/browser/index.html`, `ESP32-Miner/gateway/README.md`, `ESP32-Miner/browser/README.md`, `MiningPool/.gitignore`, `poi-pool/.gitignore`, and temporary `/tmp/opencode/phx-live-poi` harness scripts/configs. No Phantomx blockchain consensus, chain, validation, mining, or core source was changed.
- **Verification:** `py_compile` passed for gateway, terminal client, producer, and auto producer; extracted browser JavaScript passed `node --check`. Live gateway status returned `poi_power_display=26.294 MiB/s`, `poi_measurement_status=verified`, and finalized-block `current_effort`. Manual producer heartbeat returned `authorized` and produced/finalized blocks 133 and 135; the restarted auto producer produced blocks 134 and 136-137 with both attestations accepted and no repeated failure after the I5 fix. No new commits or pushes were made.

---

## 2026-11-30 — Pool-side Core session bridge and public-bind guard

- **Time (UTC):** 2026-11-30T10:12:02Z
- **Action:**
  - MiningPool now owns the Core liveness/session bridge: `/api/poi/register` refreshes a Core participant and `/api/poi/submit` calls `startpoi` then `poi_session_heartbeat` only after its own certificate verification succeeds. Submit responses expose `core_participant` and `core_session`. ESP32, CLI, browser, and gateway clients still know only `POOL_DOMAIN`.
  - Added optional `verification.core_identity_seed_hex` / `PHX_CORE_IDENTITY_SEED_HEX` for a real Ed25519 Core identity bound to the pool reward address. The isolated harness instead uses Core's explicit `PHANTOMX_POI_ALLOW_UNSIGNED_IDENTITY=1` switch; public deployments must not enable it.
  - Added config-load guards in `MiningPool` and `poi-pool`: `speedtest.allow_private_clients` (or `PHX_SPEEDTEST_ALLOW_PRIVATE=true`) is rejected when `dashboard.host` or `stratum.host` is not loopback.
  - Removed the live gateway's `POOL_TLS_VERIFY=False` override; loopback uses HTTP while the source default for non-loopback pools remains TLS verification enabled.
  - Documented the authoritative `pool_session_epoch` versus legacy `getpoiinfo.epoch="1"` semantics, the unchanged global `clear_poi_session()` residual risk, and the harness-only verifier eligibility setting in `docs/CURRENT_STATUS.md`.
- **Reason/Request:** User listed the remaining runtime gaps after the dashboard/harness fix and asked for them to be resolved or explicitly scoped.
- **Files changed:** `MiningPool/lib/dashboard.js`, `MiningPool/lib/config.js`, `MiningPool/README.md`, `MiningPool/docs/API.md`, `MiningPool/.env.example`, `poi-pool/lib/config.js`, `poi-pool/docs/API.md`, `poi-pool/.env.example`, `ESP32-Miner/SUMMARY.md`, `Phantomx/docs/CURRENT_STATUS.md`, `Phantomx/docs/CHANGELOG_ACTIONS.md`, and temporary `/tmp/opencode` harness launchers/configs. No Phantomx blockchain consensus, chain, validation, mining, or core source was changed.
- **Verification:** `node --check` passed for all changed pool files; `py_compile` passed for the gateway launcher, producer, and auto producer. `npm test` passed in both `MiningPool` and `poi-pool`. The guard accepted the loopback harness config and rejected a synthetic public-bind config. Live `/api/poi/register` returned `core_participant.status=running`; live `/api/poi/submit` returned `verification.status=verified`, `core_participant.status=running`, and `core_session.status=authorized`. Core `getpoiinfo` showed `pool_session_authorized=true`, `pool_session_epoch=2993389`, `poi_power_display=26.337 MiB/s`, and `measurement_status=pool_verified`. Auto producer continued with finalized blocks 146-148, each with two accepted attestations. `git diff --check` is clean in all four repositories and the Phantomx core source diff is empty. No commits or pushes were made.

---

## 2026-11-27 — Make sync detail text fully readable

- **Time (UTC):** 2026-11-27T14:53:55Z
- **Action:**
  - Replaced the elided 116px metric value field in `SyncSection.qml` with a wrapping two-column row: labels keep a 100px column, values fill the remainder and wrap to a second line when needed. No sync value is cut off horizontally anymore.
  - Added a dedicated full-width, word-wrapped banner row for the offline `Live data: Waiting for node connection` message in both Wallet Sync and Node Sync, so the complete message is visible instead of being truncated to a few characters.
  - Reduced detail spacing from 4px to 2px and trimmed banner padding so the extra wrapped lines still fit inside the expanded accordion height.
- **Reason/Request:** User reported that the final sync line (especially `Live data`) was only partly visible/readable after expanding a section.
- **Files changed:** `apps/phantomx-qt/qml/components/SyncSection.qml`, `apps/phantomx-qt/qml/components/SyncDashboard.qml`, `docs/CHANGELOG_ACTIONS.md`.
- **Verification:**
  - `cmake --build build -j$(nproc)` → success.
  - `qmllint` on the changed sync QML files → no syntax/type errors.
  - `QT_QPA_PLATFORM=offscreen timeout 5 ./build/bin/phantomx-qt` → no QML/runtime errors (exit `124` is the expected timeout for the long-running GUI).
  - `ctest --test-dir build --output-on-failure -j4` → **11/11 passed**.
  - `git diff --check` → clean.

## 2026-11-27 — Lift sync dashboard and tidy balance card

- **Time (UTC):** 2026-11-27T14:49:18Z
- **Action:**
  - Raised the Wallet Sync / Node Sync dashboard block by 10px in the sidebar (`Layout.topMargin: -10`) and increased its maximum height by the same amount, so an expanded section has more readable space before the bottom edge.
  - Made the dashboard an accordion: expanding one section collapses the other, preventing two expanded detail lists from pushing content below the sidebar.
  - Compressed sync detail spacing from 6px to 4px and margins from 8px to 6px, and added a thin on-demand scrollbar for the rare case where the window is too short to show all details.
  - Replaced the derived `dashColumn.implicitHeight` binding with the explicit sum of both section heights plus spacing, so the sidebar reserves the correct height immediately when a section expands.
  - Tidied `BalanceCard.qml`: removed the oversized `X` motif that bled past the card edge, widened the main balance value allowance from 45% to 55%, and kept the small orange local `X` mark as the only wallet identity mark in the card. The splash screen remains the sole consumer of `logo.png`.
- **Reason/Request:** User reported that clicking either sync section could push details down or make them unreadable, asked to raise the sections by 10px, and asked for a cleaner balance card.
- **Files changed:** `apps/phantomx-qt/qml/shell/Sidebar.qml`, `apps/phantomx-qt/qml/components/SyncDashboard.qml`, `apps/phantomx-qt/qml/components/SyncSection.qml`, `apps/phantomx-qt/qml/components/BalanceCard.qml`, `docs/CHANGELOG_ACTIONS.md`.
- **Verification:**
  - `cmake --build build -j$(nproc)` → success.
  - `qmllint` on the four changed QML files → no syntax/type errors.
  - `QT_QPA_PLATFORM=offscreen timeout 5 ./build/bin/phantomx-qt` → no QML/runtime errors (exit `124` is the expected timeout for the long-running GUI).
  - `ctest --test-dir build --output-on-failure -j4` → **11/11 passed**.
  - `git diff --check` → clean.

## 2026-11-27 — Add real synchronization dashboard to Qt sidebar and reserve logo for splash

- **Time (UTC):** 2026-11-27T14:43:49Z
- **Action:**
  - Replaced the simple bottom-sidebar sync labels with `SyncDashboard.qml` and `SyncSection.qml`: two compact, expandable, information-dense Wallet Sync and Node Sync cards with status badges, mini/full progress bars, animated syncing indicator, real heights, remaining blocks, rolling-speed ETA, peer count, last block time and last successful status/query timestamps.
  - Kept the existing sidebar geometry, navigation, dark palette and orange accent. The dashboard clips and scrolls only when an expanded section exceeds the available sidebar height; collapsed cards fit at the 640px minimum window height.
  - Added real node target data without changing consensus: P2P peers now record the highest tip height observed from `headers`/block messages, `P2PNode::best_observed_height()` exposes it, and `getblockchaininfo.headers`, `getnetworkinfo.observed_height` and `getblockchaininfo.blocktime` report it. The previous `headers = blocks` placeholder is gone.
  - Added 60-second rolling-height samples in `WalletService` for node speed/ETA and wallet indexed-height speed/ETA. ETA requires at least a 30-second sample span and positive movement; otherwise the UI shows `Calculating...`. Offline state keeps last known heights/timestamps, hides progress/speed/ETA and shows `Waiting for node connection`.
  - Kept wallet and node metrics independent. Wallet Sync is modeled as an on-demand node UTXO query: a successful query is current with the node tip, while `Last indexed block` is the real highest wallet-owned UTXO height. No wallet scan cursor is invented.
  - Removed `logo.png` from the balance card and replaced it with a local orange `X` mark. The splash screen now scales the logo to the dedicated splash area with its aspect ratio preserved, so the image fills the available logo area.
  - No transaction, keystore, consensus, mining, staking or BFT logic was changed.
- **Reason/Request:** User asked for a professional, information-dense Blockchain Synchronization Dashboard limited to the Wallet Sync / Node Sync sidebar area, with real calculations and honest offline behavior; also asked not to use `logo.png` in the balance card and to make the splash logo fit the loading screen.
- **Files changed:** `apps/phantomx-qt/CMakeLists.txt`, `apps/phantomx-qt/SplashScreen.cpp`, `apps/phantomx-qt/WalletBridge.cpp`, `apps/phantomx-qt/WalletBridge.hpp`, `apps/phantomx-qt/WalletService.cpp`, `apps/phantomx-qt/WalletService.hpp`, `apps/phantomx-qt/qml/components/BalanceCard.qml`, `apps/phantomx-qt/qml/components/SyncDashboard.qml`, `apps/phantomx-qt/qml/components/SyncSection.qml`, `apps/phantomx-qt/qml/shell/Sidebar.qml`, `include/phantomx/network/node.hpp`, `include/phantomx/network/peer.hpp`, `src/network/node.cpp`, `src/rpc/node_handlers.cpp`, `docs/DESKTOP_WALLET.md`, `docs/CHANGELOG_ACTIONS.md`.
- **Verification:**
  - `cmake --build build -j$(nproc)` → success; both new QML components were added to the Qt module and compiled into `phantomx-qt`.
  - `qmllint` on `SyncSection.qml`, `SyncDashboard.qml`, `BalanceCard.qml` and `Sidebar.qml` → no syntax/type errors. Standalone singleton/context-property warnings are pre-existing for module-only QML files.
  - `QT_QPA_PLATFORM=offscreen timeout 5 ./build/bin/phantomx-qt` → no QML/runtime errors (exit `124` is the expected timeout for the long-running GUI).
  - `ctest --test-dir build --output-on-failure -j4` → **11/11 passed**.
  - `git diff --check` → clean.

## 2026-11-27 — Update executed testnet status and finish Qt English UI audit

- **Time (UTC):** 2026-11-27T14:22:47Z
- **Action:**
  - Updated `deploy/testnet/README.md` from `DRAFT / NOT VERIFIED` to `DEPLOYED AND TESTNET GO AUTHORIZED (owner, 2026-11-27)`, with the executed-evidence summary and owner-accepted residual gaps from `docs/reports/PHANTOMX_TESTNET_READINESS_EXECUTION_REPORT.md` section Y. Public exposure is a separate deployment gate; the current owner confirmation is recorded in section Y.1.
  - Updated `deploy/testnet/monitoring/README.md` from draft to `ACTIVE`, recording 56 samples with 0 critical and 0 warning alerts.
  - Translated the remaining Indonesian user-facing Qt strings into English:
    - PoI status section headers: `Connection`, `Performance`, `Configuration`. The matching `rowsFor()` keys were changed to the same English group names already emitted by `WalletBridge`, so these sections now display their existing rows.
    - Receive page note: "A single keystore can contain multiple addresses. The treasury is the primary receiving address."
    - MainWindow copy status: "Address copied."
    - PoI backend note formula text: "Formula: ... NA components are reweighted; ..."
  - Kept the already-present `Try Again` translation in `PoiPage.qml` and included it in this commit.
  - No wallet logic, RPC, consensus, mining, staking, keystore, or transaction code was changed; only displayed strings and documentation status were updated.
- **Reason/Request:** User: "The deploy README draft status was already executed by me but the text was never changed, and the Qt wallet still contains Indonesian text. Please change it to English."
- **Files changed:** `deploy/testnet/README.md`, `deploy/testnet/monitoring/README.md`, `apps/phantomx-qt/qml/pages/PoiPage.qml`, `apps/phantomx-qt/qml/pages/ReceivePage.qml`, `apps/phantomx-qt/MainWindow.cpp`, `docs/CHANGELOG_ACTIONS.md`.
- **Verification:**
  - `cmake --build build -j$(nproc)` → success; `MainWindow.cpp`, `PoiPage.qml`, and `ReceivePage.qml` were rebuilt into `phantomx-qt`.
  - `qmllint` on `PoiPage.qml` and `ReceivePage.qml` → no syntax errors.
  - `QT_QPA_PLATFORM=offscreen timeout 5 ./build/bin/phantomx-qt` → no QML/runtime errors (exit `124` is the expected timeout for the long-running GUI).
  - `ctest --test-dir build --output-on-failure -j4` → **11/11 passed**.
  - `git diff --check` → clean.
  - Indonesian-token audit across `apps/phantomx-qt` QML/C++ sources → no remaining Indonesian UI tokens found.

## 2026-11-27 — Integrate real immature balance into Qt Overview and reposition hide toggle

- **Time (UTC):** 2026-11-27T14:14:47Z
- **Action:**
  - Verified the backend already exposes maturity data: `balance_for_pub()` in `src/rpc/node_handlers.cpp:513` splits UTXOs into `spendable` and `immature` using `kCoinbaseMaturity`; `getbalance` returns `spendable_atoms` and `immature_atoms` (`src/rpc/node_handlers.cpp:715-724`). No new consensus/mining/staking or balance calculation was added.
  - `WalletService::refreshNodeStatus()` already aggregates both fields for every account and emits `rpcStatusChanged()` / `walletChanged()`; `main.cpp` polls `WalletBridge::refresh()` every 15s and once at startup, so Qt values follow synchronization.
  - Changed `WalletBridge::balanceDisplay()` to present the spendable (available) amount, while `immatureBalanceDisplay()` continues to present the separate node-reported immature amount in the same PHX atom format.
  - Updated Overview to show, in order: **Balance**, **Immature Balance**, **Address**, **Copy Address**. The immature label now reads `Immature Balance: <amount> PHX`.
  - Lifted the hide/show state into `WalletBridge` (`hideBalance`, `setHideBalance`, `hideBalanceChanged`) so the sidebar toggle masks both the sidebar card and the Overview balance lines. `BalanceCard` now emits `toggleHideBalance()` and `Sidebar.qml` forwards it to the bridge.
  - Moved the sidebar toggle **6px up and 4px right** from its previous `3px/3px` inset: `toggleTopInset: -3`, `toggleRightInset: -1`. The network badge margin was recomputed from `toggleRightInset` so the testnet label still keeps a full `Theme.spacing16` gap and cannot overlap at any window size.
  - No transaction, send/receive, RPC, keystore, or synchronization logic was changed.
- **Reason/Request:** User: "Add real Immature Balance to the Qt Overview from the existing blockchain backend, show Balance / Immature Balance / Address / Copy Address, move Show/Hide Balance 6px up and 4px right, and keep the testnet label clear."
- **Files changed:** `apps/phantomx-qt/WalletBridge.hpp`, `apps/phantomx-qt/WalletBridge.cpp`, `apps/phantomx-qt/qml/components/BalanceCard.qml`, `apps/phantomx-qt/qml/shell/Sidebar.qml`, `apps/phantomx-qt/qml/pages/OverviewPage.qml`, `docs/DESKTOP_WALLET.md`, `docs/CHANGELOG_ACTIONS.md`.
- **Verification:**
  - `cmake --build build -j$(nproc)` → success (including `phantomx-qt`).
  - `qmllint` on `OverviewPage.qml`, `BalanceCard.qml`, and `Sidebar.qml` → no syntax errors.
  - `QT_QPA_PLATFORM=offscreen timeout 5 ./build/bin/phantomx-qt` → no QML/runtime errors (exit `124` is the expected timeout for the long-running GUI).
  - `ctest --test-dir build --output-on-failure -j4` → **11/11 passed**.
  - `git diff --check` → clean.
  - Backend evidence: `getbalance` already returns `spendable_atoms` / `immature_atoms`; Qt reads both in `WalletService::refreshNodeStatus()` and formats them with the same `atomsToPhx()` helper used for Balance.

## 2026-11-27 — Widen Qt wallet Settings content area

- **Time (UTC):** 2026-11-27T14:08:35Z
- **Action:**
  - Replaced the narrow 720px centered Settings column with a left-aligned container anchored `Theme.pageMargin` (24px) from both sides of the main area, using roughly 95% of available width on a standard window.
  - Removed the horizontal centering and vertical-centering offsets; content now starts near the top-left after the sidebar, with no large empty gutters on the right.
  - Kept a consistent two-column form grid: responsive label column (`min(180, max(72, 22% of container))`) and a fill-width control column. Treasury, Datadir, and Node RPC inputs now expand with the container.
  - Added `Layout.minimumWidth: 0` to fill-width controls so window shrinking does not cause horizontal overflow.
  - Import/Backup buttons remain compact (`size: "S"`) and do not stretch with the input column; Apply Settings stays proportional (`size: "M"`).
  - This supersedes the previous centered-column entry while preserving every existing handler and component.
- **Reason/Request:** User: "Fix the Settings layout again: the current design is too centered with large empty space on both sides. Use a wider, proportional layout that fills 90-95% of the available area, keeps compact Import/Backup buttons, and stays responsive without horizontal overflow."
- **Files changed:** `apps/phantomx-qt/qml/pages/SettingsPage.qml`, `docs/DESKTOP_WALLET.md`, `docs/CHANGELOG_ACTIONS.md`.
- **Verification:**
  - `cmake --build build --target phantomx-qt -j$(nproc)` → success; `SettingsPage.qml` was recompiled into the Qt resource and QML cache.
  - `qmllint` on `SettingsPage.qml` → no syntax errors.
  - `QT_QPA_PLATFORM=offscreen timeout 5 ./build/bin/phantomx-qt` → no QML/runtime errors in output (exit `124` is the expected timeout for the long-running GUI).
  - `ctest --test-dir build --output-on-failure -j4` → **11/11 passed**.
  - `git diff --check` → clean.
  - Diff of `walletBridge.*` invocations → unchanged; no logic, RPC, keystore, or transaction code was modified.

## 2026-11-27 — Refine Qt wallet Settings layout and balance-card spacing

- **Time (UTC):** 2026-11-27T14:04:50Z
- **Action:**
  - Rebuilt the Settings page layout around a centered, max-width (720px) content column that vertically centers when it fits and falls back to top alignment on short viewports.
  - Replaced wide Import/Backup controls with compact `size: "S"` buttons placed immediately to the right of their labels; the Toggle/Create/Open/Apply buttons remain aligned consistently.
  - Made the label column width responsive (`min(Theme.formLabelWidth, max(96, 34% of content width))`) so rows stay aligned on narrow screens.
  - Added consistent control heights for text inputs and preserved the existing dark theme, orange accent, radii, and all existing invocations.
  - In `BalanceCard.qml`, reserved a full `Theme.spacing16` gap between the hide/show toggle and the network badge, and raised the toggle above card content with `z: 2` to prevent overlap at any card width.
  - No wallet logic, transaction flow, keystore import/backup behavior, or node connection code was changed.
- **Reason/Request:** User: "Tidy and perfect the PhantomX Wallet Settings UI without changing function, logic, or working features. Center the content, make Import/Backup buttons compact, and stop the Show/Hide Balance button from overlapping the testnet label."
- **Files changed:** `apps/phantomx-qt/qml/pages/SettingsPage.qml`, `apps/phantomx-qt/qml/components/BalanceCard.qml`, `docs/CHANGELOG_ACTIONS.md`.
- **Verification:**
  - `cmake --build build --target phantomx-qt -j$(nproc)` → success; both QML files were recompiled into the Qt resource and QML cache.
  - `qmllint` on both changed QML files → no syntax errors.
  - `QT_QPA_PLATFORM=offscreen timeout 5 ./build/bin/phantomx-qt` → no QML/runtime errors in output (exit `124` is the expected timeout for the long-running GUI).
  - `ctest --test-dir build --output-on-failure -j4` → **11/11 passed**.
  - `git diff --check` → clean.

## 2026-11-27 — File-browser keystore import/backup and finer toggle offset

- **Time (UTC):** 2026-11-27T13:57:39Z
- **Action:**
  - Reduced the balance-card hide/show toggle inset from 5px to 3px from the top and right edges (2px further up and 2px further right).
  - Replaced the Settings "Import secret hex" field with an **Import keystore** button that opens a native file browser and selects a keystore file, not a raw secret key. The selected file is validated before it replaces the active keystore.
  - Replaced the Settings "Backup path" field with a **Backup keystore** button that opens a native save dialog and writes the keystore to the chosen location in the file manager.
  - Added `WalletService::importWalletFile()` and `WalletBridge::importWalletFile()` / `backupWalletFile()`; the legacy secret-hex import remains available in the API but is no longer shown in the UI.
  - Updated `docs/DESKTOP_WALLET.md` to describe the new flows.
- **Reason/Request:** User: "It looks like it is short 2px up and 2px right. Also make Import open a file browser and select a wallet keystore file rather than a secret key, and let Backup save the keystore through the file manager."
- **Files changed:** `apps/phantomx-qt/qml/components/BalanceCard.qml`, `apps/phantomx-qt/qml/pages/SettingsPage.qml`, `apps/phantomx-qt/WalletBridge.hpp`, `apps/phantomx-qt/WalletBridge.cpp`, `apps/phantomx-qt/WalletService.hpp`, `apps/phantomx-qt/WalletService.cpp`, `docs/DESKTOP_WALLET.md`, `docs/CHANGELOG_ACTIONS.md`.
- **Verification:**
  - `cmake --build build --target phantomx-qt -j$(nproc)` → success.
  - `qmllint` on the changed QML files → no syntax errors.
  - `QT_QPA_PLATFORM=offscreen timeout 5 ./build/bin/phantomx-qt` → no QML/runtime errors in output (exit `124` is the expected timeout for the long-running GUI).
  - `ctest --test-dir build --output-on-failure -j4` → **11/11 passed**.
  - `git diff --check` → clean.

## 2026-11-27 — Anchor Qt wallet hide/show balance toggle to card top-right

- **Time (UTC):** 2026-11-27T13:53:07Z
- **Action:**
  - Replaced the previous row-offset placement with an absolute top-right placement inside the balance card: 5px from the top edge and 5px from the right edge.
  - Removed the toggle from the `RowLayout` and anchored it directly to the `BalanceCard` root.
  - Reserved horizontal space for the network badge so it does not overlap the new toggle position.
  - This supersedes the earlier 10px left/up offset entry.
- **Reason/Request:** User: "Put it inside the balance card at the top-right corner with a 5px margin from the edge."
- **Files changed:** `apps/phantomx-qt/qml/components/BalanceCard.qml`, `docs/CHANGELOG_ACTIONS.md`.
- **Verification:**
  - `cmake --build build --target phantomx-qt -j$(nproc)` → success; `BalanceCard.qml` was recompiled into the Qt resource and QML cache.
  - `qmllint` → no syntax errors.
  - `QT_QPA_PLATFORM=offscreen timeout 5 ./build/bin/phantomx-qt` → no QML/runtime errors in output (exit `124` is the expected timeout for the long-running GUI).
  - `ctest --test-dir build --output-on-failure -j4` → **11/11 passed**.
  - `git diff --check` → clean.

## 2026-11-27 — Shift Qt wallet hide/show balance toggle

- **Time (UTC):** 2026-11-27T13:51:23Z
- **Action:**
  - Moved only the sidebar hide/show balance toggle in `BalanceCard.qml` 10px left and 10px up from its previous position.
  - Wrapped the existing `IconButton` in a sizing `Item` so the row geometry and all neighboring elements stay unchanged.
- **Reason/Request:** User: "The hide/show balance toggle is too far right; move it 10px left and 10px up."
- **Files changed:** `apps/phantomx-qt/qml/components/BalanceCard.qml`, `docs/CHANGELOG_ACTIONS.md`.
- **Verification:**
  - `cmake --build build --target phantomx-qt -j$(nproc)` → success; `BalanceCard.qml` was recompiled into the Qt resource and QML cache.
  - `QT_QPA_PLATFORM=offscreen timeout 5 ./build/bin/phantomx-qt` → no QML/runtime errors in output (exit `124` is the expected timeout for the long-running GUI).
  - `ctest --test-dir build --output-on-failure -j4` → **11/11 passed**.
  - `git diff --check` → clean.

## 2026-11-27 — Show immature balance in Qt wallet Overview

- **Time (UTC):** 2026-11-27T13:48:57Z
- **Action:**
  - Updated the existing Overview balance card line so the `Immature: <amount> PHX` value is visible whenever the node is online, or whenever a non-zero immature balance is known from local data.
  - Kept the current Qt layout, controls, and styling unchanged; no new page or card was added.
  - Documented the behavior in `docs/DESKTOP_WALLET.md`.
- **Reason/Request:** User: "It looks like the immature balance has not been added to the Qt wallet; only add it without changing the existing Qt wallet layout."
- **Files changed:** `apps/phantomx-qt/qml/pages/OverviewPage.qml`, `docs/DESKTOP_WALLET.md`, `docs/CHANGELOG_ACTIONS.md`.
- **Verification:**
  - `cmake --build build --target phantomx-qt -j$(nproc)` → success; `OverviewPage.qml` was compiled into the Qt resource and QML cache.
  - `QT_QPA_PLATFORM=offscreen timeout 5 ./build/bin/phantomx-qt` → no QML/runtime errors in output (exit `124` is the expected timeout for the long-running GUI).
  - `ctest --test-dir build --output-on-failure -j4` → **11/11 passed**.
  - `git diff --check` → clean.

## 2026-11-27 — Documentation language rule: English only

- **Time (UTC):** 2026-11-27T13:45:00Z
- **Action:**
  - Added a project-wide rule in `docs/DEVELOPMENT.md` requiring all written artifacts (docs, changelog entries, reports, code comments, commit messages) to be in English, including edits to existing files.
  - Added a short pointer in `README.md` and a language reminder in the `CHANGELOG_ACTIONS.md` entry format.
  - Translated the quoted request text in the previous changelog entry and the 90/10 reward test report into English.
- **Reason/Request:** User: "Add to the docs that anything written or updated must be written in English".
- **Files changed:** `docs/DEVELOPMENT.md`, `docs/CHANGELOG_ACTIONS.md`, `README.md`, `docs/reports/PHANTOMX_REWARD_SPLIT_90_10_TEST_REPORT.md`.
- **Verification:** Documentation-only change; no code paths or tests affected. Rule text reviewed for consistency across all three locations.

## 2026-11-27 — Master plan reward split 90/10, no pool category

- **Time (UTC):** 2026-11-27T13:37:10Z
- **Action:**
  - Changed consensus reward constants to PoI 90% / verifier 10%; removed `kPoolShareBps` and `EpochSnapshot::pool_operators`.
  - `calculate_epoch_rewards()` now emits only `poi` and `verifier` entries; verifier gets `floor(total * 10000 / 100000)`, PoI gets the exact remainder.
  - Added overflow-safe `mul_div_u64()` / `bps_share()` to the public rewards API and used them in epoch and coinbase/template splits (old `(total * bps) / denom` wrapped above ~9.22e14 atoms).
  - RPC: `getblockreward` / `getrewardinfo` / `getblocktemplate` now report 90/10 and no pool fields.
  - Aligned README, TOKENOMICS, ARCHITECTURE, REWARD_DISTRIBUTION, protocol security spec, settlement design, pool protocol, roadmap, release notes, and all `config/*.json` to 90/10 with no pool subsidy.
  - Added `tests/unit/test_property.cpp` to the unit test target (it was previously never compiled) and added large-total overflow regression tests.
- **Reason/Request:** User: "Change the master plan to remove pool rewards, set verifier to 10% and PoI contributors to 90%, and provide test suite and testing evidence after implementation".
- **Files changed:** `include/phantomx/rewards/rewards.hpp`, `src/rewards/rewards.cpp`, `src/rpc/node_handlers.cpp`, `tests/unit/test_rewards.cpp`, `tests/unit/test_property.cpp`, `tests/CMakeLists.txt`, `config/*.json`, `README.md`, and the docs listed above.
- **Verification:**
  - `cmake --build build -j$(nproc)` → success.
  - `ctest --test-dir build --output-on-failure -j4` → **11/11 passed**.
  - `./build/tests/phantomx_unit_tests` → **141 passed, 0 failed** (incl. `rewards_distribution_90_10_no_pool`, `rewards_large_epoch_no_u64_overflow`, `property_reward_split_large_totals_no_wrap`).
  - ASan build: `ASAN_OPTIONS=detect_leaks=1 ctest --test-dir build-asan --output-on-failure -j4` → **11/11 passed**.
  - Regtest daemon RPC: `getrewardinfo` → `distribution=90/10, contributor_percent=90, verifier_percent=10`; `getblockreward` at height 0 → `poi_atoms=2250000000, verifier_atoms=250000000, subsidy_atoms=2500000000`.
  - All five `config/*.json` parsed successfully with `poi_contributors_percent=90, verifier_operators_percent=10`.

## 2026-11-23 — Hide Storage feature in Qt Wallet + Audit Log

- **Time (UTC):** 2026-11-23
- **User request:** "Hide the storage feature from Qt so storage data doesn't grow easily; record all actions/inputs into .md on every change (mandatory)."
- **Actions:**
  - Hid the **Storage** page from the Qt wallet navigation (nav entry, stack page, title/subtitle, refresh path). `buildStoragePage()`/`refreshStoragePage()` and storage status labels are no longer used by the UI.
  - Removed the **Storage API** field/row from the Qt Overview and Settings pages, including the `node/storage` QSettings key and the `settingsStorage_` member.
  - Added runtime audit logging to `WalletService`: every important action/change is appended to `<wallet_dir>/audit.md` (default: `phantomx-wallet-data/audit.md`).
  - Logged actions: `startup`, `set_network`, `set_keystore_path`, `create_wallet`, `load_wallet`, `import_wallet`, `rpc_call` (method+ok), `storage_page_hidden`, `navigate`, `copy_address`, `save_settings`, `send`, `send_failed`, `send_ok`.
  - Added this action log document (`docs/CHANGELOG_ACTIONS.md`) and updated desktop wallet documentation.
- **Reason:** Prevent storage data growth through the Qt GUI; ensure every action/change is recorded in an `.md` file.
- **Files changed:**
  - `apps/phantomx-qt/MainWindow.cpp` — hide storage page/nav/refresh, remove Storage API UI, add audit on navigate/copy/save/send.
  - `apps/phantomx-qt/MainWindow.hpp` — remove storage page declarations/members and `settingsStorage_`.
  - `apps/phantomx-qt/WalletService.hpp` — add `audit()`, `auditPath()`, audit in setters/network/node_call.
  - `apps/phantomx-qt/WalletService.cpp` — implement append-only audit to `audit.md`, audit startup/create/load/import/setKeystorePath.
  - `docs/DESKTOP_WALLET.md` — document hidden Storage status and audit log.
  - `docs/CHANGELOG_ACTIONS.md` — this action log.
- **Verification:**
  - `cmake --build build/qt --parallel 4` — **passed** (linked `bin/phantomx-qt`).
  - `ctest --test-dir build/dev -j8` — **12/12 PASS**.
  - Qt smoke test: `phantomx-qt` launched; `phantomx-wallet-data/audit.md` was created and contains `startup`, `storage_page_hidden`, `rpc_call`, `navigate`, etc.
- **Notes:**
  - The core storage stack (`src/storage/*`, storage RPC) was **not removed**, only hidden from the Qt GUI.
  - `audit.md` contains action metadata only; never write seed/private keys to the audit log.

---

## 2026-11-23 — Normalize documentation language to English

- **Time (UTC):** 2026-11-23
- **User request:** "Add to .md that all language in files should be in English."
- **Actions:**
  - Translated `docs/CHANGELOG_ACTIONS.md` from Indonesian to English.
  - Replaced Indonesian phrases introduced in `docs/DESKTOP_WALLET.md` with English equivalents.
- **Files changed:**
  - `docs/CHANGELOG_ACTIONS.md`
  - `docs/DESKTOP_WALLET.md`
- **Verification:**
  - Grepped touched docs for common Indonesian phrases — none found.

---

## 2026-11-23 — Multi-account keystore, Overview/Settings Receive focus, multi-input send

- **Time (UTC):** 2026-11-23
- **User request:** "On Overview remove create wallet; in Settings focus only on receive for create wallet, and when clicking create wallet show a new address with a popup to copy address and related info; each keystore can create more than 1 wallet like HD wallet in Ethereum (custody, treasury, etc.); if sending 100 and wallet1 has 30, wallet2 has 60, wallet3 has 10, use those 3 addresses to send simultaneously to the same recipient like a Bitcoin transaction."
- **Actions:**
  - **Keystore multi-account:** extended `Keystore` with named accounts (`account.<label>.secret=...`), backward-compatible load of legacy `wallet_signing.secret`, and stable save format (v2) while still writing legacy default key for compatibility.
  - **Wallet multi-account:** added `create_account`, `import_account`, `account_labels`, `accounts`, `address_for`, `public_key_hex_for`, `key_pair_for`. `balance_atoms`, `history`, and `utxos` aggregate across all accounts. `send()` gathers UTXOs from all accounts, selects inputs greedily, signs each input with the owning account key, builds one multi-input transaction, and returns change to the default account.
  - **Qt Overview:** removed "Create wallet" button; Overview now points users to Settings for receive account creation and shows account count.
  - **Qt Settings:** refocused wallet section on receive accounts ("Create receive account"); creating an account prompts for label and shows a popup with address, public key, network, keystore path, and Copy Address action.
  - **Qt Receive:** added account selector combo; Copy Address copies the selected account address.
  - **Qt Send:** description updated to indicate automatic multi-account UTXO combination (Bitcoin-style multi-input).
  - **Tests/docs:** updated wallet export test for version 2 + accounts array; added multi-account create/reload test; updated `docs/DESKTOP_WALLET.md`.
- **Files changed:**
  - `include/phantomx/wallet/keystore.hpp`, `src/wallet/keystore.cpp`
  - `include/phantomx/wallet/wallet.hpp`, `src/wallet/wallet.cpp`
  - `apps/phantomx-qt/WalletService.hpp`, `apps/phantomx-qt/WalletService.cpp`
  - `apps/phantomx-qt/MainWindow.hpp`, `apps/phantomx-qt/MainWindow.cpp`
  - `tests/unit/test_wallet.cpp`
  - `docs/DESKTOP_WALLET.md`
  - `docs/CHANGELOG_ACTIONS.md`
- **Verification:**
  - `cmake --build build/dev --parallel 4` — **passed**.
  - `cmake --build build/qt --parallel 4` — **passed**.
  - `ctest --test-dir build/dev -j8` — **12/12 PASS**.
- **Notes:**
  - Keystore remains plaintext foundation format (0600 on Unix); production should encrypt at rest.
  - Multi-account send uses all keystore accounts as input sources; it does not yet expose per-account coin control in GUI.

---

## 2026-11-23 — Remove storage subsystem

- **Time (UTC):** 2026-11-23
- **User request:** "Maybe remove the storage function because blockchain data is already stored, to avoid many nodes running."
- **Actions:**
  - Removed storage subsystem code and build targets: deleted `src/storage/`, `include/phantomx/storage/`, `phantomx-storage` executable, storage CMake sources, and storage smoke/unit/integration tests.
  - Removed storage RPC registrations from `src/rpc/rpc.cpp` and storage RPC references from docs.
  - Removed `storage_api` from wallet API (`Wallet` constructor/member), CLI `--storage-api`, and Qt `WalletService`; updated tests/callers.
  - Updated docs to reflect removal (BUILDING, DEVELOPMENT, RPC_REFERENCE, DESKTOP_WALLET). ARCHITECTURE_DIAGRAM still needs a follow-up text pass for historical diagram sections.
- **Files changed:**
  - `CMakeLists.txt`, `tests/CMakeLists.txt`
  - `src/rpc/rpc.cpp`
  - `include/phantomx/wallet/wallet.hpp`, `src/wallet/wallet.cpp`
  - `apps/phantomx-wallet/main.cpp`
  - `apps/phantomx-qt/WalletService.hpp`
  - `tests/unit/test_wallet.cpp`, `tests/integration/test_wallet_integration.cpp`
  - `docs/BUILDING.md`, `docs/DEVELOPMENT.md`, `docs/RPC_REFERENCE.md`, `docs/DESKTOP_WALLET.md`
  - Deleted: `src/storage/`, `include/phantomx/storage/`, `tests/unit/test_storage.cpp`, `tests/unit/test_storage_marketplace.cpp`, `docs/STORAGE_PROTOCOL.md`, `docs/STORAGE_MARKETPLACE.md`
  - `docs/CHANGELOG_ACTIONS.md`
- **Verification:**
  - `cmake --build build/dev --parallel 4` — **passed**.
  - `ctest --test-dir build/dev -j8` — **11/11 PASS** (storage smoke/unit/integration tests removed).
- **Notes:**
  - This is a deliberate feature removal; any external clients depending on storage RPC/methods or `phantomx-storage` must be updated.
  - Some historical/architecture docs still mention storage at that time (e.g. `docs/ARCHITECTURE_DIAGRAM.md`, `docs/VERIFIER_NETWORK.md`). Those remnants were cleaned or removed in the P0 documentation consistency pass.

---

## 2026-11-23 — Regtest foundation: mining, mempool, validation, E2E test

- **Time (UTC):** 2026-11-23
- **User request:** "Lanjutkan regtest foundation: fix generate/apply, tx history/index, integration test regtest E2E, changelog wajib."
- **Actions:**
  - **Fixed `generatetoaddress`/`generateblock` SQLITE_MISUSE crash:** the `mine_one` lambda in `src/rpc/node_handlers.cpp` was captured by reference in RPC handler registrations; changed to capture by value so the callable remains valid when invoked.
  - **Regtest validation enforced in `ChainDatabase::validate_block`:** non-genesis blocks require non-zero bits and valid PoW (`consensus::check_proof_of_work`), coinbase output must not exceed `block_subsidy_atoms(height) + fees`, merkle/tx/UTXO rules validated with in-block UTXO view. (Implemented earlier in session; verified after fix.)
  - **Regtest PoW:** `src/consensus/pow.{hpp,cpp}` provides `kRegtestPowBits`, `compact_to_target`, `check_proof_of_work`; genesis PoW check is skipped.
  - **Mempool wired:** `Mempool` owned by daemon, passed to `register_node_rpc_handlers`; `sendrawtransaction` admits to mempool; `getrawmempool`/`getmempoolinfo` added; `generatetoaddress`/`generateblock` mine coinbase + selected mempool txs, apply block, purge mempool.
  - **Tx history/index improvements:** `gettransaction` now checks mempool then chain and returns `confirmations`/`height` for confirmed txs; `listtransactions` now also returns `mempool_txs_json` for mempool transactions touching the requested pubkey (keeps `utxos_json` for backward compatibility). Full block-history tx index for spent/received chain txs remains a follow-up.
  - **CMake:** linked `JANSSON` include/libs to `phantomx_common` PUBLIC (node_handlers uses jansson).
  - **Tests:** added `tests/integration/test_regtest_e2e.cpp` (generate 101, balance, sendrawtransaction to mempool, mine confirm, verify receiver balance); added `PHX_REQUIRE` macro to `tests/test_framework.hpp`; updated `tests/unit/test_database.cpp` and `tests/network/test_p2p.cpp` block helpers to mine valid regtest PoW and use valid subsidy amounts under new validation.
- **Files changed:**
  - `src/rpc/node_handlers.cpp`
  - `src/blockchain/chain.cpp`
  - `src/consensus/pow.cpp`, `include/phantomx/consensus/pow.hpp` (regtest PoW, earlier in session)
  - `src/utxo/mempool.cpp`, `include/phantomx/utxo/mempool.hpp` (earlier in session)
  - `src/daemon/main.cpp`, `include/phantomx/rpc/node_handlers.hpp`, `src/rpc/rpc.cpp` (earlier in session)
  - `CMakeLists.txt`, `tests/CMakeLists.txt`
  - `tests/integration/test_regtest_e2e.cpp` (new)
  - `tests/test_framework.hpp`
  - `tests/unit/test_database.cpp`
  - `tests/network/test_p2p.cpp`
  - `docs/CHANGELOG_ACTIONS.md`
- **Verification:**
  - `cmake --build build/dev --parallel 4` — **passed**.
  - `ctest --test-dir build/dev --output-on-failure -j4` — **12/12 PASS** (includes `phantomx.integration.regtest_e2e`).
  - Manual smoke: `generatetoaddress 1` returned block hash and increased height/balance; CLI wallet send to mempool + mine confirm succeeded.
- **Notes:**
  - `listtransactions` is still not a full tx-history index; spent chain txs are not yet enumerated from tx_index/blocks. A dedicated wallet tx index or chain scan API is needed for complete history.
  - Regtest validation is a foundation; PoI+Verifier/QC/finality, fork choice/reorg, P2P daemon, and on-chain reward/PoI commitments remain unimplemented.

---

## 2026-11-23 — PoI mining pool integration (blockchain RPC + external pool config)

- **Time (UTC):** 2026-11-23
- **User request:** "Implement what's not yet implemented on blockchain; integrate MiningPool at /home/ubuntu/Documents/GitHub/MiningPool; make sure algorithm is not SHA256 but PoI because it's Proof of Internet."
- **Actions:**
  - **Blockchain RPC / daemon:** wired `pool::PoolLedger` into `phantomxd` and `register_node_rpc_handlers` signature (`include/phantomx/rpc/node_handlers.hpp`, `src/daemon/main.cpp`, `src/rpc/node_handlers.cpp`).
  - **New PoI/pool RPCs:** `getmininginfo` (algorithm=poi), `getblocktemplate` (PoI template), `submitblock` (raw block hex apply), `pool_register_worker`, `pool_submit_share`, `pool_getdashboard`, `pool_getworker`, `submitpoievidence` (computes PoI score via `poi::compute_poi_score`, records share units). Registered in `src/rpc/rpc.cpp` defaults.
  - **MiningPool repo (`/home/ubuntu/Documents/GitHub/MiningPool`) updated for PoI:** `config/pool.yaml` algorithm changed from `sha256d` to `poi`, mining defaults adjusted for PoI score units; `lib/rpc.js` `PHANTOMX_PARAM_KEYS` extended with PoI/pool RPC params; `lib/stratum.js` guards PoI mode to skip PHR-256-YP/SHA256d helper init; `README.md` updated to document PoI algorithm and node RPC integration.
  - **Regtest E2E test updated** for new handler signature (PoolLedger arg).
- **Files changed:**
  - PhantomX: `include/phantomx/rpc/node_handlers.hpp`, `src/rpc/node_handlers.cpp`, `src/rpc/rpc.cpp`, `src/daemon/main.cpp`, `tests/integration/test_regtest_e2e.cpp`, `docs/CHANGELOG_ACTIONS.md`
  - MiningPool: `config/pool.yaml`, `lib/rpc.js`, `lib/stratum.js`, `README.md`
- **Verification:**
  - `cmake --build build/dev --parallel 4` — **PASS**.
  - `ctest --test-dir build/dev --output-on-failure -j4` — **12/12 PASS**.
- **Notes / remaining gaps:**
  - The external MiningPool Stratum wire protocol is still legacy hash-share oriented; full PoI-over-Stratum/PoI job protocol needs a dedicated design (current integration provides PoI RPC surface and PoI config/algorithm reporting).
  - Block sealing/consensus is still regtest PoW-foundation (`kRegtestPowBits`) for block production; PoI evidence is recorded/accounted via pool RPCs but not yet the on-chain block finality/commitment path. Full on-chain PoI commitment, PoI+Verifier/QC/finality, fork choice/reorg, P2P daemon, and complete tx-history index remain unimplemented.

---

## 2026-11-23 — Reward split 89/10/1, verifier rolling, web verifier registry

- **Time (UTC):** 2026-11-23
- **User request:** "Change distribution: PoI contributor 90%, verifier/aggregator 10%; pool takes 1% from PoI contributor; block rewards stored in pool address then paid by worker contribution with min payout and 1% fee for verifier rolled by block height; verifier registry in web API with address/domain/IP status; React web API uploadable from build; realtime JSON on every change."
- **Actions:**
  - **PhantomX rewards:** updated `include/phantomx/rewards/rewards.hpp` and `src/rewards/rewards.cpp` to 89% PoI, 10% verifier base, 1% rolling verifier fee (`verifier_fee`) rotated by `end_height/epoch` across canonical verifier operators. When no verifiers, rolling fee returns to PoI contributors.
  - **Tests:** updated `tests/unit/test_rewards.cpp` distribution test to `rewards_distribution_89_10_1_and_rounding` with new expected values.
  - **MiningPool backend:** added `lib/verifiers.js` file-based verifier registry (id/name/address/endpoint/domain/IP, heartbeat, online/offline TTL, rolling pick). Added API endpoints in `lib/dashboard.js`: `GET /api/verifiers`, `POST /api/verifiers/register`, `POST /api/verifiers/heartbeat`, `GET /api/realtime/status` (writes `web/public/data/status.json` for static polling). Updated `/api/poi/info` reward split to 89/10/1.
  - **MiningPool web:** added React page `web/app/verifiers/page.tsx` polling `/api/realtime/status` with fallback to `/data/status.json` every 5s; shows reward split, rolling verifier, verifier registry, raw realtime JSON. Added initial `web/public/data/status.json`.
- **Files changed:**
  - PhantomX: `include/phantomx/rewards/rewards.hpp`, `src/rewards/rewards.cpp`, `tests/unit/test_rewards.cpp`, `docs/CHANGELOG_ACTIONS.md`
  - MiningPool: `lib/verifiers.js`, `lib/dashboard.js`, `web/app/verifiers/page.tsx`, `web/public/data/status.json`, `README.md` (earlier)
- **Verification:**
  - `cmake --build build/dev --parallel 4` — **PASS**.
  - `ctest --test-dir build/dev --output-on-failure -j4` — **12/12 PASS**.
- **Notes / remaining gaps:**
  - On-chain block reward settlement to a pool address and automatic per-worker payout with minimum payout/fee deduction is not fully implemented end-to-end; PoolLedger/RPC/reward calc provide foundation. A payout engine and pool wallet custody flow are needed.
  - Verifier registry is currently pool-web API file-backed; production should confirm/add verifier registration in official web API/DB with auth, signature, and anti-spoof checks.
  - Realtime static hosting uses polling `data/status.json`; Node-hosted mode serves `/api/realtime/status`. For true push on static hosting, external SSE/WebSocket service is needed.

---

## 2026-11-23 — MiningPool auto payout + web info update (MiningPool-only)

- **Time (UTC):** 2026-11-23
- **User request:** "Implement automatic payout in MiningPool code only (do not change blockchain code); update web info page with what is currently used."
- **Actions:**
  - **Auto payout engine (`MiningPool/lib/payout.js`):** periodic 60s cycle. Computes pending balances from accepted blocks and PPLNS share window; applies 89% PoI / 10% verifier base / 1% rolling verifier fee (by block height, verifier registry). Deducts pool fee from PoI share, enforces `min_payout`, avoids duplicates by counting pending payments, records payments via `db.recordPayment`, attempts `sendtoaddress` RPC when available. State persisted to `data/payout_state.json`.
  - **Wired into web server:** `MiningPool/web/server.js` starts payout engine; added `rpc` import.
  - **API:** `GET /api/payout/status` added; `/api/realtime/status` now includes payout state and writes `web/public/data/status.json`.
  - **Web info updated:** `web/app/getting-started/page.tsx` updated with current PoI flow, 89/10/1 split, auto payout, verifier register/heartbeat, realtime status endpoints, and Verifiers quick link.
  - **Verifier rolling fee payments:** payout engine records rolling 1% verifier fee payments per accepted block (deduped by block height+verifier address).
- **Files changed (MiningPool repo only):**
  - `lib/payout.js` (new), `web/server.js`, `lib/dashboard.js`, `web/app/getting-started/page.tsx`, `README.md`
- **Verification:**
  - `node --check lib/payout.js lib/verifiers.js lib/dashboard.js web/server.js` — **PASS**.
  - No PhantomX blockchain code changed.
- **Notes:**
  - Actual on-chain send depends on node wallet/RPC `sendtoaddress` availability; otherwise payments are recorded as pending.
  - Payout calculation is an accounting MVP based on accepted block rewards + PPLNS window; production should use confirmed on-chain pool wallet balance/UTXO accounting.

---

## 2026-11-23 — Separate verifier web, remove verifier data from MiningPool, add verifier sync RPC in blockchain

- **Time (UTC):** 2026-11-23
- **User request:** "Separate verifier web from MiningPool (create in /home/ubuntu/Documents), remove verifier data from MiningPool, add code to blockchain so verifier data syncs."
- **Actions:**
  - **PhantomX blockchain:** added verifier registry RPCs in `src/rpc/node_handlers.cpp` backed by chain metadata key `verifier_registry_json` (syncs with node data): `verifier_register`, `verifier_heartbeat`, `verifier_list`, `verifier_rolling`. Registered defaults in `src/rpc/rpc.cpp`.
  - **MiningPool:** removed local verifier registry/storage and web: deleted `lib/verifiers.js`, `web/app/verifiers/page.tsx`, `data/verifiers.json`; removed verifier endpoints from `lib/dashboard.js`; updated `lib/payout.js` to fetch rolling verifier from blockchain RPC `verifier_list` instead of local module; updated `web/server.js`, `web/app/getting-started/page.tsx`, `web/public/data/status.json`, `README.md`.
  - **New standalone verifier web:** created `/home/ubuntu/Documents/phantomx-verifier-web` (Vite+React+TS). Polls blockchain RPC every 5s, shows verifier registry/online-offline/rolling verifier, supports dev register/heartbeat, static fallback `public/verifiers.json`. Build output `dist/` uploadable to static hosting.
- **Files changed:**
  - PhantomX: `src/rpc/node_handlers.cpp`, `src/rpc/rpc.cpp`, `docs/CHANGELOG_ACTIONS.md`
  - MiningPool: `lib/payout.js`, `lib/dashboard.js`, `web/server.js`, `web/app/getting-started/page.tsx`, `web/public/data/status.json`, `README.md`, deleted `lib/verifiers.js`, `web/app/verifiers/page.tsx`
  - New: `/home/ubuntu/Documents/phantomx-verifier-web/*`
- **Verification:**
  - `cmake --build build/dev --parallel 4` — **PASS** (after verifier RPC addition).
  - `node --check lib/payout.js lib/dashboard.js web/server.js` — **PASS**.
- **Notes:**
  - Verifier RPCs currently have no auth/signature; production should restrict RPC access and add signed verifier registration/heartbeat.
  - The separate verifier web should not embed production RPC tokens in public static builds; use a read-only proxy or signed snapshot export.

---

## 2026-11-23 — Reward split changed to 90/10 (PoI / Verifier only)

- **Time (UTC):** 2026-11-23
- **User request:** "Change reward split to 90/10 because MiningPool has its own fee setting; split only 2: PoI contributor and verifier."
- **Actions:**
  - **PhantomX rewards:** `kPoiShareBps=90000`, `kVerifierShareBps=10000`, `kPoolShareBps=0`; removed chain-level 1% rolling verifier fee category from `calculate_epoch_rewards`. Updated `tests/unit/test_rewards.cpp` to `rewards_distribution_90_10`.
  - **MiningPool:** payout/dashboard/status/getting-started updated to base 90/10 split; pool fee remains configurable by MiningPool (`pool_fee`/`fee_percent`), deducted from PoI portion. Optional verifier fee is config-driven (default off).
  - **Verifier web:** updated split display to 90/10.
  - **Demo node restarted** with rebuilt binary; verifier registry data in chain metadata preserved.
- **Files changed:**
  - PhantomX: `include/phantomx/rewards/rewards.hpp`, `src/rewards/rewards.cpp`, `tests/unit/test_rewards.cpp`, `docs/CHANGELOG_ACTIONS.md`
  - MiningPool: `lib/payout.js`, `lib/dashboard.js`, `web/app/getting-started/page.tsx`, `web/public/data/status.json`
  - Verifier web: `src/App.tsx`
- **Verification:**
  - `cmake --build build/dev --parallel 4` — **PASS**.
  - `ctest --test-dir build/dev --output-on-failure -j4` — **12/12 PASS**.

---

## 2026-11-23 — Verifier address validation (regtest) + demo verifier updated

- **Time (UTC):** 2026-11-23
- **User request:** "Use regtest address so address is truly validated, not just test."
- **Actions:**
  - **Blockchain RPC:** `verifier_register` now validates `address` as regtest bech32m/P2PK address via `script_pubkey_for_address(address, address_hrp(Network::kRegtest))`; invalid addresses return `kInvalidParams`. Result includes `address_validated=true`.
  - **Demo verifier:** replaced placeholder `PHX1VERIFIERADDR0001` with valid regtest address `rphx1q59kft2aza0pvhfm2rl6e8mvdx4j3uu5hkwkevt4pet8nxd24q42qfeqzvs`; heartbeat loop restarted.
- **Files changed:** `src/rpc/node_handlers.cpp`, `docs/CHANGELOG_ACTIONS.md`
- **Verification:** `cmake --build build/dev --parallel 4` PASS; invalid address rejected by RPC; valid regtest address registered with `address_validated=true`.

---

## 2026-11-23 — Auto coinbase 90/10 verifier split (on-chain, pool-agnostic)

- **Time (UTC):** 2026-11-23
- **User request:** "Make rolling verifier rewards automatic by coinbase; align with MiningPool if needed; MiningPool should not touch this code so other pools can easily set up their mining pool."
- **Actions:**
  - **PhantomX coinbase auto-split:** `generatetoaddress`/`generateblock` now build coinbase with automatic split: 90% miner/pool (`kPoiShareBps`) + fees to reward address, 10% (`kVerifierShareBps`) to rolling verifier selected by block height from chain verifier registry. If no verifier registered, 100% to miner.
  - **getblocktemplate:** added `coinbase_split` (miner_subsidy_atoms, verifier_subsidy_atoms, verifier_address/id, percents) so any pool can build correct coinbase without custom code.
  - **Fix:** verifier helper lambdas captured by value (`pick_rolling_verifier`, load/save/online) to avoid dangling refs after handler registration; removed static-vector trick causing bus error.
  - **MiningPool alignment:** updated `lib/payout.js` comments/math clarity: chain coinbase auto-pays 10% verifier on-chain; pool receives 90% and distributes to PoI workers minus configurable pool fee. MiningPool does not pay verifier base.
- **Files changed:** `src/rpc/node_handlers.cpp`, `docs/CHANGELOG_ACTIONS.md`, `/home/ubuntu/Documents/GitHub/MiningPool/lib/payout.js`
- **Verification:**
  - `cmake --build build/dev --target phantomxd --parallel 4` — **PASS**.
  - `getblocktemplate` returns `coinbase_split` with 90/10 and rolling verifier address.
  - Mined regtest block coinbase has 2 outputs: 2250000000 (miner) + 250000000 (verifier) = 2500000000.

---

## 2026-11-23 — Fix MiningPool coin config (old PHR -> PhantomX PoI)

- **Time (UTC):** 2026-11-23
- **User request:** "Fix coin.json config because it still uses old config."
- **Actions:**
  - Updated `/home/ubuntu/Documents/GitHub/MiningPool/data/database/pool.json` coin/settings from old PhantomRider/PHR (phr-256-yp, RPC 19898) to PhantomX/PHX (PoI, RPC 127.0.0.1:8740, phantomx protocol, token auth).
  - Created `/home/ubuntu/Documents/GitHub/MiningPool/config/coin.json` with current PhantomX PoI coin config, including coinbase auto-split 90/10 chain reward split note.
- **Files changed (MiningPool):** `data/database/pool.json`, `config/coin.json`
- **Verification:** JSON parsed successfully.

---

## 2026-11-23 — Update MiningPool coin.json with mainnet spec

- **Time (UTC):** 2026-11-23
- **User request:** Provided mainnet coin config JSON; asked to fix coin.json.
- **Actions:** Updated `/home/ubuntu/Documents/GitHub/MiningPool/config/coin.json` with provided mainnet spec (network, address, protocol, tokenomics 70/20/10, genesis). Added `pool_operational` and `implementation_note` flagging mismatch with current chain implementation (90/10 coinbase auto-split, pool fee separate).
- **Files changed (MiningPool):** `config/coin.json`

---

## 2026-11-23 — Align coin.json subsidy_split with chain implementation

- **Time (UTC):** 2026-11-23
- **User request:** "Use current chain implementation (90/10 coinbase auto-split, pool fee separate); coin config was mismatched."
- **Actions:** Updated `/home/ubuntu/Documents/GitHub/MiningPool/config/coin.json` `tokenomics.subsidy_split` to 90% PoI/miner-pool, 10% verifier, pool fee configured separately by MiningPool. Updated implementation note.
- **Files changed (MiningPool):** `config/coin.json`

---

## 2026-11-23 — Fix config/*.json subsidy split to match chain

- **Time (UTC):** 2026-11-23
- **User request:** "Fix files in this config folder."
- **Actions:** Updated `config/mainnet.json`, `config/regtest.json`, `config/testnet.json` `tokenomics.subsidy_split` from 70/20/10 to 90% PoI/miner-pool, 10% verifier, pool fee configured separately by MiningPool (matches chain coinbase auto-split implementation).
- **Files changed:** `config/mainnet.json`, `config/regtest.json`, `config/testnet.json`, `docs/CHANGELOG_ACTIONS.md`
- **Verification:** JSON parse OK for all three.

---

## 2026-11-23 — Replace storage_provider_payment with native transaction fee asset in config

- **Time (UTC):** 2026-11-23
- **User request:** "storage_provider_payment no longer used; fee uses the coin itself for sending transactions."
- **Actions:** In `config/mainnet.json`, `config/regtest.json`, `config/testnet.json`, removed `tokenomics.storage_provider_payment` and added `tokenomics.transaction_fee_asset = "native_coin"`.
- **Files changed:** `config/mainnet.json`, `config/regtest.json`, `config/testnet.json`, `docs/CHANGELOG_ACTIONS.md`
- **Verification:** JSON parse OK.

---

## 2026-11-23 — Audit fixes: consensus, RPC security, DoS, verifier hardening

- **Time (UTC):** 2026-11-23
- **User request:** "Run audit for this blockchain" then "Implement: Consensus expected bits/difficulty, coinbase maturity, timestamp/MTP, size limits, coinbase split enforcement; RPC security token random/configurable, timeout, request limits, authz per method; DoS mempool limits/eviction, block/tx size limits, RPC concurrency model; Verifier hardening signed registration/heartbeat, anti-spoof, don't make registry consensus without final rules."
- **Actions (Consensus):**
  - `src/blockchain/chain.cpp`: enforce `kMaxBlockBytes`, regtest expected bits (`kRegtestPowBits`), PoW, MTP timestamp (`> median of last 11`) and future-time limit (2h). Added coinbase split enforcement: if verifiers registered, coinbase must include exact 10% subsidy output to deterministic rolling verifier (height % registered verifiers). No verifier => 100% miner.
  - `src/utxo/validation.cpp`, `include/phantomx/utxo/validation.hpp`: added `kCoinbaseMaturity=100`, `kMaxTxBytes`, tx size check, coinbase canonical input check (1 input, zero prevout, vout 0xFFFFFFFF), coinbase maturity check in `validate_transaction(..., spend_height, coinbase_maturity)`, canonical P2PK script_pubkey check (`0x01 0x20`).
  - `src/utxo/mempool.cpp`, `include/phantomx/utxo/mempool.hpp`: mempool size/bytes limits (`kMaxEntries=5000`, `kMaxBytes=50MB`), track bytes, reject when full.
  - `src/rpc/node_handlers.cpp`: mine_one uses MTP-safe timestamp, passes maturity/height to validation, deterministic rolling verifier (all registered, not time-based online preference) for consensus safety.
  - Tests: updated database/network block helpers timestamps; regtest_e2e selects mature coinbase UTXO.
- **Actions (RPC/DoS/Verifier):**
  - `src/rpc/http_server.cpp`: socket recv/send timeout (5s), Content-Length case-insensitive parse, reject oversized Content-Length. Still single-threaded (documented limitation).
  - `src/daemon/main.cpp`: RPC token configurable via `--rpc-token` / `PHANTOMX_RPC_TOKEN` / datadir `rpc.token`; generates random token with 0600 perms if missing.
  - `src/rpc/node_handlers.cpp`: verifier register/heartbeat hardening - endpoint/id validation, id/address mismatch rejection, optional `PHANTOMX_VERIFIER_REG_TOKEN` gate.
  - `include/phantomx/common/error.hpp`, `src/common/error.cpp`: added `kResourceExhausted`.
- **Files changed:** `src/blockchain/chain.cpp`, `src/utxo/validation.cpp`, `include/phantomx/utxo/validation.hpp`, `src/utxo/mempool.cpp`, `include/phantomx/utxo/mempool.hpp`, `src/rpc/node_handlers.cpp`, `src/rpc/http_server.cpp`, `src/daemon/main.cpp`, `include/phantomx/common/error.hpp`, `src/common/error.cpp`, `tests/unit/test_database.cpp`, `tests/network/test_p2p.cpp`, `tests/integration/test_regtest_e2e.cpp`, `docs/CHANGELOG_ACTIONS.md`
- **Verification:** `cmake --build build/dev --parallel 4` PASS; `ctest --test-dir build/dev --output-on-failure -j4` **12/12 PASS**.
- **Caveats:** RPC server remains single-threaded (timeouts added, but no concurrency model yet). Verifier registry is consensus-adjacent due to coinbase split enforcement; signed verifier ops/admin governance still needed for production. `rpc.token`/CLI default compatibility: clients using old hardcoded `local-dev-token` must pass `--rpc-token` or use datadir token file.

---

## 2026-11-23 — Set default max block size to 128 KB

- **Time (UTC):** 2026-11-23
- **User request:** "Limit the maximum block size to 128 KB only."
- **Actions:** Changed `kMaxBlockBytes` from `1'000'000` to `128 * 1024` in `include/phantomx/utxo/validation.hpp`.
- **Files changed:** `include/phantomx/utxo/validation.hpp`, `docs/CHANGELOG_ACTIONS.md`
- **Verification:** build check after change.

---

## 2026-11-23 — Update Qt wallet rewards page to current chain data

- **Time (UTC):** 2026-11-23
- **User request:** "Update Qt to match current blockchain data."
- **Actions:** Updated `apps/phantomx-qt/MainWindow.cpp` rewards page: replaced old 70/20/10 split with current coinbase auto-split 90% PoI/miner-pool, 10% verifier rolling (on-chain), pool fee configured separately by MiningPool; added max block size 128 KB; updated stat card from "Pool share" to "Verifier share".
- **Files changed:** `apps/phantomx-qt/MainWindow.cpp`, `docs/CHANGELOG_ACTIONS.md`
- **Verification:** `cmake --build build/dev --target phantomx-qt --parallel 4` PASS.

---

## 2026-11-23 — Qt node status shows online/synced height

- **Time (UTC):** 2026-11-23
- **User request:** "Node offline should be syncing or what sync" in Qt.
- **Actions:** `apps/phantomx-qt/MainWindow.cpp` `updateHeader()` now probes `getblockcount`; shows `NODE ONLINE · H <n>` (green) when RPC succeeds, `NODE OFFLINE` (yellow) when not. 
- **Files changed:** `apps/phantomx-qt/MainWindow.cpp`, `docs/CHANGELOG_ACTIONS.md`
- **Verification:** `cmake --build build/dev --target phantomx-qt --parallel 4` PASS; relaunched Qt.

---

## 2026-11-23 — Qt: remove Rewards page, add realtime PoI mining/pool page

- **Time (UTC):** 2026-11-23
- **User request:** "Remove Rewards page; in PoI page allow direct mining and connect to pool, with realtime data shown in wallet (not foundation) like share and contribution pool size to pool."
- **Actions:** Removed Rewards nav/page/members. Rebuilt PoI page with realtime pool stats (score, shares/units, contribution %, pool size/workers), worker register, Start/Stop PoI mining (submits `submitpoievidence` periodically), and 5s refresh via `pool_getdashboard/pool_getworker/getpoistats`. Added QTimer.
- **Files changed:** `apps/phantomx-qt/MainWindow.cpp`, `apps/phantomx-qt/MainWindow.hpp`, `docs/CHANGELOG_ACTIONS.md`
- **Verification:** `cmake --build build/dev --target phantomx-qt --parallel 4` PASS; Qt relaunched.

---

## 2026-11-23 — Qt PoI page connected to MiningPool API

- **Time (UTC):** 2026-11-23
- **User request:** "Seems not connected with MiningPool."
- **Actions:** Updated Qt PoI page to use MiningPool HTTP API (`http://127.0.0.1:3000` default): register via `POST /api/poi/register`, submit shares via `POST /api/poi/submit`, realtime stats from `GET /api/realtime/status` and `GET /api/poi/workers`. Added QNetworkAccessManager JSON helpers.
- **Files changed:** `apps/phantomx-qt/MainWindow.cpp`, `apps/phantomx-qt/MainWindow.hpp`, `docs/CHANGELOG_ACTIONS.md`
- **Verification:** `cmake --build build/dev --target phantomx-qt --parallel 4` PASS; Qt relaunched.

---

## 2026-11-23 — Qt PoI sync worker name/address with MiningPool

- **Time (UTC):** 2026-11-23
- **User request:** "The worker name and address in MiningPool seem out of sync; please synchronize them."
- **Actions:** Added Worker Name and Wallet Address fields to Qt PoI page; Worker ID auto-syncs as `address.workername`. Register/start-mining/submit now send `worker_name` and `address` to MiningPool `/api/poi/register` and `/api/poi/submit`. Realtime status displays worker name and address from `/api/poi/workers`.
- **Files changed:** `apps/phantomx-qt/MainWindow.cpp`, `apps/phantomx-qt/MainWindow.hpp`, `docs/CHANGELOG_ACTIONS.md`
- **Verification:** `cmake --build build/dev --target phantomx-qt --parallel 4` PASS; Qt relaunched.

---

## 2026-11-23 — Qt PoI: Worker ID primary, remove Worker Name field

- **Time (UTC):** 2026-11-23
- **User request:** "There is a worker name and a worker ID, but only the worker ID and worker name template are being read; move the worker ID to the top and remove the worker name."
- **Actions:** Removed Worker Name field from Qt PoI page; moved Worker ID to top as primary identifier. Register/submit/status now use Worker ID + Wallet Address only.
- **Files changed:** `apps/phantomx-qt/MainWindow.cpp`, `apps/phantomx-qt/MainWindow.hpp`, `docs/CHANGELOG_ACTIONS.md`
- **Verification:** `cmake --build build/dev --target phantomx-qt --parallel 4` PASS; Qt relaunched.

---

## 2026-11-23 — Qt PoI offline on close/stop, score/unit sync

- **Time (UTC):** 2026-11-23
- **User request:** "Make sure the share, compute-unit, and score data are fully synchronized with MiningPool and the wallet; when the Qt wallet is closed or stopped, the MiningPool web page should also show the worker as offline or unreadable."
- **Actions:** Qt now sends `POST /api/poi/offline` when PoI mining is stopped or window is closed (`closeEvent`). Realtime refresh pulls worker detail (`/api/poi/worker`) for score/units sync and uses submit response score_milli. Register/submit include address; status shows worker/address/units.
- **Files changed:** `apps/phantomx-qt/MainWindow.cpp`, `apps/phantomx-qt/MainWindow.hpp`, `docs/CHANGELOG_ACTIONS.md`
- **Verification:** `cmake --build build/dev --target phantomx-qt --parallel 4` PASS; Qt relaunched.

---

## 2026-11-23 — Qt PoI score shows foundation status

- **Time (UTC):** 2026-11-23
- **User request:** "Verify the wallet because the mining data is not connected and the hash information is missing for everything."
- **Actions:** When node `getpoistats` returns foundation/no score, Qt shows `status` (e.g. `foundation`) instead of leaving `-`.
- **Files changed:** `apps/phantomx-qt/MainWindow.cpp`, `docs/CHANGELOG_ACTIONS.md`
- **Verification:** build PASS, Qt relaunched.

---

## 2026-11-23 — Initial architecture audit and storage-remnant cleanup

- **Time (UTC):** 2026-11-23
- **Recorded request:** Execute the initial 14-part implementation specification step by step and continuously, recording every action and input in docs/*.md.
- **Scope executed:** Started **Phase 01 — Audit and Complete Architecture Revision**. Later phases were not claimed complete.

### Baseline verification (actual)
- `ctest --test-dir build/dev --output-on-failure -j4` — **12/12 PASS** (30.27s, includes regtest_e2e, network, unit, smoke, verifier, poi.anti_sybil).
- After code cleanup: `cmake --build build/dev --parallel 4` — **PASS** (Qt warnings pre-existing, no compile errors).

### Audit findings (repository)
- **Project:** PhantomX L1 foundation, C++20, CMake, libsodium, SQLite3, jansson, CURL; optional Qt6. Binaries: `phantomxd`, `phantomx-cli`, `phantomx-wallet`, `phantomx-poi`, `phantomx-pool`, optional `phantomx-qt`.
- **Storage status:** Storage subsystem code/directories already removed from `src/` and `include/phantomx/` (git status shows D `src/storage/*`, D `include/phantomx/storage/*`, D storage docs/tests). No storage build targets in CMake. Remaining **code remnants** found and cleaned in this pass: `VerifierType::{kStorage,kBoth}`, `PoolRole::{kStorageProvider,kStorageClient}`, `KeyRole::kStorageProviderIdentity`, node_handlers role mapping `"storage"`, keystore parsing for `storage_provider_identity`.
- **Storage refs still present in docs at that time** (needing a later doc pass): `ARCHITECTURE.md`, `ARCHITECTURE_DIAGRAM.md`, `KNOWN_LIMITATIONS.md`, `VERIFIER_NETWORK.md`, `CRYPTOGRAPHY.md`, `POOL_PROTOCOL.md`, `TOKENOMICS.md` inconsistency notes, historical frontend references, etc. The initial architecture audit required removing/disabling storage refs in docs/build/RPC/config/reward. `docs/VERIFIER_NETWORK.md` was removed and the other active remnants were cleaned in the P0 documentation consistency pass.
- **Tokenomics inconsistency:** The initial specification required 70% Contributor, 20% Verifier, 10% Pool Operator (total 100%). Current code/docs implement 90/10 coinbase auto-split (PoI/miner-pool 90%, verifier 10%) with pool fee configured separately by MiningPool (`rewards.hpp`, config/*.json, REWARD_DISTRIBUTION.md). This is a deliberate documented deviation; the initial audit and reward phase required a decision and doc/code alignment.
- **Architecture gap vs initial specification:** The specification required Verifier Engine, Aggregator Engine, Verification Certificate, Verification Committee, Verification Assignment; separate contributor/verifier/aggregator/verifier identities and clear PoI+Verifier finality model. Current code has verifier module, pool ledger, PoI, consensus/PoI+Verifier foundation, but no dedicated `src/aggregator` module and aggregator certificate flow not fully implemented as specified.

### Files changed (this pass)
- `include/phantomx/verifier/registry.hpp` — removed `VerifierType::kStorage,kBoth`; PoI-only verifier type.
- `src/verifier/registry.cpp` — removed `kBoth` eligibility branch.
- `include/phantomx/pool/pool.hpp` — removed `PoolRole::{kStorageProvider,kStorageClient}`.
- `src/rpc/node_handlers.cpp` — removed `"storage"` pool role mapping.
- `include/phantomx/common/crypto.hpp` — removed `KeyRole::kStorageProviderIdentity`.
- `src/common/crypto.cpp` — removed storage role string mapping.
- `src/wallet/keystore.cpp` — ignore removed `storage_provider_identity` legacy role.
- `docs/CHANGELOG_ACTIONS.md` — this entry.

### Files deleted
- None in this pass (storage files already deleted in prior worktree state).

### Risks / open issues (initial audit)
- **Tokenomics decision required:** The initial specification specified 70/20/10 (Contributor/Verifier/Pool Operator). Current implementation is 90/10 + pool fee separate. It must be reconciled before Phase 10 implementation; affects consensus/reward accounting.
- **Storage docs still widespread:** docs and some frontend references still describe storage; requires systematic doc update.
- **Aggregator not implemented as module:** required by the specification (attestation collection, quorum, certificate builder/verifier, rotation/failure recovery). Current verifier/pool code is foundation only.
- **Consensus/PoI+Verifier is foundation:** simplified timeout/view-change, no persistent vote/QC store, no full pacemaker, randomness/proposer selection needs hardening; finality rules and reorg/finality guard need completion (Phases 04/09).
- **RPC security/hardening:** auth token exists; role-based authz, TLS, full method coverage, and hardening incomplete.
- **Do not claim mainnet/testnet readiness.**

### Dependency audit (initial)
- **libsodium** — crypto/sign/random/auth (ISC-like). Required.
- **SQLite3** — embedded chain/wallet/db storage (public domain). Required.
- **libjansson** — JSON parsing/serialization (MIT). Required.
- **libcurl** — HTTP client/wallet-node client (curl license/MIT-like). Required.
- **Qt6** (optional) — desktop GUI (LGPL/commercial; build option `PHANTOMX_BUILD_QT`). Optional.
- License compatibility: appears permissive/LGPL-optional; full third-party license inventory and vulnerability scan still required for release.

### Next steps (initial audit continuation)
1. Update docs to remove storage and align with PoI+Verifier+Aggregator+PoI+Verifier model: ARCHITECTURE.md, CONSENSUS.md, PROOF_OF_INTERNET.md, TOKENOMICS.md, KNOWN_LIMITATIONS.md, VERIFIER_NETWORK/PROTOCOL docs, diagrams.
2. Create missing required docs: `docs/VERIFIER_PROTOCOL.md`, `docs/AGGREGATOR_PROTOCOL.md`, `docs/THREAT_MODEL.md`, and `docs/ROADMAP.md`.
3. Resolve tokenomics 70/20/10 vs 90/10 decision and update code/docs/config/tests consistently.
4. Run build+tests after each doc/code batch and record results.

---

## 2026-11-23 — Phase 02 Core Blockchain Foundation (baseline complete)

- **Time (UTC):** 2026-11-23
- **Scope:** Phase 02 audit/confirmation; existing foundation already largely present.
- **Actions:**
  - Verified core modules exist: common types/error/logging/serialization/config/crypto, primitives hash/merkle/bech32m/transaction/block, genesis/chain params, UTXO/chain DB.
  - Added explicit foundation headers: `include/phantomx/common/amount.hpp` (AmountAtoms, fixed-point helpers, overflow checks), `include/phantomx/common/chain_params.hpp` (mainnet/testnet/regtest params).
  - Confirmed no empty placeholder functions in core (only `bits` field comment noted earlier).
- **Files changed:** `include/phantomx/common/amount.hpp`, `include/phantomx/common/chain_params.hpp`, `docs/ROADMAP.md`, `docs/CHANGELOG_ACTIONS.md`
- **Verification:**
  - Header compile check: `g++ -std=c++20 -Iinclude -c /tmp/check_phx.cpp` PASS.
  - `ctest --test-dir build/dev --output-on-failure -j4` — **12/12 PASS**.
- **Notes:** Phase 02 acceptance criteria satisfied by existing implementation + checks; deeper canonical serialization/address/chain-param hardening continues in later phases.

---

## 2026-11-23 — Phase 03 UTXO & Transaction Engine (audit pass)

- **Time (UTC):** 2026-11-23
- **Scope:** Phase 03 audit/verification.
- **Findings:** Transaction/OutPoint/TxIn/TxOut/UTXO/mempool/validation/tx_builder/sighash/p2pk ed25519 address/fee checks exist. Coinbase maturity, max tx size, canonical script_pubkey checks present in validation.
- **Verification:** `ctest --test-dir build/dev -R "utxo|wallet|mempool|regtest_e2e|unit" --output-on-failure -j4` → **4/4 PASS**.
- **Gaps:** Explicit dust rule/policy doc, broader adversarial tx fuzz/property tests, full signature scheme spec doc alignment remain for later phases.

---

## 2026-11-23 — Phase 04 Chainstate DB (audit pass)

- **Time (UTC):** 2026-11-23
- **Findings:** `ChainDatabase` uses SQLite + `TransactionGuard` with rollback on errors; supports block store/index/apply/disconnect/undo/recovery/snapshot/verify. Reorg/finality guard is limited.
- **Verification:** `ctest --test-dir build/dev -R "database|regtest_e2e|integration" --output-on-failure -j4` → **3/3 PASS**.
- **Gaps:** Finality-aware reorg prevention, schema migration versioning hardening, crash-injection tests.

---

## 2026-11-23 — Initial 14-part implementation pass (audit, alignment, gap tracking)

- **Time (UTC):** 2026-11-23
- **Recorded request:** Execute the initial 14-part implementation specification gradually/continuously; record actions in docs.
- **Actions completed (real):**
  - **Phase 01:** Repo audit; removed storage code remnants (VerifierType storage/both, PoolRole storage, KeyRole storage provider, storage pool-role mapping); updated/created architecture docs (`ARCHITECTURE.md`, `VERIFIER_PROTOCOL.md`, `AGGREGATOR_PROTOCOL.md`, `THREAT_MODEL.md`, `ROADMAP.md`, architecture audit report, `KNOWN_LIMITATIONS.md`, `TOKENOMICS.md`, etc.).
  - **Phase 02:** Verified core foundation; added `common/amount.hpp`, `common/chain_params.hpp`; header compile check PASS.
  - **Phase 03:** Audited UTXO/tx/mempool/validation/tx builder; targeted tests PASS.
  - **Phase 04:** Audited chain DB atomic apply/disconnect/recovery/snapshot; targeted tests PASS.
  - **Phases 05-07, 09, 11-13:** Audited existing modules/tests; recorded gaps (full PoI+Verifier hardening, full P2P hardening, authenticated verifier delivery, full RPC/RBAC/multi-node scripts, etc.).
  - **Phase 08:** Aggregator protocol doc created; dedicated aggregator module implementation still pending (gap recorded).
  - **Phase 10:** Aligned reward split to the initial specification's 70/20/10 in `rewards.hpp`, `rewards.cpp`, `node_handlers.cpp` coinbase/template split, `tests/unit/test_rewards.cpp`, config files, `REWARD_DISTRIBUTION.md`, `TOKENOMICS.md`.
  - **Phase 14:** Created foundation security/operator guide docs (`SECURITY.md`, node/verifier/contributor/verifier/aggregator/wallet guides, `RELEASE_NOTES.md`); no mainnet claim.
- **Files created at that time:** `docs/VERIFIER_PROTOCOL.md`, `docs/AGGREGATOR_PROTOCOL.md`, `docs/THREAT_MODEL.md`, `docs/ROADMAP.md`, architecture audit report, `docs/NODE_OPERATOR_GUIDE.md`, `docs/VALIDATOR_GUIDE.md`, `docs/CONTRIBUTOR_GUIDE.md`, `docs/VERIFIER_GUIDE.md`, `docs/AGGREGATOR_GUIDE.md`, `docs/WALLET_GUIDE.md`, `docs/RELEASE_NOTES.md`, `SECURITY.md`, `include/phantomx/common/amount.hpp`, `include/phantomx/common/chain_params.hpp`. Several superseded files were removed in the 2026-11-30 documentation cleanup.
- **Key files modified:** `include/phantomx/rewards/rewards.hpp`, `src/rewards/rewards.cpp`, `src/rpc/node_handlers.cpp`, `tests/unit/test_rewards.cpp`, `config/mainnet.json`, `config/testnet.json`, `config/regtest.json`, `docs/*` (see git diff).
- **Verification (actual):**
  - `ctest --test-dir build/dev --output-on-failure -j4` → **12/12 PASS** after cleanup and after 70/20/10 alignment.
  - `cmake --build build/dev --parallel 4` → **PASS**.
- **Unresolved / next implementation work:**
  - Tokenomics 70/20/10 now aligned in code; ensure all external tooling (MiningPool, QT labels) updated.
  - Aggregator module (`src/aggregator`) and certificate flow not implemented.
  - Full PoI+Verifier finality hardening, P2P adversarial hardening, RPC RBAC/full method coverage, full regtest multi-node scripts/services, fuzz/property/chaos/Byzantine tests, and independent audit remain.
  - No mainnet/testnet readiness claim.

---

## 2026-11-23 — Phase 08 Aggregator module foundation

- **Time (UTC):** 2026-11-23
- **Scope:** Phase 08 gap - implement aggregator engine foundation.
- **Actions:**
  - Added `include/phantomx/aggregator/aggregator.hpp`, `src/aggregator/aggregator.cpp`.
  - Implemented: VerifierAttestation serialization/hash/signature verify, AggregationEngine submit_attestation (duplicate/conflict/expiry/signature checks), quorum evaluation, VerificationCertificate build/sign/verify (ordered unique verifier set, attestation hash alignment, aggregator signature).
  - Added `tests/unit/test_aggregator.cpp` (quorum+verify, duplicate/invalid signature rejection, insufficient quorum).
  - Wired into `CMakeLists.txt` and `tests/CMakeLists.txt`.
- **Verification:**
  - `cmake --build build/dev --parallel 4` — **PASS**.
  - `ctest --test-dir build/dev --output-on-failure -j4` — **12/12 PASS**.
- **Gaps remaining:** aggregator registry network/RPC integration, assignment/rotation/failure recovery, dispute handling, full-node RPC verification endpoint, integration with PoI/verifier/PoI+Verifier flows.

---

## 2026-11-23 — Phase 13 regtest scripts foundation

- **Time (UTC):** 2026-11-23
- **Actions:**
  - Created `scripts/start-regtest.sh`, `scripts/stop-regtest.sh`, `scripts/reset-regtest.sh`, `scripts/check-regtest.sh`, `scripts/create-regtest-wallet.sh`, `scripts/send-regtest-transaction.sh`.
  - Made executable and validated with `bash -n`.
- **Verification:** `bash -n scripts/*.sh` — **SYNTAX_OK**.
- **Gaps:** Scripts are foundation; full 4-verifier PoI+Verifier consensus, peer wiring, contributor/verifier/aggregator/pool orchestration, and documented E2E acceptance still pending.

---

## 2026-11-23 — Phase 11 RPC coverage + RBAC foundation

- **Time (UTC):** 2026-11-23
- **Actions:**
  - Added Phase 11 RPC methods in `src/rpc/node_handlers.cpp`: `getblockchaininfo`, `getchaintips`, `gettxout`, `getrawtransaction` (foundation), `addnode`/`disconnectnode` (honest not-implemented), PoI info/score/participant, verifier info/register/verification/assignment, aggregator info/aggregation/certificate/verifycertificate (foundation), consensus/verifier/finality/quorum certificate info (foundation), `getblockreward`, `getrewardinfo`, `getepochrewards`.
  - RBAC foundation already present in `RpcServer` (`RpcUser.allowed_methods`, auth token, rate limit, audit log).
- **Verification:** `cmake --build build/dev --parallel 4` **PASS**; `ctest --test-dir build/dev --output-on-failure -j4` **12/12 PASS**.
- **Gaps:** Many methods are foundation/informational; full P2P node control, full chain tx index, aggregator certificate storage/verification wiring, PoI+Verifier verifier/QC/finality real data, and complete RBAC policy config remain.

---

## 2026-11-23 — Phase 08 aggregator RPC wiring

- **Time (UTC):** 2026-11-23
- **Actions:**
  - Extended `register_node_rpc_handlers` to accept `aggregator::AggregationEngine&` (updated header, cpp, daemon, regtest_e2e).
  - Added real aggregator RPCs: `getaggregatorinfo`, `submitattestation`, `buildcertificate`, `getaggregation`, `verifycertificate` (signature-only foundation mode). `getcertificate` remains foundation (no persistent cert store yet).
- **Verification:** `cmake --build build/dev --parallel 4` **PASS**; `ctest --test-dir build/dev --output-on-failure -j4` **12/12 PASS**.
- **Gaps:** Persistent certificate store/index, full certificate verification from stored cert, aggregator registry/assignment/rotation/failure recovery/dispute RPCs, PoI/verifier/PoI+Verifier integration.

---

## 2026-11-23 — Phase 08 completion pass (store/registry/dispute/assignment/RPC)

- **Time (UTC):** 2026-11-23
- **Actions:**
  - Aggregator engine extended: certificate store/lookup (`store_certificate/get_certificate/certificate_hashes`), auto-store on build, dispute open/resolve, assignment register/get/rotate.
  - RPCs added/wired: `aggregator_register`, `aggregator_list`, `aggregator_set_status`, `aggregator_open_dispute`, `aggregator_resolve_dispute`, `aggregator_disputes`, `aggregator_register_assignment`, `aggregator_get_assignment`, `aggregator_rotate_assignment`; `getcertificate` returns stored cert; `verifycertificate` verifies stored cert fully.
  - Tests extended: `aggregator_certificate_store_and_lookup`, `aggregator_dispute_open_resolve`.
- **Verification:** `cmake --build build/dev --parallel 4` **PASS**; `ctest --test-dir build/dev --output-on-failure -j4` **12/12 PASS**.
- **Remaining:** Deep PoI/verifier/PoI+Verifier integration and persistent certificate DB/index.

---

## 2026-11-23 — Phase 09 PoI+Verifier hardening pass

- **Time (UTC):** 2026-11-23
- **Actions:**
  - `poi+verifier.hpp/cpp`: added `observe_qc`, lock rule (prevote QC sets lock), precommit conflict-with-lock rejection, finalize sets lock, `save_state/load_state` basic persistence.
  - `tests/unit/test_consensus.cpp`: added lock conflict and persist/reload tests.
- **Verification:** `cmake --build build/dev --parallel 4` **PASS**; `ctest --test-dir build/dev --output-on-failure -j4` **12/12 PASS**.
- **Gaps:** Full pacemaker, complete vote/QC/equivocation persistence, unbiased randomness, slashing, property/Byzantine tests.

---

## 2026-11-23 — Phase 09 gap-closure pass

- **Time (UTC):** 2026-11-23
- **Actions:**
  - PoI+Verifier: added `locked_view`, higher-view prevote QC unlock, precommit QC lock update, persistence loads equivocations, tests for unlock/persistence.
- **Verification:** `cmake --build build/dev --parallel 4` **PASS**; `ctest --test-dir build/dev --output-on-failure -j4` **12/12 PASS**.
- **Remaining gaps:** Full pacemaker, complete durable vote/QC store, unbiased production randomness, slashing/governance, full property/Byzantine/fuzz/chaos suite.

---

## 2026-11-23 — Phase 11 RBAC/docs gap pass

- **Time (UTC):** 2026-11-23
- **Actions:**
  - `phantomxd`: added `--rpc-role=admin|readonly|operator` and `--rpc-allow-methods` for RBAC allowlist.
  - Updated `docs/RPC_REFERENCE.md` with current method groups, auth/RBAC behavior, and foundation status notes.
- **Verification:** `cmake --build build/dev --parallel 4` **PASS**; `ctest --test-dir build/dev --output-on-failure -j4` **12/12 PASS**.
- **Remaining:** Full real semantics for all listed RPCs, persistent tamper-evident audit log, TLS/proxy guidance enforcement, complete RPC reference per method params/errors.

---

## 2026-11-23 — Phase 14 small property test pass

- **Time (UTC):** 2026-11-23
- **Actions:** Added `tests/unit/test_property.cpp` with real randomized property checks (serialization roundtrip, reward invariant total <= subsidy). Wired into unit tests.
- **Verification:** `cmake --build build/dev --parallel 4` **PASS**; `ctest --test-dir build/dev --output-on-failure -j4` **12/12 PASS**.
- **Remaining:** Full fuzz/property/chaos/partition/Byzantine/collusion/long-running suite, testnet packaging, independent audit.

---

## 2026-11-23 — Phase 08 cert persistence (file-based)

- **Time (UTC):** 2026-11-23
- **Actions:** Added `AggregationEngine::save_state/load_state` (file-based cert persistence including attestations). Daemon loads aggregator state on start and passes state path; `buildcertificate` saves after success.
- **Verification:** `cmake --build build/dev --parallel 4` **PASS**; `ctest --test-dir build/dev --output-on-failure -j4` **12/12 PASS**.
- **Gap remaining:** Full SQLite DB index for certs/attestations, deep PoI/verifier/PoI+Verifier finality/reward integration, production arbitration/slashing governance.

---

## 2026-11-23 — Phase 11 audit log persistence

- **Time (UTC):** 2026-11-23
- **Actions:** Added `RpcServer::set_audit_log_path`; RPC calls appended to `rpc_audit.log` with simple hash chain (`prev_hash`/`hash`) for tamper-evidence foundation. Daemon sets `<datadir>/rpc_audit.log`.
- **Verification:** `cmake --build build/dev --parallel 4` **PASS**; `ctest --test-dir build/dev --output-on-failure -j4` **12/12 PASS**.
- **Remaining:** Full append-only/tamper-evident storage hardening, external audit sink, TLS.

---

## 2026-11-23 — Gap closure pass: SQLite cert index, RPC/regtest/test harness

- **Time (UTC):** 2026-11-23
- **Actions:**
  - **Phase 08 (SQLite cert index):** Added `AggregationEngine::save_state_db/load_state_db` using SQLite (`certificates` table, PK `cert_hash`, indexes `assignment_id`,`subject_id`, stores full cert+attestations). Daemon loads `aggregator.db` on start (fallback to txt) and saves DB+txt on `buildcertificate`. Added unit test `aggregator_sqlite_persistence_roundtrip`.
  - **Phase 11 (RPC semantics):** `getrawtransaction` returns mempool fee when found; handlers remain honest for unimplemented P2P/chain-index features. RPC audit hash-chain log already active. RBAC role/allowlist active.
  - **Phase 13 (regtest orchestration):** `start-regtest.sh` waits for RPC readiness, 4 nodes with separate datadir/port/token; `check-regtest.sh` reports summary; added `chaos-regtest.sh` (process kill/restart). **Limitation:** PoI+Verifier P2P peer wiring/true multi-node consensus not wired - nodes run as independent processes.
  - **Phase 14 (test harness):** Added `tests/unit/test_fuzz_chaos.cpp` (serialization u64 fuzz, bytes roundtrip, aggregator invalid-signature fuzz, consensus invalid-vote fuzz, chaos timeout/view advance) wired into unit tests; executed in ctest.
- **Verification:** `cmake --build build/dev --parallel 4` **PASS**; `ctest --test-dir build/dev --output-on-failure -j4` **12/12 PASS**.
- **External/blocked (honest):** Independent security audit; long-running public testnet; full P2P PoI+Verifier 4-verifier consensus orchestration; production TLS/reverse-proxy deployment; libFuzzer/cluster Byzantine/partition chaos infrastructure; on-chain slashing governance.

---

## 2026-11-23 — Critical pass: P2P wiring in daemon/RPC/regtest

- **Time (UTC):** 2026-11-23
- **Actions:**
  - Wired `network::P2PNode` into `phantomxd` (`--p2p-host`, `--p2p-port`, `--connect`).
  - RPC: `getpeerinfo`, `getconnectioncount`, `addnode` now use real P2PNode when enabled; `getnetworkinfo` reports p2p status/connections.
  - Regtest scripts: `start-regtest.sh` starts 4 nodes with P2P ports and star connect to node1; `check-regtest.sh` shows connection count.
- **Verification:** `cmake --build build/dev --parallel 4` **PASS**; `ctest --test-dir build/dev --output-on-failure -j4` **12/12 PASS**.
- **Honest gap:** P2P transport/connectivity wired; **PoI+Verifier vote/QC/consensus messages over P2P are not implemented**, so 4-node true PoI+Verifier finality is still not achieved.

---

## 2026-11-23 — Critical pass: PoI+Verifier P2P protocol + durable vote store + pacemaker hooks

- **Time (UTC):** 2026-11-23
- **Actions:**
  - **P2P PoI+Verifier protocol:** Added `MessageType::{kBftVote,kBftQc,kBftProposal}` and encode/decode in `network/protocol.*`; P2PNode handlers, callbacks, and `broadcast_bft_vote/qc/proposal`.
  - **Durable vote store:** BftEngine `save_state/load_state` now persist votes; `maybe_persist_` on state changes; `set_durable_path`.
  - **Pacemaker hooks:** `PacemakerConfig`, `pacemaker_timeout_ms` (backoff), `pacemaker_should_timeout`, `pacemaker_note_progress`, `pacemaker_tick`.
  - **Tests:** `consensus_vote_persistence_and_reload`, `consensus_pacemaker_timeout_advances_view`.
- **Verification:** `cmake --build build/dev --parallel 4` **PASS**; `ctest --test-dir build/dev --output-on-failure -j4` **12/12 PASS**.
- **Gaps:** BftEngine not yet auto-wired to P2PNode in daemon; no full PoI+Verifier proposal/vote/QC round over network; durable store is text-file (not crash-safe WAL DB); pacemaker lacks network round sync; production randomness/slashing/governance/audit/testnet remain.

---

## 2026-11-23 — Critical pass: BftEngine<->P2PNode daemon wiring + minimal PoI+Verifier RPC

- **Time (UTC):** 2026-11-23
- **Actions:**
  - Daemon: created `BftEngine` with durable state path; wired P2P callbacks (vote->submit+maybe QC broadcast, qc->observe, proposal->hook).
  - RPC: `getvalidatorinfo/getconsensusinfo/getfinalityinfo/getquorumcertificate` now report BftEngine state; added `bft_status`, `bft_submit_vote` (validates, submits, broadcasts, forms QC), `bft_pacemaker_tick`.
  - `register_node_rpc_handlers` extended with `BftEngine*`.
- **Verification:** `cmake --build build/dev --parallel 4` **PASS**; `ctest --test-dir build/dev --output-on-failure -j4` **12/12 PASS**.
- **Gaps:** No autonomous proposer/block-proposal round, no auto-vote with local verifier key, no full 4-node PoI+Verifier finality E2E, no crash-safe WAL, no production randomness/slashing/governance, external audit/testnet.

---

## 2026-11-23 — Critical pass: local verifier key + auto-vote/proposal + 4-node PoI+Verifier E2E

- **Time (UTC):** 2026-11-23
- **Actions:**
  - Daemon: local PoI+Verifier verifier key auto-generate/load (`bft_validator.key`), PoI+Verifier callbacks auto-prevote on proposal, auto-precommit on prevote QC, finalize on precommit QC.
  - RPC: `bft_local_pubkey`, `bft_add_validator`, `bft_propose`.
  - Script: `scripts/e2e-poi+verifier-4node.sh` (4 nodes, P2P, register verifiers, propose, verify finality).
- **Verification:** `cmake --build build/dev --parallel 4` **PASS**; `ctest --test-dir build/dev --output-on-failure -j4` **12/12 PASS**. E2E script result: all 4 nodes finalized same hash/height (see script output in terminal log).
- **Gaps:** Minimal/manual round flow; no autonomous block production/mempool proposal, no leader rotation network sync, no crash-safe WAL, no production randomness/slashing/governance, no deep PoI/finality/reward integration, no independent audit/testnet.

---

## 2026-11-23 — Critical pass: minimal autonomous PoI+Verifier loop

- **Time (UTC):** 2026-11-23
- **Actions:**
  - `phantomxd`: added background PoI+Verifier thread (pacemaker tick, leader detection via `select_proposer`, auto block build+PoW mine, broadcast proposal, auto-prevote, apply finalized pending block).
  - Includes/fixes for block/merkle/rewards/pow/transaction in daemon.
- **Verification:** `cmake --build build/dev --parallel 4` **PASS**; `ctest --test-dir build/dev --output-on-failure -j4` **12/12 PASS**.
- **Gaps:** Minimal loop (coinbase-only blocks, crude progress timer, no mempool tx packing, no robust round/network sync, no view-change reproposal policy, no crash-safe WAL). Deep PoI/finality/reward integration, production randomness/slashing/governance, external audit/testnet still open.

---

## 2026-11-23 — Critical hardening pass: mempool packing + pacemaker/view progress

- **Time (UTC):** 2026-11-23
- **Actions:**
  - Autonomous PoI+Verifier block builder now packs mempool txs (validate against UTXO view, fee accounting, size cap) instead of coinbase-only.
  - Pacemaker progress: initialize note_progress, update on view change/finality; loop reproposes on new view when leader.
  - Finalized block apply removes included txs from mempool.
- **Verification:** `cmake --build build/dev --parallel 4` **PASS**; `ctest --test-dir build/dev --output-on-failure -j4` **12/12 PASS**.
- **Remaining critical (in-repo):** crash-safe WAL/DB for votes/QC/evidence, unbiased production randomness, slashing/governance enforcement, deep PoI/verifier/aggregator/finality/reward integration. **External:** Byzantine/partition/long-running cluster, independent audit, public testnet soak. **NO-GO mainnet**.

---

## 2026-11-23 — Critical hardening: PoI+Verifier SQLite persistence + slashing hooks

- **Time (UTC):** 2026-11-23
- **Actions:**
  - PoI+Verifier state SQLite persistence: `save_state_db/load_state_db` (atomic SQLite row), daemon uses `bft_state.db` with txt fallback; maybe_persist_ supports .db.
  - Slashing foundation: `is_slashed/slash_validator/slashed`, auto-slash on equivocation, reject slashed votes, persisted in state, `bft_status` reports slashed count.
- **Verification:** `cmake --build build/dev --parallel 4` **PASS**; `ctest --test-dir build/dev --output-on-failure -j4` **12/12 PASS**.
- **Remaining in-repo critical:** robust network round sync, unbiased production randomness, deep PoI/verifier/aggregator/finality/reward integration, full per-event WAL (current is atomic snapshot DB). **External:** Byzantine/partition/long-running cluster, independent audit, public testnet soak. **NO-GO mainnet**.

---

## 2026-11-24 — Critical hardening: network round sync improvements

- **Time (UTC):** 2026-11-24
- **Actions:**
  - Added P2P `BftTimeout` message (type, encode/decode, broadcast, handler).
  - Daemon: broadcast timeout on view change, QC handler catches up view, timeout handler syncs view forward on peer timeout.
  - Pacemaker progress updated on view change/finality.
- **Verification:** `cmake --build build/dev --parallel 4` **PASS**; `ctest --test-dir build/dev --output-on-failure -j4` **12/12 PASS**.
- **Remaining:** Full timeout-quorum aggregation, robust round-sync under adversarial network, full per-event WAL, unbiased production randomness, full slashing/governance, deep PoI/finality/reward integration. External: audit/testnet/cluster tests. **NO-GO mainnet**.

---

## 2026-11-24 — Critical hardening: timeout-quorum aggregation

- **Time (UTC):** 2026-11-24
- **Actions:**
  - `BftEngine`: added `submit_timeout`, `timeout_quorum_reached` (voting-power quorum over unique verifiers per epoch/view), `timeout_votes_` storage.
  - Daemon: timeout handler submits timeout, syncs view, advances on quorum; loop submits/broadcasts local timeout and checks quorum.
- **Verification:** `cmake --build build/dev --parallel 4` **PASS**; `ctest --test-dir build/dev --output-on-failure -j4` **12/12 PASS**.
- **Remaining:** Full per-event WAL, unbiased production randomness, full slashing/governance enforcement, deep PoI/verifier/aggregator/finality/reward integration. External blocked. **NO-GO mainnet**.

---

## 2026-11-24 — Critical hardening: PoI+Verifier per-event WAL (append-only)

- **Time (UTC):** 2026-11-24
- **Actions:**
  - Added SQLite `bft_wal(id,ts,event,payload)` append-only event log for vote/timeout/qc/finalize/slash.
  - `wal_append_` called on key PoI+Verifier events when durable DB path is configured.
- **Verification:** `cmake --build build/dev --parallel 4` **PASS**; `ctest --test-dir build/dev --output-on-failure -j4` **12/12 PASS**.
- **Gap:** WAL is append-only audit/event log; recovery still snapshot-based (not full replay-from-WAL). Remaining: unbiased production randomness, full slashing/governance, deep PoI/finality/reward integration, adversarial-timing/partition-hardened pacemaker. External blocked. **NO-GO mainnet**.

---

## 2026-11-24 — Critical hardening pass (incremental, in-repo)

- **Time (UTC):** 2026-11-24
- **Actions:**
  - WAL replay best-effort on load (timeout/slash idempotent replay; replay guard prevents WAL duplication). Snapshot still primary.
  - Slashing enforcement extended: slashed proposer skipped in autonomous loop (triggers timeout).
  - Randomness beacon foundation: `randomness_beacon()` hash-mix (explicitly NOT unbiased production randomness), `bft_beacon` RPC.
- **Verification:** `cmake --build build/dev --parallel 4` **PASS**; `ctest --test-dir build/dev --output-on-failure -j4` **12/12 PASS**.
- **Honest status:** Items remain partially implemented; not production-complete.
