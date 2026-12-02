# PHANTOMX_PRODUCTION_TESTNET_BASELINE

## Snapshot
- Date: 2026-12-03
- Repo: PhantomX `d7bdadd` (Develop)
- VPS: `173.212.202.60:20175` (authorized operator access), Ubuntu, ufw active, disk 15% used.
- Scope: Phase A baseline audit (read-only inspection + repo review). No production/testnet deployment performed.

## Status legend
READY / PARTIALLY_READY / NOT_READY / BLOCKED_EXTERNAL

## Component baseline

| Component | Status | Evidence / Notes |
|---|---:|---|
| PhantomX Core build/tests (local) | READY | `cmake --build build -j4 --target phantomxd` PASS; `ctest --test-dir build --output-on-failure` 9/9 PASS (recent). |
| Regtest VPS runtime | READY | 4 regtest nodes active on 127.0.0.1 RPC/P2P; synced h6 at snapshot. |
| Public testnet config/release candidate | NOT_READY | No testnet chain params/genesis/seed config deployed. Current nodes run regtest. |
| P2P/RPC binding separation | PARTIALLY_READY | Regtest RPC/P2P bound to 127.0.0.1. UFW allows 18750-18753/tcp from anywhere (rule exists) but nodes are not public-testnet configured. |
| Public RPC exposure control | NOT_READY | No public testnet RPC profile. Pool dashboard/stratum bind 0.0.0.0:3000/3333; ufw default deny incoming may block externally, but service binding is overly broad. Nginx 80 open. |
| Admin RPC hardening | PARTIALLY_READY | Regtest RPC on localhost with token. No public testnet admin-surface review complete. |
| TLS/mTLS (internal security services) | PARTIALLY_READY | audit-sink/policy-authority/stake-verifier active with TLS certs on 10.129.215.230:8787-8789; self-managed certs in /etc/phantomx-security/tls. No managed CA/rotation/revocation. |
| Stake verifier | PARTIALLY_READY | `STAKE_BACKEND=phantomx-rpc`, authoritative=true, but `STAKE_EXPECTED_CHAIN=regtest`, RPC points to 127.0.0.1:18740 regtest, min_confirmations=1, require_finality=false. Not testnet-configured. |
| Audit pipeline | PARTIALLY_READY | Core->audit-sink delivery validated previously; audit-sink fsync/hash-chain/idempotent. No WORM Object Lock provider. |
| WORM immutable storage | BLOCKED_EXTERNAL | No Object Lock/Compliance provider/credentials/evidence. Local disk not WORM. |
| HSM/KMS custody | BLOCKED_EXTERNAL | No production HSM/KMS. File/env-based keys/tokens present. |
| Managed CA lifecycle | BLOCKED_EXTERNAL | Self-managed certs only; no automated renewal/CRL/OCSP/CA rotation. |
| Monitoring/alerting | NOT_READY | No Prometheus/Grafana/alertmanager/SIEM stack observed; no alert rules for chain divergence, audit backlog, cert expiry, etc. |
| Backup/restore | NOT_READY | No cron backups; no /opt backup scripts; restore not tested as DR procedure. Disk 15% used. |
| Firewall/host hardening | PARTIALLY_READY | ufw active, default deny incoming. fail2ban inactive. SSH/root/public services need hardening review. 22/80/443/18750-18753/20175 open; 3000/3333 not allowed but bound 0.0.0.0. |
| Secrets management | PARTIALLY_READY | Secrets in env/config files (redacted). No vault/KMS workflow evidenced. No secrets in repo intended; reports must not include secrets. |
| Public testnet deployment | NOT_DEPLOYED | No public testnet endpoints/DNS/acceptance evidence. |
| RC2 reorg consensus | INCOMPLETE | No fork-choice/reorg engine; controlled reorg NOT_RUN/failed prior; stake reorg invalidation NOT_VALIDATED. |

## Key risks (must be disclosed)
- RC2 incomplete: chain cannot reorg; stake invalidation after reorg not validated. Public testnet must be labeled experimental with consensus/reorg limitation.
- Testnet infra not deployed; current VPS is regtest.
- WORM/HSM/managed CA external blockers remain.
- Pool/dashboard exposed on 0.0.0.0; verify ufw/proxy before public exposure.
- No monitoring/backup/restore evidence.

## Next Phase A->B actions
1. Define testnet chain params/genesis/seed/ports/config profile; separate from regtest.
2. Harden RPC exposure, reverse proxy, auth, rate limits, firewall.
3. Reconfigure stake verifier for testnet (not regtest) when testnet deployed.
4. Add monitoring, backup/restore drills, alerting.
5. Prepare public deployment only with authorization, DNS/TLS/secrets/rollback.
