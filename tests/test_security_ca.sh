#!/usr/bin/env bash
# Positive/negative test for the VPS-local security CA script.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

CA1="$TMP/ca1"
CA2="$TMP/ca2"

PHX_SECURITY_CA_DIR="$CA1" bash "$ROOT/scripts/security-ca.sh" init >/dev/null
PHX_SECURITY_CA_DIR="$CA1" bash "$ROOT/scripts/security-ca.sh" issue svc --san "DNS:localhost,IP:127.0.0.1" >/dev/null
PHX_SECURITY_CA_DIR="$CA1" bash "$ROOT/scripts/security-ca.sh" verify svc >/dev/null
echo "PASS leaf verifies against local CA"

# Wrong CA: same leaf copied under a different CA must be rejected.
PHX_SECURITY_CA_DIR="$CA2" bash "$ROOT/scripts/security-ca.sh" init >/dev/null
cp "$CA1/svc.crt" "$CA2/svc.crt"
cp "$CA1/svc.key" "$CA2/svc.key"
chmod 600 "$CA2/svc.key"
if PHX_SECURITY_CA_DIR="$CA2" bash "$ROOT/scripts/security-ca.sh" verify svc >/dev/null 2>&1; then
  echo "FAIL leaf accepted by wrong CA" >&2; exit 1
fi
echo "PASS wrong CA rejected"

# Key/cert mismatch is rejected.
cp "$CA1/svc.crt" "$CA1/mismatch.crt"
openssl genpkey -algorithm ED25519 -out "$CA1/mismatch.key" 2>/dev/null
chmod 600 "$CA1/mismatch.key"
if PHX_SECURITY_CA_DIR="$CA1" bash "$ROOT/scripts/security-ca.sh" verify mismatch >/dev/null 2>&1; then
  echo "FAIL mismatched key accepted" >&2; exit 1
fi
echo "PASS key/cert mismatch rejected"

# Insecure key permissions are rejected.
chmod 644 "$CA1/svc.key"
if PHX_SECURITY_CA_DIR="$CA1" bash "$ROOT/scripts/security-ca.sh" verify svc >/dev/null 2>&1; then
  echo "FAIL insecure key permissions accepted" >&2; exit 1
fi
chmod 600 "$CA1/svc.key"
echo "PASS insecure key permissions rejected"

# Rotation keeps the previous leaf and produces a verifiable new one.
PHX_SECURITY_CA_DIR="$CA1" bash "$ROOT/scripts/security-ca.sh" rotate svc >/dev/null
ls "$CA1"/svc.crt.prev-* >/dev/null 2>&1 || { echo "FAIL previous leaf not kept" >&2; exit 1; }
PHX_SECURITY_CA_DIR="$CA1" bash "$ROOT/scripts/security-ca.sh" verify svc >/dev/null
echo "PASS rotation keeps previous leaf and verifies new one"

echo "ALL SECURITY CA TESTS PASS"
