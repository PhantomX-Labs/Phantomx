# PhantomX Anti-Sybil Test Report

## Date / Scope
- Date: 2026-12-03
- Scope: anti-sybil Core + stake-verifier service + poi-pool integration (VPS-only, regtest evidence). No DE-SCOPED/ACCEPTED_RISK items included as tests.

## Commits (local, not pushed)
- PhantomX: `77050b1` anti-sybil stake ownership binding enforcement; `ad3bc49` docs evidence.
- phantomx-security-services: `56655fe` stake-bind challenge/verify endpoints.
- poi-pool: `efb9a8e` stake bind verification in stake flow.

## Automated Tests
| Test | Result |
|---|---:|
| `ctest --test-dir build --output-on-failure` | 9/9 PASS |
| `phantomx.poi.anti_sybil` | PASS |
| `build/tests/phantomx_unit_tests` | 194/194 PASS |
| `phantomxd`, `phantomx-poi`, `phantomx-pool` build | PASS |

## Stake Ownership Binding (PHANTOMX-STAKE-BIND-v1)
Model (owner-approved): challenge-signature over stake `script_pubkey`; signer = stake owner private key controlling `script_pubkey`; domain-separated message `PHANTOMX-STAKE-BIND-v1 || chain_id || network || stake_outpoint(txid:vout) || script_pubkey_hex || node_pubkey || nonce(32-byte random) || issued_at || expires_at`; expiry 10 minutes; nonce one-time; auto-revoke when stake outpoint spent.

| Case | Expected | Result |
|---|---|---:|
| stake-verifier bind challenge/verify valid Ed25519 owner sig, unspent outpoint | bound/VALID | PASS |
| replay same nonce | rejected nonce_reused | PASS |
| spent outpoint reverify | REVOKED stake_outpoint_spent | PASS |
| Core `anti_sybil_set_stake` valid bind, strict `require_stake_ownership_binding=true` | recorded | PASS |
| Core `anti_sybil_set_stake` bad signature, strict | rejected `stake_bind_invalid: invalid_stake_bind_signature` | PASS |
| Core `anti_sybil_set_stake` spent/unknown outpoint, strict | rejected `stake_bind_revoked: stake_outpoint_spent_or_unknown` | PASS |

## Stake Reorg Invalidation
| Case | Result |
|---|---:|
| Stake VALID before reorg; after canonical reorg stake tx missing on canonical chain, re-query | PASS - INVALID `stake tx_ref not found on chain` |

## Notes / Limits
- Evidence collected on VPS regtest (173.212.202.60:20175). Synthetic UTXO insert/delete used in controlled maintenance window for bind tests; cleaned up after tests.
- Multi-instance distributed state and public testnet acceptance not run in this scope.
- `phantomx-poi` is a legacy wrapper; `phantomx-pool` is a legacy stub; `phantomxd` already embeds verifier/pool subsystems (`--pool`, `--verifier`). Full external pool coordinator merge remains UD-5 scope, not an anti-sybil failure.
