#!/usr/bin/env bash
# Verify and decrypt one encrypted anti-sybil audit backup on the VPS.
#
# Usage: AUDIT_BACKUP_KEY_FILE=<key> audit-backup-verify.sh <manifest.json>
#
# Checks manifest fields, ciphertext SHA-256, HMAC-SHA256 (encrypt-then-MAC),
# then decrypts and re-verifies the audit hash chain and head hash.
set -euo pipefail

fail() { echo "audit-backup-verify: ERROR: $*" >&2; exit 1; }

: "${AUDIT_BACKUP_KEY_FILE:?AUDIT_BACKUP_KEY_FILE is required}"
[ $# -eq 1 ] || fail "usage: audit-backup-verify.sh <manifest.json>"
manifest="$1"
[ -f "$manifest" ] || fail "manifest not found: $manifest"
[ -f "$AUDIT_BACKUP_KEY_FILE" ] || fail "backup key not found: $AUDIT_BACKUP_KEY_FILE"

perm="$(stat -c '%a' "$AUDIT_BACKUP_KEY_FILE")"
[ "$perm" = "600" ] || fail "backup key must be mode 600 (got $perm)"

command -v openssl >/dev/null 2>&1 || fail "openssl is required"
command -v python3 >/dev/null 2>&1 || fail "python3 is required"

backup_dir="$(cd "$(dirname "$manifest")" && pwd)"
cipher="$backup_dir/$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["ciphertext"])' "$manifest")"
[ -f "$cipher" ] || fail "ciphertext not found: $cipher"

expected_csum="$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["ciphertext_sha256"])' "$manifest")"
actual_csum="$(sha256sum "$cipher" | awk '{print $1}')"
[ "$expected_csum" = "$actual_csum" ] || fail "ciphertext sha256 mismatch"

expected_hmac="$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["hmac_sha256"])' "$manifest")"
mac_key="$(python3 -c 'import hashlib,sys; print(hashlib.sha256(b"PHX/audit-backup/mac|" + open(sys.argv[1],"rb").read()).hexdigest())' "$AUDIT_BACKUP_KEY_FILE")"
actual_hmac="$(openssl dgst -sha256 -mac HMAC -macopt "hexkey:$mac_key" -binary "$cipher" | od -An -tx1 | tr -d ' \n')"
[ "$expected_hmac" = "$actual_hmac" ] || fail "HMAC mismatch (wrong key or tampered ciphertext)"

umask 077
tmpdir="$(mktemp -d)"
trap 'rm -rf "$tmpdir"' EXIT
plain="$tmpdir/audit.jsonl"
openssl enc -d -aes-256-cbc -pbkdf2 \
  -pass "file:$AUDIT_BACKUP_KEY_FILE" \
  -in "$cipher" -out "$plain" 2>/dev/null || fail "decryption failed"

verify_script="$(cd "$(dirname "$0")" && pwd)/audit_chain_verify.py"
verify_out="$(python3 "$verify_script" "$plain")" || fail "decrypted audit chain invalid: $verify_out"

expected_events="$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1])).get("events",0))' "$manifest")"
expected_head="$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1])).get("head_hash",""))' "$manifest")"
actual_events="$(python3 -c 'import json,sys; d=json.loads(sys.argv[1]); print(d.get("events",0))' "$verify_out")"
actual_head="$(python3 -c 'import json,sys; d=json.loads(sys.argv[1]); print(d.get("head_hash",""))' "$verify_out")"
[ "$expected_events" = "$actual_events" ] || fail "event count mismatch (manifest=$expected_events actual=$actual_events)"
[ "$expected_head" = "$actual_head" ] || fail "head hash mismatch"

echo "audit-backup-verify: OK events=$actual_events head=$actual_head"
