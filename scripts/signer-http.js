#!/usr/bin/env node
/**
 * Verifier signer HTTP wrapper (regtest). SAFETY: fsync state before returning signature.
 * Optimizations: in-memory state, append-only state log (no full JSON rewrite), group-commit
 * (one fsync for concurrent requests in a short window), prune old heights.
 */
const http = require('http');
const fs = require('fs');
const path = require('path');
const crypto = require('crypto');

const PORT = Number(process.env.PORT || process.argv[2] || 19091);
const HOST = process.env.HOST || '127.0.0.1';
const KEY_FILE = process.env.PHX_VERIFIER_KEY_FILE;
const STATE_FILE = process.env.PHX_VERIFIER_SIGNER_STATE;
const BATCH_MS = Math.max(0, Number(process.env.PHX_SIGNER_BATCH_MS || '20'));
const PRUNE_KEEP = Math.max(200, Number(process.env.PHX_SIGNER_PRUNE_KEEP || '2000'));
if (!KEY_FILE || !STATE_FILE) { console.error('need PHX_VERIFIER_KEY_FILE and PHX_VERIFIER_SIGNER_STATE'); process.exit(1); }

function hexToBuf(h) { const s = String(h || '').trim().toLowerCase(); if (!/^[0-9a-f]*$/.test(s) || s.length % 2 !== 0) throw new Error('bad hex'); return Buffer.from(s, 'hex'); }
function bufToHex(b) { return Buffer.from(b).toString('hex'); }
function sha256d(...parts) { const h1 = crypto.createHash('sha256'); for (const p of parts) h1.update(p); const d1 = h1.digest(); const h2 = crypto.createHash('sha256'); h2.update(d1); return h2.digest(); }
function keyFromSecretHex(secretHex) {
  const raw = hexToBuf(secretHex); let seed = raw.length === 32 ? raw : raw.subarray(0, 32);
  if (raw.length !== 32 && raw.length !== 64) throw new Error('bad key len');
  const pk = crypto.createPublicKey({ key: Buffer.concat([Buffer.from('302e020100300506032b657004220420', 'hex'), seed]), format: 'der', type: 'pkcs8' });
  const pub = pk.export({ format: 'der', type: 'spki' }).subarray(-32);
  if (raw.length === 64 && !raw.subarray(32).equals(pub)) throw new Error('secret hex pubkey mismatch');
  const priv = crypto.createPrivateKey({ key: Buffer.concat([Buffer.from('302e020100300506032b657004220420', 'hex'), seed]), format: 'der', type: 'pkcs8' });
  return { pubHex: bufToHex(pub), priv };
}
function u64le(n) { const b = Buffer.alloc(8); b.writeBigUInt64LE(BigInt(n)); return b; }
function u32le(n) { const b = Buffer.alloc(4); b.writeUInt32LE(Number(n) >>> 0); return b; }
function encStr(s) { const b = Buffer.from(String(s), 'utf8'); return Buffer.concat([u64le(b.length), b]); }
function signingMessage(req) {
  const wcr = req.worker_contribution_root ? hexToBuf(req.worker_contribution_root) : Buffer.alloc(32, 0);
  if (wcr.length !== 32) throw new Error('bad worker_contribution_root length');
  return Buffer.concat([encStr('PHXATT1'), encStr(String(req.network)), encStr('v1'), encStr('block_commitment'), u32le(req.height), hexToBuf(req.prev_hash), hexToBuf(req.merkle_noncoinbase_root), encStr(String(req.pool_id || '')), encStr(String(req.pool_reward_address)), u64le(req.slot_id || 0), u64le(req.attested_weight || 0), u64le(req.epoch || 0), encStr(String(req.certificate_hash_hex || '')), encStr(String(req.evidence_hash_hex || '')), encStr(String(req.snapshot_id_hex || '')), wcr, u32le(req.bits)]);
}

function loadState(statePath) {
  // supports legacy JSON {signed_heights:{}} and append-only JSONL
  try {
    const txt = fs.readFileSync(statePath, 'utf8');
    if (!txt.trim()) return {signed_heights:{}};
    if (txt.trim().startsWith('{')) {
      const j = JSON.parse(txt);
      return {signed_heights: j.signed_heights || {}};
    }
    // JSONL: each line {"height":..,"binding":..,"signature_hex":..,"prev_hash":..,"network":..,"ts":..}
    const st = {signed_heights:{}};
    for (const line of txt.split('\n')) {
      const l=line.trim(); if(!l) continue;
      try { const r=JSON.parse(l); if(r && r.height!==undefined) st.signed_heights[String(r.height)] = r; } catch (_) {}
    }
    return st;
  } catch (_) { return {signed_heights:{}}; }
}

let dirSynced = false;
function ensureDir(dir){ fs.mkdirSync(dir,{recursive:true}); if(!dirSynced){ try{ const dfd=fs.openSync(dir,'r'); try{fs.fsyncSync(dfd);}finally{fs.closeSync(dfd);} dirSynced=true; }catch(_){} } }

// append-only: append JSONL lines then fsync once for the whole batch
function appendEntries(statePath, entries) {
  const dir = path.dirname(statePath); ensureDir(dir);
  const data = entries.map(e=>JSON.stringify(e)).join('\n') + '\n';
  const fd = fs.openSync(statePath, 'a');
  try { fs.writeFileSync(fd, data, 'utf8'); fs.fsyncSync(fd); } finally { fs.closeSync(fd); }
}

function compactIfNeeded(statePath, state) {
  const keys = Object.keys(state.signed_heights||{});
  if (keys.length <= PRUNE_KEEP + 500) return;
  keys.sort((a,b)=>Number(a)-Number(b));
  const keep = new Set(keys.slice(-PRUNE_KEEP));
  const pruned = {};
  for (const k of keys) if (keep.has(k)) pruned[k] = state.signed_heights[k];
  state.signed_heights = pruned;
  // rewrite compacted file atomically (still fsynced)
  const dir = path.dirname(statePath); ensureDir(dir);
  const tmp = statePath + '.tmp.' + process.pid;
  const fd = fs.openSync(tmp,'w');
  try { for (const k of Object.keys(state.signed_heights).sort((a,b)=>Number(a)-Number(b))) { fs.writeFileSync(fd, JSON.stringify(state.signed_heights[k])+'\n', 'utf8'); } fs.fsyncSync(fd); } finally { fs.closeSync(fd); }
  fs.renameSync(tmp, statePath);
}

const secretHex = fs.readFileSync(KEY_FILE, 'utf8').trim();
const KEY = keyFromSecretHex(secretHex);
let STATE = loadState(STATE_FILE);
STATE.signed_heights = STATE.signed_heights || {};

// group commit queue
const pending = []; // {req, resolve}
let flushScheduled = false;
function scheduleFlush(){ if(flushScheduled) return; flushScheduled=true; setTimeout(flush, BATCH_MS); }

function flush(){
  flushScheduled=false;
  if(!pending.length) return;
  const batch = pending.splice(0,pending.length);
  const newEntries = [];
  const results = [];
  for (const item of batch) {
    try {
      const req=item.req;
      const heightKey = String(req.height);
      const msg = signingMessage(req);
      const binding = sha256d(msg).toString('hex');
      const prev = STATE.signed_heights[heightKey];
      if (prev) {
        if (prev.binding !== binding) {
          const evidencePath = (process.env.PHX_VERIFIER_EVIDENCE_DIR || path.join(path.dirname(STATE_FILE), 'double-sign-evidence'));
          fs.mkdirSync(evidencePath, { recursive: true });
          const ev = { ts: new Date().toISOString(), height: req.height, verifier_pubkey: KEY.pubHex, existing: prev, requested_binding: binding, request: req };
          try { fs.writeFileSync(path.join(evidencePath, `height-${req.height}-${Date.now()}.json`), JSON.stringify(ev)); } catch(_){ }
          results.push({item, status:200, body:{ok:false, error:'double_sign_refused', height:req.height, verifier_pubkey:KEY.pubHex, existing:prev}});
        } else {
          results.push({item, status:200, body:{ok:true, verifier_pubkey:KEY.pubHex, signature_hex:prev.signature_hex, height:req.height, block_hash_binding:binding, idempotent:true}});
        }
        continue;
      }
      const sig = crypto.sign(null, msg, KEY.priv);
      const signatureHex = bufToHex(sig);
      const entry = { height:req.height, binding, signature_hex: signatureHex, prev_hash: req.prev_hash, network: req.network, ts: new Date().toISOString() };
      STATE.signed_heights[heightKey] = entry;
      newEntries.push(entry);
      results.push({item, status:200, body:{ok:true, verifier_pubkey:KEY.pubHex, signature_hex:signatureHex, height:req.height, block_hash_binding:binding}});
    } catch(e) {
      results.push({item, status:500, body:{ok:false,error:String(e.message||e)}});
    }
  }
  // SAFETY: persist new signatures before returning them
  try {
    if (newEntries.length) appendEntries(STATE_FILE, newEntries);
    compactIfNeeded(STATE_FILE, STATE);
  } catch(e) {
    // if persistence fails, do NOT return signatures as ok
    for (const r of results) { if (r.body && r.body.ok && !r.body.idempotent && r.body.signature_hex) { r.status=500; r.body={ok:false,error:'persist_failed:'+String(e.message||e)}; } }
  }
  for (const r of results) r.item.resolve({status:r.status, body:r.body});
}

function signReqAsync(req){
  return new Promise((resolve)=>{ pending.push({req, resolve}); scheduleFlush(); });
}

const server = http.createServer((req, res) => {
  if (req.method !== 'POST' || req.url !== '/sign') { res.writeHead(404); return res.end('not found'); }
  let body = '';
  req.on('data', d => { body += d; if (body.length > 1024*1024) req.destroy(); });
  req.on('end', async () => {
    try {
      const r = await signReqAsync(JSON.parse(body));
      res.writeHead(r.status, {'content-type':'application/json'});
      res.end(JSON.stringify(r.body));
    } catch (e) {
      res.writeHead(500, {'content-type':'application/json'});
      res.end(JSON.stringify({ok:false,error:String(e.message||e)}));
    }
  });
});
server.listen(PORT, HOST, () => console.log(`signer-http-v3 listening ${HOST}:${PORT} key=${KEY_FILE} state=${STATE_FILE} batch_ms=${BATCH_MS}`));
