#!/usr/bin/env node
const {spawn, spawnSync}=require('child_process');
const fs=require('fs'); const path=require('path'); const crypto=require('crypto'); const http=require('http');

function tmp(){ return fs.mkdtempSync(path.join(require('os').tmpdir(),'phx-signer-test-')); }
function sleep(ms){return new Promise(r=>setTimeout(r,ms));}
function post(port,body){return new Promise((resolve,reject)=>{const data=JSON.stringify(body); const req=http.request({hostname:'127.0.0.1',port,path:'/sign',method:'POST',headers:{'content-type':'application/json','content-length':Buffer.byteLength(data)}},res=>{let b='';res.on('data',d=>b+=d);res.on('end',()=>{try{resolve(JSON.parse(b));}catch(e){reject(new Error('bad json: '+b));}});}); req.on('error',reject); req.write(data); req.end();});}
async function waitReady(port,ms=5000){const t=Date.now(); while(Date.now()-t<ms){try{ await post(port,{});}catch(e){ if(String(e).includes('ECONNREFUSED')){ await sleep(50); continue;} return; } return; } throw new Error('not ready');}

async function main(){
  const dir=tmp();
  const key=crypto.randomBytes(32).toString('hex');
  const keyFile=path.join(dir,'key.hex'); fs.writeFileSync(keyFile,key);
  const stateFile=path.join(dir,'state.jsonl');
  const port=19190 + Math.floor(Math.random()*500);
  const signerScript=path.resolve(__dirname,'..','scripts','signer-http.js');
  // fallback to /tmp copy
  const script = fs.existsSync(signerScript) ? signerScript : '/tmp/signer-http-v3.js';
  function start(){ return spawn(process.execPath,[script,String(port)],{env:{...process.env,PORT:String(port),HOST:'127.0.0.1',PHX_VERIFIER_KEY_FILE:keyFile,PHX_VERIFIER_SIGNER_STATE:stateFile,PHX_SIGNER_BATCH_MS:'5'},stdio:['ignore','pipe','pipe']}); }

  const baseReq={network:'regtest',height:1,prev_hash:'00'.repeat(32),merkle_noncoinbase_root:'11'.repeat(32),pool_id:'pool-vps-1',pool_reward_address:'rphx1q55f7xrrlv5n4krhmkpzdw5f8j46kq98r4jk7apf5svdgkxf4g0lsq6xa6z',slot_id:1,attested_weight:1000,epoch:0,certificate_hash_hex:'0'.repeat(64),evidence_hash_hex:'0'.repeat(64),snapshot_id_hex:'0'.repeat(64),worker_contribution_root:'22'.repeat(32),bits:'207fffff'};

  let p=start(); await waitReady(port);
  const r1=await post(port,baseReq);
  if(!r1.ok) throw new Error('first sign failed: '+JSON.stringify(r1));
  const r2=await post(port,baseReq); // idempotent
  if(!r2.ok || !r2.idempotent) throw new Error('idempotent failed: '+JSON.stringify(r2));
  // kill mid-life
  p.kill('SIGKILL'); await sleep(200);
  // restart
  p=start(); await waitReady(port);
  const r3=await post(port,baseReq); // same binding after restart
  if(!r3.ok || r3.signature_hex!==r1.signature_hex) throw new Error('restart same-binding failed: '+JSON.stringify(r3));
  // different binding -> must refuse
  const bad={...baseReq, merkle_noncoinbase_root:'33'.repeat(32)};
  const r4=await post(port,bad);
  if(r4.ok || r4.error!=='double_sign_refused') throw new Error('double sign not refused: '+JSON.stringify(r4));
  p.kill('SIGKILL');
  console.log(JSON.stringify({ok:true, checks:['sign','idempotent','restart_same_binding','double_sign_refused']}));
}
main().catch(e=>{ console.error(e); process.exit(1); });
