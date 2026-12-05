# POI Heartbeat v1 (P1)

Status: pool-side endpoint implemented (`/api/poi/heartbeat/challenge`, `/api/poi/heartbeat`). Client rollout pending.

## Purpose
Bind a worker heartbeat to a worker-controlled Ed25519 key (challenge-response) so the pool can rate-limit/cap by real worker identity and IP/subnet. Label is metadata only; it never affects rewards.

## Endpoints

### 1) Challenge
`POST /api/poi/heartbeat/challenge`

Request JSON:
```json
{"worker_id":"w1"}
```

Response JSON:
```json
{
  "ok": true,
  "worker_id": "w1",
  "nonce": "<32-hex-random>",
  "expires_at_ms": 1760000000000,
  "payload": "PHX-POI-HEARTBEAT-v1|w1|<nonce>|<expires_at_ms>"
}
```

### 2) Heartbeat (signed)
`POST /api/poi/heartbeat`

Request JSON:
```json
{
  "worker_id": "w1",
  "ts_ms": 1760000000123,
  "nonce": "<nonce-from-challenge>",
  "pubkey_hex": "<32-byte-ed25519-pubkey-hex>",
  "signature_hex": "<64-byte-ed25519-signature-hex>",
  "requested_boost": 0.10,
  "server_verified": false
}
```

Signature is Ed25519 over the exact UTF-8 `payload` string returned by challenge.

Response JSON (accepted):
```json
{
  "ok": true,
  "worker_id": "w1",
  "heartbeat": "accepted",
  "subnet_key": "v4:1.2.3.0/24",
  "boost": {"base":1,"applied":0.0,"effective":1.0,"cap_reason":null}
}
```

## Rules
- Nonce single-use, expires (60s). Replay/expired nonce => 403.
- Signature must verify against provided pubkey.
- Boost is applied only when `server_verified=true` (server-side verified compute challenge). Clamp: `boost <= 0.15`.
- Subnet cap: IPv4 /24, IPv6 /64. When subnet active workers exceed cap, effective share is scaled and `cap_reason="subnet_cap"`.
- Legacy heartbeat (no signature) accepted only during transition period (`heartbeat.legacy_accept_until`, default `2027-01-01T00:00:00Z`) with no boost.

## Errors
- 400 `worker_id required`
- 400 `invalid_pubkey_or_signature_length`
- 400 `worker_id, nonce, pubkey_hex, signature_hex required` (after transition cutoff)
- 403 `unknown_or_expired_nonce`
- 403 `nonce_expired`
- 403 `invalid_signature`

## Size/interval
- Request/response < 1 KB.
- Recommended heartbeat interval: 10s (matches existing window).

## Client migration
- Old clients: may continue sending legacy heartbeat until `legacy_accept_until`.
- New clients: obtain challenge -> sign payload with worker Ed25519 key -> POST heartbeat.
- Qt/terminal/ESP32/browser: implement challenge+sign+send; keep worker private key local.
