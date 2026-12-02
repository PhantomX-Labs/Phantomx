# Migration: Unified Daemon Subsystems (UD)

This document describes the migration from standalone `phantomx-poi` / `phantomx-pool` binaries to `phantomxd` subsystem flags/config.

## Status

- **UD-1–4:** functional for current smoke paths (CLI HTTP RPC, daemon flags/config, reusable verifier service, embedded verifier lifecycle).
- **UD-5:** partial. `phantomxd --pool` provides embedded pool ledger/status only by default (`pool.coordinator_mode=ledger_only`). Transitional `managed_external` can supervise an external coordinator command. **Official pool coordinator logic remains external `poi-pool` until full in-daemon UD-5 is implemented and E2E-tested.**
- **UD-6:** done (binary merge). `phantomx-poi` and `phantomx-pool` no longer built/installed as separate binaries; `phantomxd` is the single service binary with `--verifier`/`--pool` subsystems.

## Preferred configuration

```ini
# Verifier subsystem
verifier.enabled=1
verifier.mode=verifier
verifier.id=verifier-01
verifier.owner=<owner>
verifier.address=<payout-address>
verifier.endpoint=verifier.example.net:9000
verifier.key_file=/var/lib/phantomx/verifier.key
# Dev/regtest only, explicit opt-in:
# verifier.auto_activate=1
# verifier.admin_token=<admin-token>  # or PHANTOMX_ADMIN_TOKEN

# Pool subsystem (embedded ledger/status)
pool.enabled=1
pool.listen=0.0.0.0:8750
pool.api_listen=127.0.0.1:8751
pool.coordinator_mode=ledger_only
# Transitional managed external coordinator (e.g. poi-pool):
# pool.coordinator_mode=managed_external
# pool.coordinator_command=node /opt/poi-pool/bin/pool.js start --foreground
# pool.coordinator_workdir=/opt/poi-pool
# pool.coordinator_log_file=/var/log/phantomx/pool-coordinator.log
```

## Operational checks

```bash
phantomx-cli --rpc http://127.0.0.1:8332 --rpc-token <token> getsubsystems
phantomx-cli --rpc http://127.0.0.1:8332 --rpc-token <token> verifier_service_status
phantomx-cli --rpc http://127.0.0.1:8332 --rpc-token <token> pool_service_status
```

## Deprecation policy

- `phantomx-poi` / `phantomx-pool` are no longer built/installed as separate binaries. Use `phantomxd --verifier` / `phantomxd --pool`.
- Do **not** claim `phantomxd --pool` as a full pool coordinator until UD-5 is complete. Transitional `managed_external` can supervise external `poi-pool`.
- Auto-activate is dev/regtest opt-in; blocked by default on mainnet.
