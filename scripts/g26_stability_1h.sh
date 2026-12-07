#!/usr/bin/env bash
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
RUNID="$(date -u +%Y%m%d-%H%M%S)"
OUTDIR="${OUTDIR:-$HOME/Music/Pengembangan/laporan/stabil-1jam-pool-asli/run-$RUNID}"
mkdir -p "$OUTDIR"
LOG="$OUTDIR/g26.log"
JSONL="$OUTDIR/g26.jsonl"
SUMMARY="$OUTDIR/summary.json"
PIDFILE="$OUTDIR/g26.pid"
echo $$ > "$PIDFILE"

RPC1="${RPC1:-http://127.0.0.1:19240}"
RPC2="${RPC2:-http://127.0.0.1:19241}"
TOKEN="${TOKEN:-t}"
HRP="${HRP:-rphx}"
NETWORK="${NETWORK:-regtest}"
SEEDS="${SEEDS:-01,02,03,04}"
FUND_SEED="${FUND_SEED:-09}"
INTERVAL_MS="${INTERVAL_MS:-2000}"
CHUNK="${CHUNK:-150}" # 5 minutes at 2s
DURATION_S="${DURATION_S:-3600}"
SIGNER_PID_FILE="${SIGNER_PID_FILE:-}" # optional
PERTURB_SIGNER_AT_S="${PERTURB_SIGNER_AT_S:-1200}"
PERTURB_SIGNER_DUR_S="${PERTURB_SIGNER_DUR_S:-300}"
PERTURB_POOL_AT_S="${PERTURB_POOL_AT_S:-2400}"
PERTURB_POOL_DUR_S="${PERTURB_POOL_DUR_S:-300}"

log(){ echo "[$(date -u +%Y-%m-%dT%H:%M:%SZ)] $*" | tee -a "$LOG"; }

rpc(){ curl -sf -X POST "$1/" -H 'content-type: application/json' -d "{\"jsonrpc\":\"1.0\",\"id\":\"1\",\"method\":\"$2\",\"params\":${3:-{}},\"token\":\"$TOKEN\"}" 2>/dev/null; }
get_height(){ rpc "$1" getblockcount | python3 -c "import sys,json; r=json.load(sys.stdin); v=r.get('result',{}); print(v.get('block_count',v))" 2>/dev/null || echo 0; }
get_tip(){ local h; h=$(get_height "$1"); rpc "$1" getblockhash "{\"height\":$h}" | python3 -c "import sys,json; r=json.load(sys.stdin); v=r.get('result',{}); print(v.get('blockhash',v.get('hash','')))" 2>/dev/null || echo ""; }

START=$(date +%s)
END=$((START+DURATION_S))
ok=0; fail=0; n=0; pool_idx=0
pools=(pool-g26-a pool-g26-b)
signer_perturbed=0; signer_restored=0; pool_perturbed=0; pool_restored=0

log "START run=$RUNID duration=${DURATION_S}s interval=${INTERVAL_MS}ms chunk=$CHUNK pools=${pools[*]}"
log "NOTE: interval cause 2.4s pada smoke 5 menit = overhead spawn proses per blok (node startup). Fix: gunakan b8_submit_blocks.js dengan --interval_ms (pacing internal). Bukti C12: avg 2020ms p95 2023ms."

while [ "$(date +%s)" -lt "$END" ]; do
  NOWS=$(($(date +%s)-START))
  # signer perturbation (time-based; drops 1 seed; also SIGSTOP if signer pid provided)
  if [ "$signer_perturbed" -eq 0 ] && [ "$NOWS" -ge "$PERTURB_SIGNER_AT_S" ]; then
    if [ -n "$SIGNER_PID_FILE" ] && [ -f "$SIGNER_PID_FILE" ]; then
      SPID=$(cat "$SIGNER_PID_FILE" 2>/dev/null||echo "")
      if [ -n "$SPID" ]; then kill -STOP "$SPID" 2>/dev/null && log "PERTURB signer STOP pid=$SPID at ${NOWS}s" || true; fi
    fi
    log "PERTURB signer window start at ${NOWS}s (drop 1 seed, keep 3/4)"
    signer_perturbed=1
  fi
  if [ "$signer_perturbed" -eq 1 ] && [ "$signer_restored" -eq 0 ] && [ "$NOWS" -ge $((PERTURB_SIGNER_AT_S+PERTURB_SIGNER_DUR_S)) ]; then
    if [ -n "$SIGNER_PID_FILE" ] && [ -f "$SIGNER_PID_FILE" ]; then
      SPID=$(cat "$SIGNER_PID_FILE" 2>/dev/null||echo "")
      if [ -n "$SPID" ]; then kill -CONT "$SPID" 2>/dev/null && log "PERTURB signer CONT pid=$SPID at ${NOWS}s" || true; fi
    fi
    log "PERTURB signer window end at ${NOWS}s (restore 4/4 seeds)"
    signer_restored=1
  fi

  # pool perturbation: skip pool-g26-b by forcing pool-g26-a
  if [ "$pool_perturbed" -eq 0 ] && [ "$NOWS" -ge "$PERTURB_POOL_AT_S" ]; then
    log "PERTURB pool disable pool-g26-b at ${NOWS}s (only pool-g26-a submits)"
    pool_perturbed=1
  fi
  if [ "$pool_perturbed" -eq 1 ] && [ "$pool_restored" -eq 0 ] && [ "$NOWS" -ge $((PERTURB_POOL_AT_S+PERTURB_POOL_DUR_S)) ]; then
    log "PERTURB pool re-enable pool-g26-b at ${NOWS}s"
    pool_restored=1
  fi

  POOL=${pools[$((pool_idx % 2))]}
  if [ "$pool_perturbed" -eq 1 ] && [ "$pool_restored" -eq 0 ]; then POOL="pool-g26-a"; fi
  pool_idx=$((pool_idx+1))

  ACTIVE_SEEDS="$SEEDS"
  # signer perturbation: drop 1 seed (keep 3 of 4) during window
  if [ "$signer_perturbed" -eq 1 ] && [ "$signer_restored" -eq 0 ]; then
    ACTIVE_SEEDS=$(echo "$SEEDS" | awk -F, '{out=$1; for(i=2;i<NF;i++) out=out","$i; print out}')
  fi

  REMAIN=$((END-$(date +%s)))
  [ "$REMAIN" -le 0 ] && break
  # cap chunk to remaining time
  MAX_CHUNK=$(( REMAIN / (INTERVAL_MS/1000) ))
  [ "$MAX_CHUNK" -le 0 ] && MAX_CHUNK=1
  THIS_CHUNK=$CHUNK
  [ "$THIS_CHUNK" -gt "$MAX_CHUNK" ] && THIS_CHUNK=$MAX_CHUNK

  OUTFILE="$OUTDIR/chunk-${n}-${POOL}.json"
  ERRFILE="$OUTDIR/chunk-${n}-${POOL}.err"
  node "$ROOT/scripts/b8_submit_blocks.js" --rpc "$RPC1" --rpc2 "$RPC2" --token "$TOKEN" --count "$THIS_CHUNK" --pool_id "$POOL" --hrp "$HRP" --network "$NETWORK" --seeds "$ACTIVE_SEEDS" --fund_seed "$FUND_SEED" --interval_ms "$INTERVAL_MS" --out "$OUTFILE" >"$ERRFILE" 2>&1
  RC=$?
  HA=$(get_height "$RPC1"); HB=$(get_height "$RPC2")
  TA=$(get_tip "$RPC1"); TB=$(get_tip "$RPC2")
  TIP_SAME="false"; [ "$TA" = "$TB" ] && [ -n "$TA" ] && TIP_SAME="true"

  # extract stats from outfile
  STATS=$(python3 - <<PY 2>/dev/null
import json,os
p='$OUTFILE'
if not os.path.exists(p):
    print('{"ok":false,"error":"no_outfile"}')
    raise SystemExit
j=json.load(open(p))
ts=j.get('timings',[])
iv=[x['interval_ms'] for x in ts[1:]]
def s(arr):
    if not arr: return {'n':0,'avg':0,'p50':0,'p95':0,'max':0}
    a=sorted(arr); n=len(a)
    return {'n':n,'avg':round(sum(a)/n,2),'p50':a[int(0.5*(n-1))],'p95':a[min(n-1,int(0.95*(n-1)))],'max':max(a)}
errs=[t for t in ts if t.get('status')!='accepted' or t.get('status_b')!='accepted']
print(json.dumps({'ok':True,'count':j.get('count'),'first':j.get('first',{}).get('height'),'last':j.get('last',{}).get('height'),'last_status':j.get('last',{}).get('status'),'last_status_b':j.get('last',{}).get('status_b'),'errors':len(errs),'interval':s(iv)}))
PY
  )
  CHUNK_ERRS=$(echo "$STATS" | python3 -c "import sys,json; j=json.load(sys.stdin); print(j.get('errors',0))" 2>/dev/null || echo 0)
  if [ "$RC" -ne 0 ] || [ "$CHUNK_ERRS" != "0" ]; then fail=$((fail+1)); else ok=$((ok+1)); fi
  n=$((n+1))

  ELAPSED=$(($(date +%s)-START))
  LINE=$(python3 - <<PY 2>/dev/null
import json
stats=json.loads('''$STATS''')
rec={'ts':'$(date -u +%Y-%m-%dT%H:%M:%SZ)','elapsed_s':$ELAPSED,'chunk':$n,'pool':'$POOL','rc':$RC,'height_a':$HA,'height_b':$HB,'tip_same':$TIP_SAME,'stats':stats}
print(json.dumps(rec))
PY
  )
  echo "$LINE" >> "$JSONL"
  log "CHUNK n=$n pool=$POOL rc=$RC hA=$HA hB=$HB tipSame=$TIP_SAME stats=$STATS"
done

HA=$(get_height "$RPC1"); HB=$(get_height "$RPC2")
TA=$(get_tip "$RPC1"); TB=$(get_tip "$RPC2")
TIP_SAME="false"; [ "$TA" = "$TB" ] && [ -n "$TA" ] && TIP_SAME="true"
ELAPSED=$(($(date +%s)-START))
python3 - <<PY
import json,glob
recs=[json.loads(l) for l in open('$JSONL') if l.strip()]
errs=sum(1 for r in recs if r.get('rc')!=0 or (r.get('stats',{}).get('errors',0)>0))
all_iv=[]
for p in sorted(glob.glob('$OUTDIR/chunk-*.json')):
    try:
        j=json.load(open(p)); ts=j.get('timings',[]); all_iv.extend([x['interval_ms'] for x in ts[1:]])
    except: pass
def s(arr):
    if not arr: return {'n':0,'avg':0,'p50':0,'p95':0,'max':0}
    a=sorted(arr); n=len(a)
    return {'n':n,'avg':round(sum(a)/n,2),'p50':a[int(0.5*(n-1))],'p95':a[min(n-1,int(0.95*(n-1)))],'max':max(a)}
summary={'ok':errs==0 and $HA==$HB and '$TIP_SAME'=='true','duration_s':$ELAPSED,'chunks':len(recs),'chunk_failures':errs,'height_a':$HA,'height_b':$HB,'tip_same':$TIP_SAME,'tip':'$TA','interval_all':s(all_iv),'outdir':'$OUTDIR'}
open('$SUMMARY','w').write(json.dumps(summary,indent=2))
print(json.dumps(summary))
PY
log "DONE summary=$(cat $SUMMARY)"
