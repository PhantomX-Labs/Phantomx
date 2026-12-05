# PoI Heartbeat v1 (Draft, regtest-first)

Status: draft for regtest implementation. English (repo doc).

## Goal

Provide a lightweight, pool-only liveness and bandwidth/compute verification signal for all supported devices (ESP32/Arduino 1-core and 2-core, OpenWrt routers, Android Termux, NAS, Linux/Windows/macOS terminals, browser, Qt wallet) using the same pool protocol.

The heartbeat does **not** grant consensus authority. Consensus remains pool-only and is enforced by PHXATT1 + verifier quorum (see pool-only consensus spec).

## Device support

All devices use the same heartbeat v1 protocol over pool HTTP(S):

- ESP32/Arduino: ESP32-C3/S2 (1 core), ESP32/S3 (2 cores)
- Router: OpenWrt
- Android: Termux
- NAS / server
- Terminal: Linux/Windows/macOS
- Browser
- Qt wallet

## Verification flow

1. **Initial adaptive throughput probe (server-driven)**
   - Server starts with a small payload and increases gradually.
   - Stops when a single probe step takes > 3 seconds or when the device size limit is reached.
   - Size limits: small for ESP32-class devices, up to ~25 MB for PC-class devices.
   - Measures download throughput, upload throughput, and latency.
   - The measured peak is recorded as `P_puncak`.

2. **Initial CPU compute challenge (boost measurement)**
   - Server issues a CPU challenge (see below) during initial verification.
   - Result determines compute boost. No device label or core count is trusted.

3. **Heartbeat (steady state)**
   - Ed25519-signed heartbeat, < 1 KB payload, every 60 seconds (configurable).
   - Server responds with a nonce/challenge window for the next heartbeat (anti-replay).

4. **Random spot-check (1-6 hours)**
   - Small probe (256 KB - 1 MB) + small CPU challenge.
   - If measured result < 50% of initial value, worker is flagged and must re-verify.
   - Re-verification is required when IP/subnet changes or `P_puncak` is older than 7 days.

## Heartbeat message (v1)

Worker -> pool (JSON, signed):

```json
{
  "v": 1,
  "type": "heartbeat",
  "worker_id": "<id>",
  "address": "<reward_address>",
  "ts": 1730000000,
  "nonce": "<server_nonce>",
  "cap_mbps": 100.0,
  "rtt_ms": 40,
  "sig": "<ed25519 signature hex>"
}
```

Signature domain (example, deterministic): `PHXHB1|<network>|<worker_id>|<ts>|<nonce>|<cap_mbps>|<rtt_ms>`

Server verifies Ed25519 signature, nonce freshness, and timestamp window. Replayed nonce is rejected.

## CPU compute challenge (CPU, not GPU)

- Server generates `N` independent sub-challenges (e.g., small SHA-256 hash chains), so work can run in parallel across all cores.
- Memory-light: < 32 KB per sub-challenge (ESP32 1-core friendly).
- Time-bounded; server verifies a random sample of results.
- Core count and device label are NOT reported and NOT used. Only measured result counts.

Challenge response (concept):

```json
{
  "v": 1,
  "type": "challenge_response",
  "worker_id": "<id>",
  "challenge_id": "<id>",
  "solutions": ["..."],
  "elapsed_ms": 1200,
  "sig": "<ed25519 signature hex>"
}
```

## PoI Power formula (deterministic, fixed-point in implementation)

- `B = clamp(min(download_mbps, upload_mbps), 0, 1000)`
- `S = log2(1+B) / log2(1001)`
- `P = 50 + 50*S`  (range 50..100)
- `fL = 1.0` if latency <= 50 ms; linear down to `0.85` at >= 500 ms
- `R = subchallenges_correct_per_sec / ESP32_C3_1CORE_REF`
- `R_max = DESKTOP_8CORE_REF / ESP32_C3_1CORE_REF` (above R_max, boost stays max)
- `boost = 0.15 * min(1, log2(1+R) / log2(1+R_max))` (max 15%)
- `uptime = successful_heartbeats / expected_heartbeats` (24h window)
- `P_tampil = P_puncak * fL * (1+boost)` (displayed on dashboard/explorer)
- `P_live   = min(P_terkini, P_puncak) * fL * (1+boost) * uptime` (used for reward/share)

Subnet cap is applied to `P_live`: /24 (IPv4) and /64 (IPv6). Pool total PoI power = sum of `P_live`.

## Targets (acceptance)

- Boost: ESP32-C3/S2 (1 core) ~1%, ESP32/S3 (2 cores) ~2%, router 2-4 cores ~4%, Termux 4-8 cores ~8%, PC 8+ cores 15%.
- PoI power: ESP32 ~8 Mbps -> ~68; Termux/router ~50 Mbps -> ~83-86; PC 500 Mbps + full boost -> ~109. PC/ESP32 ratio <= 2.
- A client claiming many cores without matching challenge results gets no boost.
- Device label spoofing does not change result.
- Lowering bandwidth after verification lowers `P_live`, keeps `P_tampil`, and spot-check flags the worker.
- Many workers in one subnet are capped.

## Examples

### ESP32-C3 (1 core)
- Throughput: 8 Mbps down/up, latency 40 ms
- `P ~= 68` (bandwidth), `fL = 1.0`, boost ~1%
- `P_tampil ~= 69`, `P_live ~= 69 * uptime`

### ESP32-S3 (2 cores)
- Similar bandwidth to ESP32-C3 but higher compute challenge result -> boost ~2%
- `P_tampil` slightly higher than 1-core ESP32 at same bandwidth

### OpenWrt router (2-4 cores)
- Throughput: 50 Mbps, latency 30 ms
- `P ~= 83`, boost ~4%
- `P_tampil ~= 86`

### Termux (4-8 cores)
- Throughput: 50 Mbps, latency 35 ms
- `P ~= 83`, boost ~8%
- `P_tampil ~= 90`

### PC (8+ cores)
- Throughput: 500 Mbps, latency 20 ms
- `P ~= 95`, boost 15% (capped at R_max)
- `P_tampil ~= 109`

## Security notes

- Never trust client-reported core count or device type.
- Server generates and verifies challenges; verify random samples.
- Bind heartbeat to Ed25519 key and server nonce (anti-replay).
- Apply subnet cap on `P_live` (anti-Sybil).
- Spot-check and re-verification prevent "verify high then throttle" abuse.
