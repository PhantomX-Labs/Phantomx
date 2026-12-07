#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# Pool integration E2E (regtest, 2 nodes, 4 signers, poi-pool, B8 submitblock path)
bash "$HOME/Music/Pengembangan/script/e2e-pool-integration.sh"
# E18 extra: reorg + invalid-block negative
bash "$ROOT/scripts/e2e_reorg_coinbase.sh"
