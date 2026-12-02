#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
DAEMON="$BUILD_DIR/bin/phantomxd"
TMPDIR="$(mktemp -d /tmp/phx-e2e-identity.XXXXXX)"
RPC_PORT="${PHX_IDENTITY_TEST_RPC_PORT:-18965}"
P2P_PORT="${PHX_IDENTITY_TEST_P2P_PORT:-18964}"
TOKEN="identity-e2e-token"
RPC_URL="http://127.0.0.1:${RPC_PORT}"
DATADIR="$TMPDIR/datadir"
CONF="$TMPDIR/node.conf"
LOG="$TMPDIR/daemon.log"
mkdir -p "$DATADIR"

cleanup() {
  if [[ -n "${DAEMON_PID:-}" ]] && kill -0 "$DAEMON_PID" 2>/dev/null; then
    kill "$DAEMON_PID" 2>/dev/null || true
    wait "$DAEMON_PID" 2>/dev/null || true
  fi
  if [[ "${KEEP_TMP:-0}" != "1" ]]; then rm -rf "$TMPDIR"; else echo "Kept $TMPDIR"; fi
}
trap cleanup EXIT

cat >"$CONF" <<EOF
regtest=1
server=1
rpcbind=127.0.0.1
rpcport=${RPC_PORT}
port=${P2P_PORT}
rpctoken=${TOKEN}
rpcallowip=127.0.0.1
anti_sybil.require_operator_wallet_proof=1
EOF

fail() { echo "FAIL: $*" >&2; tail -n 100 "$LOG" >&2 || true; exit 1; }
rpc() {
  local method="$1"; shift
  local params="${1:-}"
  if [[ -z "$params" ]]; then params='{}'; fi
  curl --fail-with-body -s -H "Content-Type: application/json" \
    -d "{\"id\":\"identity-e2e\",\"method\":\"${method}\",\"token\":\"${TOKEN}\",\"params\":${params}}" \
    "$RPC_URL/"
}

if [[ ! -x "$DAEMON" ]]; then fail "daemon binary not found: $DAEMON"; fi
"$DAEMON" --regtest --config "$CONF" --datadir "$DATADIR" \
  --rpc-port "$RPC_PORT" --p2p-port "$P2P_PORT" --rpc-token "$TOKEN" \
  --rpc-allowip 127.0.0.1 >"$LOG" 2>&1 &
DAEMON_PID=$!

for _ in $(seq 1 60); do
  if rpc getantisibylstatus >/dev/null 2>&1; then break; fi
  sleep 1
done
STATUS="$(rpc getantisibylstatus)" || fail "anti-sybil RPC did not become ready"
echo "$STATUS"
echo "$STATUS" | grep -q '"enabled":"true"' || fail "anti-sybil registry is disabled"

IDENTITY_PARAMS="$(node <<'NODE'
const crypto = require('crypto');
const u64 = (value) => { const out = Buffer.alloc(8); out.writeBigUInt64LE(BigInt(value)); return out; };
const bytes = (value) => Buffer.concat([u64(value.length), value]);
const sha256d = (value) => crypto.createHash('sha256').update(
  crypto.createHash('sha256').update(value).digest()
).digest();
const node = crypto.generateKeyPairSync('ed25519');
const operator = crypto.generateKeyPairSync('ed25519');
const walletKeys = crypto.generateKeyPairSync('ed25519');
const nodePub = node.publicKey.export({format: 'der', type: 'spki'}).subarray(-32);
const operatorPub = operator.publicKey.export({format: 'der', type: 'spki'}).subarray(-32);
const walletPub = walletKeys.publicKey.export({format: 'der', type: 'spki'}).subarray(-32);
const registered = Math.floor(Date.now() / 1000);
const expires = registered + 3600;
const nonce = crypto.randomBytes(32);
// Core binds a wallet address to the wallet public key; raw hex is accepted.
const walletAddress = walletPub.toString('hex');
const wallet = Buffer.from(walletAddress);
const endpoint = Buffer.from('127.0.0.1:19005');
const preimage = Buffer.concat([
  u64(1), bytes(nodePub), bytes(operatorPub), bytes(wallet), bytes(endpoint),
  u64(registered), u64(expires), bytes(nonce),
]);
const digest = sha256d(Buffer.concat([Buffer.from('PHX/poi/identity/v1'), preimage]));
const proofPreimage = Buffer.concat([
  u64(1), bytes(nodePub), bytes(operatorPub), bytes(walletPub), bytes(wallet),
  u64(registered), u64(expires), bytes(nonce),
]);
const operatorDigest = sha256d(
  Buffer.concat([Buffer.from('PHX/poi/ownership/operator/v1'), proofPreimage]));
const walletDigest = sha256d(
  Buffer.concat([Buffer.from('PHX/poi/ownership/wallet/v1'), proofPreimage]));
process.stdout.write(JSON.stringify({
  node_pubkey_hex: nodePub.toString('hex'),
  operator_pubkey_hex: operatorPub.toString('hex'),
  wallet_address: walletAddress,
  network_endpoint: endpoint.toString(),
  registered_at: String(registered),
  expires_at: String(expires),
  version: '1',
  nonce_hex: nonce.toString('hex'),
  signature_hex: crypto.sign(null, digest, node.privateKey).toString('hex'),
  ownership_wallet_pubkey_hex: walletPub.toString('hex'),
  ownership_operator_signature_hex:
    crypto.sign(null, operatorDigest, operator.privateKey).toString('hex'),
  ownership_wallet_signature_hex:
    crypto.sign(null, walletDigest, walletKeys.privateKey).toString('hex'),
}));
NODE
)"

MISSING_OWNERSHIP="$(node -e 'const p=JSON.parse(process.argv[1]); delete p.ownership_wallet_pubkey_hex; delete p.ownership_operator_signature_hex; delete p.ownership_wallet_signature_hex; process.stdout.write(JSON.stringify(p));' "$IDENTITY_PARAMS")"
MISSING_RESULT="$(rpc anti_sybil_register_identity "$MISSING_OWNERSHIP")" || true
echo "$MISSING_RESULT"
echo "$MISSING_RESULT" | grep -q 'ownership proof required' || fail "Core accepted an identity without the required ownership proof"

TAMPERED_OWNERSHIP="$(node -e 'const p=JSON.parse(process.argv[1]); const b=Buffer.from(p.ownership_wallet_signature_hex,"hex"); b[0]^=1; p.ownership_wallet_signature_hex=b.toString("hex"); process.stdout.write(JSON.stringify(p));' "$IDENTITY_PARAMS")"
TAMPERED_RESULT="$(rpc anti_sybil_register_identity "$TAMPERED_OWNERSHIP")" || true
echo "$TAMPERED_RESULT"
echo "$TAMPERED_RESULT" | grep -q 'anti_sybil_rejected' || fail "Core accepted a tampered ownership proof"

REGISTER="$(rpc anti_sybil_register_identity "$IDENTITY_PARAMS")" || fail "signed identity registration RPC failed"
echo "$REGISTER"
echo "$REGISTER" | grep -q '"verified":"true"' || fail "Core did not verify signed identity registration"

VERIFY="$(rpc anti_sybil_verify_identity "$IDENTITY_PARAMS")" || fail "identity verification RPC failed"
echo "$VERIFY"
echo "$VERIFY" | grep -q '"verified":"true"' || fail "Core did not verify the registered identity"

REPLAY="$(rpc anti_sybil_register_identity "$IDENTITY_PARAMS")" || fail "idempotent identity registration RPC failed"
echo "$REPLAY"
echo "$REPLAY" | grep -q '"already_registered"' || fail "identity replay was not idempotent"

INVALID="$(node -e 'const crypto=require("crypto"); const p=JSON.parse(process.argv[1]); p.node_pubkey_hex=crypto.generateKeyPairSync("ed25519").publicKey.export({format:"der",type:"spki"}).subarray(-32).toString("hex"); process.stdout.write(JSON.stringify(p));' "$IDENTITY_PARAMS")"
REJECTED="$(rpc anti_sybil_register_identity "$INVALID")" || true
echo "$REJECTED"
echo "$REJECTED" | grep -q 'anti_sybil_rejected' || fail "Core accepted a tampered identity signature"

POOL_IDENTITY_TEST="$ROOT/../poi-pool/test/anti-sybil-identity-live.test.js"
if [[ -f "$POOL_IDENTITY_TEST" ]]; then
  PHX_IDENTITY_TEST_RPC_URL="$RPC_URL" PHX_IDENTITY_TEST_RPC_TOKEN="$TOKEN" \
    node "$POOL_IDENTITY_TEST" || fail "live pool identity handoff failed"
else
  echo "SKIP live pool identity handoff: poi-pool checkout is not present"
fi

echo "E2E_ANTI_SYBIL_IDENTITY_OK"
