# D14 Activation Evidence Gap Review (P3)

**Time (UTC):** 2026-11-30T12:47:04Z  
**Decision:** no consensus-visible Core activation was performed. Mainnet remains **NO-GO**. Owner testnet **GO / READY** is unchanged.

This review separates isolated regtest evidence from the real public testnet validation the owner requires before activation. Source: `docs/evidence/live/README.md` and `docs/evidence/live/evidence.json`.

## Evidence already recorded

| Gate | Isolated evidence |
|---|---|
| Two independent pools | Pool A: 2 workers / 60 attested shares; Pool B: 4 workers / 240 attested shares. |
| Public verifiers | 4 registered, PoP-verified, online verifiers. |
| Aggregators | 2 registered and activated aggregators. |
| BFT operators | 4 distinct validators, 10 voting power each, 3-of-4 quorum; `bft_propose` rejected self-proposal. |
| Bootstrap / I6 | Enforcing Core proved one bootstrap verifier before height `8000`, activation at `8000`, `20,000 PHX` threshold, bootstrap quorum `1`, and rejection of random verifier registration before activation. |
| Negative tests | 1 PHX spend revokes eligibility; duplicate node/address binding rejected; conflicting/non-canonical and expired certificates rejected; fake attestation rejected; wrong config reward address rejected; self-attestation rejected. |
| No-stall and allocation | Soft cap `0.70`, 10,000/10,000 slots assigned over 100 epochs, and 6 consecutive live blocks. |
| Coinbase binding | All 6 live coinbases paid the verifier-attested pool reward script; none paid the deliberately wrong config reward address. |
| No PHX spent | 0 non-coinbase transactions across the isolated live chain; no PHX transferred, burned, or paid for attestation, aggregation, or finalization. |
| Production gates | No live attested session means no production block; `bft_propose` rejects non-pool-authorized candidates. |

The historical unit run recorded 185 passed / 0 failed. The current working tree later recorded 186 passed / 0 failed. Both are isolated test evidence, not public testnet evidence.

## Gaps before consensus-visible activation

1. **Owner acceptance:** the owner has not yet reviewed the D14 evidence as the activation gate. The existing owner TESTNET GO decision is a deployment-status decision, not consensus activation.
2. **Public testnet evidence:** the isolated regtest run is not a public testnet run. It does not prove independent failure domains, public DNS/proxy stability, or adversarial internet conditions.
3. **Real eligibility accumulation:** isolated evidence proves the `8000` threshold rule and spend revocation, but not live accumulation of `20,000 PHX` by the bootstrap verifier from the 10% reward before a public activation.
4. **Long-run distribution:** 6 live blocks plus a 100-epoch deterministic simulation are not a long-running public distribution sample. A soak window and per-pool metrics are required.
5. **Independent verifier domains:** 4 validators on 2 VPS remain 2 physical failure domains. Public activation needs the owner decision from P2.
6. **Runtime hardening:** authenticated worker delivery, full governance/slashing enforcement, crash-safe WAL replay as primary recovery, VRF/randomness, and full BftEngine-to-P2P wiring remain open.
7. **Formal/adversarial proof:** TLC/Apalache or equivalent model checking and long-running partition/Byzantine/collusion cluster evidence are not complete.
8. **Operations:** signed identity, eligibility enforcement, TLS, funded reward wallet, monitoring, backup/restore drill, and incident runbook must be proven on the public testnet.

## Gate status

| Item | Status |
|---|---|
| Isolated D14 two-pool regtest | Recorded |
| Isolated negative tests | Recorded |
| Isolated coinbase/reward binding | Recorded |
| Current unit suite | 186 passed / 0 failed |
| Owner review of D14 as activation gate | Open |
| Public testnet validation | Open |
| Public eligibility and identity | Open |
| Long-running soak | Open |
| Formal/adversarial evidence | Open |
| Consensus-visible activation | **Not performed** |
| Mainnet | **NO-GO** |
