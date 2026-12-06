#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BIN="$ROOT/build/bin"
TMPD=$(mktemp -d /tmp/phx-sync500.XXXXXX)
RPC_A=0; RPC_B=0; P2P_A=0; P2P_B=0
cleanup() {
  for f in "$TMPD/pidA" "$TMPD/pidB"; do
    if [ -f "$f" ]; then pid=$(cat "$f" 2>/dev/null||true); if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then kill "$pid" 2>/dev/null||true; wait "$pid" 2>/dev/null||true; fi; fi
  done
  rm -rf "$TMPD"
}
trap cleanup EXIT

pick_port() {
  python3 - <<'PY'
import socket
s=socket.socket(); s.bind(('127.0.0.1',0)); print(s.getsockname()[1]); s.close()
PY
}
RPC_A=$(pick_port); RPC_B=$(pick_port); P2P_A=$(pick_port); P2P_B=$(pick_port)

PUBS=$(node -e "const c=require('crypto'); function k(s){const seed=Buffer.from(s.padStart(64,'0'),'hex'); const priv=c.createPrivateKey({key:Buffer.concat([Buffer.from('302e020100300506032b657004220420','hex'),seed]),format:'der',type:'pkcs8'}); return c.createPublicKey(priv).export({format:'der',type:'spki'}).subarray(-32).toString('hex');} console.log([1,2,3,4].map(i=>k(String(i))).join(','));")
cat > "$TMPD/poi-master.conf" <<CONF
production.require_active_pool_session=0
production.pool_authorized_production=0
CONF

PHX_POOL_ONLY_REGTEST_ENABLED=1 PHX_POOL_ONLY_REGTEST_ACTIVATION_HEIGHT=0 PHX_POOL_ONLY_REGTEST_VERIFIER_PUBKEYS="$PUBS" "$BIN/phantomxd" --regtest --datadir "$TMPD/nodeA" --rpc-host 127.0.0.1 --rpc-port "$RPC_A" --rpc-token t --rpc-allowip 127.0.0.1 --p2p-host 127.0.0.1 --p2p-port "$P2P_A" >"$TMPD/nodeA.log" 2>&1 & echo $! > "$TMPD/pidA"
for _ in $(seq 1 50); do if "$BIN/phantomx-cli" --regtest --rpc "http://127.0.0.1:$RPC_A" --rpc-token t getblockcount >/dev/null 2>&1; then break; fi; sleep 0.2; done

node "$ROOT/scripts/b8_submit_blocks.js" --rpc "http://127.0.0.1:$RPC_A" --token t --count 500 --pool_id pool-sync --hrp rphx --network regtest --seeds 01,02,03,04 --fund_seed 09 >"$TMPD/produce.json" 2>"$TMPD/produce.err"

PHX_POOL_ONLY_REGTEST_ENABLED=1 PHX_POOL_ONLY_REGTEST_ACTIVATION_HEIGHT=0 PHX_POOL_ONLY_REGTEST_VERIFIER_PUBKEYS="$PUBS" "$BIN/phantomxd" --regtest --datadir "$TMPD/nodeB" --rpc-host 127.0.0.1 --rpc-port "$RPC_B" --rpc-token t --rpc-allowip 127.0.0.1 --p2p-host 127.0.0.1 --p2p-port "$P2P_B" --connect "127.0.0.1:$P2P_A" >"$TMPD/nodeB.log" 2>&1 & echo $! > "$TMPD/pidB"
for _ in $(seq 1 50); do if "$BIN/phantomx-cli" --regtest --rpc "http://127.0.0.1:$RPC_B" --rpc-token t getblockcount >/dev/null 2>&1; then break; fi; sleep 0.2; done

START=$(python3 -c 'import time; print(time.time())')
TIP_B=0
for _ in $(seq 1 60); do
  TIP_B=$(curl -sf -X POST "http://127.0.0.1:$RPC_B/" -H 'content-type: application/json' -d '{"jsonrpc":"1.0","id":"1","method":"getblockcount","params":{},"token":"t"}' | python3 -c "import sys,json; r=json.load(sys.stdin); v=r.get('result',{}); print(v.get('block_count',v) if isinstance(v,dict) else v)" 2>/dev/null || echo 0)
  if [ "$TIP_B" = "500" ]; then break; fi
  sleep 1
done
END=$(python3 -c 'import time; print(time.time())')
SEC=$(python3 -c "print(round($END-$START,2))")
echo "TIP_B=$TIP_B SEC=$SEC"
if [ "$TIP_B" != "500" ]; then echo "FAIL: sync did not reach 500 (got $TIP_B)"; exit 1; fi
python3 -c "import sys; sec=float(sys.argv[1]); sys.exit(0 if sec < 30 else 1)" "$SEC" || { echo "FAIL: sync too slow (${SEC}s)"; exit 1; }
echo "PASS: sync 500 blocks in ${SEC}s"
