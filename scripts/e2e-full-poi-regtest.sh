#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
BIN_DIR="$BUILD_DIR/bin"
DAEMON="$BIN_DIR/phantomxd"
TMPDIR="$(mktemp -d /tmp/phx-full-e2e.XXXXXX)"
RPC_PORT=18933; P2P_PORT=18932; TOKEN=full-e2e-token
RPC_URL="http://127.0.0.1:${RPC_PORT}"
DATADIR="$TMPDIR/datadir"; mkdir -p "$DATADIR"
CONF="$TMPDIR/node.conf"; POI_CONF="$TMPDIR/poi-master.conf"; LOG="$TMPDIR/daemon.log"

cleanup() {
  if [[ -n "${DAEMON_PID:-}" ]] && kill -0 "$DAEMON_PID" 2>/dev/null; then
    kill "$DAEMON_PID" 2>/dev/null || true; wait "$DAEMON_PID" 2>/dev/null || true
  fi
  if [[ "${KEEP_TMP:-0}" != "1" ]]; then rm -rf "$TMPDIR"; else echo "Kept $TMPDIR"; fi
}
trap cleanup EXIT

cat > "$CONF" <<EOF
regtest=1
server=1
rpcbind=127.0.0.1
rpcport=${RPC_PORT}
port=${P2P_PORT}
rpctoken=${TOKEN}
rpcallowip=0.0.0.0
pool.enabled=1
pool.coordinator_mode=ledger_only
verifier.enabled=1
verifier.mode=verifier
verifier.id=full-e2e-verifier
verifier.owner=full-e2e-owner
verifier.endpoint=127.0.0.1:19009
verifier.key_file=${DATADIR}/verifier.key
verifier.interval_seconds=2
verifier.auto_register=1
verifier.auto_heartbeat=1
verifier.auto_activate=1
verifier.admin_token=${TOKEN}
verification.require_verifier_attestation=false
verifier.eligibility_enforcement=false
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
pool.session_shared_secret=full-e2e-session-secret
pool.session_heartbeat_seconds=120
EOF

export PHANTOMX_POI_MASTER_CONF="$POI_CONF"
export PHANTOMX_ADMIN_TOKEN="$TOKEN"

"$DAEMON" --regtest --config "$CONF" --datadir "$DATADIR" --rpc-port "$RPC_PORT" --p2p-port "$P2P_PORT" --rpc-token "$TOKEN" --rpc-allowip 0.0.0.0 >"$LOG" 2>&1 &
DAEMON_PID=$!

RPC_URL="$RPC_URL" RPC_TOKEN="$TOKEN" ADMIN_TOKEN="$TOKEN" VERIFIER_KEY="$DATADIR/verifier.key" \
node <<'NODE'
'use strict';
const crypto = require('crypto');
const fs = require('fs');
const http = require('http');

const endpoint = new URL(process.env.RPC_URL);
const token = process.env.RPC_TOKEN;
const adminToken = process.env.ADMIN_TOKEN;
const ED25519_PKCS8_PREFIX = Buffer.from('302e020100300506032b657004220420', 'hex');
const ED25519_SPKI_PREFIX = Buffer.from('302a300506032b6570032100', 'hex');

// Use a second loopback source address so worker anti-sybil endpoint binding
// is distinct from the embedded verifier's 127.0.0.1 binding.
const LOCAL_ADDRESS = '127.0.0.2';

function fail(msg) { throw new Error(msg); }
async function rpc(method, params = {}) {
  const body = JSON.stringify({id: '1', method, token, params});
  const text = await new Promise((resolve, reject) => {
    const req = http.request({
      hostname: endpoint.hostname,
      port: Number(endpoint.port || 80),
      path: '/',
      method: 'POST',
      localAddress: LOCAL_ADDRESS,
      headers: {'Content-Type': 'application/json', 'Content-Length': Buffer.byteLength(body)},
    }, (res) => {
      let data = '';
      res.setEncoding('utf8');
      res.on('data', (chunk) => { data += chunk; });
      res.on('end', () => resolve(data));
    });
    req.on('error', reject);
    req.write(body);
    req.end();
  });
  let out;
  try { out = JSON.parse(text); } catch (_) { fail(`${method} invalid JSON response: ${text}`); }
  if (out.error) fail(`${method} RPC error: ${JSON.stringify(out.error)}`);
  return out.result;
}
function sha256(...parts) {
  return crypto.createHash('sha256').update(Buffer.concat(parts.map(p => Buffer.isBuffer(p) ? p : Buffer.from(String(p), 'utf8')))).digest();
}
function sha256d(data) { return sha256(sha256(data)); }
function privateKeyFromSeed(seed) {
  const privateKey = crypto.createPrivateKey({key: Buffer.concat([ED25519_PKCS8_PREFIX, seed]), format: 'der', type: 'pkcs8'});
  const publicKey = crypto.createPublicKey(privateKey).export({format: 'der', type: 'spki'}).subarray(-32);
  return {privateKey, publicKeyHex: publicKey.toString('hex')};
}
function privateKeyFromSecretHex(secretHex) {
  const raw = Buffer.from(String(secretHex).trim(), 'hex');
  if (raw.length !== 64) fail('verifier key must be 64 bytes');
  const derived = privateKeyFromSeed(raw.subarray(0, 32));
  if (derived.publicKeyHex !== raw.subarray(32).toString('hex')) fail('verifier key pubkey suffix mismatch');
  return {...derived, seed: raw.subarray(0, 32), secretHex: raw.toString('hex')};
}
function canonicalSnapshotJson(s) {
  return '{' +
    `"epoch":${Number(s.epoch_id || s.epoch || 0)},` +
    `"pool_id":${JSON.stringify(String(s.pool_id || ''))},` +
    `"pool_poi_reward_address":${JSON.stringify(String(s.pool_poi_reward_address || ''))},` +
    `"units":${Number(s.units || 0)},` +
    `"window":{"from":${Number(s.window_from || 0)},"to":${Number(s.window_to || 0)}},` +
    `"worker_contribution_root":${JSON.stringify(String(s.worker_contribution_root || ''))}` +
    '}';
}
function snapshotId(s) { return sha256d(Buffer.from(canonicalSnapshotJson(s), 'utf8')).toString('hex'); }
function attestationHash(att) {
  const sid = att.snapshot_id || snapshotId(att);
  return sha256d(Buffer.from(`PHX/verifier/attest/v1|${Number(att.epoch_id || 0)}|${sid}|${canonicalSnapshotJson(att)}`, 'utf8'));
}
function signMessage(msg, privateKey) { return crypto.sign(null, Buffer.from(msg, 'utf8'), privateKey).toString('hex'); }
function signAttestation(att, privateKey) { return crypto.sign(null, attestationHash(att), privateKey).toString('hex'); }
function addr(result) { return typeof result === 'string' ? result : (result && result.address) || fail('address result missing'); }

(async () => {
  for (let i = 0; i < 60; i++) {
    try { await rpc('getblockchaininfo'); break; } catch (_) { await new Promise(r => setTimeout(r, 1000)); }
  }

  const subsystem = await rpc('getsubsystems');
  if (subsystem.anti_sybil_enabled !== 'true') fail('anti-sybil not enabled');
  if (subsystem.pool_running !== 'true' || subsystem.verifier_running !== 'true') fail('subsystems not running');
  console.log('SUBSYSTEMS_OK');

  let verifierStatus;
  for (let i = 0; i < 60; i++) {
    verifierStatus = await rpc('verifier_service_status');
    if (verifierStatus.registered === 'true' && verifierStatus.heartbeats_ok !== '0') break;
    await new Promise(r => setTimeout(r, 1000));
  }
  if (verifierStatus.registered !== 'true' || verifierStatus.pop_verified !== 'true') fail('verifier PoP registration failed');
  console.log('VERIFIER_POP_OK');

  const verifierKey = privateKeyFromSecretHex(fs.readFileSync(process.env.VERIFIER_KEY, 'utf8'));
  if (verifierKey.publicKeyHex !== verifierStatus.pubkey_hex) fail('verifier key does not match registered pubkey');
  const aggregatorSeed = sha256('full-e2e-aggregator-seed');
  const aggregatorKey = privateKeyFromSeed(aggregatorSeed);
  const aggregatorSecretHex = Buffer.concat([aggregatorSeed, Buffer.from(aggregatorKey.publicKeyHex, 'hex')]).toString('hex');

  const poolReward = addr(await rpc('getnewaddress'));
  const workerReward = addr(await rpc('getnewaddress'));
  if (!poolReward || !workerReward || poolReward === workerReward) fail('distinct reward addresses required');

  const workerId = '0000000000000000000000000000000000000000000000000000000000000001';
  const operatorId = '0000000000000000000000000000000000000000000000000000000000000002';
  const evidenceHash = 'a'.repeat(64);
  const epoch = 1;
  const units = 100;

  const reg = await rpc('pool_register_worker', {worker_id: workerId, operator_id: operatorId, role: 'poi', auth_hash: 'none'});
  if (!reg || reg.status !== 'registered') fail('worker register failed');
  console.log('WORKER_REGISTER_OK');

  const share = await rpc('pool_submit_share', {worker_id: workerId, epoch: String(epoch), units: String(units), evidence_hash: evidenceHash});
  if (!share || !share.status) fail('share submit failed');
  console.log('SHARE_SUBMIT_OK');

  // Deterministic ids/snapshot mirror the poi-pool verifier/aggregator contract.
  const networkId = 'regtest';
  const poolDomain = 'full-e2e-pool';
  const poolId = sha256d(Buffer.from(`PHX/pool/id/v1|${poolDomain}`, 'utf8')).subarray(0, 8).toString('hex');
  const assignmentId = sha256(`PHX/pool/assignment/v1|${networkId}|${poolId}|${workerId}|${epoch}|${evidenceHash}`).toString('hex');
  const subjectId = sha256(`PHX/pool/subject/v1|${evidenceHash}`).toString('hex');
  const workerContributionRoot = sha256d(Buffer.from(`PHX/pool/contribution-root/v1|${poolId}|${epoch}|${workerId}|${evidenceHash}`, 'utf8')).toString('hex');

  const snapshot = {
    epoch_id: epoch,
    pool_id: poolId,
    pool_poi_reward_address: poolReward,
    units,
    window_from: (epoch - 1) * 60,
    window_to: epoch * 60,
    worker_contribution_root: workerContributionRoot,
  };
  snapshot.snapshot_id = snapshotId(snapshot);

  try {
    await rpc('aggregator_register', {
      admin_token: adminToken,
      aggregator_pubkey: aggregatorKey.publicKeyHex,
      operator_pubkey: verifierKey.publicKeyHex,
      endpoint: '',
    });
  } catch (e) {
    if (!/already registered/i.test(String(e.message))) throw e;
  }
  try {
    await rpc('aggregator_register_assignment', {
      admin_token: adminToken,
      assignment_id: assignmentId,
      subject_id: subjectId,
      aggregator_pubkey: aggregatorKey.publicKeyHex,
    });
  } catch (e) {
    if (!/already (registered|exists)/i.test(String(e.message))) throw e;
  }

  const now = Math.floor(Date.now() / 1000);
  const att = {
    verifier_pubkey: verifierKey.publicKeyHex,
    assignment_id: assignmentId,
    subject_id: subjectId,
    evidence_hash: evidenceHash,
    subject_type: 1,
    result: 'accept',
    timestamp: now,
    expires_at: now + 3600,
    epoch_id: epoch,
    pool_id: poolId,
    pool_poi_reward_address: poolReward,
    units,
    window_from: snapshot.window_from,
    window_to: snapshot.window_to,
    worker_contribution_root: workerContributionRoot,
    snapshot_id: snapshot.snapshot_id,
  };
  await rpc('submitattestation', {
    admin_token: adminToken,
    verifier_pubkey: att.verifier_pubkey,
    assignment_id: att.assignment_id,
    subject_id: att.subject_id,
    evidence_hash: att.evidence_hash,
    signature: signAttestation(att, verifierKey.privateKey),
    result: att.result,
    timestamp: String(att.timestamp),
    expires_at: String(att.expires_at),
    epoch_id: String(epoch),
    network_id: networkId,
    pool_reward_address: poolReward,
    pool_id: poolId,
    units: String(units),
    window_from: String(snapshot.window_from),
    window_to: String(snapshot.window_to),
    worker_contribution_root: workerContributionRoot,
  });
  console.log('VERIFIER_ATTESTATION_OK');

  const built = await rpc('buildcertificate', {
    admin_token: adminToken,
    assignment_id: assignmentId,
    subject_id: subjectId,
    evidence_hash: evidenceHash,
    aggregator_pubkey: aggregatorKey.publicKeyHex,
    aggregator_secret_hex: aggregatorSecretHex,
    epoch_id: String(epoch),
    network_id: networkId,
    pool_reward_address: poolReward,
    pool_id: poolId,
    units: String(units),
    window_from: String(snapshot.window_from),
    window_to: String(snapshot.window_to),
    worker_contribution_root: workerContributionRoot,
  });
  if (!built || built.status !== 'ok' || built.result !== 'accept') fail('certificate build did not accept: ' + JSON.stringify(built));
  const certificateHash = built.certificate_hash;
  const verified = await rpc('verifycertificate', {certificate_hash: certificateHash});
  if (verified.valid !== 'true') fail('certificate verification failed: ' + JSON.stringify(verified));
  const cert = await rpc('getcertificate', {certificate_hash: certificateHash});
  if (cert.result !== 'accept' || cert.pool_reward_address !== poolReward || cert.snapshot_id !== snapshot.snapshot_id) {
    console.error('CERT=' + JSON.stringify(cert));
    console.error('EXPECTED_SNAPSHOT=' + snapshot.snapshot_id);
    fail('certificate binding mismatch');
  }
  console.log('CERTIFICATE_OK');

  const identitySeed = sha256('full-e2e-worker-identity-seed');
  const identityKey = privateKeyFromSeed(identitySeed);
  const identityTs = Math.floor(Date.now() / 1000);
  const participant = 'full-e2e-worker';
  const machine = participant;
  const identityMsg = `PHX/poi/identity/v1|${workerReward}|${machine}|${participant}|${identityTs}`;
  const start = await rpc('startpoi', {
    participant,
    owner_address: workerReward,
    reward_address: workerReward,
    machine_id: machine,
    identity_pubkey: identityKey.publicKeyHex,
    identity_sig: signMessage(identityMsg, identityKey.privateKey),
    identity_ts: String(identityTs),
    bandwidth_bytes: '1000000',
    bandwidth_unit: 'MB',
  });
  if (!start || start.status !== 'running') fail('startpoi failed: ' + JSON.stringify(start));
  console.log('POI_PARTICIPANT_OK');

  const sessionToken = sha256(`full-e2e-session-secret|${workerId}|${epoch}|${evidenceHash}`).toString('hex');
  const heartbeat = await rpc('poi_session_heartbeat', {
    worker_id: workerId,
    reward_address: workerReward,
    pool_reward_address: poolReward,
    evidence_hash_hex: evidenceHash,
    certificate_hash: certificateHash,
    epoch: String(epoch),
    units: String(units),
    poi_rate: '1',
    share_rate: '1',
    session_token: sessionToken,
    cumulative_units: String(units),
    cumulative_shares: String(units),
  });
  if (!heartbeat || heartbeat.status !== 'authorized') fail('pool session heartbeat failed: ' + JSON.stringify(heartbeat));
  console.log('POOL_SESSION_AUTHORIZED_OK');

  const produced = await rpc('produce_attested_block');
  if (!produced || !produced.hash) fail('produce_attested_block failed: ' + JSON.stringify(produced));
  if (produced.reward_address !== poolReward) fail('block reward address is not verifier-attested pool address');
  console.log(`ATTESTED_BLOCK_OK height=${produced.height} hash=${produced.hash}`);

  const msg = `PHX/poi/attest/v2|regtest|1|${epoch}|${produced.hash}|${produced.height}|${verifierKey.publicKeyHex}|${now}`;
  const blockAtt = await rpc('poi_submit_attestation', {
    block_hash: produced.hash,
    height: String(produced.height),
    verifier_pubkey: verifierKey.publicKeyHex,
    signature: signMessage(msg, verifierKey.privateKey),
    timestamp: String(now),
    epoch: String(epoch),
  });
  if (!blockAtt || !blockAtt.status) fail('block attestation failed: ' + JSON.stringify(blockAtt));
  console.log('BLOCK_ATTESTATION_OK');

  let finality;
  for (let i = 0; i < 30; i++) {
    finality = await rpc('getfinalityinfo');
    if (Number(finality.finalized_height) >= Number(produced.height)) break;
    await new Promise(r => setTimeout(r, 500));
  }
  if (Number(finality.finalized_height) < Number(produced.height)) fail('finality did not advance: ' + JSON.stringify(finality));
  console.log(`FINALITY_OK finalized_height=${finality.finalized_height}`);

  const payout = await rpc('pool_record_payout', {
    admin_token: adminToken,
    worker_id: workerId,
    epoch: String(epoch),
    amount_atoms: '1000',
    category: 'poi',
    idempotency_key: 'full-e2e-payout-1',
  });
  if (!payout || payout.status !== 'recorded') fail('payout record failed: ' + JSON.stringify(payout));
  console.log('PAYOUT_RECORDED_OK');

  const dashboard = await rpc('pool_getdashboard');
  if (Number(dashboard.total_paid_atoms) < 1000) fail('payout not reflected in dashboard: ' + JSON.stringify(dashboard));
  console.log('PAYOUT_DASHBOARD_OK');

  const chain = await rpc('getblockchaininfo');
  if (chain.chain !== 'regtest' || Number(chain.blocks) < Number(produced.height)) fail('chain regression: ' + JSON.stringify(chain));
  console.log(`CHAIN_OK blocks=${chain.blocks}`);

  console.log('FULL_E2E_OK');
})().catch((e) => {
  console.error('FULL_E2E_FAIL: ' + (e && e.stack ? e.stack : String(e)));
  process.exit(1);
});
NODE

echo "FULL_E2E_SCRIPT_OK"
