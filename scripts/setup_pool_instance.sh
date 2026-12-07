#!/usr/bin/env bash
set -euo pipefail
NAME="pool1"; RPC_PORT=18400; P2P_PORT=18500; STRATUM_PORT=3333; RPC_TOKEN="regtest-$(date +%s)-$RANDOM"
while [ $# -gt 0 ]; do case "$1" in
  --name) NAME="$2"; shift 2;; --rpc-port) RPC_PORT="$2"; shift 2;; --p2p-port) P2P_PORT="$2"; shift 2;;
  --stratum-port) STRATUM_PORT="$2"; shift 2;; --rpc-token) RPC_TOKEN="$2"; shift 2;; *) echo "unknown arg $1"; exit 2;; esac; done
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BASE="$HOME/Music/Pengembangan/run/pools/$NAME"
mkdir -p "$BASE"
cat > "$BASE/pool.env" <<EOF
NAME=$NAME
RPC_PORT=$RPC_PORT
P2P_PORT=$P2P_PORT
STRATUM_PORT=$STRATUM_PORT
RPC_TOKEN=$RPC_TOKEN
DATADIR=$BASE/datadir
PID=$BASE/phantomxd.pid
LOG=$BASE/phantomxd.log
EOF
cat > "$BASE/start-node.sh" <<'SH'
#!/usr/bin/env bash
set -euo pipefail
BASE="$(cd "$(dirname "$0")" && pwd)"; source "$BASE/pool.env"
ROOT="${ROOT:-/home/ubuntu/Documents/GitHub/Phantomx}"
mkdir -p "$DATADIR"
"$ROOT/build/bin/phantomxd" --regtest --datadir "$DATADIR" --rpc-host 127.0.0.1 --rpc-port "$RPC_PORT" --rpc-token "$RPC_TOKEN" --rpc-allowip 127.0.0.1 --p2p-host 127.0.0.1 --p2p-port "$P2P_PORT" >"$LOG" 2>&1 & echo $! > "$PID"
echo "started pid=$(cat "$PID") name=$NAME rpc=$RPC_PORT p2p=$P2P_PORT"
SH
cat > "$BASE/stop-node.sh" <<'SH'
#!/usr/bin/env bash
set -euo pipefail
BASE="$(cd "$(dirname "$0")" && pwd)"; source "$BASE/pool.env"
[ -f "$PID" ] && kill "$(cat "$PID")" 2>/dev/null || true
echo "stopped $NAME"
SH
chmod +x "$BASE/start-node.sh" "$BASE/stop-node.sh"
echo "OK instance=$NAME dir=$BASE"
echo "next: edit poi-pool config for rpc_port=$RPC_PORT stratum_port=$STRATUM_PORT then start-node.sh"
