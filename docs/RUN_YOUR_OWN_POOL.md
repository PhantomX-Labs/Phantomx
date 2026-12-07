# Run Your Own Pool (regtest)

> Testnet/mainnet disabled. Regtest only.

## Prerequisites
- Built binaries: `build/bin/phantomxd`, `build/bin/phantomx-cli`
- Node.js 22+
- `poi-pool` repo

## Single command (one machine, multiple instances)

```bash
./scripts/setup_pool_instance.sh --name pool1 --rpc-port 18400 --p2p-port 18500 --stratum-port 3333
./scripts/setup_pool_instance.sh --name pool2 --rpc-port 18410 --p2p-port 18510 --stratum-port 3334
```

Each instance gets its own datadir, ports, PID/log files under `~/Music/Pengembangan/run/`.

## Manual
1. Start node (regtest): `phantomxd --regtest --datadir <dir> --rpc-port <p> --rpc-token <t> ...`
2. Configure `poi-pool/config/pool.yaml` (rpc_url, rpc_token, pool identity, reward address).
3. Start pool: `node index.js` (or systemd with PID file).
4. Register pool on-chain (poolregister tx) with bond per rules.
5. Submit blocks via pool block template path (`getpooltemplate` -> sign -> `submitblock`).

## Notes
- No `pkill` by process name; use PID files.
- Do not expose public endpoints without domain+TLS+Nginx+firewall.
- Pool reward goes to configured reward address; verifier share is on-chain by coinbase rules.
