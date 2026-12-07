# Run Your Own Verifier (regtest)

> Testnet/mainnet disabled. Regtest only.

## Prerequisites
- Built `phantomxd`/`phantomx-cli`
- Verifier keypair (Ed25519)

## Single command (multiple instances per machine)

```bash
./scripts/setup_verifier_instance.sh --name verifier1 --rpc-port 18600 --p2p-port 18700
./scripts/setup_verifier_instance.sh --name verifier2 --rpc-port 18610 --p2p-port 18710
```

Each instance uses its own datadir/ports/PID/log.

## Manual
1. Generate keypair and register verifier role on-chain (bond 500 from activation height).
2. Start node with verifier config.
3. Run verifier signer process (external signer; private key not in pool config).
4. Monitor via `phantomx-cli verifier_list` / dashboard.

## Notes
- Committee selection is deterministic per cycle; quorum required for attestation.
- Verifier reward is paid by coinbase (10%) to active verifier turn/leader per rules.
- No `pkill` by process name; use PID files.
