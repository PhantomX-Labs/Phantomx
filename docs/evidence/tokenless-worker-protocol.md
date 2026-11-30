# Tokenless Worker Protocol Evidence

This records the non-consensus evidence for the approved token-free worker surface. It does **not** claim the D14 two-pool regtest or Core reward-address binding has passed.

## Commands

```bash
# PhantomX Qt and all Core targets
cmake --build build -j4
./build/tests/phantomx_unit_tests

# MiningPool worker/API tests
cd ../MiningPool
npm test
```

## Recorded results

- `phantomx-qt` builds successfully after removing the auto-generated pool UUID and all worker-side `auth_token` fields.
- Qt now exposes only the derived pool domain and worker name in the PoI form; no token or separate API URL field is shown.
- `phantomx_unit_tests`: `168 passed, 0 failed, 168 total`.
- `MiningPool npm test`: 20 test files passed, 0 failed; `40 PASS` lines, `0 FAIL` lines, 1 pre-existing skip.
- `test/poi-tokenless.test.js` verifies tokenless register/submit/offline/capacity, ignored v1 tokens below cutover, rejection of tokens on v2, rejection at height 8000, compatibility when Core height is unavailable, invalid worker-name rejection, and tokenless speedtest sessions.
- `lib/speedtest.js` now caps JSON bodies at 32768 bytes and applies the same protocol-version rules to session/ping/finish.

## Live tokenless worker usage

The two-pool, 2-vs-4-worker regtest ran tokenless v2 workers through `/api/poi/register` and `/api/poi/submit`; only `pool_domain`, worker name, and payout address were supplied. Public verifier/aggregator/BFT operators, Core attested reward-address binding, coinbase inspection, and negative tests are recorded in [`live/README.md`](live/README.md). The owner acceptance statement for the current testnet status is recorded in English translation in `docs/reports/PHANTOMX_TESTNET_READINESS_EXECUTION_REPORT.md` §Y.1. This document remains the technical evidence record for tokenless v2; it is not a separate owner gate.
