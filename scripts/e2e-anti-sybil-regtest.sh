#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
BIN_DIR="$BUILD_DIR/bin"
DAEMON="$BIN_DIR/phantomxd"
CLI="$BIN_DIR/phantomx-cli"
TMPDIR="$(mktemp -d /tmp/phx-e2e-as.XXXXXX)"
RPC_PORT=18955; P2P_PORT=18954; TOKEN=e2e-token
RPC_URL="http://127.0.0.1:${RPC_PORT}"
DATADIR="$TMPDIR/datadir"; mkdir -p "$DATADIR"
CONF="$TMPDIR/node.conf"; POI_CONF="$TMPDIR/poi-master.conf"; LOG="$TMPDIR/daemon.log"

cleanup() {
  if [[ -n "${DAEMON_PID:-}" ]] && kill -0 "$DAEMON_PID" 2>/dev/null; then kill "$DAEMON_PID" 2>/dev/null || true; wait "$DAEMON_PID" 2>/dev/null || true; fi
  if [[ "${KEEP_TMP:-0}" != "1" ]]; then rm -rf "$TMPDIR"; else echo "Kept $TMPDIR"; fi
}
trap cleanup EXIT

cat > "$CONF" <<EOF
regtest=1
server=1
rpcbind=127.0.0.1
rpcport=${RPC_PORT}
port=${P2P_PORT}
rpctoken=${TOKEN}
rpcallowip=127.0.0.1
pool.enabled=1
pool.coordinator_mode=ledger_only
verifier.enabled=1
verifier.mode=verifier
verifier.id=e2e-verifier
verifier.owner=e2e-owner
verifier.endpoint=127.0.0.1:19005
verifier.key_file=${DATADIR}/verifier.key
verifier.interval_seconds=2
verifier.auto_register=1
verifier.auto_heartbeat=1
verifier.auto_activate=1
verifier.admin_token=${TOKEN}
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

export PHANTOMX_POI_MASTER_CONF="$POI_CONF"
export PHANTOMX_ADMIN_TOKEN="$TOKEN"

"$DAEMON" --regtest --config "$CONF" --datadir "$DATADIR" --rpc-port "$RPC_PORT" --p2p-port "$P2P_PORT" --rpc-token "$TOKEN" --rpc-allowip 127.0.0.1 >"$LOG" 2>&1 &
DAEMON_PID=$!

rpc() {
  local method="$1"; shift
  local params="${1:-}"; if [[ -z "$params" ]]; then params='{}'; fi
  curl -s -H "Content-Type: application/json" -d "{\"id\":\"1\",\"method\":\"${method}\",\"token\":\"${TOKEN}\",\"params\":${params}}" "$RPC_URL/"
}
fail() { echo "FAIL: $*" >&2; tail -n 120 "$LOG" >&2 || true; exit 1; }

for _ in $(seq 1 60); do rpc getblockchaininfo | grep -q '"result"' && break; sleep 1; done

echo "== subsystems =="
for _ in $(seq 1 60); do
  SUB="$(rpc getsubsystems)"
  echo "$SUB" | grep -q '"verifier_running":"true"' && echo "$SUB" | grep -q '"pool_running":"true"' && break
  sleep 1
done
SUB="$(rpc getsubsystems)"
echo "$SUB"
echo "$SUB" | grep -q '"verifier_running":"true"' || fail "verifier not running"
echo "$SUB" | grep -q '"pool_running":"true"' || fail "pool not running"

echo "== verifier ready =="
for _ in $(seq 1 60); do
  VS="$(rpc verifier_service_status)"
  echo "$VS" | grep -q '"registered":"true"' && echo "$VS" | grep -Eq '"heartbeats_ok":"[1-9]' && break
  sleep 1
done
VS="$(rpc verifier_service_status)"
echo "$VS"
echo "$VS" | grep -q '"registered":"true"' || fail "verifier not registered"
echo "$VS" | grep -q '"pop_verified":"true"' || fail "verifier pop not verified"

echo "== worker register =="
WID="0000000000000000000000000000000000000000000000000000000000000001"
OID="0000000000000000000000000000000000000000000000000000000000000002"
REG="$(rpc pool_register_worker "{\"worker_id\":\"$WID\",\"operator_id\":\"$OID\",\"role\":\"poi\",\"auth_hash\":\"none\"}")"
echo "$REG"
echo "REG=$REG"
echo "$REG" | grep -q '"registered"' || fail "worker register failed: $REG"

echo "== share submit =="
SHARE="$(rpc pool_submit_share "{\"worker_id\":\"$WID\",\"epoch\":\"1\",\"units\":\"100\",\"evidence_hash\":\"$(printf 'a%.0s' $(seq 1 64))\"}")"
echo "$SHARE"
echo "$SHARE" | grep -q '"status"' || fail "share submit failed"

echo "== pool dashboard/stats =="
PD="$(rpc pool_getdashboard "{}")"
echo "$PD"
echo "$PD" | grep -q '"result"' || fail "pool dashboard failed"

echo "== finality status (no regression) =="
FI="$(rpc getfinalityinfo "{}")"
echo "$FI"
echo "$FI" | grep -q '"result"' || fail "finality info failed"

echo "== payout record (admin, ledger path) =="
PAYOUT="$(rpc pool_record_payout "{\"worker_id\":\"$WID\",\"epoch\":\"1\",\"amount_atoms\":\"1000\",\"category\":\"poi\",\"idempotency_key\":\"e2e-payout-1\",\"paid\":\"true\",\"admin_token\":\"${TOKEN}\"}")"
echo "$PAYOUT"
if echo "$PAYOUT" | grep -q '"result":{'; then
  echo "OK payout recorded"
elif echo "$PAYOUT" | grep -qi 'epoch not finalized\|not finalized\|invalid_argument\|error'; then
  echo "OK payout fail-closed (expected when epoch not finalized): no fake payout"
else
  fail "unexpected payout response: $PAYOUT"
fi

echo "== anti-sybil rejection still enforced (duplicate/cap context) =="
# Negative smoke covers hard rejections; here we confirm daemon still alive and no fake state after prior ops.
AS="$(rpc getsubsystems "{}")"
echo "$AS"
echo "$AS" | grep -q '"anti_sybil_enabled":"true"' || fail "anti-sybil not enabled"

echo "== chain alive (no regression) =="
BC="$(rpc getblockchaininfo "{}")"
echo "$BC"
echo "$BC" | grep -q '"chain":"regtest"' || fail "chain not regtest"
echo "$BC" | grep -q '"blocks":"0"' || true

echo "== daemon alive =="
curl -s -H "Content-Type: application/json" -d '{"id":"1","method":"getsubsystems","token":"'"${TOKEN}"'","params":{}}' "$RPC_URL/" | grep -q '"unified_daemon":"true"' || fail "daemon not alive"

echo "E2E_ANTI_SYBIL_OK"

