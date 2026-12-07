#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="$ROOT/build/bin/phantomxd"
CLI="$ROOT/build/bin/phantomx-cli"
TMPD=$(mktemp -d /tmp/phx-e18.XXXXXX)
cleanup(){ set +e; [ -f "$TMPD/pidA" ] && kill "$(cat $TMPD/pidA)" 2>/dev/null; [ -f "$TMPD/pidB" ] && kill "$(cat $TMPD/pidB)" 2>/dev/null; rm -rf "$TMPD"; }
trap cleanup EXIT

PUBS=$(node -e "const c=require('crypto'); function k(s){const seed=Buffer.from(s.padStart(64,'0'),'hex'); const priv=c.createPrivateKey({key:Buffer.concat([Buffer.from('302e020100300506032b657004220420','hex'),seed]),format:'der',type:'pkcs8'}); return c.createPublicKey(priv).export({format:'der',type:'spki'}).subarray(-32).toString('hex');} console.log([1,2,3,4].map(i=>k(String(i))).join(','));")
cat > "$TMPD/poi-master.conf" <<CONF
production.require_active_pool_session=0
production.pool_authorized_production=0
CONF
PHX_POOL_ONLY_REGTEST_ENABLED=1 PHX_POOL_ONLY_REGTEST_ACTIVATION_HEIGHT=0 PHX_POOL_ONLY_REGTEST_VERIFIER_PUBKEYS="$PUBS" "$BIN" --regtest --datadir "$TMPD/A" --rpc-host 127.0.0.1 --rpc-port 19340 --rpc-token t --rpc-allowip 127.0.0.1 --p2p-host 127.0.0.1 --p2p-port 19350 >"$TMPD/A.log" 2>&1 & echo $! > "$TMPD/pidA"
PHX_POOL_ONLY_REGTEST_ENABLED=1 PHX_POOL_ONLY_REGTEST_ACTIVATION_HEIGHT=0 PHX_POOL_ONLY_REGTEST_VERIFIER_PUBKEYS="$PUBS" "$BIN" --regtest --datadir "$TMPD/B" --rpc-host 127.0.0.1 --rpc-port 19341 --rpc-token t --rpc-allowip 127.0.0.1 --p2p-host 127.0.0.1 --p2p-port 19351 --connect 127.0.0.1:19350 >"$TMPD/B.log" 2>&1 & echo $! > "$TMPD/pidB"
for p in 19340 19341; do for _ in $(seq 1 50); do if "$CLI" --regtest --rpc http://127.0.0.1:$p --rpc-token t getblockcount >/dev/null 2>&1; then break; fi; sleep 0.2; done; done

# mine 20 blocks on A
node "$ROOT/scripts/b8_submit_blocks.js" --rpc http://127.0.0.1:19340 --rpc2 http://127.0.0.1:19341 --token t --count 20 --pool_id pool-a --hrp rphx --network regtest --seeds 01,02,03,04 --fund_seed 09 --interval_ms 0 --out "$TMPD/base.json" >/dev/null
HA=$($CLI --regtest --rpc http://127.0.0.1:19340 --rpc-token t getblockcount | python3 -c "import sys,json; r=json.load(sys.stdin); v=r.get('result',{}); print(v.get('block_count',v))")
HB=$($CLI --regtest --rpc http://127.0.0.1:19341 --rpc-token t getblockcount | python3 -c "import sys,json; r=json.load(sys.stdin); v=r.get('result',{}); print(v.get('block_count',v))")
echo "BASE A=$HA B=$HB"

# malformed/invalid block must be rejected
RES=$(curl -s -X POST http://127.0.0.1:19340/ -H 'content-type: application/json' -d '{"jsonrpc":"1.0","id":"1","method":"submitblock","params":{"hex":"0000"},"token":"t"}')
echo "INVALID_BLOCK_NEG=$RES" | python3 -c "import sys; s=sys.stdin.read(); print('INVALID_BLOCK_NEG=rejected' if 'error' in s.lower() or 'reject' in s.lower() or 'invalid' in s.lower() else 'INVALID_BLOCK_NEG=unexpected:'+s[:120])"

# coinbase over-mint negative (must be rejected)
BAD=/tmp/b8_coinbase_bad_$$.js
cp "$ROOT/scripts/b8_submit_blocks.js" "$BAD"
python3 -c "p='$BAD'; s=open(p).read(); s=s.replace(\"    const minerShare=BigInt(tmpl.contributor_reward_atoms|| (subsidy-verifierShare));\", \"    const minerShare=BigInt(tmpl.contributor_reward_atoms|| (subsidy-verifierShare)) + 1n;\"); open(p,'w').write(s)"
set +e
node "$BAD" --rpc http://127.0.0.1:19340 --token t --count 1 --pool_id pool-a --hrp rphx --network regtest --seeds 01,02,03,04 --fund_seed 09 >/tmp/e18cb.txt 2>&1
RC=$?
set -e
rm -f "$BAD"
if grep -q "coinbase total exceeds allowed subsidy" /tmp/e18cb.txt; then echo "COINBASE_OVERMINT_NEG=rejected"; else echo "COINBASE_OVERMINT_NEG=unexpected rc=$RC"; tail -2 /tmp/e18cb.txt; exit 1; fi

# reorg test: disconnect B by stopping it, extend A, restart B connected to A
kill "$(cat $TMPD/pidB)"; sleep 1
node "$ROOT/scripts/b8_submit_blocks.js" --rpc http://127.0.0.1:19340 --token t --count 5 --pool_id pool-a --hrp rphx --network regtest --seeds 01,02,03,04 --fund_seed 09 --interval_ms 0 --out "$TMPD/a_ext.json" >/dev/null
HA2=$($CLI --regtest --rpc http://127.0.0.1:19340 --rpc-token t getblockcount | python3 -c "import sys,json; r=json.load(sys.stdin); v=r.get('result',{}); print(v.get('block_count',v))")
# restart B
PHX_POOL_ONLY_REGTEST_ENABLED=1 PHX_POOL_ONLY_REGTEST_ACTIVATION_HEIGHT=0 PHX_POOL_ONLY_REGTEST_VERIFIER_PUBKEYS="$PUBS" "$BIN" --regtest --datadir "$TMPD/B" --rpc-host 127.0.0.1 --rpc-port 19341 --rpc-token t --rpc-allowip 127.0.0.1 --p2p-host 127.0.0.1 --p2p-port 19351 --connect 127.0.0.1:19350 >"$TMPD/B2.log" 2>&1 & echo $! > "$TMPD/pidB"
for _ in $(seq 1 50); do if "$CLI" --regtest --rpc http://127.0.0.1:19341 --rpc-token t getblockcount >/dev/null 2>&1; then break; fi; sleep 0.2; done
sleep 3
HB2=$($CLI --regtest --rpc http://127.0.0.1:19341 --rpc-token t getblockcount | python3 -c "import sys,json; r=json.load(sys.stdin); v=r.get('result',{}); print(v.get('block_count',v))")
TA=$($CLI --regtest --rpc http://127.0.0.1:19340 --rpc-token t getbestblockhash | python3 -c "import sys,json; r=json.load(sys.stdin); v=r.get('result',{}); print(v.get('block_hash',v.get('hash',v)))")
TB=$($CLI --regtest --rpc http://127.0.0.1:19341 --rpc-token t getbestblockhash | python3 -c "import sys,json; r=json.load(sys.stdin); v=r.get('result',{}); print(v.get('block_hash',v.get('hash',v)))")
echo "REORG A=$HA2 B=$HB2 TIP_SAME=$([ "$TA" = "$TB" ] && echo yes || echo no)"
# P_live 2x / subnet cap (poi-pool unit test)
node /home/ubuntu/Documents/GitHub/poi-pool/test/poi-subnet-cap.test.js >/dev/null && echo "SUBNET_CAP_PLIVE_2X=pass"
