# PhantomX Verifier Integration Guide

## Status

This guide describes how to run and integrate a PhantomX verifier with the current Core implementation. It covers node configuration, the operator RPC registration flow, eligibility requirements, heartbeat/liveness, and PoI attestation submission.

For the protocol design and target model, see [VERIFIER_PROTOCOL.md](VERIFIER_PROTOCOL.md). For PoI evidence concepts, see [PROOF_OF_INTERNET.md](PROOF_OF_INTERNET.md).

> **Consensus note:** PoI verifiers attest to PoI evidence and candidate block data. They do **not** finalize blocks. BFT validators/operators apply the finalization stamp to pool-authorized candidates backed by verifier attestations.

## Integration Overview

A verifier integration has four main responsibilities:

1. **Register** a verifier identity with proof-of-possession (PoP).
2. **Maintain eligibility** by satisfying network policy and sending heartbeats.
3. **Receive/observe verification work** (challenge, assignment, or candidate block context, depending on deployment mode).
4. **Submit signed attestations** for valid PoI evidence/candidate blocks.

Current RPC methods used by verifier integrations:

| Method | Purpose | Auth / Gate |
|---|---|---|
| `verifier_register_challenge` | Issue a one-time PoP challenge | Node RPC auth token |
| `verifier_register` | Register or update a verifier identity after PoP verification | Node RPC auth token; optional `PHANTOMX_VERIFIER_REG_TOKEN` |
| `verifier_set_status` | Admin status transition (`PENDING`, `ACTIVE`, `SUSPENDED`, `REVOKED`, `EXPIRED`) | `PHANTOMX_ADMIN_TOKEN` |
| `verifier_heartbeat` | Refresh verifier liveness signal | Node RPC auth token; optional `PHANTOMX_VERIFIER_REG_TOKEN` |
| `verifier_list` | List registered verifiers and computed online/offline state | Node RPC auth token |
| `poi_submit_attestation` | Submit a signed PoI block attestation | Node RPC auth token; verifier must be registered, node-bound, and eligible |

> **Note:** `getverifierinfo`, `getverifierjobs`, and `getverificationresult` are present in RPC reference as foundation/legacy entries; the primary current integration flow is the `verifier_*` and `poi_submit_attestation` methods above.

## Running a Verifier

This section describes the practical operator flow: configure a node, run it, register a verifier identity, activate it, and keep it alive.

> **Current implementation note:** PhantomX supports an embedded verifier subsystem in `phantomxd` (`--verifier` / `verifier.enabled=1`). Standalone `phantomx-poi` and `phantomx-pool` binaries have been removed; use `phantomxd` subsystems. For manual/debug flows, the RPC procedure below remains valid.

### 1. Build PhantomX

Build the node and CLI from the repository root:

```bash
cmake -S . -B build
cmake --build build -j
```

Useful binaries after build:

| Binary | Purpose |
|---|---|
| `build/phantomxd` | PhantomX node daemon (RPC server, chain, PoI/finality logic) |
| `build/phantomx-cli` | CLI for RPC interaction |
| `build/phantomxd` | Also runs embedded verifier/pool subsystems when enabled |

### 2. Configure `phantomxd`

Create or edit your node config file (for example `~/.phantomx/phantomx.conf`, or a custom path passed with `--config`). Minimum verifier-related settings depend on your deployment.

**Example: local/dev verifier testing**

```ini
# Network
# testnet=1
# regtest=1

# RPC
server=1
rpcbind=127.0.0.1
rpcport=8332
rpcuser=rpcuser
rpcpassword=replace-with-strong-password

# PoI / verifier attestation
verification.enabled=true
verification.require_verifier_attestation=true
verification.require_aggregator_certificate=false
verification.require_bft_qc=false
verification.min_quorum=1

# I6 eligibility enforcement (disable only for local/dev harnesses)
verifier.eligibility_enforcement=false
```

**Example: public/testnet-style verifier settings**

```ini
verification.enabled=true
verification.require_verifier_attestation=true
verification.require_aggregator_certificate=true
verification.certificate_required=true
verification.min_quorum=1

# Public deployments should enforce eligibility
verifier.eligibility_enforcement=true
```

Set admin/registration tokens as environment variables before starting the node when needed:

```bash
export PHANTOMX_ADMIN_TOKEN="replace-with-admin-token"
# Optional: require an extra token for verifier_register/verifier_heartbeat
export PHANTOMX_VERIFIER_REG_TOKEN="replace-with-registration-token"
```

> **Security:** Bind RPC to localhost or a trusted private interface. Do not expose `rpcpassword`, `PHANTOMX_ADMIN_TOKEN`, or `PHANTOMX_VERIFIER_REG_TOKEN` publicly.

### 3. Start the node

```bash
./build/phantomxd --config /path/to/phantomx.conf
```

For regtest/testnet, use the appropriate network flag/config used by your deployment. Confirm RPC is reachable before registering:

```bash
curl -s http://127.0.0.1:8332 \
  -H 'Content-Type: application/json' \
  -d '{"id":"1","method":"getblockchaininfo","token":"replace-with-rpc-token","params":{}}'
```

### 3b. Preferred: enable embedded verifier subsystem in `phantomxd`

To run verifier as part of the unified daemon, enable it by flag or config:

```bash
./build/phantomxd --config /path/to/phantomx.conf --verifier
```

Or in config:

```ini
verifier.enabled=1
verifier.mode=verifier
verifier.id=verifier-01
verifier.owner=<owner-or-operator-id>
verifier.address=<phantomx-payout-address>
verifier.endpoint=verifier.example.net:9000
verifier.key_file=/path/to/verifier.key
verifier.reg_token=<optional-reg-token>
verifier.eligibility_utxo=<txid:vout>   # when I6 enforcement is active

# Optional dev/regtest auto-activation (OFF by default).
# Requires explicit opt-in AND admin token. Blocked on mainnet unless
# verifier.auto_activate_allow_mainnet=true is explicitly set.
# verifier.auto_activate=1
# verifier.admin_token=<admin-token-or-env PHANTOMX_ADMIN_TOKEN>
# verifier.retry_interval_seconds=5
```

The embedded service uses the PoP challenge/signature registration flow, stores/loads the Ed25519 key from `verifier.key_file`, and sends periodic heartbeats. Check status via RPC:

```bash
./build/phantomx-cli --rpc http://127.0.0.1:8332 --rpc-token <token> verifier_service_status
```

### 4. Generate a verifier Ed25519 keypair

The verifier identity is an Ed25519 keypair. Keep the private key secret; the public key is registered as `pubkey` (and `node_pubkey` under I6 enforcement).

Example using Python (`cryptography` package):

```python
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
from cryptography.hazmat.primitives import serialization

priv = Ed25519PrivateKey.generate()
pub = priv.public_key().public_bytes(
    encoding=serialization.Encoding.Raw,
    format=serialization.PublicFormat.Raw,
)
raw_priv = priv.private_bytes(
    encoding=serialization.Encoding.Raw,
    format=serialization.PrivateFormat.Raw,
    encryption_algorithm=serialization.NoEncryption(),
)
print("pubkey_hex=" + pub.hex())
print("privkey_hex=" + raw_priv.hex())  # store securely
```

### 5. Register the verifier (PoP challenge flow)

#### 5.1 Request challenge

```bash
curl -s http://127.0.0.1:8332 \
  -H 'Content-Type: application/json' \
  -d '{
    "id":"1",
    "method":"verifier_register_challenge",
    "token":"replace-with-rpc-token",
    "params":{
      "id":"verifier-01",
      "pubkey":"<32-byte-ed25519-pubkey-hex>",
      "owner":"<owner-or-operator-id>"
    }
  }'
```

Save `challenge_id` and `payload_hex` from the response.

#### 5.2 Sign `payload_hex`

Sign the **raw bytes** of `payload_hex` with the verifier Ed25519 private key. Do not sign the hex string.

Example Python snippet:

```python
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey

priv_hex = "<verifier-private-key-hex>"
payload_hex = "<payload_hex-from-challenge>"

priv = Ed25519PrivateKey.from_private_bytes(bytes.fromhex(priv_hex))
sig = priv.sign(bytes.fromhex(payload_hex))
print(sig.hex())
```

#### 5.3 Call `verifier_register`

```bash
curl -s http://127.0.0.1:8332 \
  -H 'Content-Type: application/json' \
  -d '{
    "id":"1",
    "method":"verifier_register",
    "token":"replace-with-rpc-token",
    "params":{
      "id":"verifier-01",
      "address":"<phantomx-payout-address>",
      "endpoint":"verifier.example.net:9000",
      "pubkey":"<32-byte-ed25519-pubkey-hex>",
      "owner":"<owner-or-operator-id>",
      "challenge_id":"<challenge_id>",
      "pop_sig":"<64-byte-ed25519-signature-hex>",
      "node_pubkey":"<32-byte-ed25519-pubkey-hex>",
      "eligibility_utxo":"<txid>:<vout>",
      "name":"Verifier 01"
    }
  }'
```

Notes:

- `reg_token` is required only when `PHANTOMX_VERIFIER_REG_TOKEN` is set on the node.
- `node_pubkey` can be omitted for legacy compatibility, but under I6 enforcement it must equal `pubkey`.
- `eligibility_utxo` is required for I6-eligible registration when eligibility enforcement is active.
- New verifiers are stored as `PENDING`.

### 6. Activate the verifier (admin)

Activation is an explicit admin transition:

```bash
curl -s http://127.0.0.1:8332 \
  -H 'Content-Type: application/json' \
  -d '{
    "id":"1",
    "method":"verifier_set_status",
    "token":"replace-with-rpc-token",
    "params":{
      "id":"verifier-01",
      "status":"ACTIVE",
      "admin_token":"replace-with-admin-token"
    }
  }'
```

### 7. Run heartbeat loop

Heartbeats are liveness signals. Run them periodically (well within heartbeat freshness expectations).

```bash
while true; do
  curl -s http://127.0.0.1:8332 \
    -H 'Content-Type: application/json' \
    -d '{
      "id":"1",
      "method":"verifier_heartbeat",
      "token":"replace-with-rpc-token",
      "params":{
        "id":"verifier-01",
        "endpoint":"verifier.example.net:9000"
      }
    }'
  sleep 60
done
```

For production, run this as a systemd service/timer or supervised process, not a foreground shell loop.

### 8. Submit attestations

When your verifier has validated a candidate block/evidence context, submit `poi_submit_attestation`.

**V2 message to sign (recommended):**

```text
PHX/poi/attest/v2|<network>|1|<epoch>|<block_hash>|<height>|<verifier_pubkey>|<timestamp>
```

**RPC call:**

```bash
curl -s http://127.0.0.1:8332 \
  -H 'Content-Type: application/json' \
  -d '{
    "id":"1",
    "method":"poi_submit_attestation",
    "token":"replace-with-rpc-token",
    "params":{
      "block_hash":"<32-byte-block-hash-hex>",
      "height":"12345",
      "verifier_pubkey":"<32-byte-ed25519-pubkey-hex>",
      "timestamp":"1735689600",
      "epoch":"12345",
      "signature":"<64-byte-ed25519-signature-hex>"
    }
  }'
```

A successful response includes `status`, `attestations`, `quorum_required`, `finalized`, and `attestation_domain`.

## Configuration

Relevant node configuration/environment variables:

| Setting | Location | Meaning |
|---|---|---|
| `verification.require_verifier_attestation` | Core config (`poi`/verification config) | Requires verifier attestation for the PoI attestation/finality path. Default is enabled in current node config handling. |
| `verifier.eligibility_enforcement` | Core config | Enables I6 chain-backed verifier eligibility checks. Public deployments should enable this. |
| `PHANTOMX_VERIFIER_REG_TOKEN` | Environment variable | Optional extra gate for `verifier_register` and `verifier_heartbeat`. If set, requests must include matching `reg_token`. |
| `PHANTOMX_ADMIN_TOKEN` | Environment variable | Required for admin-only RPCs such as `verifier_set_status`. |

Eligibility policy constants (from `include/phantomx/poi/verifier_eligibility.hpp`):

| Network | Activation height | Eligibility threshold |
|---|---:|---:|
| Mainnet | 8000 | 20,000 PHX (`2000000000000` atoms) |
| Testnet | 8000 | 20,000 PHX (`2000000000000` atoms) |
| Regtest | 8 | 20 PHX (`2000000000` atoms) |

Before activation height, the bootstrap verifier policy applies. The eligibility threshold is an eligibility condition, not a fee: no PHX is transferred, burned, or spent to attest.

## Registration Flow

### 1. Request a PoP challenge

Call `verifier_register_challenge` with the verifier identity you intend to register.

**Request params:**

```json
{
  "id": "verifier-01",
  "pubkey": "<32-byte-ed25519-pubkey-hex>",
  "owner": "<owner-or-operator-id>"
}
```

**Important response fields:**

| Field | Description |
|---|---|
| `challenge_id` | Unique challenge identifier; must be sent back in `verifier_register`. |
| `payload_hex` | Canonical PoP payload bytes to sign. |
| `domain` | PoP domain (`PHXVERPOP\x01`). |
| `network` | Network name bound into challenge. |
| `nonce_hex` | Random nonce included in payload. |
| `issued_at` / `expires_at` | Challenge validity window. |
| `algorithm` | `ed25519`. |

The challenge is bound to `verifier_id`, `pubkey`, `owner`, and network. It is one-time use and expires.

### 2. Sign the PoP payload

Decode `payload_hex` as raw bytes and sign those exact bytes with the Ed25519 private key corresponding to `pubkey`.

- Sign the payload bytes, not the hex string.
- Use the same verifier keypair that owns `pubkey`.
- The signature must be a standard Ed25519 signature (64-byte hex when submitted).

The payload format is defined by `phantomx::poi::PopPayloadFieldsV1` (`include/phantomx/poi/verifier_pop.hpp`) and includes magic `PHXVERPOP\1`, version/protocol, network, verifier ID, pubkey, owner, challenge ID, nonce, issued/expiry timestamps.

### 3. Register the verifier

Call `verifier_register` with the challenge ID and PoP signature.

**Request params:**

```json
{
  "id": "verifier-01",
  "address": "<phantomx-payout-address>",
  "endpoint": "verifier.example.net:9000",
  "pubkey": "<32-byte-ed25519-pubkey-hex>",
  "owner": "<owner-or-operator-id>",
  "challenge_id": "<challenge_id>",
  "pop_sig": "<64-byte-ed25519-signature-hex>",
  "node_pubkey": "<32-byte-ed25519-node-pubkey-hex>",
  "eligibility_utxo": "<txid>:<vout>",
  "name": "Verifier 01",
  "api_url": "https://verifier.example.net/api"
}
```

**Parameter notes:**

| Param | Required | Description |
|---|---:|---|
| `id` | Yes | Verifier identifier (max 64 chars). |
| `address` | Yes | Verifier payout/address on the target network. Must be valid for network HRP. |
| `endpoint` | Yes | Operator endpoint/identifier (max 256 chars, no `/`). |
| `pubkey` | Yes | Verifier PoP/identity Ed25519 pubkey hex (32 bytes). |
| `owner` | Yes | Owner/operator identifier bound to challenge. |
| `challenge_id` | Yes | Challenge returned by `verifier_register_challenge`. |
| `pop_sig` | Yes | Ed25519 signature over canonical `payload_hex` bytes. |
| `node_pubkey` | No | Node identity pubkey. If omitted, `pubkey` is used for compatibility. Under I6 enforcement, `node_pubkey` must equal `pubkey`. |
| `eligibility_utxo` | Conditionally | Dedicated eligibility UTXO reference (`txid:vout`) when I6 enforcement is active. |
| `name` | No | Human-readable name. |
| `api_url` | No | Optional operator API URL. |
| `reg_token` | Conditionally | Required if `PHANTOMX_VERIFIER_REG_TOKEN` is configured. |

**Validation performed by Core:**

- Validates address for the configured network.
- Validates pubkey/signature encoding.
- Validates and consumes the PoP challenge atomically.
- Rejects challenge replay, expiry, network mismatch, binding mismatch, or bad signature.
- Rejects verifier identity conflicts/rebinding (same node/address/pubkey conflicts).
- Enforces I6 eligibility when `verifier.eligibility_enforcement=true`.
- Stores new verifiers with default status `PENDING`.

**Typical success result:**

```json
{
  "status": "registered",
  "pop_verified": "true",
  "node_pubkey": "<pubkey-hex>",
  "eligibility": "eligible"
}
```

## Activation and Status Management

New verifiers are registered as `PENDING`. Activation is an explicit admin-controlled transition.

Call `verifier_set_status` with admin authorization:

```json
{
  "id": "verifier-01",
  "status": "ACTIVE",
  "admin_token": "<PHANTOMX_ADMIN_TOKEN>"
}
```

Allowed transitions:

| From | To |
|---|---|
| `PENDING` | `ACTIVE`, `SUSPENDED`, `REVOKED`, `EXPIRED` |
| `ACTIVE` | `SUSPENDED`, `REVOKED`, `EXPIRED` |
| `SUSPENDED` | `ACTIVE`, `REVOKED`, `EXPIRED` |
| Any | Same status (no-op) |

`PENDING` cannot be used as a demotion target. When I6 enforcement is enabled, activation to `ACTIVE` requires the verifier to be eligible.

## Heartbeat and Liveness

Verifiers should send periodic heartbeats while active.

**Request params:**

```json
{
  "id": "verifier-01",
  "endpoint": "verifier.example.net:9000",
  "reg_token": "<optional-reg-token>"
}
```

Behavior:

- Requires `id` or `address`.
- If `PHANTOMX_VERIFIER_REG_TOKEN` is set, `reg_token` must match.
- Verifier must be `ACTIVE`/online for heartbeat acceptance.
- With I6 enforcement, eligibility is rechecked; ineligible verifiers are marked `REVOKED` and heartbeat is rejected.
- Heartbeat updates liveness only. It does not recalculate quorum policy and does not finalize blocks.

Use `verifier_list` to inspect registry state. The `status` field in `verifier_list` is computed as online/offline from heartbeat/liveness.

## Submitting PoI Attestations

The current attestation RPC is `poi_submit_attestation`. It submits a signed attestation for a candidate/finality-relevant block hash.

**Request params:**

```json
{
  "block_hash": "<32-byte-block-hash-hex>",
  "height": "12345",
  "verifier_pubkey": "<32-byte-ed25519-pubkey-hex>",
  "timestamp": "1735689600",
  "epoch": "12345",
  "signature": "<64-byte-ed25519-signature-hex>"
}
```

**Field notes:**

| Param | Required | Description |
|---|---:|---|
| `block_hash` | Yes | Block hash being attested (32-byte hex). |
| `height` | Recommended | Block height. If block is known locally, height must match. |
| `verifier_pubkey` | Yes | Registered verifier pubkey. Must be registered, node-bound, and eligible. |
| `timestamp` | Recommended | Unix timestamp (seconds). Future/stale timestamps are rejected. |
| `epoch` | Recommended | Epoch used by v2 attestation domain. Omit only for legacy v1 compatibility. |
| `signature` | Yes | Ed25519 signature over the attestation message. |

### Attestation message formats

Current Core verifies two domains:

**V2 (recommended, with `epoch`):**

```text
PHX/poi/attest/v2|<network>|1|<epoch>|<block_hash>|<height>|<verifier_pubkey>|<timestamp>
```

**V1 (legacy compatibility, no `epoch`):**

```text
PHX_POI_ATTEST_V1|<block_hash>|<height>|<verifier_pubkey>|<timestamp>
```

Sign the UTF-8 bytes of the selected message string with the verifier Ed25519 private key. Use v2 for new integrations.

### Attestation result

A successful response includes fields such as:

- `status`: `accepted` or `duplicate`
- `attestations`: current attestation count for the block
- `quorum_required`: quorum required at block height
- `finalized`: whether block reached finalized state in PoI finality tracking
- `attestation_domain`: `v2` or `v1_legacy`

Replays, invalid signatures, unregistered/ineligible verifiers, mismatched heights, and stale/future timestamps are rejected.

## Eligibility and Security Rules

- **No self-verification:** verifier service logic rejects evidence where subject equals verifier identity.
- **No simulator evidence:** simulator-marked evidence is not accepted as valid proof.
- **Node binding:** when I6 enforcement is active, attestation key must be the registered node pubkey and `node_pubkey` must equal verifier pubkey.
- **Eligibility checks:** I6 enforcement checks verifier address balance/UTXO policy and detects outgoing PHX from the verifier eligibility address.
- **Heartbeat max age:** online/eligibility logic uses verifier heartbeat freshness (`kVerifierHeartbeatMaxAgeMs = 180000`).
- **One-time PoP challenge:** challenge consumption is atomic; replay/consume conflicts are rejected.
- **Admin separation:** status activation requires `PHANTOMX_ADMIN_TOKEN`; do not expose this token to untrusted clients.

## Developer Integration Points (In-Process)

If you are integrating verifier logic inside the PhantomX codebase, key components are:

| Component | Path | Role |
|---|---|---|
| Verifier registry | `include/phantomx/verifier/registry.hpp`, `src/verifier/registry.cpp` | Register verifiers, status, reputation, eligibility lookup. |
| Assignment | `include/phantomx/verifier/assignment.hpp`, `src/verifier/assignment.cpp` | Deterministic verifier assignment foundation. |
| Verifier service | `include/phantomx/verifier/service.hpp`, `src/verifier/service.cpp` | Challenge creation, delivery, result signing/verification, disputes. |
| PoP payload | `include/phantomx/poi/verifier_pop.hpp` | Canonical PoP payload encode/decode (v1). |
| Eligibility policy | `include/phantomx/poi/verifier_eligibility.hpp`, `src/poi/verifier_eligibility.cpp` | I6 eligibility evaluation and chain-backed checks. |
| RPC handlers | `src/rpc/node_handlers.cpp` | External verifier registration, heartbeat, status, attestation submission. |

For signing verifier results in-process, `verifier::sign_result` uses domain `PHX/verifier/result/v1` over the serialized `SignedVerifierResult`.

## Operational Checklist

- [ ] Generate and securely store verifier Ed25519 keys.
- [ ] Configure node RPC access and required tokens.
- [ ] Request PoP challenge and verify challenge fields (network, owner, verifier ID, expiry).
- [ ] Sign canonical `payload_hex` bytes and register verifier.
- [ ] Activate verifier through admin-controlled status transition.
- [ ] Run periodic heartbeat with monitoring/alerting.
- [ ] Submit attestations using v2 domain (`epoch` included).
- [ ] Monitor `verifier_list`, attestation responses, and node logs for rejections.
- [ ] In public deployments, enable `verifier.eligibility_enforcement=true` and do not use local harness-only bypasses.

## Troubleshooting

| Symptom | Likely cause | Action |
|---|---|---|
| `invalid proof-of-possession signature` | Signed wrong bytes, wrong key, or altered payload | Sign raw `payload_hex` bytes with the `pubkey`'s Ed25519 private key. |
| `challenge replay/consume conflict` | Challenge already used or concurrent consume | Request a new challenge. |
| `challenge expired` | PoP submitted after `expires_at` | Request a fresh challenge and sign immediately. |
| `verifier identity conflict/rebinding rejected` | Attempted to change bound identity fields | Use same identity tuple or register a new verifier identity through an approved process. |
| `invalid verifier reg_token` | `PHANTOMX_VERIFIER_REG_TOKEN` set but request missing/mismatched | Provide correct `reg_token`. |
| `verifier not eligible` | I6 eligibility check failed | Check address, balance threshold, eligibility UTXO, outgoing PHX, node pubkey binding, bootstrap policy. |
| `admin authorization required` | Missing/invalid `PHANTOMX_ADMIN_TOKEN` | Use admin token only on trusted admin channels. |
| `invalid attestation signature` | Wrong attestation domain/message or key | Use v2 message format, include correct network/epoch/height/hash/pubkey/timestamp. |
| `stale attestation` or `attestation timestamp in future` | Clock skew or old attestation | Ensure NTP-synced clock and submit fresh attestations. |

## Related Documents

- [VERIFIER_PROTOCOL.md](VERIFIER_PROTOCOL.md) - Verifier protocol design and target flow.
- [PROOF_OF_INTERNET.md](PROOF_OF_INTERNET.md) - PoI evidence and scoring model.
- [AGGREGATOR_PROTOCOL.md](AGGREGATOR_PROTOCOL.md) - Aggregation/certificate flow.
- [CONSENSUS.md](CONSENSUS.md) - Consensus/finality model.
- [RPC_REFERENCE.md](RPC_REFERENCE.md) - RPC surface reference.
- [SECURITY.md](SECURITY.md) - Security model and reporting.
