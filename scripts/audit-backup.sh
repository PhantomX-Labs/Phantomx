#!/usr/bin/env bash
# Encrypted daily backup of the local anti-sybil audit hash chain.
#
# Everything runs on the VPS: the chain, the backup directory, and the
# encryption key. No cloud storage or external KMS is used.
#
# Required environment:
#   AUDIT_CHAIN_PATH       path to anti_sybil_audit_chain.jsonl
#   AUDIT_BACKUP_DIR       directory for encrypted snapshots + manifests
#   AUDIT_BACKUP_KEY_FILE  local key file (must be mode 600)
#
# The snapshot is hash-chain verified BEFORE encryption. The ciphertext is
# authenticated with HMAC-SHA256 (encrypt-then-MAC) and recorded in a manifest.
set -euo pipefail

fail() { echo "audit-backup: ERROR: $*" >&2; exit 1; }

: "${AUDIT_CHAIN_PATH:?AUDIT_CHAIN_PATH is required}"
: "${AUDIT_BACKUP_DIR:?AUDIT_BACKUP_DIR is required}"
: "${AUDIT_BACKUP_KEY_FILE:?AUDIT_BACKUP_KEY_FILE is required}"

command -v openssl >/dev/null 2>&1 || fail "openssl is required"
command -v python3 >/dev/null 2>&1 || fail "python3 is required"

[ -f "$AUDIT_CHAIN_PATH" ] || fail "audit chain not found: $AUDIT_CHAIN_PATH"
[ -f "$AUDIT_BACKUP_KEY_FILE" ] || fail "backup key not found: $AUDIT_BACKUP_KEY_FILE"

perm="$(stat -c '%a' "$AUDIT_BACKUP_KEY_FILE")"
[ "$perm" = "600" ] || fail "backup key must be mode 600 (got $perm)"

mkdir -p "$AUDIT_BACKUP_DIR"
chmod 700 "$AUDIT_BACKUP_DIR"

umask 077
tmpdir="$(mktemp -d)"
trap 'rm -rf "$tmpdir"' EXIT

snapshot="$tmpdir/audit.jsonl"
cat "$AUDIT_CHAIN_PATH" > "$snapshot"

verify_script="$(cd "$(dirname "$0")" && pwd)/audit_chain_verify.py"
[ -f "$verify_script" ] || fail "audit_chain_verify.py not found next to this script"
verify_out="$(python3 "$verify_script" "$snapshot")" || fail "audit chain verification failed: $verify_out"
events="$(python3 -c 'import json,sys; d=json.loads(sys.argv[1]); print(d.get("events",0))' "$verify_out")"
head_hash="$(python3 -c 'import json,sys; d=json.loads(sys.argv[1]); print(d.get("head_hash",""))' "$verify_out")"

ts="$(date -u +%Y%m%d-%H%M%S)"
cipher="$AUDIT_BACKUP_DIR/audit-$ts.enc"
manifest="$AUDIT_BACKUP_DIR/audit-$ts.manifest.json"

openssl enc -aes-256-cbc -pbkdf2 -salt \
  -pass "file:$AUDIT_BACKUP_KEY_FILE" \
  -in "$snapshot" -out "$cipher" 2>/dev/null || fail "encryption failed"

mac_key="$(python3 -c 'import hashlib,sys; print(hashlib.sha256(b"PHX/audit-backup/mac|" + open(sys.argv[1],"rb").read()).hexdigest())' "$AUDIT_BACKUP_KEY_FILE")"
hmac_hex="$(openssl dgst -sha256 -mac HMAC -macopt "hexkey:$mac_key" -binary "$cipher" | od -An -tx1 | tr -d ' \n')"
cipher_sha256="$(sha256sum "$cipher" | awk '{print $1}')"
key_fingerprint="$(python3 -c 'import hashlib,sys; print(hashlib.sha256(open(sys.argv[1],"rb").read()).hexdigest()[:16])' "$AUDIT_BACKUP_KEY_FILE")"
created_at="$(date -u +%Y-%m-%dT%H:%M:%SZ)"

python3 - "$manifest" "$created_at" "$AUDIT_CHAIN_PATH" "$events" "$head_hash" "$cipher_sha256" "$hmac_hex" "$key_fingerprint" "$(basename "$cipher")" <<'PY'
import json, os, sys
path, created_at, source, events, head, csum, hmac, fingerprint, cipher_name = sys.argv[1:10]
manifest = {
    "version": 1,
    "created_at": created_at,
    "source": source,
    "ciphertext": cipher_name,
    "algorithm": "aes-256-cbc+pbkdf2+hmac-sha256",
    "events": int(events),
    "head_hash": head,
    "ciphertext_sha256": csum,
    "hmac_sha256": hmac,
    "key_fingerprint": fingerprint,
}
tmp = path + ".tmp"
with open(tmp, "w", encoding="utf-8") as f:
    json.dump(manifest, f, indent=2, sort_keys=True)
    f.write("\n")
    f.flush()
    os.fsync(f.fileno())
os.replace(tmp, path)
PY

echo "audit-backup: OK ciphertext=$cipher manifest=$manifest events=$events head=$head_hash"
