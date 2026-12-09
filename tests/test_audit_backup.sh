#!/usr/bin/env bash
# Positive/negative test for the VPS-local encrypted audit backup scripts.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

KEY="$TMP/key.bin"
head -c 32 /dev/urandom > "$KEY"
chmod 600 "$KEY"
CHAIN="$TMP/audit.jsonl"
BACKUP="$TMP/backup"

make_chain() {
  python3 - "$1" <<'PY'
import hashlib, json, sys
def sha256d(b): return hashlib.sha256(hashlib.sha256(b).digest()).digest()
prev = "0" * 64
lines = []
for i, (ctx, dec) in enumerate([("ctx", "reject"), ("ctx", "allow"), ("ctx2", "allow")], 1):
    e = {"seq": i, "ts": 100 + i, "context": ctx, "node_key": "n", "operator_key": "o",
         "endpoint": "1.2.3.4:0", "risk_score": 0, "signals": "", "decision": dec, "prev_hash": prev}
    material = "|".join([str(e["seq"]), str(e["ts"]), e["context"], e["node_key"], e["operator_key"],
                         e["endpoint"], str(e["risk_score"]), e["signals"], e["decision"], e["prev_hash"]])
    e["event_hash"] = sha256d(material.encode()).hex()
    prev = e["event_hash"]
    lines.append(json.dumps(e, separators=(",", ":")))
open(sys.argv[1], "w").write("\n".join(lines) + "\n")
PY
}

make_chain "$CHAIN"

# Positive: backup then verify/decrypt.
AUDIT_CHAIN_PATH="$CHAIN" AUDIT_BACKUP_DIR="$BACKUP" AUDIT_BACKUP_KEY_FILE="$KEY" \
  bash "$ROOT/scripts/audit-backup.sh" >/dev/null
MANIFEST="$(ls "$BACKUP"/*.manifest.json)"
AUDIT_BACKUP_KEY_FILE="$KEY" bash "$ROOT/scripts/audit-backup-verify.sh" "$MANIFEST" >/dev/null
echo "PASS backup roundtrip"

# No plaintext files in the backup directory.
if ls "$BACKUP" | grep -vE '\.(enc|json)$' | grep -q .; then
  echo "FAIL plaintext artifact in backup dir" >&2; exit 1
fi
echo "PASS no plaintext artifacts"

# Negative: tampered ciphertext fails HMAC.
CIPHER="$BACKUP/$(python3 -c 'import json,sys;print(json.load(open(sys.argv[1]))["ciphertext"])' "$MANIFEST")"
cp "$CIPHER" "$CIPHER.orig"
python3 - "$CIPHER" <<'PY'
import sys
p = sys.argv[1]
b = bytearray(open(p, "rb").read())
b[len(b)//2] ^= 0x01
open(p, "wb").write(b)
PY
if AUDIT_BACKUP_KEY_FILE="$KEY" bash "$ROOT/scripts/audit-backup-verify.sh" "$MANIFEST" >/dev/null 2>&1; then
  echo "FAIL tampered ciphertext accepted" >&2; exit 1
fi
mv "$CIPHER.orig" "$CIPHER"
echo "PASS tampered ciphertext rejected"

# Negative: wrong key fails.
WRONG="$TMP/wrong.bin"
head -c 32 /dev/urandom > "$WRONG"
chmod 600 "$WRONG"
if AUDIT_BACKUP_KEY_FILE="$WRONG" bash "$ROOT/scripts/audit-backup-verify.sh" "$MANIFEST" >/dev/null 2>&1; then
  echo "FAIL wrong key accepted" >&2; exit 1
fi
echo "PASS wrong key rejected"

# Negative: tampered chain is rejected before encryption.
python3 - "$CHAIN" <<'PY'
import sys
p = sys.argv[1]
s = open(p).read().replace('"decision":"allow"', '"decision":"reject"', 1)
open(p, "w").write(s)
PY
if AUDIT_CHAIN_PATH="$CHAIN" AUDIT_BACKUP_DIR="$TMP/backup2" AUDIT_BACKUP_KEY_FILE="$KEY" \
    bash "$ROOT/scripts/audit-backup.sh" >/dev/null 2>&1; then
  echo "FAIL tampered chain backed up" >&2; exit 1
fi
[ ! -d "$TMP/backup2" ] || [ -z "$(ls -A "$TMP/backup2" 2>/dev/null)" ] || { echo "FAIL backup written for tampered chain" >&2; exit 1; }
echo "PASS tampered chain rejected"

# Negative: insecure key permissions are rejected.
chmod 644 "$KEY"
if AUDIT_CHAIN_PATH="$CHAIN" AUDIT_BACKUP_DIR="$TMP/backup3" AUDIT_BACKUP_KEY_FILE="$KEY" \
    bash "$ROOT/scripts/audit-backup.sh" >/dev/null 2>&1; then
  echo "FAIL insecure key permissions accepted" >&2; exit 1
fi
echo "PASS insecure key permissions rejected"

echo "ALL AUDIT BACKUP TESTS PASS"
