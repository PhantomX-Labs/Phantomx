#!/usr/bin/env node
/**
 * Separate verifier signing process (Decision A).
 * - Holds verifier private key (env PHX_VERIFIER_SECRET_HEX or --key-file), NEVER pool config.
 * - Reads one JSON signing request from stdin, returns one JSON response to stdout.
 * - Enforces anti-double-sign state on disk (height -> block_hash) with atomic write+fsync.
 *
 * Request: {"network":"regtest","height":1,"prev_hash":"...","merkle_noncoinbase_root":"...","pool_reward_address":"...","slot_id":0,"attested_weight":0,"epoch":0,"certificate_hash_hex":"...","evidence_hash_hex":"...","snapshot_id_hex":"...","bits":545259519}
 * Response: {"ok":true,"verifier_pubkey":"...","signature_hex":"...","height":1,"block_hash_binding":"..."}
 */
const fs = require('fs');
const path = require('path');
const crypto = require('crypto');

function readStdin() {
  return fs.readFileSync(0, 'utf8');
}
function hexToBuf(h) {
  const s = String(h || '').trim().toLowerCase();
  if (!/^[0-9a-f]*$/.test(s) || s.length % 2 !== 0) throw new Error('bad hex');
  return Buffer.from(s, 'hex');
}
function bufToHex(b) { return Buffer.from(b).toString('hex'); }
function sha256d(...parts) {
  const h1 = crypto.createHash('sha256'); for (const p of parts) h1.update(p); const d1 = h1.digest();
  const h2 = crypto.createHash('sha256'); h2.update(d1); return h2.digest();
}

function keyFromSecretHex(secretHex) {
  const raw = hexToBuf(secretHex);
  let seed;
  if (raw.length === 32) seed = raw;
  else if (raw.length === 64) seed = raw.subarray(0, 32);
  else throw new Error('PHX_VERIFIER_SECRET_HEX must be 32-byte seed or 64-byte libsodium secret');
  const pk = crypto.createPublicKey({ key: Buffer.concat([Buffer.from('302e020100300506032b657004220420', 'hex'), seed]), format: 'der', type: 'pkcs8' });
  const pubDer = pk.export({ format: 'der', type: 'spki' });
  const pub = pubDer.subarray(pubDer.length - 32);
  // verify consistency if 64-byte secret given
  if (raw.length === 64 && !raw.subarray(32).equals(pub)) throw new Error('secret hex pubkey mismatch');
  const priv = crypto.createPrivateKey({ key: Buffer.concat([Buffer.from('302e020100300506032b657004220420', 'hex'), seed]), format: 'der', type: 'pkcs8' });
  return { seed, pub, priv, pubHex: bufToHex(pub) };
}

function u64le(n) { const b = Buffer.alloc(8); b.writeBigUInt64LE(BigInt(n)); return b; }
function u32le(n) { const b = Buffer.alloc(4); b.writeUInt32LE(Number(n) >>> 0); return b; }
function encStr(s) { const b = Buffer.from(String(s), 'utf8'); return Buffer.concat([u64le(b.length), b]); }

function signingMessage(req) {
  // Must match C++ block_attestation_signing_message (pool_only.cpp)
  const wcr = req.worker_contribution_root ? hexToBuf(req.worker_contribution_root) : Buffer.alloc(32, 0);
  if (wcr.length !== 32) throw new Error('bad worker_contribution_root length');
  return Buffer.concat([
    encStr('PHXATT1'),
    encStr(String(req.network)),
    encStr('v1'),
    encStr('block_commitment'),
    u32le(req.height),
    hexToBuf(req.prev_hash),
    hexToBuf(req.merkle_noncoinbase_root),
    encStr(String(req.pool_reward_address)),
    u64le(req.slot_id || 0),
    u64le(req.attested_weight || 0),
    u64le(req.epoch || 0),
    encStr(String(req.certificate_hash_hex || '')),
    encStr(String(req.evidence_hash_hex || '')),
    encStr(String(req.snapshot_id_hex || '')),
    wcr,
    u32le(req.bits),
    // active_miners intentionally excluded (decision #5)
  ]);
}

function loadState(statePath) {
  try { return JSON.parse(fs.readFileSync(statePath, 'utf8')); } catch (_) { return {signed_heights:{}}; }
}
function saveStateAtomic(statePath, state) {
  const dir = path.dirname(statePath);
  fs.mkdirSync(dir, { recursive: true });
  const tmp = statePath + '.tmp.' + process.pid + '.' + Date.now();
  const fd = fs.openSync(tmp, 'w');
  try {
    fs.writeFileSync(fd, JSON.stringify(state, null, 2) + '\n', 'utf8');
    fs.fsyncSync(fd);
  } finally {
    fs.closeSync(fd);
  }
  fs.renameSync(tmp, statePath);
  // fsync dir for durability
  try { const dfd = fs.openSync(dir, 'r'); try { fs.fsyncSync(dfd); } finally { fs.closeSync(dfd); } } catch (_) {}
}

function main() {
  const req = JSON.parse(readStdin());
  const secret = process.env.PHX_VERIFIER_SECRET_HEX || '';
  const keyFile = process.env.PHX_VERIFIER_KEY_FILE || '';
  let secretHex = secret.trim();
  if (!secretHex && keyFile) secretHex = fs.readFileSync(keyFile, 'utf8').trim();
  if (!secretHex) throw new Error('PHX_VERIFIER_SECRET_HEX or PHX_VERIFIER_KEY_FILE required');
  const key = keyFromSecretHex(secretHex);

  const statePath = process.env.PHX_VERIFIER_SIGNER_STATE || path.join(process.env.HOME || '/tmp', '.phantomx-verifier-signer-state.json');
  const state = loadState(statePath);
  state.signed_heights = state.signed_heights || {};

  const heightKey = String(req.height);
  const msg = signingMessage(req);
  const binding = sha256d(msg).toString('hex');

  const prev = state.signed_heights[heightKey];
  if (prev) {
    if (prev.binding !== binding) {
      // Decision D: evidence of double-sign attempt; refuse to sign.
      const evidencePath = (process.env.PHX_VERIFIER_EVIDENCE_DIR || path.join(path.dirname(statePath), 'double-sign-evidence'));
      fs.mkdirSync(evidencePath, { recursive: true });
      const ev = { ts: new Date().toISOString(), height: req.height, verifier_pubkey: key.pubHex, existing: prev, requested_binding: binding, request: req };
      const ep = path.join(evidencePath, `height-${req.height}-${Date.now()}.json`);
      fs.writeFileSync(ep, JSON.stringify(ev, null, 2));
      process.stdout.write(JSON.stringify({ok:false, error:'double_sign_refused', height:req.height, verifier_pubkey:key.pubHex, existing:prev}));
      process.exit(2);
    }
    // Same binding: idempotent re-sign
    process.stdout.write(JSON.stringify({ok:true, verifier_pubkey:key.pubHex, signature_hex:prev.signature_hex, height:req.height, block_hash_binding:binding, idempotent:true}));
    return;
  }

  const sig = crypto.sign(null, msg, key.priv);
  const signatureHex = bufToHex(sig);
  // Decision C: persist before returning signature
  state.signed_heights[heightKey] = { binding, signature_hex: signatureHex, prev_hash: req.prev_hash, network: req.network, ts: new Date().toISOString() };
  saveStateAtomic(statePath, state);

  process.stdout.write(JSON.stringify({ok:true, verifier_pubkey:key.pubHex, signature_hex:signatureHex, height:req.height, block_hash_binding:binding}));
}

try { main(); } catch (e) { process.stdout.write(JSON.stringify({ok:false, error:String(e.message || e)})); process.exit(1); }
