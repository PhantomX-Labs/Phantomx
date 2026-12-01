#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
BIN_DIR="$BUILD_DIR/bin"
DAEMON="$BIN_DIR/phantomxd"
CLI="$BIN_DIR/phantomx-cli"
TMPDIR="$(mktemp -d /tmp/phx-rpc-contract.XXXXXX)"
cleanup() { if [[ -n "${DAEMON_PID:-}" ]] && kill -0 "$DAEMON_PID" 2>/dev/null; then kill "$DAEMON_PID" 2>/dev/null || true; wait "$DAEMON_PID" 2>/dev/null || true; fi; rm -rf "$TMPDIR"; }
trap cleanup EXIT
RPC_PORT=18957; P2P_PORT=18956; TOKEN=t; RPC_URL="http://127.0.0.1:${RPC_PORT}"
DATADIR="$TMPDIR/d"; mkdir -p "$DATADIR"
cat > "$TMPDIR/n.conf" <<EOF
regtest=1
server=1
rpcbind=127.0.0.1
rpcport=${RPC_PORT}
port=${P2P_PORT}
rpctoken=${TOKEN}
rpcallowip=127.0.0.1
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
export PHANTOMX_POI_MASTER_CONF="$TMPDIR/poi.conf"
"$DAEMON" --regtest --config "$TMPDIR/n.conf" --datadir "$DATADIR" --rpc-port "$RPC_PORT" --p2p-port "$P2P_PORT" --rpc-token "$TOKEN" --rpc-allowip 127.0.0.1 >"$TMPDIR/log" 2>&1 &
DAEMON_PID=$!
for _ in $(seq 1 60); do "$CLI" --rpc "$RPC_URL" --rpc-token "$TOKEN" getblockchaininfo >/dev/null 2>&1 && break; sleep 1; done

call() { "$CLI" --rpc "$RPC_URL" --rpc-token "$TOKEN" "$@"; }
fail() { echo "FAIL: $*" >&2; exit 1; }

# Core methods used by poi-pool / integrations
for m in getblockchaininfo getbestblockhash getnetworkinfo getfinalityinfo getcheckpointstatus getsubsystems pool_service_status verifier_service_status; do
  out="$(call "$m" 2>&1 || true)"
  echo "$out" | grep -q '"result"' || fail "$m missing result"
  echo "$out" | grep -qi 'method not found' && fail "$m not found"
  echo "OK $m"
done

# Named param method (use curl to avoid CLI unknown-option parsing issues)
out="$(curl -s -H "Content-Type: application/json" -d '{"id":"1","method":"getblockreward","token":"'"$TOKEN"'","params":{"height":1}}' "$RPC_URL/" 2>&1 || true)"
echo "$out" | grep -q '"result"' || fail "getblockreward missing result"
echo "OK getblockreward"

echo "RPC_CONTRACT_SMOKE_OK"
