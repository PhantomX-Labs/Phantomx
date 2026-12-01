#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
BIN_DIR="$BUILD_DIR/bin"
DAEMON="$BIN_DIR/phantomxd"
CLI="$BIN_DIR/phantomx-cli"

if [[ ! -x "$DAEMON" || ! -x "$CLI" ]]; then
  echo "Missing binaries. Build first: cmake --build build -j4 --target phantomxd phantomx-cli" >&2
  exit 1
fi

TMPDIR="$(mktemp -d /tmp/phx-unified-smoke.XXXXXX)"
DATADIR="$TMPDIR/datadir"
mkdir -p "$DATADIR"
CONF="$TMPDIR/node.conf"
POI_CONF="$TMPDIR/poi-master.conf"
LOG="$TMPDIR/daemon.log"
RPC_PORT="${RPC_PORT:-18999}"
P2P_PORT="${P2P_PORT:-18998}"
RPC_TOKEN="${RPC_TOKEN:-smoke-token}"
RPC_URL="http://127.0.0.1:${RPC_PORT}"

cat > "$CONF" <<EOF
regtest=1
server=1
rpcbind=127.0.0.1
rpcport=${RPC_PORT}
port=${P2P_PORT}
rpctoken=${RPC_TOKEN}
rpcallowip=127.0.0.1

# Unified subsystems
pool.enabled=1
pool.listen=127.0.0.1:18750
pool.api_listen=127.0.0.1:18751
verifier.enabled=1
verifier.mode=verifier
verifier.id=smoke-verifier-1
verifier.owner=smoke-owner
verifier.endpoint=127.0.0.1:19000
verifier.key_file=${DATADIR}/verifier.key
verifier.interval_seconds=2
verifier.auto_register=1
verifier.auto_heartbeat=1
verifier.auto_activate=1
verifier.admin_token=${RPC_TOKEN}

# Relaxed for smoke
verification.require_verifier_attestation=false
verifier.eligibility_enforcement=false
EOF

cat > "$POI_CONF" <<EOF
verification.require_verifier_attestation=false
verifier.eligibility_enforcement=false
production.require_active_pool_session=false
production.fail_closed=false
production.pool_authorized_production=false
production.allow_local_autoproduce=false
rpc.disable_block_generation=false
EOF

cleanup() {
  if [[ -n "${DAEMON_PID:-}" ]] && kill -0 "$DAEMON_PID" 2>/dev/null; then
    kill "$DAEMON_PID" 2>/dev/null || true
    wait "$DAEMON_PID" 2>/dev/null || true
  fi
  if [[ "${KEEP_TMP:-0}" != "1" ]]; then
    rm -rf "$TMPDIR"
  else
    echo "Kept temp dir: $TMPDIR"
  fi
}
trap cleanup EXIT

export PHANTOMX_POI_MASTER_CONF="$POI_CONF"
export PHANTOMX_ADMIN_TOKEN="$RPC_TOKEN"

"$DAEMON" --regtest --config "$CONF" --datadir "$DATADIR" --rpc-port "$RPC_PORT" --p2p-port "$P2P_PORT" --rpc-token "$RPC_TOKEN" --rpc-allowip 127.0.0.1 >"$LOG" 2>&1 &
DAEMON_PID=$!

rpc_call() {
  local method="$1"
  shift
  "$CLI" --rpc "$RPC_URL" --rpc-token "$RPC_TOKEN" "$method" "$@"
}

wait_for_rpc() {
  for _ in $(seq 1 60); do
    if rpc_call getblockchaininfo >/tmp/phx-smoke-rpc.json 2>/dev/null; then
      return 0
    fi
    sleep 1
  done
  echo "Daemon RPC did not become ready. Log tail:" >&2
  tail -n 80 "$LOG" >&2 || true
  return 1
}

echo "Waiting for RPC..."
wait_for_rpc

echo "Checking getsubsystems..."
SUBSYS="$(rpc_call getsubsystems)"
echo "$SUBSYS"
echo "$SUBSYS" | grep -q '"pool_enabled":"true"'
echo "$SUBSYS" | grep -q '"verifier_enabled":"true"'
echo "$SUBSYS" | grep -q '"anti_sybil_enabled":"true"'
echo "$SUBSYS" | grep -q '"verifier_auto_activate":"true"'

echo "Checking pool_service_status..."
POOL_OK=0
for _ in $(seq 1 30); do
  POOL="$(rpc_call pool_service_status || true)"
  echo "$POOL"
  if echo "$POOL" | grep -q '"enabled":"true"' && echo "$POOL" | grep -q '"running":"true"'; then
    POOL_OK=1
    break
  fi
  sleep 1
done
if [[ "$POOL_OK" != "1" ]]; then
  echo "Pool subsystem did not become running in time. Log tail:" >&2
  tail -n 120 "$LOG" >&2 || true
  exit 1
fi

echo "Waiting for verifier auto-register/heartbeat..."
VERIFIER_OK=0
for _ in $(seq 1 40); do
  VSTAT="$(rpc_call verifier_service_status || true)"
  echo "$VSTAT"
  if echo "$VSTAT" | grep -q '"running":"true"' && echo "$VSTAT" | grep -q '"registered":"true"' && echo "$VSTAT" | grep -q '"auto_activate":"true"'; then
    VERIFIER_OK=1
    break
  fi
  sleep 1
done

if [[ "$VERIFIER_OK" != "1" ]]; then
  echo "Verifier did not auto-register in time. Log tail:" >&2
  tail -n 120 "$LOG" >&2 || true
  exit 1
fi

echo "Waiting for heartbeat..."
HEARTBEAT_OK=0
for _ in $(seq 1 40); do
  VSTAT="$(rpc_call verifier_service_status || true)"
  echo "$VSTAT"
  if echo "$VSTAT" | grep -Eq '"heartbeats_ok":"[1-9][0-9]*"'; then
    HEARTBEAT_OK=1
    break
  fi
  sleep 1
done

if [[ "$HEARTBEAT_OK" != "1" ]]; then
  echo "Heartbeat did not succeed in time. Log tail:" >&2
  tail -n 160 "$LOG" >&2 || true
  exit 1
fi

echo "SMOKE_OK"
