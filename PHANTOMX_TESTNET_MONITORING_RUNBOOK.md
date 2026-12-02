# PHANTOMX_TESTNET_MONITORING_RUNBOOK

## Status
NOT_READY (no monitoring stack deployed)

## Required monitoring
- Node uptime, block height, tip hash, peer count, peer disconnect rate, chain tip divergence.
- RPC health/auth failures, P2P port health.
- Stake verifier healthz, decision rates, fail-closed counts, backend unavailable.
- Audit sink delivery success/failure, spool backlog, sequence continuity, disk usage.
- CPU/memory/disk/inode, TLS cert expiry, service restart frequency.
- Nginx/proxy errors, rate limit hits.

## Required alerts
- Chain divergence / tip mismatch across nodes.
- Block production stalled.
- Peer isolation.
- RPC unavailable or high error rate.
- Stake verifier unhealthy or authoritative=false.
- Audit delivery failure / spool growth.
- Disk >80/90%.
- Cert expiry <30/14/7 days.
- Repeated service crashes/restart loops.

## Current gap
No Prometheus/Grafana/Alertmanager/Loki/SIEM observed. Cloudflared/nginx present but not a monitoring stack. Implement before public testnet GO.
