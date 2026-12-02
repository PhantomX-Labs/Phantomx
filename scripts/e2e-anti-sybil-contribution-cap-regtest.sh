#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
DAEMON="$BUILD_DIR/bin/phantomxd"
CLI="$BUILD_DIR/bin/phantomx-cli"
RPC_PORT="${RPC_PORT:-18941}"
P2P_PORT="${P2P_PORT:-18940}"
RPC_URL="http://127.0.0.1:${RPC_PORT}"
RPC_TOKEN="contribution-cap-test"
TMPDIR="$(mktemp -d /tmp/phx-anti-sybil-cap.XXXXXX)"
DAEMON_PID=""

cleanup() {
  if [[ -n "$DAEMON_PID" ]] && kill -0 "$DAEMON_PID" 2>/dev/null; then
    kill "$DAEMON_PID" 2>/dev/null || true
    wait "$DAEMON_PID" 2>/dev/null || true
  fi
  rm -rf "$TMPDIR"
}
trap cleanup EXIT

fail() {
  echo "FAIL: $*" >&2
  exit 1
}

[[ -x "$DAEMON" && -x "$CLI" ]] || fail "build phantomxd and phantomx-cli first"
mkdir -p "$TMPDIR/datadir"
cat > "$TMPDIR/node.conf" <<EOF
regtest=1
server=1
rpcbind=127.0.0.1
rpcport=${RPC_PORT}
port=${P2P_PORT}
rpctoken=${RPC_TOKEN}
rpcallowip=127.0.0.1
anti_sybil.max_contribution_per_node=1
anti_sybil.max_contribution_per_operator=1000
anti_sybil.max_contribution_per_wallet=1000
anti_sybil.enforce_contribution_caps=true
anti_sybil.enforce_contribution_window=false
verification.require_verifier_attestation=false
verifier.eligibility_enforcement=false
EOF
cat > "$TMPDIR/poi.conf" <<EOF
verification.require_verifier_attestation=false
verifier.eligibility_enforcement=false
production.require_active_pool_session=false
production.fail_closed=false
production.pool_authorized_production=false
production.allow_local_autoproduce=false
rpc.disable_block_generation=false
EOF

PHANTOMX_POI_MASTER_CONF="$TMPDIR/poi.conf" "$DAEMON" --regtest \
  --config "$TMPDIR/node.conf" --datadir "$TMPDIR/datadir" \
  --rpc-port "$RPC_PORT" --p2p-port "$P2P_PORT" \
  --rpc-token "$RPC_TOKEN" --rpc-allowip 127.0.0.1 >"$TMPDIR/daemon.log" 2>&1 &
DAEMON_PID=$!

ready=false
for _ in $(seq 1 60); do
  if "$CLI" --rpc "$RPC_URL" --rpc-token "$RPC_TOKEN" getblockchaininfo >/dev/null 2>&1; then
    ready=true
    break
  fi
  sleep 1
done
[[ "$ready" == true ]] || fail "regtest daemon did not become ready"

WORKER_ID="0000000000000000000000000000000000000000000000000000000000000001"
OPERATOR_ID="0000000000000000000000000000000000000000000000000000000000000002"
REGISTER="$(curl -sS -H "Content-Type: application/json" \
  -d '{"id":"1","method":"pool_register_worker","token":"'"$RPC_TOKEN"'","params":{"worker_id":"'"$WORKER_ID"'","operator_id":"'"$OPERATOR_ID"'","role":"poi","auth_hash":"none","wallet_address":"contribution-cap-wallet"}}' \
  "$RPC_URL/")"
echo "$REGISTER"
echo "$REGISTER" | grep -q '"registered"' || fail "worker registration failed"

SHARE="$(curl -sS -H "Content-Type: application/json" \
  -d '{"id":"2","method":"pool_submit_share","token":"'"$RPC_TOKEN"'","params":{"worker_id":"'"$WORKER_ID"'","operator_id":"'"$OPERATOR_ID"'","wallet_address":"contribution-cap-wallet","epoch":"1","units":"2","evidence_hash":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa","role":"poi"}}' \
  "$RPC_URL/")"
echo "$SHARE"
echo "$SHARE" | grep -qi "anti_sybil_rejected\|node contribution cap exceeded" || fail "oversized share was not rejected"

DASHBOARD="$(curl -sS -H "Content-Type: application/json" \
  -d '{"id":"3","method":"pool_getdashboard","token":"'"$RPC_TOKEN"'","params":{}}' \
  "$RPC_URL/")"
echo "$DASHBOARD"
echo "$DASHBOARD" | grep -q '"total_shares":"0"' || fail "rejected share was written to the pool ledger"

echo "ANTI_SYBIL_CONTRIBUTION_CAP_REGTEST_OK"
