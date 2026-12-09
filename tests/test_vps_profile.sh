#!/usr/bin/env bash
# Positive/negative test for the VPS-only PoI master profile checker.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PROFILE="$ROOT/config/poi-master.vps.conf.example"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

bash "$ROOT/scripts/check-vps-profile.sh" "$PROFILE" >/dev/null
echo "PASS example VPS profile accepted"

expect_fail() {
  local name="$1" file="$2"
  if bash "$ROOT/scripts/check-vps-profile.sh" "$file" >/dev/null 2>&1; then
    echo "FAIL mutated profile accepted: $name" >&2
    exit 1
  fi
  echo "PASS rejected: $name"
}

# Loose pool session.
sed 's/^production.require_active_pool_session=true/production.require_active_pool_session=false/' \
  "$PROFILE" > "$TMP/loose_session.conf"
expect_fail "pool session not required" "$TMP/loose_session.conf"

# Local audit disabled.
sed 's/^anti_sybil.local_audit_required=true/anti_sybil.local_audit_required=false/' \
  "$PROFILE" > "$TMP/no_audit.conf"
expect_fail "local audit disabled" "$TMP/no_audit.conf"

# Endpoint cap enforcement disabled.
sed 's/^anti_sybil.enforce_endpoint_cap=true/anti_sybil.enforce_endpoint_cap=false/' \
  "$PROFILE" > "$TMP/no_endpoint_cap.conf"
expect_fail "endpoint cap disabled" "$TMP/no_endpoint_cap.conf"

# ASN enabled but pointed at a remote URL.
sed -e 's/^anti_sybil.asn_enabled=false/anti_sybil.asn_enabled=true/' \
    -e 's#^anti_sybil.asn_db_path=.*#anti_sybil.asn_db_path=https://example.invalid/asn.csv#' \
  "$PROFILE" > "$TMP/asn_url.conf"
expect_fail "ASN remote URL" "$TMP/asn_url.conf"

# Stake mode not backed by the node UTXO set.
sed 's/^anti_sybil.stake_verifier_mode=rpc/anti_sybil.stake_verifier_mode=attestation/' \
  "$PROFILE" > "$TMP/stake_attestation.conf"
expect_fail "stake not UTXO-verified" "$TMP/stake_attestation.conf"

echo "ALL VPS PROFILE TESTS PASS"
