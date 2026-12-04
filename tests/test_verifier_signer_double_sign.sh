#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SCRIPT="$ROOT/scripts/verifier-signer.js"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
export PHX_VERIFIER_SECRET_HEX="$(python3 -c "print('01'*32)")"
export PHX_VERIFIER_SIGNER_STATE="$TMP/state.json"
export PHX_VERIFIER_EVIDENCE_DIR="$TMP/evidence"
python3 - <<'PY' > "$TMP/req1.json"
import json
req={"network":"regtest","height":7,"prev_hash":"11"*32,"merkle_noncoinbase_root":"22"*32,
"pool_reward_address":"PHX1qyqszqgpqyqszqgpqyqszqgpqyqszqgpqyqszqgpqyqszqgpq5krw5s",
"slot_id":7,"attested_weight":9,"epoch":0,"certificate_hash_hex":"00"*32,"evidence_hash_hex":"00"*32,"snapshot_id_hex":"00"*32,"bits":545259519}
print(json.dumps(req))
PY
python3 - <<'PY' > "$TMP/req2.json"
import json
req={"network":"regtest","height":7,"prev_hash":"33"*32,"merkle_noncoinbase_root":"22"*32,
"pool_reward_address":"PHX1qyqszqgpqyqszqgpqyqszqgpqyqszqgpqyqszqgpqyqszqgpq5krw5s",
"slot_id":7,"attested_weight":9,"epoch":0,"certificate_hash_hex":"00"*32,"evidence_hash_hex":"00"*32,"snapshot_id_hex":"00"*32,"bits":545259519}
print(json.dumps(req))
PY

out1=$(cat "$TMP/req1.json" | node "$SCRIPT")
echo "$out1" | grep -q '"ok":true'
out2=$(cat "$TMP/req1.json" | node "$SCRIPT")
echo "$out2" | grep -q '"idempotent":true'
# restart/new process signs different hash for same height => must refuse
set +e
out3=$(cat "$TMP/req2.json" | node "$SCRIPT")
rc=$?
set -e
echo "$out3" | grep -q '"ok":false'
echo "$out3" | grep -q 'double_sign_refused'
test -n "$(ls -A "$TMP/evidence")"
echo "PASS"
