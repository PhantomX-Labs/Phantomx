# PhantomX RPC Reference

## Overview

PhantomX provides a JSON-RPC-style method dispatch foundation with authentication, authorization, rate limiting, error codes, and audit logging. The CLI (`phantomx-cli` / `apps/phantomx-cli`) accesses allowed functions through RPC dispatch.

This is a foundation implementation: method handlers are registered in-process; production deployment should expose them over authenticated transport (HTTP/TLS or Unix socket) with persistent audit storage.

## Request / Response

### Request

```json
{
  "id": "1",
  "method": "getblockcount",
  "params": { "key": "value" },
  "auth_token": "<token>"
}
```

### Success Response

```json
{
  "id": "1",
  "result": { "method": "getblockcount", "status": "foundation" },
  "error": null
}
```

### Error Response

```json
{
  "id": "1",
  "result": null,
  "error": { "code": -32601, "message": "method not found" }
}
```

## Error Codes

| Code | Name | Meaning |
|---:|---|---|
| 0 | OK | Success |
| -32600 | Invalid Request | Malformed request |
| -32601 | Method Not Found | Unknown method |
| -32602 | Invalid Params | Missing/invalid params |
| -32603 | Internal Error | Handler failure |
| -32001 | Unauthorized | Missing/invalid auth token |
| -32002 | Forbidden | Authenticated but not authorized for method |
| -32003 | Rate Limited | Request limit exceeded |

## Authentication / Authorization

- Every RPC call requires `auth_token`.
- Users are configured with token, name, and allowed method list.
- Empty allowed method list means all registered methods are allowed for that user (admin/dev policy; production should default deny).
- CLI uses `--rpc-token` and `--rpc-user`.

## Rate Limits

- Configurable per-server: `max_requests_per_window`, `window_seconds`.
- Rate limiting is applied after auth/authz and before handler execution.
- Exceeded requests return `-32003 Rate Limited` and are audit-logged.

## Audit Log

Each RPC call records an audit entry:

- timestamp
- user
- method
- allowed
- success
- detail

Production should persist audit logs append-only and protect them from tampering.

## Method Groups

### Node RPC
- `getnodeinfo`
- `getnetworkinfo`
- `getblockchaininfo`
- `getpeerinfo`
- `getconnectioncount`

### Blockchain RPC
- `getblockcount`
- `getbestblockhash`
- `getblock`
- `getblockhash`
- `gettransaction`
- `sendrawtransaction`
- `getcheckpointstatus` — built-in chainparams checkpoint descriptor, state, reason, and last verification
- `verifycheckpoints` — replay active chain from genesis and verify all reached checkpoints

`getblockchaininfo` also reports `assumeutxo_enabled`, `assumeutxo_state`,
`assumeutxo_reason`, `assumeutxo_height`, and `resync_required`. All RPC result
values are strings. When `resync_required=true`, `generatetoaddress`,
`generateblock`, `produce_attested_block`, and `submitblock` return `forbidden`.
Peer block import remains allowed only when it continues the rebuilt genesis
tip; the flag clears after the full replay passes every checkpoint.

### Wallet RPC
- `getnewaddress`
- `getbalance`
- `listtransactions`
- `sendtoaddress` — `amount` and optional `fee` are PHX amounts (`10`, `0.5`, `0.001`), not atom counts
- `sendmany` — `amounts_json` maps each reward address to a PHX amount (number or numeric string); optional `fee` is one PHX amount charged once for the whole batch. Responses keep exact integer fields such as `total_atoms` for accounting.
- `backupwallet`

### PoI RPC
- `getpoistats`
- `getcontributions`
- `getpoievidence`
- `getepochinfo`

### Verifier RPC
- `getverifierinfo`
- `getverifierjobs`
- `getverificationresult`

### Pool RPC
- `getpoolinfo`
- `getpoolworkers`
- `getpoolrewards`

## CLI

`phantomx-cli <method> [--key value ...] --rpc-token <token>`

- CLI dispatches commands through RPC.
- `--help` shows CLI options; running with no command lists registered RPC methods.
- In foundation mode, dispatch is in-process; production can point `--rpc` to a remote authenticated RPC endpoint.

## Files

- `include/phantomx/rpc/rpc.hpp`
- `src/rpc/rpc.cpp`
- `apps/phantomx-cli/main.cpp`
- `tests/unit/test_rpc.cpp`
- `docs/RPC_REFERENCE.md`

## Verified PoI Throughput

`poi_measurement_attest` and `poi_measurement_withdraw` are pool-only RPC
methods. The MiningPool authenticates each sample with a double SHA256 MAC over
a canonical pipe-delimited payload. The secret is
`pool.measurement_shared_secret` from `PHANTOMX_POI_MASTER_CONF`, or
`pool.session_shared_secret` when the measurement secret is not configured.
No wallet-supplied Mbps, RTT, jitter, or declared capacity is accepted.

`getpoiinfo` exposes the resulting authoritative fields:

- `poi_power_bytes_per_sec` / `poi_power_display`: sum of each active worker's
  verified effective rate, `min(download, upload)`, in binary units with `/s`.
- `measured_download_bytes_per_sec` / `measured_upload_bytes_per_sec` and their
  `*_display` forms: aggregate pool-observed rates.
- `measurement_status`, `measurement_availability`, `measurement_source`,
  `measurement_age_seconds`, `measurement_sample_count`, `measurement_reason`.
- `declared_capacity_bytes` / `declared_capacity_display`: configuration only,
  never used as PoI Power or as proof of internet throughput.
- `poi_threshold_bytes` / `poi_threshold_display`: `not_available`.

A sample is accepted only while the worker's PoI participant is running or a
matching authorized pool session exists. Samples expire after
`metrics.measurement_ttl_seconds` (180 by default). `stoppoi`, session clear,
and `poi_measurement_withdraw` remove live readings immediately. Cumulative
units and shares are accounting-only (`cumulative_visibility=internal`) and are
rendered only by the Qt wallet.
