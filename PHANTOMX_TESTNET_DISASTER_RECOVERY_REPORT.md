# PHANTOMX_TESTNET_DISASTER_RECOVERY_REPORT

## Status
NOT_READY (no tested backup/restore procedure)

## Current state
- VPS disk 15% used. No backup cron/scripts observed.
- Regtest data dirs exist under /var/lib/phantomx.
- Security service state under /var/lib/phantomx-security.

## Required
- Scheduled backups: node data, chain DB snapshots, security service state, audit logs, configs, certs (not private keys in insecure backups), pool DB.
- Encrypted backup storage, access control, retention.
- Restore drills: node restore, audit sink restore, stake verifier state restore, pool DB restore.
- RTO/RPO defined and measured.
- Runbook with exact commands and rollback.

## Evidence
- No restore test executed. **NOT_READY**.
