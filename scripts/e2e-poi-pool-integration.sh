#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
BIN_DIR="$BUILD_DIR/bin"
DAEMON="$BIN_DIR/phantomxd"
DEFAULT_POOL_SRC="$(cd "$ROOT/../poi-pool" 2>/dev/null && pwd || true)"
POOL_SRC="${POOL_SRC:-$DEFAULT_POOL_SRC}"

if [[ ! -x "$DAEMON" ]]; then
  echo "Missing phantomxd. Build first: cmake --build build -j4 --target phantomxd" >&2
  exit 1
fi
if [[ -z "$POOL_SRC" || ! -f "$POOL_SRC/lib/poi-verification.js" ]]; then
  if [[ "${REQUIRE_POOL:-0}" == "1" ]]; then
    echo "Missing poi-pool source at ${POOL_SRC:-<unset>} (REQUIRE_POOL=1)" >&2
    exit 1
  fi
  echo "SKIP: poi-pool source not found at ${POOL_SRC:-../poi-pool}; cross-repo E2E skipped"
  exit 0
fi

TMPDIR="$(mktemp -d /tmp/phx-pool-integration.XXXXXX)"
POOL_DIR="$TMPDIR/poi-pool"
RPC_PORT="${RPC_PORT:-18943}"
P2P_PORT="${P2P_PORT:-18942}"
POOL_PORT="${POOL_PORT:-13000}"
TOKEN="pool-integration-token"
RPC_URL="http://127.0.0.1:${RPC_PORT}"
POOL_URL="http://127.0.0.1:${POOL_PORT}"
DATADIR="$TMPDIR/datadir"
mkdir -p "$DATADIR"

cleanup() {
  if [[ -n "${POOL_PID:-}" ]] && kill -0 "$POOL_PID" 2>/dev/null; then
    kill "$POOL_PID" 2>/dev/null || true; wait "$POOL_PID" 2>/dev/null || true
  fi
  if [[ -n "${DAEMON_PID:-}" ]] && kill -0 "$DAEMON_PID" 2>/dev/null; then
    kill "$DAEMON_PID" 2>/dev/null || true; wait "$DAEMON_PID" 2>/dev/null || true
  fi
  if [[ "${KEEP_TMP:-0}" != "1" ]]; then rm -rf "$TMPDIR"; else echo "Kept $TMPDIR"; fi
}
trap cleanup EXIT

CONF="$TMPDIR/node.conf"
POI_CONF="$TMPDIR/poi-master.conf"
DAEMON_LOG="$TMPDIR/phantomxd.log"
POOL_LOG="$TMPDIR/pool.log"
SESSION_SECRET="pool-integration-session-secret"

cat > "$CONF" <<EOF
regtest=1
server=1
rpcbind=127.0.0.1
rpcport=${RPC_PORT}
port=${P2P_PORT}
rpctoken=${TOKEN}
# Loopback-only regtest harness: worker calls use 127.0.0.2 so anti-sybil
# endpoint bindings stay distinct from the coordinator's 127.0.0.1 calls.
rpcallowip=0.0.0.0
pool.enabled=1
pool.coordinator_mode=ledger_only
verifier.enabled=0
EOF

cat > "$POI_CONF" <<EOF
production.require_active_pool_session=true
production.fail_closed=true
production.pool_authorized_production=true
production.allow_local_autoproduce=false
rpc.disable_block_generation=true
verification.enabled=true
verification.require_verifier_attestation=false
verification.require_aggregator_certificate=true
verification.certificate_required=true
verification.min_quorum=1
verifier.eligibility_enforcement=false
pool.session_shared_secret=${SESSION_SECRET}
pool.measurement_shared_secret=${SESSION_SECRET}
pool.session_heartbeat_seconds=120
# Keep the background PoI producer from racing the scripted maturity blocks.
metrics.target_block_interval_seconds=3600
metrics.min_block_interval_ms=3600000
metrics.max_block_interval_ms=3600000
EOF

export PHANTOMX_POI_MASTER_CONF="$POI_CONF"
export PHANTOMX_ADMIN_TOKEN="$TOKEN"

"$DAEMON" --regtest --config "$CONF" --datadir "$DATADIR" --rpc-port "$RPC_PORT" --p2p-port "$P2P_PORT" --rpc-token "$TOKEN" --rpc-allowip 0.0.0.0 >"$DAEMON_LOG" 2>&1 &
DAEMON_PID=$!

# Work on a throwaway copy so the source repo's dashboard status artifacts are
# never overwritten by the pool process.
mkdir -p "$POOL_DIR"
tar -C "$POOL_SRC" --exclude=./.git --exclude=./data -cf - . | tar -C "$POOL_DIR" -xf -

RPC_URL="$RPC_URL" RPC_TOKEN="$TOKEN" SESSION_SECRET="$SESSION_SECRET" \
node >"$TMPDIR/generated.env" <<'NODE'
'use strict';
const crypto = require('crypto');
const END = Buffer.from('302e020100300506032b657004220420', 'hex');
const SPKI = Buffer.from('302a300506032b6570032100', 'hex');
const url = process.env.RPC_URL;

async function rpc(method, params = {}) {
  const res = await fetch(url + '/', {
    method: 'POST',
    headers: {'Content-Type': 'application/json'},
    body: JSON.stringify({id: '1', method, token: process.env.RPC_TOKEN, params}),
  });
  const out = await res.json();
  if (out.error) throw new Error(`${method}: ${JSON.stringify(out.error)}`);
  return out.result;
}
function addr(r) { return typeof r === 'string' ? r : r && r.address; }
function keyFromSeed(seed) {
  const privateKey = crypto.createPrivateKey({key: Buffer.concat([END, seed]), format: 'der', type: 'pkcs8'});
  const publicKey = crypto.createPublicKey(privateKey).export({format: 'der', type: 'spki'}).subarray(-32);
  return {secretHex: Buffer.concat([seed, publicKey]).toString('hex'), pubkey: publicKey.toString('hex')};
}
(async () => {
  for (let i = 0; i < 60; i++) {
    try { await rpc('getblockchaininfo'); break; } catch (_) { await new Promise(r => setTimeout(r, 500)); }
  }
  const poolReward = addr(await rpc('getnewaddress'));
  const workerReward = addr(await rpc('getnewaddress'));
  if (!poolReward || !workerReward || poolReward === workerReward) throw new Error('address setup failed');
  const verifier = keyFromSeed(crypto.createHash('sha256').update('pool-integration-verifier').digest());
  const aggregator = keyFromSeed(crypto.createHash('sha256').update('pool-integration-aggregator').digest());
  const identitySeed = crypto.createHash('sha256').update('pool-integration-identity').digest().toString('hex');
  console.log(`POOL_REWARD=${poolReward}`);
  console.log(`WORKER_REWARD=${workerReward}`);
  console.log(`VERIFIER_SECRET=${verifier.secretHex}`);
  console.log(`VERIFIER_PUBKEY=${verifier.pubkey}`);
  console.log(`AGGREGATOR_SECRET=${aggregator.secretHex}`);
  console.log(`AGGREGATOR_PUBKEY=${aggregator.pubkey}`);
  console.log(`IDENTITY_SEED=${identitySeed}`);
})().catch((e) => { console.error(String(e && e.stack || e)); process.exit(1); });
NODE
# shellcheck disable=SC1090
source "$TMPDIR/generated.env"

POOL_CONF="$POOL_DIR/config/integration.yaml"
cat > "$POOL_CONF" <<EOF
pool:
  name: "Integration Pool"
  public_host: "127.0.0.1"
network:
  protocol: "phantomx"
  network: "regtest"
  rpc_url: "${RPC_URL}"
  rpc_user: "integration"
  rpc_password: "${TOKEN}"
  timeout: 30000
stratum:
  host: "127.0.0.1"
  port: 13333
  tls: false
verification:
  enabled: true
  require_active_pool_session: true
  finalize_blocks: true
  min_quorum: 1
  verifier_count: 1
  session_shared_secret: "${SESSION_SECRET}"
  measurement_shared_secret: "${SESSION_SECRET}"
  verifier_secret_hex: "${VERIFIER_SECRET}"
  verifier_pubkey: "${VERIFIER_PUBKEY}"
  aggregator_secret_hex: "${AGGREGATOR_SECRET}"
  aggregator_pubkey: "${AGGREGATOR_PUBKEY}"
  core_identity_seed_hex: "${IDENTITY_SEED}"
  pool_reward_address: "${POOL_REWARD}"
  admin_token: "${TOKEN}"
metrics:
  min_share_interval_seconds: 1
payouts:
  interval_ms: 10000
  confirmation_target: 6
dashboard:
  host: "127.0.0.1"
  port: ${POOL_PORT}
  auth:
    enabled: false
database:
  type: "sqlite"
  path: "./data/database/integration.db"
logging:
  level: "info"
  file: "./data/logs/integration.log"
EOF

POOL_CONFIG="$POOL_CONF" PORT="$POOL_PORT" HOST="127.0.0.1" PHANTOMX_ADMIN_TOKEN="$TOKEN" \
node "$POOL_DIR/bin/pool.js" start --foreground --dev >"$POOL_LOG" 2>&1 &
POOL_PID=$!

POOL_CONFIG="$POOL_CONF" CORE_RPC_URL="$RPC_URL" CORE_RPC_TOKEN="$TOKEN" ADMIN_TOKEN="$TOKEN" \
POOL_URL="$POOL_URL" POOL_DIR="$POOL_DIR" SESSION_SECRET="$SESSION_SECRET" \
POOL_REWARD="$POOL_REWARD" WORKER_REWARD="$WORKER_REWARD" IDENTITY_SEED="$IDENTITY_SEED" \
VERIFIER_SECRET="$VERIFIER_SECRET" \
WORKER_ID="0000000000000000000000000000000000000000000000000000000000000001" \
OPERATOR_ID="0000000000000000000000000000000000000000000000000000000000000002" \
EVIDENCE_HASH="bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb" \
EPOCH="1" UNITS="100" node <<'NODE'
'use strict';
const crypto = require('crypto');
const http = require('http');
const path = require('path');
const {loadConfig} = require(path.join(process.env.POOL_DIR, 'lib', 'config.js'));
const {createPoiCertificateClient, deterministicIds} = require(
  path.join(process.env.POOL_DIR, 'lib', 'poi-verification.js'));

const cfg = loadConfig(process.env.POOL_CONFIG);
const endpoint = new URL(process.env.CORE_RPC_URL);
const TOKEN = process.env.CORE_RPC_TOKEN;
const ADMIN = process.env.ADMIN_TOKEN;
const WORKER_ID = process.env.WORKER_ID;
const OPERATOR_ID = process.env.OPERATOR_ID;
const EVIDENCE = process.env.EVIDENCE_HASH;
const EPOCH = Number(process.env.EPOCH);
const UNITS = Number(process.env.UNITS);
const POOL_REWARD = process.env.POOL_REWARD;
const WORKER_REWARD = process.env.WORKER_REWARD;
const LOCAL_ADDRESS = '127.0.0.2';

function fail(msg) { throw new Error(msg); }
function sha256(...parts) {
  return crypto.createHash('sha256').update(
    Buffer.concat(parts.map(p => Buffer.isBuffer(p) ? p : Buffer.from(String(p), 'utf8')))).digest();
}
function keyFromSeed(seed) {
  const prefix = Buffer.from('302e020100300506032b657004220420', 'hex');
  const privateKey = crypto.createPrivateKey({key: Buffer.concat([prefix, seed]), format: 'der', type: 'pkcs8'});
  const publicKey = crypto.createPublicKey(privateKey).export({format: 'der', type: 'spki'}).subarray(-32);
  return {privateKey, pubkey: publicKey.toString('hex')};
}

async function coreRpc(method, params = {}) {
  const body = JSON.stringify({id: '1', method, token: TOKEN, params});
  const text = await new Promise((resolve, reject) => {
    const req = http.request({
      hostname: endpoint.hostname,
      port: Number(endpoint.port || 80),
      path: '/',
      method: 'POST',
      localAddress: LOCAL_ADDRESS,
      headers: {'Content-Type': 'application/json', 'Content-Length': Buffer.byteLength(body)},
    }, (res) => {
      let data = ''; res.setEncoding('utf8');
      res.on('data', c => { data += c; });
      res.on('end', () => resolve(data));
    });
    req.on('error', reject);
    req.write(body); req.end();
  });
  let out;
  try { out = JSON.parse(text); } catch (_) { fail(`${method} invalid JSON: ${text}`); }
  if (out.error) fail(`${method} RPC error: ${JSON.stringify(out.error)}`);
  return out.result;
}

async function poolPost(pathName, body) {
  const res = await fetch(process.env.POOL_URL + pathName, {
    method: 'POST',
    headers: {'Content-Type': 'application/json'},
    body: JSON.stringify(body),
  });
  const text = await res.text();
  let out;
  try { out = JSON.parse(text); } catch (_) { fail(`${pathName} invalid JSON: ${text}`); }
  if (!res.ok || out.ok === false) fail(`${pathName} HTTP ${res.status}: ${text}`);
  return out;
}

(async () => {
  for (let i = 0; i < 120; i++) {
    try { await coreRpc('getblockchaininfo'); break; } catch (_) { await new Promise(r => setTimeout(r, 500)); }
  }
  for (let i = 0; i < 120; i++) {
    try {
      const res = await fetch(process.env.POOL_URL + '/api/coins');
      if (res.ok) { await res.json(); break; }
    } catch (_) {}
    await new Promise(r => setTimeout(r, 500));
  }

  const subsystem = await coreRpc('getsubsystems');
  if (subsystem.anti_sybil_enabled !== 'true' || subsystem.pool_running !== 'true') fail('core subsystems not ready');
  console.log('CORE_SUBSYSTEMS_OK');

  const reg = await poolPost('/api/poi/register', {
    worker_id: WORKER_ID,
    operator_id: OPERATOR_ID,
    role: 'poi_worker',
    worker_name: 'integration-worker',
    address: WORKER_REWARD,
    capacity_bytes: 1000000,
    declared_mbps: 100,
  });
  if (!reg || reg.worker_id !== WORKER_ID) fail('pool worker register failed: ' + JSON.stringify(reg));
  console.log('POOL_WORKER_REGISTER_OK');

  const coreReg = await coreRpc('pool_register_worker', {
    worker_id: WORKER_ID, operator_id: OPERATOR_ID, role: 'poi_worker', auth_hash: 'none',
  });
  if (!coreReg || coreReg.status !== 'registered') fail('core worker register failed: ' + JSON.stringify(coreReg));
  console.log('CORE_WORKER_REGISTER_OK');

  // Use the coordinator's own certificate client so the certificate is built
  // from the exact deterministic IDs and signatures poi-pool uses in
  // production. submit() below reuses this stored certificate.
  const certClient = createPoiCertificateClient({cfg});
  const certificate = await certClient.ensureCertificate({
    workerId: WORKER_ID, epoch: EPOCH, evidenceHashHex: EVIDENCE, units: UNITS,
  });
  if (certificate.result !== 'accept' || !certificate.certificate_hash) {
    fail('coordinator certificate failed: ' + JSON.stringify(certificate));
  }
  console.log(`COORDINATOR_CERTIFICATE_OK hash=${certificate.certificate_hash}`);

  const ids = deterministicIds(cfg, WORKER_ID, EPOCH, EVIDENCE);
  const sessionToken = sha256(`${cfg.verification.session_shared_secret}|${WORKER_ID}|${EPOCH}|${EVIDENCE}`).toString('hex');

  const coreShare = await coreRpc('pool_submit_share', {
    worker_id: WORKER_ID, epoch: String(EPOCH), units: String(UNITS), evidence_hash: EVIDENCE,
  });
  if (!coreShare || !coreShare.status) fail('core share submit failed: ' + JSON.stringify(coreShare));
  console.log('CORE_SHARE_SUBMIT_OK');

  const identity = keyFromSeed(sha256('pool-integration-worker-identity'));
  const participant = 'integration-worker';
  const ts = Math.floor(Date.now() / 1000);
  const identityMsg = `PHX/poi/identity/v1|${WORKER_REWARD}|${participant}|${participant}|${ts}`;
  const start = await coreRpc('startpoi', {
    participant,
    owner_address: WORKER_REWARD,
    reward_address: WORKER_REWARD,
    machine_id: participant,
    identity_pubkey: identity.pubkey,
    identity_sig: crypto.sign(null, Buffer.from(identityMsg, 'utf8'), identity.privateKey).toString('hex'),
    identity_ts: String(ts),
    bandwidth_bytes: '1000000',
    bandwidth_unit: 'MB',
  });
  if (!start || start.status !== 'running') fail('startpoi failed: ' + JSON.stringify(start));
  console.log('POI_PARTICIPANT_OK');

  const heartbeat = await coreRpc('poi_session_heartbeat', {
    worker_id: WORKER_ID,
    reward_address: WORKER_REWARD,
    pool_reward_address: POOL_REWARD,
    evidence_hash_hex: EVIDENCE,
    certificate_hash: certificate.certificate_hash,
    epoch: String(EPOCH),
    units: String(UNITS),
    poi_rate: '1',
    share_rate: '1',
    session_token: sessionToken,
    cumulative_units: String(UNITS),
    cumulative_shares: String(UNITS),
  });
  if (!heartbeat || heartbeat.status !== 'authorized') fail('session heartbeat failed: ' + JSON.stringify(heartbeat));
  console.log('POOL_SESSION_AUTHORIZED_OK');

  const produced = await coreRpc('produce_attested_block');
  if (!produced || !produced.hash) fail('produce_attested_block failed: ' + JSON.stringify(produced));
  if (produced.reward_address !== POOL_REWARD) fail('block reward is not the verifier-attested pool address');
  console.log(`ATTESTED_BLOCK_OK height=${produced.height} hash=${produced.hash}`);

  const submit = await poolPost('/api/poi/submit', {
    worker_id: WORKER_ID,
    role: 'poi_worker',
    epoch: EPOCH,
    units: UNITS,
    evidence_hash_hex: EVIDENCE,
    reward_address: WORKER_REWARD,
  });
  if (!submit.verification || submit.verification.status !== 'verified') {
    fail('coordinator did not verify the certificate: ' + JSON.stringify(submit));
  }
  if (!submit.block_finality || submit.block_finality.status !== 'finalized') {
    fail('coordinator did not finalize the block: ' + JSON.stringify(submit.block_finality || submit));
  }
  console.log(`COORDINATOR_SUBMIT_OK certificate=${submit.certificate_hash}`);
  console.log(`COORDINATOR_FINALITY_OK status=${submit.block_finality.status} height=${submit.block_finality.height}`);
  if (!submit.recorded_block || submit.recorded_block.inserted !== true) {
    fail('coordinator did not record the finalized block: ' + JSON.stringify(submit.recorded_block));
  }
  console.log('COORDINATOR_BLOCK_RECORDED_OK');

  let finality;
  for (let i = 0; i < 60; i++) {
    finality = await coreRpc('getfinalityinfo');
    if (finality.finality_status === 'finalized' && finality.finalized_hash === produced.hash) break;
    await new Promise(r => setTimeout(r, 500));
  }
  if (finality.finality_status !== 'finalized' || finality.finalized_hash !== produced.hash) {
    fail('core finality did not match block: ' + JSON.stringify(finality));
  }
  console.log(`FINALITY_OK finalized_height=${finality.finalized_height}`);

  const binding = await coreRpc('getpoiblockbinding', {block_hash: produced.hash});
  if (binding.session_worker_id !== WORKER_ID || binding.reward_address !== POOL_REWARD) {
    fail('pool block binding mismatch: ' + JSON.stringify(binding));
  }
  const reward = await coreRpc('getblockreward', {height: String(produced.height)});
  if (!reward || Number(reward.total_atoms || reward.poi_atoms || 0) <= 0) {
    fail('finalized block has no real reward: ' + JSON.stringify(reward));
  }
  console.log('BLOCK_BINDING_AND_REWARD_OK');

  // Mature the recorded block to 100 confirmations with real attested blocks.
  // No synthetic mining and no finality shortcut: each block gets a real v2
  // verifier attestation and must reach finalized status before the next one.
  const verifierRaw = Buffer.from(process.env.VERIFIER_SECRET, 'hex');
  const verifierKey = keyFromSeed(verifierRaw.subarray(0, 32));
  let chainInfo = await coreRpc('getblockchaininfo');
  let maturityTick = Number(chainInfo.blocks);
  while (Number(chainInfo.blocks) < 101) {
    if (maturityTick % 25 === 0) {
      await coreRpc('poi_session_heartbeat', {
        worker_id: WORKER_ID,
        reward_address: WORKER_REWARD,
        pool_reward_address: POOL_REWARD,
        evidence_hash_hex: EVIDENCE,
        certificate_hash: certificate.certificate_hash,
        epoch: String(EPOCH),
        units: String(UNITS),
        poi_rate: '1',
        share_rate: '1',
        session_token: sessionToken,
        cumulative_units: String(UNITS),
        cumulative_shares: String(UNITS),
      });
    }
    const block = await coreRpc('produce_attested_block');
    if (!block || !block.hash) fail('maturity block production failed: ' + JSON.stringify(block));
    chainInfo = await coreRpc('getblockchaininfo');
    const canonicalHash = String(chainInfo.bestblockhash || chainInfo.best_block_hash || block.hash).toLowerCase();
    const canonicalHeight = Number(chainInfo.blocks);
    const attTs = Math.floor(Date.now() / 1000);
    const message = `PHX/poi/attest/v2|regtest|1|${EPOCH}|${canonicalHash}|${canonicalHeight}|${verifierKey.pubkey}|${attTs}`;
    const signature = crypto.sign(null, Buffer.from(message, 'utf8'), verifierKey.privateKey).toString('hex');
    const att = await coreRpc('poi_submit_attestation', {
      block_hash: canonicalHash,
      height: String(canonicalHeight),
      epoch: String(EPOCH),
      verifier_pubkey: verifierKey.pubkey,
      timestamp: String(attTs),
      signature,
    });
    if (!att || !att.status) fail('maturity attestation failed at ' + canonicalHeight + ': ' + JSON.stringify(att));
    if (att.finalized !== 'true') fail('maturity attestation did not reach quorum at ' + canonicalHeight + ': ' + JSON.stringify(att));
    let finalized;
    for (let i = 0; i < 60; i++) {
      finalized = await coreRpc('getfinalityinfo');
      if (finalized.finality_status === 'finalized' && finalized.finalized_hash === canonicalHash) break;
      await new Promise(r => setTimeout(r, 250));
    }
    if (finalized.finality_status !== 'finalized' || finalized.finalized_hash !== canonicalHash) {
      fail('finality did not advance at height ' + canonicalHeight + ': ' + JSON.stringify(finalized));
    }
    maturityTick = canonicalHeight;
    if (maturityTick % 25 === 0) console.log(`MATURITY_OK height=${maturityTick}`);
  }
  console.log('MATURITY_100_CONFIRMATIONS_OK');

  const payout = await coreRpc('pool_record_payout', {
    admin_token: ADMIN,
    worker_id: WORKER_ID,
    epoch: String(EPOCH),
    amount_atoms: '1000',
    category: 'poi',
    idempotency_key: 'pool-integration-payout-1',
  });
  if (!payout || payout.status !== 'recorded') fail('payout record failed: ' + JSON.stringify(payout));
  const dashboard = await coreRpc('pool_getdashboard');
  if (Number(dashboard.total_paid_atoms) < 1000) fail('payout not reflected in dashboard');
  console.log('PAYOUT_RECORDED_OK');

  const payoutStatus = await (await fetch(process.env.POOL_URL + '/api/payout/status')).json();
  if (!payoutStatus || payoutStatus.ok !== true || !payoutStatus.schedule) {
    fail('coordinator payout scheduler missing: ' + JSON.stringify(payoutStatus));
  }
  console.log('COORDINATOR_PAYOUT_SCHEDULER_OK');

  // The coordinator's real payout timer must now send a batch. A successful
  // batch is the only accepted evidence; pending/failed rows are not payment.
  let realtime;
  let paid = null;
  for (let i = 0; i < 90; i++) {
    realtime = await (await fetch(process.env.POOL_URL + '/api/realtime/status')).json();
    const results = (realtime && realtime.payout && realtime.payout.last_results) || [];
    paid = results.find(r => r.status === 'paid' || r.status === 'sent' || r.status === 'confirmed');
    if (paid && paid.txid) break;
    await new Promise(r => setTimeout(r, 1000));
  }
  if (!paid || !paid.txid) {
    fail('no real payout transaction after maturity: ' + JSON.stringify(realtime && realtime.payout));
  }
  console.log(`COORDINATOR_PAYOUT_PAID_OK txid=${paid.txid} amount=${paid.amount}`);

  const chain = await coreRpc('getblockchaininfo');
  if (chain.chain !== 'regtest' || Number(chain.blocks) < Number(produced.height)) fail('chain regression');
  console.log(`CHAIN_OK blocks=${chain.blocks}`);
  console.log('POOL_INTEGRATION_E2E_OK');
})().catch((e) => {
  console.error('POOL_INTEGRATION_E2E_FAIL: ' + (e && e.stack ? e.stack : String(e)));
  process.exit(1);
});
NODE

echo "POOL_INTEGRATION_SCRIPT_OK"
