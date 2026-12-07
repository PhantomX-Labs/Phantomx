# Checklist (Consensus branch)

## Regtest pool-only
- [x] Testnet/mainnet disabled in code (regtest only)
- [x] C++ unit tests pass (`phantomx_unit_tests`: 252 passed)
- [x] B8 E2E (2 nodes, 4 signers, external submitblock) LULUS
- [x] C12 real-interval 200 blocks (2s cadence) LULUS
- [x] C13 sync 500/2500/10000 + crash recovery PASS
- [x] poi-pool JS tests 24/24 PASS
- [x] G26 smoke 5 min (2 pools, 4 signers, 2 nodes) LULUS
- [ ] G26 full 1 hour LULUS (running)
- [ ] G27 finalized

## E
- [x] E18 block_evidence auto-capture + recheck in poi-pool sync; reorg/invalid-block E2E
- [ ] E19 dashboard/RPC/explorer field definitions (deprecated old fields) - partial
- [ ] E20 scan/replace Indonesian terms in code/docs (repo-only)
- [ ] E21 anti-sybil v4 (hash-chain audit, strict config outside regtest, <24h ramp 50%->100%, ASN offline hook default off)

## F
- [x] F22 RUN_YOUR_OWN_POOL/VERIFIER docs + setup scripts
- [x] F23 miner heartbeat includes pool_id + listpools selection
- [x] F24 ESP32-Miner heartbeat v1 skeleton (1-core/2-core)
- [x] F25 README/checklist updated

## Blockers (owner/infra)
- [ ] E18-E21 HA/failover multi-VPS+domain+TLS (infra)
- [ ] F22-F25 mainnet prep (owner keys/genesis/signature/soak)
