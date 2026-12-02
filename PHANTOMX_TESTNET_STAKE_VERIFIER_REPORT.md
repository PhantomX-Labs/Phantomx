# PHANTOMX_TESTNET_STAKE_VERIFIER_REPORT

## Status
PARTIALLY_READY (regtest-configured) / NOT_READY for public testnet

## Current VPS config (redacted)
- Service: `phantomx-stake-verifier.service` active.
- Backend: `STAKE_BACKEND=phantomx-rpc`, `STAKE_VERIFIER_BACKEND=phantomx-rpc`.
- RPC: `PHANTOMX_RPC_URL=http://127.0.0.1:18740` (regtest local).
- Chain: `STAKE_EXPECTED_CHAIN=regtest`.
- Confirmations: `STAKE_MIN_CONFIRMATIONS=1`.
- Finality: `STAKE_REQUIRE_FINALITY=false`.
- Tip lag: `STAKE_MAX_TIP_LAG_SECONDS=0`.
- TLS/mTLS: server cert/key/client CA configured.
- State: `STAKE_STATE_PATH=/var/lib/phantomx-security/stake/stake-state.json`.

## Evidence
- Healthz (2026-12-03 snapshot): `authoritative=true, backend=phantomx-rpc, expected_chain=regtest, status=ok`.
- Prior regtest validation: VALID/INVALID/expired/amount-low/insufficient-confirmations/RPC-unavailable/tip-lag/restart-recovery/double-assignment/vout/script/unspent checks passed.

## Gaps for public testnet
- Must point to **testnet** RPC endpoint, not regtest localhost.
- `STAKE_EXPECTED_CHAIN` must match testnet chain identity.
- `STAKE_MIN_CONFIRMATIONS` and `STAKE_REQUIRE_FINALITY` must be set per testnet policy and RC2 risk register.
- Finality behavior must be documented; RC2 reorg invalidation NOT_VALIDATED.
- Persistent state backup/restore not tested.
- No public testnet end-to-end stake flow evidence.

## RC2 risk note
Stake decisions are not reorg-safe until RC2 complete and stake reorg invalidation validated. Do not claim otherwise.
