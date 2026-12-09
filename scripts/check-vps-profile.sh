#!/usr/bin/env bash
# Validate a PhantomX VPS-only PoI master profile.
# Rejects loose anti-sybil settings and external-service dependencies.
set -euo pipefail

[ $# -eq 1 ] || { echo "usage: check-vps-profile.sh <poi-master.conf>" >&2; exit 2; }
CONF="$1"
[ -f "$CONF" ] || { echo "check-vps-profile: ERROR: config not found: $CONF" >&2; exit 2; }

errors=0
err() { echo "check-vps-profile: ERROR: $*" >&2; errors=$((errors + 1)); }

get() {
  local key="$1"
  awk -v k="$key" '
    { line=$0; sub(/^[ \t]+/, "", line); sub(/[ \t]+$/, "", line) }
    line ~ ("^" k "[ \t]*=") { sub("^" k "[ \t]*=[ \t]*", "", line); value=line }
    END { if (value != "") print value }
  ' "$CONF"
}

require_eq() {
  local key="$1" expected="$2"
  local value
  value="$(get "$key")"
  if [ -z "$value" ]; then err "missing required key: $key (expected $expected)"; return; fi
  [ "$value" = "$expected" ] || err "$key=$value (expected $expected)"
}

require_nonempty() {
  local key="$1"
  local value
  value="$(get "$key")"
  [ -n "$value" ] || err "missing required value: $key"
}

# Pool-authorized production and fail-closed posture.
require_eq production.require_active_pool_session true
require_eq production.pool_authorized_production true
require_eq production.fail_closed true
require_eq production.allow_local_autoproduce false
require_eq production.allow_daemon_state_production false
require_eq rpc.disable_block_generation true
require_eq bft.block_creation_enabled false

# Verifier-attested certificates.
require_eq verification.enabled true
require_eq verification.require_verifier_attestation true
require_eq verification.require_aggregator_certificate true
require_eq verification.certificate_required true

# Anti-sybil strictness: no enforcement flag may be disabled.
for key in \
  anti_sybil.enforce_operator_cap \
  anti_sybil.enforce_endpoint_cap \
  anti_sybil.enforce_wallet_cap \
  anti_sybil.enforce_endpoint_window_cap \
  anti_sybil.enforce_contribution_caps \
  anti_sybil.enforce_contribution_window \
  anti_sybil.enforce_collusion_signals \
  anti_sybil.require_verified_identity_remote \
  anti_sybil.require_full_signed_identity_remote; do
  require_eq "$key" true
done

# Stake is verified from the node's own UTXO set.
require_eq anti_sybil.stake_verifier_mode rpc

# Local audit chain is mandatory; external sink is optional and must be complete.
require_eq anti_sybil.local_audit_required true
require_nonempty anti_sybil.local_audit_path
if [ "$(get anti_sybil.require_audit_sink)" = "true" ]; then
  require_nonempty anti_sybil.audit_sink_url
  require_nonempty anti_sybil.audit_sink_ca_file
  require_nonempty anti_sybil.audit_sink_cert_file
  require_nonempty anti_sybil.audit_sink_key_file
fi

# ASN is offline CSV only: enabling it requires a local path, never a URL.
if [ "$(get anti_sybil.asn_enabled)" = "true" ]; then
  require_nonempty anti_sybil.asn_db_path
  case "$(get anti_sybil.asn_db_path)" in
    http://*|https://*) err "anti_sybil.asn_db_path must be a local CSV file, not a URL" ;;
  esac
fi

if [ "$errors" -ne 0 ]; then
  echo "check-vps-profile: FAIL ($errors error(s))" >&2
  exit 1
fi
echo "check-vps-profile: OK"
