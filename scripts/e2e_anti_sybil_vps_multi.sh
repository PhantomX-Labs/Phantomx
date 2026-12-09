#!/usr/bin/env bash
# VPS-only anti-sybil E2E: two regtest nodes + two pools on the same machine.
#
# Covers: bootstrap verifier auto-online, manual extra verifiers, pool-authorized
# block production (produce_attested_block), verifier-quorum finalization,
# P2P block sync between nodes, cross-pool block visibility, restart recovery,
# and local audit backup when audit events exist.
#
# All data dirs/ports are separate and recorded under one run dir. Only PIDs
# listed in that run dir are stopped. No testnet/mainnet process is touched.
#
# Usage: scripts/e2e_anti_sybil_vps_multi.sh
# Env: PHX_E2E_RUN_DIR, PHX_E2E_PORT_BASE, POI_POOL_DIR, PHX_KEEP_STACK=1
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
POI_POOL="${POI_POOL_DIR:-$ROOT/../poi-pool}"
PHANTOXD="$ROOT/build/bin/phantomxd"
BASE="${PHX_E2E_PORT_BASE:-23400}"
A_RPC=$((BASE + 40)); A_P2P=$((BASE + 50))
B_RPC=$((BASE + 60)); B_P2P=$((BASE + 70))
POOL_A=$((BASE + 200)); POOL_B=$((BASE + 300))
RUN_DIR="${PHX_E2E_RUN_DIR:-$HOME/Music/Pengembangan/run/local-multi-$(date +%Y%m%d-%H%M%S)}"
KEEP="${PHX_KEEP_STACK:-0}"

POOL_REWARD="rphx1qyjqdczhn8apph20ylg52fms6emsmy65jymj7rvtmzkd9uhr4wuksdxfnhp"
POOL_SECRET="10cc33f33bf438d6c78f668b86d18ee2e550b544efb87accb018fa8558c8582dd58c469c3ba95cf62da52c400ad3e3df46991f5d33f07d126424ed7cfbebfd57"
VERIFIER1_PUB="d58c469c3ba95cf62da52c400ad3e3df46991f5d33f07d126424ed7cfbebfd57"
SIGNER_SEEDS="10cc33f33bf438d6c78f668b86d18ee2e550b544efb87accb018fa8558c8582d,9dcba4fe40cc7c3b478f81135ac1e8ed19f27e53280610dbb62a22544e086032,6bc5744eeb1e29ee2174f8fdec5147f33fad52ad9b091e6f22fa3b5dda830852,005d75ba60e18f80666423a0c8d997c210838053870e4ff58176cc2252c1f9f3"
SESSION_SECRET="local-dev-session-secret"
WORKER_REWARD="rphx1qrj5629xev7m0hrgwew6vwpt0nlkyc5ga3dz8yfka8rt3elr9zn4qsnhut5"
WORKER_ID="8d509b9e1efb4a18/$WORKER_REWARD.qt-wallet"

log() { echo "e2e-multi: $*"; }
fail() { echo "e2e-multi: FAIL: $*" >&2; exit 1; }

[ -x "$PHANTOXD" ] || fail "phantomxd not built: $PHANTOXD"
[ -d "$POI_POOL/lib" ] || fail "poi-pool not found: $POI_POOL"

mkdir -p "$RUN_DIR"
cleanup() {
  if [ "$KEEP" = "1" ]; then log "keeping stack (PHX_KEEP_STACK=1) in $RUN_DIR"; return; fi
  for pidfile in "$RUN_DIR"/*/*.pid; do
    [ -f "$pidfile" ] || continue
    pid="$(cat "$pidfile" 2>/dev/null || true)"
    if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then kill "$pid" 2>/dev/null || true; fi
  done
}
trap cleanup EXIT

# Derive the four pool-only signer pubkeys from the seeds with the project's own helper.
VERIFIER_PUBS="$(cd "$ROOT" && node -e '
const crypto=require("crypto");
const seeds=process.argv[1].split(",");
const pubs=seeds.map((s)=>{
  const priv=crypto.createPrivateKey({key:Buffer.concat([Buffer.from("302e020100300506032b657004220420","hex"),Buffer.from(s,"hex")]),format:"der",type:"pkcs8"});
  return crypto.createPublicKey(priv).export({format:"der",type:"spki"}).subarray(-32).toString("hex");
});
console.log(pubs.join(","));
' "$SIGNER_SEEDS")"

rpc() { # rpc <url> <token> <method> [params-json]
  local url="$1" token="$2" method="$3" params="${4:-}"
  [ -n "$params" ] || params='{}'
  curl -s --max-time 60 -X POST "$url/" -H 'content-type: application/json' \
    -d "{\"jsonrpc\":\"1.0\",\"id\":\"1\",\"method\":\"$method\",\"params\":$params,\"token\":\"$token\"}"
}

jget() { # jget <key>  (reads RPC response on stdin, checks error)
  python3 -c '
import json,sys
d=json.load(sys.stdin)
if d.get("error"): raise SystemExit("rpc error: "+json.dumps(d["error"]))
r=d.get("result")
if isinstance(r,dict) and sys.argv[1] in r: print(r[sys.argv[1]])
elif sys.argv[1]=="__raw__": print(json.dumps(r))
else: print("")
' "$1"
}

wait_rpc() { # wait_rpc <port> <token>
  for _ in $(seq 1 120); do
    if curl -sf --max-time 2 -X POST "http://127.0.0.1:$1/" -H 'content-type: application/json' \
        -d "{\"jsonrpc\":\"1.0\",\"id\":\"1\",\"method\":\"getblockcount\",\"params\":{},\"token\":\"$2\"}" >/dev/null 2>&1; then return 0; fi
    sleep 0.5
  done
  fail "node RPC on port $1 did not become ready"
}

wait_http() { # wait_http <url>
  for _ in $(seq 1 120); do
    if curl -sf --max-time 2 "$1" >/dev/null 2>&1; then return 0; fi
    sleep 0.5
  done
  fail "HTTP endpoint not ready: $1"
}

write_poi_conf() { # write_poi_conf <dir>
  cat > "$1/poi-master.conf" <<EOF
production.require_active_pool_session=true
production.pool_authorized_production=true
production.fail_closed=true
production.allow_local_autoproduce=false
production.allow_daemon_state_production=false
rpc.disable_block_generation=true
bft.block_creation_enabled=false
bft.finalize_pool_candidates_only=true
verification.enabled=true
verification.require_verifier_attestation=true
verification.require_aggregator_certificate=true
verification.require_bft_qc=false
verification.certificate_required=true
verification.min_quorum=1
pool.session_shared_secret=$SESSION_SECRET
pool.measurement_shared_secret=$SESSION_SECRET
pool.session_heartbeat_seconds=120
metrics.target_block_interval_seconds=2
metrics.poi_rate_window_seconds=300
# Local regtest: eligibility UTXO funding RPC is not available yet.
verifier.eligibility_enforcement=false
reward.pool_poi_address=$POOL_REWARD
anti_sybil.local_audit_required=true
anti_sybil.local_audit_path=$1/anti_sybil_audit_chain.jsonl
anti_sybil.asn_enabled=false
anti_sybil.stake_verifier_mode=rpc
EOF
}

start_node() { # start_node <name> <rpc-port> <p2p-port> [connect]
  local name="$1" rpc_port="$2" p2p_port="$3" connect="${4:-}"
  local dir="$RUN_DIR/node-$name"
  mkdir -p "$dir"
  if [ ! -f "$dir/rpc.token" ]; then head -c 24 /dev/urandom | od -An -tx1 | tr -d ' \n' > "$dir/rpc.token"; fi
  local token; token="$(cat "$dir/rpc.token")"
  write_poi_conf "$dir"
  local args=(--regtest --datadir "$dir" --rpc-host 127.0.0.1 --rpc-port "$rpc_port"
              --rpc-token "$token" --rpc-allowip 127.0.0.1 --p2p-host 127.0.0.1 --p2p-port "$p2p_port")
  [ -n "$connect" ] && args+=(--connect "$connect")
  nohup env \
    PHX_POOL_ONLY_REGTEST_ENABLED=1 PHX_POOL_ONLY_REGTEST_ACTIVATION_HEIGHT=0 \
    PHX_POOL_ONLY_REGTEST_VERIFIER_PUBKEYS="$VERIFIER_PUBS" \
    PHX_POOL_ONLY_REGTEST_SIGNER_SEEDS="$SIGNER_SEEDS" \
    PHX_POOL_ONLY_TEST_HOOKS=1 PHANTOMX_ADMIN_TOKEN="$token" \
    PHANTOMX_POI_ALLOW_UNSIGNED_IDENTITY=1 \
    PHANTOMX_POI_MASTER_CONF="$dir/poi-master.conf" \
    "$PHANTOXD" "${args[@]}" > "$dir/node.log" 2>&1 < /dev/null &
  echo $! > "$dir/node.pid"
  wait_rpc "$rpc_port" "$token"
}

write_pool_conf() { # write_pool_conf <dir> <rpc-port> <rpc-token> <stratum-port>
  mkdir -p "$1"
  cat > "$1/pool.yaml" <<EOF
pool:
  name: "PhantomX Pool (Multi E2E)"
  enabled: true
  public_host: "127.0.0.1"
network:
  protocol: "phantomx"
  rpc_url: "http://127.0.0.1:$2"
  rpc_user: "u"
  rpc_password: "$3"
  timeout: 30000
stratum:
  enabled: false
  host: "127.0.0.1"
  port: $4
  tls: false
algorithm:
  name: "phr-256-yp"
  source: "./algorithm/phr-256-yp"
  helper_path: ""
  helper_threads: 2
  verify_shares: true
mining:
  pool_script_hex: ""
  coinbase_tag: "/PhantomXPoolMulti/"
  solo_enabled: false
  min_difficulty: 1
  max_difficulty: 1000000
  default_difficulty: 256
  vardiff: true
  target_share_time: 15
  retarget_time: 60
  variance_percent: 30
  max_jump_percent: 100
metrics:
  min_share_interval_seconds: 0
worker_protocol:
  current_version: 2
  min_version: 1
  legacy_token_cutover_height: 8000
  max_request_bytes: 16384
  max_clock_skew_ms: 300000
  challenge_ttl_ms: 120000
verification:
  enabled: true
  require_active_pool_session: true
  finalize_blocks: true
  produce_blocks: true
  produce_block_interval_seconds: 0
  pool_reward_address: "$POOL_REWARD"
  min_quorum: 1
  verifier_count: 2
  verifier_pubkey: "$VERIFIER1_PUB"
  aggregator_pubkey: "$VERIFIER1_PUB"
  verifier_secret_hex: "$POOL_SECRET"
  aggregator_secret_hex: "$POOL_SECRET"
payouts:
  interval_ms: 600000
  confirmation_target: 6
security_services:
  enabled: false
database:
  path: "$1/pool.db"
dashboard:
  host: "127.0.0.1"
  port: 0
logging:
  level: "info"
  file: "$1/pool.log"
  max_size: 10485760
  max_files: 5
EOF
}

start_pool() { # start_pool <name> <port> <node-rpc-port> <node-token> <stratum-port>
  local name="$1" port="$2" rpc_port="$3" token="$4" stratum="$5"
  local dir="$RUN_DIR/pool-$name"
  write_pool_conf "$dir" "$rpc_port" "$token" "$stratum"
  ( cd "$POI_POOL"; nohup env POOL_CONFIG="$dir/pool.yaml" PORT="$port" HOST=127.0.0.1 \
      TEST_ALLOW_PRIVATE_PROBE=1 PHANTOMX_ADMIN_TOKEN="$token" \
      node -e '
        process.env.POOL_CONFIG=process.argv[1];
        process.env.PORT=process.argv[2];
        process.env.HOST="127.0.0.1";
        process.env.TEST_ALLOW_PRIVATE_PROBE="1";
        (async()=>{
          const {loadConfig}=require("./lib/config");
          const cfg=loadConfig(process.argv[1]);
          const {start}=require("./web/server.js");
          await start({config:cfg, dev:false});
        })().catch((e)=>{console.error(e);process.exit(1);});
      ' "$dir/pool.yaml" "$port" > "$dir/pool.stdout.log" 2>&1 < /dev/null & echo $! > "$dir/pool.pid" )
  wait_http "http://127.0.0.1:$port/api/status"
}

register_verifiers() { # register_verifiers <pool-config> <admin-token>
  ( cd "$POI_POOL" && PHANTOMX_ADMIN_TOKEN="$2" node - "$1" <<'NODE'
const {loadConfig} = require(process.cwd() + '/lib/config');
const rpc = require(process.cwd() + '/lib/rpc');
const pv = require(process.cwd() + '/lib/poi-verification');
const crypto = require('crypto');
const cfgPath = process.argv[2];
const cfg = loadConfig(cfgPath);
const token = String(process.env.PHANTOMX_ADMIN_TOKEN || '').trim();
const parseList = (x) => {
  const v = x && x.verifiers_json;
  if (Array.isArray(v)) return v;
  try { return JSON.parse(v || '[]'); } catch (_) { return []; }
};
(async () => {
  const keys = pv.verifierKeys(cfg);
  for (let i = 0; i < keys.length; i++) {
    const key = keys[i];
    const listed = await pv.rpcCall(rpc, cfg, 'verifier_list', {});
    let entry = parseList(listed).find((e) => String(e && e.pubkey || '').toLowerCase() === key.pubkey) || null;
    if (!entry) {
      const id = 'multi-verifier-' + (i + 1);
      const addrRes = await pv.rpcCall(rpc, cfg, 'getnewaddress', {label: id});
      const address = String(addrRes && addrRes.address || '').trim();
      const ch = await pv.rpcCall(rpc, cfg, 'verifier_register_challenge', {id, pubkey: key.pubkey, owner: address});
      const {privateKey} = pv.privateKeyFromSecretHex(key.secretHex);
      const sig = crypto.sign(null, Buffer.from(String(ch.payload_hex), 'hex'), privateKey).toString('hex');
      await pv.rpcCall(rpc, cfg, 'verifier_register', {
        id, address, endpoint: '127.0.0.1:0', pubkey: key.pubkey, owner: address,
        challenge_id: String(ch.challenge_id), pop_sig: sig,
      });
      const listed2 = await pv.rpcCall(rpc, cfg, 'verifier_list', {});
      entry = parseList(listed2).find((e) => String(e && e.pubkey || '').toLowerCase() === key.pubkey) || null;
    }
    if (!entry) throw new Error('verifier registration failed for ' + key.pubkey);
    await pv.rpcCall(rpc, cfg, 'verifier_set_status', {id: entry.id, status: 'ACTIVE', admin_token: token});
    await pv.rpcCall(rpc, cfg, 'verifier_heartbeat', {id: entry.id, endpoint: '127.0.0.1:0'});
  }
})().then(() => process.exit(0)).catch((e) => { console.error(e && e.stack || e); process.exit(1); });
NODE
  )
}

finalize_block() { # finalize_block <pool-config> <admin-token>
  ( cd "$POI_POOL" && PHANTOMX_ADMIN_TOKEN="$2" node - "$1" <<'NODE'
const {loadConfig} = require(process.cwd() + '/lib/config');
const rpc = require(process.cwd() + '/lib/rpc');
const {createPoiBlockFinalizer} = require(process.cwd() + '/lib/poi-block-finality');
const cfg = loadConfig(process.argv[2]);
(async () => {
  const f = createPoiBlockFinalizer({cfg, rpc});
  console.log(JSON.stringify(await f.finalizeLatest({})));
})().catch((e) => { console.error(e && e.stack || e); process.exit(1); });
NODE
  )
}

log "run dir: $RUN_DIR"
log "ports: A rpc=$A_RPC p2p=$A_P2P | B rpc=$B_RPC p2p=$B_P2P | poolA=$POOL_A poolB=$POOL_B"

# --- Nodes: A first, then B connected to A. ---
start_node a "$A_RPC" "$A_P2P"
TA="$(cat "$RUN_DIR/node-a/rpc.token")"
start_node b "$B_RPC" "$B_P2P" "127.0.0.1:$A_P2P"
TB="$(cat "$RUN_DIR/node-b/rpc.token")"
log "nodes started"

# Bootstrap verifier must be online with no manual registration.
for pair in "a:$A_RPC:$TA" "b:$B_RPC:$TB"; do
  name="${pair%%:*}"; rest="${pair#*:}"; port="${rest%%:*}"; token="${rest#*:}"
  online="$(rpc "http://127.0.0.1:$port" "$token" getfinalityinfo | jget verifiers_online)"
  [ -n "$online" ] && [ "$online" -ge 1 ] || fail "bootstrap verifier not online on node $name"
done
log "bootstrap verifier auto-online on both nodes"

# --- Pools ---
start_pool a "$POOL_A" "$A_RPC" "$TA" $((BASE + 233))
start_pool b "$POOL_B" "$B_RPC" "$TB" $((BASE + 333))
log "pools started"

register_verifiers "$RUN_DIR/pool-a/pool.yaml" "$TA"
register_verifiers "$RUN_DIR/pool-b/pool.yaml" "$TB"
log "verifiers registered/activated on both nodes"

# --- Worker share through pool A -> certificate + session ---
REG="$(curl -s --max-time 30 -X POST "http://127.0.0.1:$POOL_A/api/poi/register" -H 'content-type: application/json' -d "{
  \"worker_id\":\"$WORKER_ID\",\"operator_id\":\"$WORKER_REWARD\",\"role\":\"poi_worker\",
  \"coin_id\":\"PHX\",\"capacity_bytes\":104857600,\"declared_mbps\":800,
  \"worker_name\":\"qt-wallet\",\"address\":\"$WORKER_REWARD\"}")"
echo "$REG" | grep -q '"ok":true' || fail "worker registration failed: $REG"

EVIDENCE="$(python3 -c 'import hashlib;print(hashlib.sha256(b"multi-e2e").hexdigest())')"
SUBMIT="$(curl -s --max-time 120 -X POST "http://127.0.0.1:$POOL_A/api/poi/submit" -H 'content-type: application/json' -d "{
  \"worker_id\":\"$WORKER_ID\",\"role\":\"poi_worker\",\"epoch\":1,\"units\":50,
  \"evidence_hash_hex\":\"$EVIDENCE\",\"bandwidth_milli\":62000,\"uptime_milli\":100000,
  \"latency_milli\":50000,\"relay_milli\":0,\"score_milli\":50000,\"reward_address\":\"$WORKER_REWARD\"}")"
echo "$SUBMIT" | grep -q '"ok":true' || fail "share submission failed: $SUBMIT"
SESSION_TOKEN="$(echo "$SUBMIT" | python3 -c 'import json,sys;print(json.load(sys.stdin)["session_token"])')"
CERT="$(echo "$SUBMIT" | python3 -c 'import json,sys;print(json.load(sys.stdin)["certificate_hash"])')"
POOL_REWARD="$(echo "$SUBMIT" | python3 -c 'import json,sys;print(json.load(sys.stdin)["pool_reward_address"])')"
log "certificate $CERT, session token acquired"

# The session heartbeat requires a running PoI participant for the reward.
START="$(rpc "http://127.0.0.1:$A_RPC" "$TA" startpoi "{\"participant\":\"$WORKER_REWARD\",\"reward_address\":\"$WORKER_REWARD\",\"owner_address\":\"$WORKER_REWARD\",\"machine_id\":\"multi-e2e\",\"bandwidth_bytes\":\"104857600\",\"bandwidth_unit\":\"MB\",\"running\":\"true\"}")"
echo "$START" | grep -q '"error":null' || fail "startpoi failed: $START"

HB="$(rpc "http://127.0.0.1:$A_RPC" "$TA" poi_session_heartbeat "{\"worker_id\":\"$WORKER_ID\",\"reward_address\":\"$WORKER_REWARD\",\"epoch\":\"1\",\"units\":\"50\",\"evidence_hash_hex\":\"$EVIDENCE\",\"certificate_hash\":\"$CERT\",\"pool_reward_address\":\"$POOL_REWARD\",\"session_token\":\"$SESSION_TOKEN\"}")"
echo "$HB" | grep -q '"status":"authorized"' || fail "session heartbeat failed: $HB"
log "pool session authorized on node A"

# --- Pool-authorized block production + finalization on A ---
# PHX_E2E_PRODUCE_BLOCKS=500 crosses the regtest CPU mining activation height.
PRODUCE_BLOCKS="${PHX_E2E_PRODUCE_BLOCKS:-1}"
PRODUCED=""
for _i in $(seq 1 "$PRODUCE_BLOCKS"); do
  if [ $((_i % 50)) -eq 0 ]; then
    rpc "http://127.0.0.1:$A_RPC" "$TA" poi_session_heartbeat "{\"worker_id\":\"$WORKER_ID\",\"reward_address\":\"$WORKER_REWARD\",\"epoch\":\"1\",\"units\":\"50\",\"evidence_hash_hex\":\"$EVIDENCE\",\"certificate_hash\":\"$CERT\",\"pool_reward_address\":\"$POOL_REWARD\",\"session_token\":\"$SESSION_TOKEN\"}" | grep -q '"status":"authorized"' || fail "session refresh failed at block $_i"
  fi
  PRODUCED="$(rpc "http://127.0.0.1:$A_RPC" "$TA" produce_attested_block)"
  echo "$PRODUCED" | grep -q '"hash"' || fail "produce failed at block $_i: $PRODUCED"
done
HEIGHT="$(echo "$PRODUCED" | jget height)"
BLOCK_HASH="$(echo "$PRODUCED" | jget hash)"
# At/after the regtest activation height the node must report CPU mode and
# PoI must be demoted to boost automatically.
if [ "$HEIGHT" -ge 500 ]; then
  MODE="$(rpc "http://127.0.0.1:$A_RPC" "$TA" getpoiinfo)"
  echo "$MODE" | grep -q '"cpu_mining_active":"true"' || fail "CPU mining not active at height $HEIGHT"
  echo "$MODE" | grep -q '"poi_role":"boost"' || fail "PoI role is not boost at height $HEIGHT"
fi
[ -n "$HEIGHT" ] && [ -n "$BLOCK_HASH" ] || fail "produce_attested_block failed: $PRODUCED"
log "produced block height=$HEIGHT hash=$BLOCK_HASH"

FIN_A="$(finalize_block "$RUN_DIR/pool-a/pool.yaml" "$TA")"
echo "$FIN_A" | grep -q '"status":"finalized"' || fail "finalization on A failed: $FIN_A"
log "block finalized on node A"

# Binding must be readable from block data even without producer metadata.
BIND_A="$(rpc "http://127.0.0.1:$A_RPC" "$TA" getpoiblockbinding "{\"block_hash\":\"$BLOCK_HASH\"}")"
echo "$BIND_A" | grep -q "$BLOCK_HASH" || fail "binding not readable on A: $BIND_A"

# --- Node B syncs the block via P2P ---
HEIGHT_B=0
for _ in $(seq 1 120); do
  HEIGHT_B="$(rpc "http://127.0.0.1:$B_RPC" "$TB" getblockcount | jget block_count)"
  [ "$HEIGHT_B" = "$HEIGHT" ] && break
  sleep 0.5
done
[ "$HEIGHT_B" = "$HEIGHT" ] || fail "node B did not sync to height $HEIGHT (got $HEIGHT_B)"
log "node B synced to height $HEIGHT"

# Binding on B comes from the verifier-signed commitment (no local metadata).
BIND_B="$(rpc "http://127.0.0.1:$B_RPC" "$TB" getpoiblockbinding "{\"block_hash\":\"$BLOCK_HASH\"}")"
echo "$BIND_B" | grep -q '"allocation_source":"block_commitment"' || fail "binding fallback missing on B: $BIND_B"
log "binding readable on B from block commitment"

# --- Finalize the same block on B independently ---
FIN_B="$(finalize_block "$RUN_DIR/pool-b/pool.yaml" "$TB")"
echo "$FIN_B" | grep -q '"status":"finalized"' || fail "finalization on B failed: $FIN_B"
log "block finalized on node B"

# --- Pool B records the block even though pool A found it ---
SEEN=0
for _ in $(seq 1 40); do
  if curl -s "http://127.0.0.1:$POOL_B/api/blocks?limit=50" | python3 -c "
import json,sys
d=json.load(sys.stdin)
h=int(sys.argv[1])
print('1' if any(int(b.get('height',-1))==h for b in d.get('blocks',[])) else '0')
" "$HEIGHT" | grep -q 1; then SEEN=1; break; fi
  sleep 1
done
[ "$SEEN" = "1" ] || fail "pool B did not record the finalized block at height $HEIGHT"
log "pool B recorded the block found by pool A"

# --- Restart node A and verify finality survives ---
PID_A="$(cat "$RUN_DIR/node-a/node.pid")"
kill "$PID_A"
for _ in $(seq 1 40); do kill -0 "$PID_A" 2>/dev/null || break; sleep 0.3; done
start_node a "$A_RPC" "$A_P2P"
FINALIZED_AFTER="$(rpc "http://127.0.0.1:$A_RPC" "$TA" getfinalityinfo | jget finalized_height)"
[ "${FINALIZED_AFTER:-0}" -ge "$HEIGHT" ] || fail "finality lost after restart (got ${FINALIZED_AFTER:-0}, want >= $HEIGHT)"
log "finality persisted after node A restart (${FINALIZED_AFTER})"

# --- Local audit backup when audit events exist ---
AUDIT_FILE="$RUN_DIR/node-a/anti_sybil_audit_chain.jsonl"
if [ -s "$AUDIT_FILE" ]; then
  KEY="$RUN_DIR/audit-backup.key"
  head -c 32 /dev/urandom > "$KEY"; chmod 600 "$KEY"
  mkdir -p "$RUN_DIR/audit-backup"
  AUDIT_CHAIN_PATH="$AUDIT_FILE" AUDIT_BACKUP_DIR="$RUN_DIR/audit-backup" AUDIT_BACKUP_KEY_FILE="$KEY" \
    bash "$ROOT/scripts/audit-backup.sh" >/dev/null
  MAN="$(ls "$RUN_DIR"/audit-backup/*.manifest.json | head -1)"
  AUDIT_BACKUP_KEY_FILE="$KEY" bash "$ROOT/scripts/audit-backup-verify.sh" "$MAN" >/dev/null
  log "audit backup created and verified"
else
  log "no anti-sybil audit events on node A yet; backup scripts covered by phantomx.anti_sybil.audit_backup"
fi

log "PASS: multi-instance VPS-only anti-sybil E2E"
