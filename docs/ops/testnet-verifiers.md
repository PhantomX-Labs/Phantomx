# Testnet Verifier Signers (Pool-only R1)

Status: testnet pool-only **DISABLED in chainparams** (regtest focus / testnet ditunda). Planned activation_height placeholder `200000` (must be set to `current_testnet_height_at_deploy + 60480` before deploy). Mainnet disabled.

## Verifier set (4-of-4, threshold 3-of-4)

| Verifier | Pubkey (hex, Ed25519) |
|---|---|
| verifier1 | d9abc07f4010d0ca18c2cd4f3e8138e3e330d47df04db97a3512c07a99389337 |
| verifier2 | fe97101c0f0128e4c9ad47d94c95d047ce008a76570c6db728c30b10332a34f8 |
| verifier3 | 16a4cddfc8650cad6da3b4392d4a2f3d13a9741db4a82c4d87cb715e32888ae3 |
| verifier4 | 1fcdc95947446182548e258597190d3f7d81223f1fd80d51e5fe4d953288ed4d |

Pubkeys match `/home/ubuntu/Music/verifier/verifiers.json` and chainparams (`src/consensus/pool_only.cpp`). **No private keys in this document.**

## Key storage (testnet)

- Current key material location (local operator machine): `/home/ubuntu/Music/verifier/` (`verifier{1..4}.seed.hex`, `verifier{1..4}.secret64.hex`, `verifier{1..4}.pub.hex`, `verifiers.json`).
- Files must be `chmod 600`, directory `chmod 700`, owned by the signer service user.
- **Never commit key files** (`.gitignore` blocks `*.seed*`, `*.secret*`, `verifier*.secret*.*`, `verifier*.seed.*`).
- Before mainnet: move to dedicated secret storage/HSM/KMS flow (current local-file storage is accepted testnet-only risk).

## Process layout (required)

Run **4 separate signer processes**, one per verifier key. Each has its own:
- key dir: `/etc/phantomx/verifiers/verifierN/` (or equivalent) containing only that verifier's key file (chmod 600)
- state dir: `/var/lib/phantomx/verifier-signer/verifierN/` (anti-double-sign state, fsync)
- evidence dir: `/var/lib/phantomx/verifier-signer/verifierN/evidence/`
- listen socket/port (one per signer)

Recommended env per process:
```bash
PHX_VERIFIER_KEY_FILE=/etc/phantomx/verifiers/verifier1/key.seed.hex
PHX_VERIFIER_SIGNER_STATE=/var/lib/phantomx/verifier-signer/verifier1/state.json
PHX_VERIFIER_EVIDENCE_DIR=/var/lib/phantomx/verifier-signer/verifier1/evidence
```

The reference signer is `scripts/verifier-signer.js` (stdin JSON -> stdout JSON). For production wiring, run it behind a small per-verifier HTTP/stdin service wrapper (one port/socket per verifier) and configure pool `PHX_POOL_ONLY_SIGNER_CMDS` / signer_cmd list to call the 4 endpoints.

## Start / stop / restart / status (template)

Example (per verifier, systemd template `phantomx-verifier-signer@.service`):
```bash
sudo systemctl start phantomx-verifier-signer@1
sudo systemctl stop phantomx-verifier-signer@1
sudo systemctl restart phantomx-verifier-signer@1
sudo systemctl status phantomx-verifier-signer@1 --no-pager
journalctl -u phantomx-verifier-signer@1 -n 100 --no-pager
```

Health/status check:
- process up and listening on its own port/socket
- `state.json` writable and fsync-capable
- test sign request returns `ok:true` and same request returns `idempotent:true`
- conflicting request for same height returns `double_sign_refused` and writes evidence file

## Distribution / risk

- **Required:** 4 signers = 4 separate processes. 
- **Preferred:** spread across >=2 machines.
- **Current (this environment):** only 1 machine confirmed (`/home/ubuntu`). **RISK (must be resolved before mainnet):** all 4 signers on one machine / one failure domain. For testnet this is an accepted temporary risk; do not carry to mainnet.

## Pool wiring

Pool must not hold verifier private keys. Pool calls signers in parallel with per-signer timeout; proceeds when >=3 valid signatures collected; assembles PHXATT1 and submits. Signer failures are logged.

## Activation safety

- Do not deploy upgraded node/pool before confirming `current_testnet_height + 60480` activation height.
- If node reaches activation height without >=3 signers available, block production stalls (no valid PHXATT1 quorum) until signers are available. (Confirmed by regtest: unsigned/insufficient-signature blocks rejected post-activation.)
