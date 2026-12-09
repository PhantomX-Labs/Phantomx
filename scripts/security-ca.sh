#!/usr/bin/env bash
# Local self-signed CA for PhantomX services on one VPS.
#
# No public CA, no paid service, no external HSM. The CA key, leaf keys, and
# certificates stay on the VPS filesystem. Keys are created with mode 600.
#
# Usage:
#   security-ca.sh init
#   security-ca.sh issue <name> [--san DNS:host,IP:127.0.0.1]
#   security-ca.sh verify <name> [--ca-dir DIR]
#   security-ca.sh rotate <name> [--san ...]
#
# Environment:
#   PHX_SECURITY_CA_DIR  CA/leaf directory (default: ~/.phantomx/security-ca)
set -euo pipefail

CA_DIR="${PHX_SECURITY_CA_DIR:-$HOME/.phantomx/security-ca}"
CA_KEY="$CA_DIR/ca.key"
CA_CRT="$CA_DIR/ca.crt"

fail() { echo "security-ca: ERROR: $*" >&2; exit 1; }
need_openssl() { command -v openssl >/dev/null 2>&1 || fail "openssl is required"; }

check_key_mode() {
  local key="$1"
  [ -f "$key" ] || fail "key not found: $key"
  local perm
  perm="$(stat -c '%a' "$key")"
  [ "$perm" = "600" ] || fail "key must be mode 600: $key (got $perm)"
}

cmd_init() {
  need_openssl
  umask 077
  mkdir -p "$CA_DIR"
  chmod 700 "$CA_DIR"
  if [ -f "$CA_KEY" ] || [ -f "$CA_CRT" ]; then
    fail "CA already exists in $CA_DIR (refusing to overwrite)"
  fi
  openssl genpkey -algorithm ED25519 -out "$CA_KEY"
  chmod 600 "$CA_KEY"
  openssl req -x509 -new -key "$CA_KEY" -days 3650 \
    -subj "/CN=PhantomX Local Security CA/O=PhantomX VPS" \
    -addext "basicConstraints=critical,CA:TRUE" \
    -addext "keyUsage=critical,keyCertSign,cRLSign" \
    -out "$CA_CRT"
  chmod 644 "$CA_CRT"
  echo "security-ca: initialized CA in $CA_DIR"
}

cmd_issue() {
  need_openssl
  [ $# -ge 1 ] || fail "usage: security-ca.sh issue <name> [--san ...]"
  local name="$1"; shift
  local san="DNS:localhost,IP:127.0.0.1"
  while [ $# -gt 0 ]; do
    case "$1" in
      --san) san="$2"; shift 2 ;;
      *) fail "unknown option: $1" ;;
    esac
  done
  [ -f "$CA_KEY" ] && [ -f "$CA_CRT" ] || fail "CA not initialized in $CA_DIR"
  check_key_mode "$CA_KEY"
  [[ "$name" =~ ^[A-Za-z0-9._-]+$ ]] || fail "invalid certificate name"
  umask 077
  local key="$CA_DIR/$name.key" crt="$CA_DIR/$name.crt" csr="$CA_DIR/$name.csr" ext="$CA_DIR/$name.ext"
  [ -f "$key" ] && fail "leaf key already exists: $key (use rotate)"
  openssl genpkey -algorithm ED25519 -out "$key"
  chmod 600 "$key"
  openssl req -new -key "$key" -subj "/CN=$name/O=PhantomX VPS" -out "$csr"
  {
    echo "basicConstraints=critical,CA:FALSE"
    echo "keyUsage=critical,digitalSignature"
    echo "extendedKeyUsage=serverAuth,clientAuth"
    echo "subjectAltName=$san"
  } > "$ext"
  openssl x509 -req -in "$csr" -CA "$CA_CRT" -CAkey "$CA_KEY" -CAcreateserial \
    -days 365 -sha256 -extfile "$ext" -out "$crt"
  chmod 644 "$crt"
  rm -f "$csr" "$ext"
  echo "security-ca: issued $crt (key $key)"
}

cmd_verify() {
  need_openssl
  [ $# -ge 1 ] || fail "usage: security-ca.sh verify <name>"
  local name="$1"
  local key="$CA_DIR/$name.key" crt="$CA_DIR/$name.crt"
  [ -f "$CA_CRT" ] || fail "CA certificate not found: $CA_CRT"
  [ -f "$crt" ] || fail "certificate not found: $crt"
  check_key_mode "$key"
  openssl verify -CAfile "$CA_CRT" "$crt" >/dev/null || fail "certificate does not chain to local CA"
  local cert_pub key_pub
  cert_pub="$(openssl x509 -in "$crt" -pubkey -noout | openssl pkey -pubin -outform DER | sha256sum | awk '{print $1}')"
  key_pub="$(openssl pkey -in "$key" -pubout -outform DER | sha256sum | awk '{print $1}')"
  [ "$cert_pub" = "$key_pub" ] || fail "certificate and key do not match"
  echo "security-ca: verify OK $crt"
}

cmd_rotate() {
  need_openssl
  [ $# -ge 1 ] || fail "usage: security-ca.sh rotate <name> [--san ...]"
  local name="$1"; shift
  local crt="$CA_DIR/$name.crt" key="$CA_DIR/$name.key"
  [ -f "$crt" ] || fail "certificate not found: $crt"
  local stamp
  stamp="$(date -u +%Y%m%d%H%M%S)"
  mv "$crt" "$crt.prev-$stamp"
  mv "$key" "$key.prev-$stamp"
  cmd_issue "$name" "$@"
  cmd_verify "$name"
  echo "security-ca: rotated $name (previous leaf kept as .prev-$stamp)"
}

cmd="${1:-}"; shift || true
case "$cmd" in
  init) cmd_init "$@" ;;
  issue) cmd_issue "$@" ;;
  verify) cmd_verify "$@" ;;
  rotate) cmd_rotate "$@" ;;
  *) fail "usage: security-ca.sh {init|issue|verify|rotate} ..." ;;
esac
