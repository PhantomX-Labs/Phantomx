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

TMPDIR="$(mktemp -d /tmp/phx-negative-smoke.XXXXXX)"
cleanup() {
  if [[ -n "${DAEMON_PID:-}" ]] && kill -0 "$DAEMON_PID" 2>/dev/null; then
    kill "$DAEMON_PID" 2>/dev/null || true
    wait "$DAEMON_PID" 2>/dev/null || true
  fi
  if [[ "${KEEP_TMP:-0}" != "1" ]]; then rm -rf "$TMPDIR"; else echo "Kept temp dir: $TMPDIR"; fi
}
trap cleanup EXIT

RPC_PORT="${RPC_PORT:-18979}"
P2P_PORT="${P2P_PORT:-18978}"
RPC_TOKEN="good-token"
RPC_URL="http://127.0.0.1:${RPC_PORT}"
DATADIR="$TMPDIR/datadir"
mkdir -p "$DATADIR"
CONF="$TMPDIR/node.conf"
POI_CONF="$TMPDIR/poi-master.conf"
LOG="$TMPDIR/daemon.log"

cat > "$CONF" <<EOF
regtest=1
server=1
rpcbind=127.0.0.1
rpcport=${RPC_PORT}
port=${P2P_PORT}
rpctoken=${RPC_TOKEN}
rpcallowip=127.0.0.1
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

echo "== start daemon =="
"$DAEMON" --regtest --config "$CONF" --datadir "$DATADIR" --rpc-port "$RPC_PORT" --p2p-port "$P2P_PORT" --rpc-token "$RPC_TOKEN" --rpc-allowip 127.0.0.1 >"$LOG" 2>&1 &
DAEMON_PID=$!

for _ in $(seq 1 60); do
  if "$CLI" --rpc "$RPC_URL" --rpc-token "$RPC_TOKEN" getblockchaininfo >/dev/null 2>&1; then break; fi
  sleep 1
done

fail() { echo "FAIL: $*" >&2; exit 1; }

echo "== wrong token rejected =="
BAD_OUT="$($CLI --rpc "$RPC_URL" --rpc-token wrong-token getblockchaininfo 2>&1 || true)"
echo "$BAD_OUT"
echo "$BAD_OUT" | grep -qi "unauthorized\|forbidden\|error" || fail "wrong token should be rejected"

echo "== rpc down =="
set +e
DOWN_OUT="$($CLI --rpc http://127.0.0.1:19999 --rpc-token "$RPC_TOKEN" getblockchaininfo 2>&1)"
DOWN_RC=$?
set -e
echo "$DOWN_OUT"
[[ $DOWN_RC -ne 0 ]] || fail "RPC down should fail"

echo "== admin RPC without admin token denied =="
ADMIN_OUT="$(curl -s -H "Content-Type: application/json" -d '{"id":"1","method":"verifier_set_status","token":"'"$RPC_TOKEN"'","params":{"id":"smoke-verifier","status":"ACTIVE","admin_token":"wrong"}}' "$RPC_URL/" 2>&1 || true)"
echo "$ADMIN_OUT"
echo "$ADMIN_OUT" | grep -qi "unauthorized\|forbidden\|admin\|denied\|error" || fail "admin RPC denial missing"

echo "== anti-sybil status readable =="
AS="$($CLI --rpc "$RPC_URL" --rpc-token "$RPC_TOKEN" getantisibylstatus 2>&1 || true)"
echo "$AS"
echo "$AS" | grep -q '"result"' || fail "getantisibylstatus should return result"

echo "== invalid config / bad port rejected =="
BADCONF="$TMPDIR/bad.conf"
cat > "$BADCONF" <<EOF
regtest=1
rpcport=999999
EOF
set +e
BADCFG_OUT="$(timeout 15s "$DAEMON" --regtest --config "$BADCONF" --datadir "$TMPDIR/bad-data" --rpc-port 999999 --p2p-port 18976 --rpc-token t --rpc-allowip 127.0.0.1 2>&1)"
BADCFG_RC=$?
set -e
echo "$BADCFG_OUT" | tail -n 20
if [[ $BADCFG_RC -eq 0 ]]; then
  echo "WARN: invalid port config did not cause non-zero exit"
else
  echo "OK: invalid config rejected or timed out (rc=$BADCFG_RC)"
fi

echo "== anti-sybil rejection (challenge required) =="
AS_TMP="$TMPDIR/as"
mkdir -p "$AS_TMP/datadir"
cat > "$AS_TMP/n.conf" <<EOF
regtest=1
server=1
rpcbind=127.0.0.1
rpcport=18971
port=18970
rpctoken=t
rpcallowip=127.0.0.1
anti_sybil.require_challenge_response=true
verification.require_verifier_attestation=false
verifier.eligibility_enforcement=false
EOF
cat > "$AS_TMP/poi.conf" <<EOF
verification.require_verifier_attestation=false
verifier.eligibility_enforcement=false
production.require_active_pool_session=false
production.fail_closed=false
production.pool_authorized_production=false
production.allow_local_autoproduce=false
rpc.disable_block_generation=false
EOF
PHANTOMX_POI_MASTER_CONF="$AS_TMP/poi.conf" "$DAEMON" --regtest --config "$AS_TMP/n.conf" --datadir "$AS_TMP/datadir" --rpc-port 18971 --p2p-port 18970 --rpc-token t --rpc-allowip 127.0.0.1 >"$AS_TMP/log" 2>&1 &
AS_PID=$!
for _ in $(seq 1 60); do curl -s -H "Content-Type: application/json" -d '{"id":"1","method":"getblockchaininfo","token":"t","params":{}}' http://127.0.0.1:18971/ | grep -q result && break; sleep 1; done
AS_OUT="$(curl -s -H "Content-Type: application/json" -d '{"id":"1","method":"pool_register_worker","token":"t","params":{"worker_id":"0000000000000000000000000000000000000000000000000000000000000001","operator_id":"0000000000000000000000000000000000000000000000000000000000000002","role":"poi","auth_hash":"none"}}' http://127.0.0.1:18971/)"
echo "$AS_OUT"
echo "$AS_OUT" | grep -qi "anti_sybil_rejected\|challenge_required" || fail "expected anti-sybil rejection"
kill $AS_PID 2>/dev/null || true; wait $AS_PID 2>/dev/null || true

echo "== anti-sybil operator cap rejection =="
CAP_TMP="$TMPDIR/cap"
mkdir -p "$CAP_TMP/datadir"
cat > "$CAP_TMP/n.conf" <<EOF
regtest=1
server=1
rpcbind=127.0.0.1
rpcport=18967
port=18966
rpctoken=t
rpcallowip=127.0.0.1
anti_sybil.max_nodes_per_operator=1
anti_sybil.max_nodes_per_wallet=1
verification.require_verifier_attestation=false
verifier.eligibility_enforcement=false
EOF
cat > "$CAP_TMP/poi.conf" <<EOF
verification.require_verifier_attestation=false
verifier.eligibility_enforcement=false
production.require_active_pool_session=false
production.fail_closed=false
production.pool_authorized_production=false
production.allow_local_autoproduce=false
rpc.disable_block_generation=false
EOF
PHANTOMX_POI_MASTER_CONF="$CAP_TMP/poi.conf" "$DAEMON" --regtest --config "$CAP_TMP/n.conf" --datadir "$CAP_TMP/datadir" --rpc-port 18967 --p2p-port 18966 --rpc-token t --rpc-allowip 127.0.0.1 >"$CAP_TMP/log" 2>&1 &
CAP_PID=$!
for _ in $(seq 1 60); do curl -s -H "Content-Type: application/json" -d '{"id":"1","method":"getblockchaininfo","token":"t","params":{}}' http://127.0.0.1:18967/ | grep -q result && break; sleep 1; done
R1="$(curl -s -H "Content-Type: application/json" -d '{"id":"1","method":"pool_register_worker","token":"t","params":{"worker_id":"0000000000000000000000000000000000000000000000000000000000000001","operator_id":"00000000000000000000000000000000000000000000000000000000000000aa","role":"poi","auth_hash":"none","wallet_address":"w1"}}' http://127.0.0.1:18967/)"
echo "$R1"
echo "$R1" | grep -q '"registered"' || fail "first worker should register"
R2="$(curl -s -H "Content-Type: application/json" -d '{"id":"1","method":"pool_register_worker","token":"t","params":{"worker_id":"0000000000000000000000000000000000000000000000000000000000000002","operator_id":"00000000000000000000000000000000000000000000000000000000000000aa","role":"poi","auth_hash":"none","wallet_address":"w2"}}' http://127.0.0.1:18967/)"
echo "$R2"
echo "$R2" | grep -qi "anti_sybil_rejected\|operator node cap" || fail "operator cap should reject"
kill $CAP_PID 2>/dev/null || true; wait $CAP_PID 2>/dev/null || true

echo "== anti-sybil unsigned remote identity rejected =="
ID_TMP="$TMPDIR/id"
mkdir -p "$ID_TMP/datadir"
cat > "$ID_TMP/n.conf" <<EOF
regtest=1
server=1
rpcbind=127.0.0.1
rpcport=18963
port=18962
rpctoken=t
rpcallowip=127.0.0.1
anti_sybil.require_verified_identity_remote=true
anti_sybil.require_full_signed_identity_remote=true
verification.require_verifier_attestation=false
verifier.eligibility_enforcement=false
EOF
cat > "$ID_TMP/poi.conf" <<EOF
verification.require_verifier_attestation=false
verifier.eligibility_enforcement=false
production.require_active_pool_session=false
production.fail_closed=false
production.pool_authorized_production=false
production.allow_local_autoproduce=false
rpc.disable_block_generation=false
EOF
PHANTOMX_POI_MASTER_CONF="$ID_TMP/poi.conf" "$DAEMON" --regtest --config "$ID_TMP/n.conf" --datadir "$ID_TMP/datadir" --rpc-port 18963 --p2p-port 18962 --rpc-token t --rpc-allowip 127.0.0.1 >"$ID_TMP/log" 2>&1 &
ID_PID=$!
for _ in $(seq 1 60); do curl -s -H "Content-Type: application/json" -d '{"id":"1","method":"getblockchaininfo","token":"t","params":{}}' http://127.0.0.1:18963/ | grep -q result && break; sleep 1; done
ID_OUT="$(curl -s -H "Content-Type: application/json" -d '{"id":"1","method":"startpoi","token":"t","params":{"participant":"p1","owner_address":"o1","bandwidth_value":"100","bandwidth_unit":"MB"}}' http://127.0.0.1:18963/)"
echo "$ID_OUT"
echo "$ID_OUT" | grep -qi "missing identity_pubkey/identity_sig/identity_ts\|unauthorized" || fail "unsigned remote identity should be rejected"
kill $ID_PID 2>/dev/null || true; wait $ID_PID 2>/dev/null || true

echo "== anti-sybil wallet cap rejection =="
WC_TMP="$TMPDIR/wc"
mkdir -p "$WC_TMP/datadir"
cat > "$WC_TMP/n.conf" <<EOF
regtest=1
server=1
rpcbind=127.0.0.1
rpcport=18935
port=18934
rpctoken=t
rpcallowip=127.0.0.1
anti_sybil.max_nodes_per_wallet=1
verification.require_verifier_attestation=false
verifier.eligibility_enforcement=false
EOF
cat > "$WC_TMP/poi.conf" <<EOF
verification.require_verifier_attestation=false
verifier.eligibility_enforcement=false
production.require_active_pool_session=false
production.fail_closed=false
production.pool_authorized_production=false
production.allow_local_autoproduce=false
rpc.disable_block_generation=false
EOF
PHANTOMX_POI_MASTER_CONF="$WC_TMP/poi.conf" "$DAEMON" --regtest --config "$WC_TMP/n.conf" --datadir "$WC_TMP/datadir" --rpc-port 18935 --p2p-port 18934 --rpc-token t --rpc-allowip 127.0.0.1 >"$WC_TMP/log" 2>&1 &
WC_PID=$!
for _ in $(seq 1 60); do curl -s -H "Content-Type: application/json" -d '{"id":"1","method":"getblockchaininfo","token":"t","params":{}}' http://127.0.0.1:18935/ | grep -q result && break; sleep 1; done
W1="$(curl -s -H "Content-Type: application/json" -d '{"id":"1","method":"pool_register_worker","token":"t","params":{"worker_id":"0000000000000000000000000000000000000000000000000000000000000001","operator_id":"00000000000000000000000000000000000000000000000000000000000000a1","role":"poi","auth_hash":"none","wallet_address":"w-same"}}' http://127.0.0.1:18935/)"
echo "$W1"
echo "$W1" | grep -q '"registered"' || fail "first wallet worker should register"
W2="$(curl -s -H "Content-Type: application/json" -d '{"id":"1","method":"pool_register_worker","token":"t","params":{"worker_id":"0000000000000000000000000000000000000000000000000000000000000002","operator_id":"00000000000000000000000000000000000000000000000000000000000000a2","role":"poi","auth_hash":"none","wallet_address":"w-same"}}' http://127.0.0.1:18935/)"
echo "$W2"
echo "$W2" | grep -qi "anti_sybil_rejected\|wallet" || fail "wallet cap should reject"
kill $WC_PID 2>/dev/null || true; wait $WC_PID 2>/dev/null || true

echo "== anti-sybil endpoint prefix cap rejection =="
EP_TMP="$TMPDIR/endpoint-cap"
mkdir -p "$EP_TMP/datadir"
cat > "$EP_TMP/n.conf" <<EOF
regtest=1
server=1
rpcbind=127.0.0.1
rpcport=18927
port=18926
rpctoken=t
rpcallowip=0.0.0.0
anti_sybil.max_nodes_per_endpoint_prefix=1
verification.require_verifier_attestation=false
verifier.eligibility_enforcement=false
EOF
cat > "$EP_TMP/poi.conf" <<EOF
verification.require_verifier_attestation=false
verifier.eligibility_enforcement=false
production.require_active_pool_session=false
production.fail_closed=false
production.pool_authorized_production=false
production.allow_local_autoproduce=false
rpc.disable_block_generation=false
EOF
PHANTOMX_POI_MASTER_CONF="$EP_TMP/poi.conf" "$DAEMON" --regtest --config "$EP_TMP/n.conf" --datadir "$EP_TMP/datadir" --rpc-port 18927 --p2p-port 18926 --rpc-token t --rpc-allowip 0.0.0.0 >"$EP_TMP/log" 2>&1 &
EP_PID=$!
for _ in $(seq 1 60); do curl -s -H "Content-Type: application/json" -d '{"id":"1","method":"getblockchaininfo","token":"t","params":{}}' http://127.0.0.1:18927/ | grep -q result && break; sleep 1; done
EP1="$(curl -s --interface 127.0.0.2 -H "Content-Type: application/json" -d '{"id":"1","method":"pool_register_worker","token":"t","params":{"worker_id":"0000000000000000000000000000000000000000000000000000000000000001","operator_id":"00000000000000000000000000000000000000000000000000000000000000e1","role":"poi","auth_hash":"none","wallet_address":"ep-w1"}}' http://127.0.0.1:18927/)"
echo "$EP1"
echo "$EP1" | grep -q '"registered"' || fail "first endpoint worker should register"
EP2="$(curl -s --interface 127.0.0.3 -H "Content-Type: application/json" -d '{"id":"1","method":"pool_register_worker","token":"t","params":{"worker_id":"0000000000000000000000000000000000000000000000000000000000000002","operator_id":"00000000000000000000000000000000000000000000000000000000000000e2","role":"poi","auth_hash":"none","wallet_address":"ep-w2"}}' http://127.0.0.1:18927/)"
echo "$EP2"
echo "$EP2" | grep -qi "anti_sybil_rejected\|endpoint_diversity" || fail "endpoint prefix cap should reject"
kill $EP_PID 2>/dev/null || true; wait $EP_PID 2>/dev/null || true

echo "== anti-sybil endpoint registration window cap rejection =="
EW_TMP="$TMPDIR/endpoint-window"
mkdir -p "$EW_TMP/datadir"
cat > "$EW_TMP/n.conf" <<EOF
regtest=1
server=1
rpcbind=127.0.0.1
rpcport=18923
port=18922
rpctoken=t
rpcallowip=0.0.0.0
anti_sybil.max_registrations_per_endpoint_prefix_window=1
anti_sybil.endpoint_window_seconds=60
verification.require_verifier_attestation=false
verifier.eligibility_enforcement=false
EOF
cat > "$EW_TMP/poi.conf" <<EOF
verification.require_verifier_attestation=false
verifier.eligibility_enforcement=false
production.require_active_pool_session=false
production.fail_closed=false
production.pool_authorized_production=false
production.allow_local_autoproduce=false
rpc.disable_block_generation=false
EOF
PHANTOMX_POI_MASTER_CONF="$EW_TMP/poi.conf" "$DAEMON" --regtest --config "$EW_TMP/n.conf" --datadir "$EW_TMP/datadir" --rpc-port 18923 --p2p-port 18922 --rpc-token t --rpc-allowip 0.0.0.0 >"$EW_TMP/log" 2>&1 &
EW_PID=$!
for _ in $(seq 1 60); do curl -s -H "Content-Type: application/json" -d '{"id":"1","method":"getblockchaininfo","token":"t","params":{}}' http://127.0.0.1:18923/ | grep -q result && break; sleep 1; done
EW1="$(curl -s --interface 127.0.0.2 -H "Content-Type: application/json" -d '{"id":"1","method":"pool_register_worker","token":"t","params":{"worker_id":"0000000000000000000000000000000000000000000000000000000000000001","operator_id":"00000000000000000000000000000000000000000000000000000000000000d1","role":"poi","auth_hash":"none","wallet_address":"ew-w1"}}' http://127.0.0.1:18923/)"
echo "$EW1"
echo "$EW1" | grep -q '"registered"' || fail "first endpoint-window worker should register"
EW2="$(curl -s --interface 127.0.0.3 -H "Content-Type: application/json" -d '{"id":"1","method":"pool_register_worker","token":"t","params":{"worker_id":"0000000000000000000000000000000000000000000000000000000000000002","operator_id":"00000000000000000000000000000000000000000000000000000000000000d2","role":"poi","auth_hash":"none","wallet_address":"ew-w2"}}' http://127.0.0.1:18923/)"
echo "$EW2"
echo "$EW2" | grep -qi "anti_sybil_rejected\|endpoint_window_cap" || fail "endpoint window cap should reject"
kill $EW_PID 2>/dev/null || true; wait $EW_PID 2>/dev/null || true

echo "== anti-sybil collusion wallet reuse rejection =="
CO_TMP="$TMPDIR/collusion"
mkdir -p "$CO_TMP/datadir"
cat > "$CO_TMP/n.conf" <<EOF
regtest=1
server=1
rpcbind=127.0.0.1
rpcport=18919
port=18918
rpctoken=t
rpcallowip=0.0.0.0
anti_sybil.enforce_wallet_cap=false
anti_sybil.max_nodes_per_wallet=10
anti_sybil.collusion_wallet_reuse_max=0
verification.require_verifier_attestation=false
verifier.eligibility_enforcement=false
EOF
cat > "$CO_TMP/poi.conf" <<EOF
verification.require_verifier_attestation=false
verifier.eligibility_enforcement=false
production.require_active_pool_session=false
production.fail_closed=false
production.pool_authorized_production=false
production.allow_local_autoproduce=false
rpc.disable_block_generation=false
EOF
PHANTOMX_POI_MASTER_CONF="$CO_TMP/poi.conf" "$DAEMON" --regtest --config "$CO_TMP/n.conf" --datadir "$CO_TMP/datadir" --rpc-port 18919 --p2p-port 18918 --rpc-token t --rpc-allowip 0.0.0.0 >"$CO_TMP/log" 2>&1 &
CO_PID=$!
for _ in $(seq 1 60); do curl -s -H "Content-Type: application/json" -d '{"id":"1","method":"getblockchaininfo","token":"t","params":{}}' http://127.0.0.1:18919/ | grep -q result && break; sleep 1; done
CO1="$(curl -s --interface 127.0.0.2 -H "Content-Type: application/json" -d '{"id":"1","method":"pool_register_worker","token":"t","params":{"worker_id":"0000000000000000000000000000000000000000000000000000000000000001","operator_id":"00000000000000000000000000000000000000000000000000000000000000c1","role":"poi","auth_hash":"none","wallet_address":"collusion-wallet"}}' http://127.0.0.1:18919/)"
echo "$CO1"
echo "$CO1" | grep -q '"registered"' || fail "first collusion worker should register"
CO2="$(curl -s --interface 127.0.0.3 -H "Content-Type: application/json" -d '{"id":"1","method":"pool_register_worker","token":"t","params":{"worker_id":"0000000000000000000000000000000000000000000000000000000000000002","operator_id":"00000000000000000000000000000000000000000000000000000000000000c2","role":"poi","auth_hash":"none","wallet_address":"collusion-wallet"}}' http://127.0.0.1:18919/)"
echo "$CO2"
echo "$CO2" | grep -qi "anti_sybil_rejected\|collusion_wallet_reuse" || fail "collusion wallet reuse should reject"
kill $CO_PID 2>/dev/null || true; wait $CO_PID 2>/dev/null || true

echo "== mainnet auto-activate blocked by default =="
MN_TMP="$TMPDIR/mainnet"
mkdir -p "$MN_TMP/datadir"
cat > "$MN_TMP/n.conf" <<EOF
mainnet=1
server=1
rpcbind=127.0.0.1
rpcport=18959
port=18958
rpctoken=t
rpcallowip=127.0.0.1
verifier.enabled=1
verifier.mode=verifier
verifier.id=v1
verifier.owner=o1
verifier.endpoint=127.0.0.1:1
verifier.key_file=$MN_TMP/datadir/v.key
verifier.auto_register=0
verifier.auto_heartbeat=0
verifier.auto_activate=1
verifier.admin_token=t
EOF
timeout 20s "$DAEMON" --config "$MN_TMP/n.conf" --datadir "$MN_TMP/datadir" --rpc-port 18959 --p2p-port 18958 --rpc-token t --rpc-allowip 127.0.0.1 >"$MN_TMP/log" 2>&1 &
MN_PID=$!
sleep 4
if grep -q "verifier_auto_activate_blocked" "$MN_TMP/log"; then
  echo "OK: mainnet auto-activate blocked"
else
  echo "log tail:"; tail -n 40 "$MN_TMP/log" || true
  kill $MN_PID 2>/dev/null || true; wait $MN_PID 2>/dev/null || true
  fail "mainnet auto-activate should be blocked by default"
fi
kill $MN_PID 2>/dev/null || true; wait $MN_PID 2>/dev/null || true

echo "NEGATIVE_SMOKE_OK"




