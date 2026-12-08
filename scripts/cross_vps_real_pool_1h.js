#!/usr/bin/env node
/**
 * Cross-VPS-local 1-hour real-pool-path runner (regtest).
 * Flow: pool snapshot P_live -> getpooltemplate -> sign via VPS signers (HTTP tunnel)
 * -> build PHXATT1+coinbase -> submitblock to node A (VPS). Node B syncs via P2P.
 * No generatetoaddress. No node-side signing.
 */
const crypto=require('crypto');
const fs=require('fs');
const {execSync,spawnSync}=require('child_process');

function hx(h){h=String(h||'').trim().toLowerCase(); if(h.startsWith('0x'))h=h.slice(2); if(h.length%2===1)h='0'+h; if(!/^[0-9a-f]*$/.test(h))throw new Error('bad hex:'+String(h).slice(0,30)); return Buffer.from(h,'hex');}
function bh(b){return Buffer.from(b).toString('hex');}
function sha256(b){return crypto.createHash('sha256').update(b).digest();}
function sha256d(b){return sha256(sha256(b));}
function u8(n){return Buffer.from([n&0xff]);}
function u32(n){const b=Buffer.alloc(4);b.writeUInt32LE(n>>>0);return b;}
function u64(n){const b=Buffer.alloc(8);b.writeBigUInt64LE(BigInt.asUintN(64,BigInt(n)));return b;}
function wbytes(buf){buf=Buffer.from(buf);return Buffer.concat([u64(buf.length),buf]);}
function cat(a){return Buffer.concat(a);}
function serTx(tx){const p=[u32(tx.version),u8(tx.kind),u32(tx.inputs.length)];for(const i of tx.inputs){p.push(wbytes(i.prev_txid),u32(i.prev_vout),wbytes(i.script_sig),u32(i.sequence));}p.push(u32(tx.outputs.length));for(const o of tx.outputs){p.push(u64(o.amount),wbytes(o.script_pubkey));}p.push(u32(tx.locktime||0));return cat(p);}
function txid(tx){return sha256d(serTx(tx));}
function merkleRoot(ids){if(!ids.length) return Buffer.alloc(32,0); let l=ids.map(x=>Buffer.from(x)); while(l.length>1){if(l.length%2===1)l.push(Buffer.from(l[l.length-1])); const n=[]; for(let i=0;i<l.length;i+=2)n.push(sha256d(Buffer.concat([l[i],l[i+1]]))); l=n;} return l[0];}
function serHeader(h){return cat([u32(h.version),wbytes(h.prev_hash),wbytes(h.merkle_root),u64(h.timestamp),u32(h.height),u32(h.nonce),u32(h.bits)]);} 
function serBlock(b){const hb=serHeader(b.header); const p=[wbytes(hb),u32(b.txs.length)]; for(const t of b.txs) p.push(wbytes(serTx(t))); return cat(p);} 
function blockHash(h){return sha256d(serHeader(h));}
function keyFromSeed(seedHex){const seed=hx(String(seedHex).padStart(64,'0')); const priv=crypto.createPrivateKey({key:Buffer.concat([Buffer.from('302e020100300506032b657004220420','hex'),seed]),format:'der',type:'pkcs8'}); const pub=crypto.createPublicKey(priv).export({format:'der',type:'spki'}).subarray(-32); return {priv,pub,pubHex:bh(pub),seed};}
function signMsg(msg,key){return Buffer.from(crypto.sign(null,Buffer.from(msg),key.priv));}
function p2pkScript(pub){const h=sha256(pub); return Buffer.concat([Buffer.from([0x01,0x20]),h]);}
function sighashV1(tx,inputIndex,scriptPubKey){const tmp={version:tx.version,kind:tx.kind,inputs:tx.inputs.map(i=>({prev_txid:Buffer.from(i.prev_txid),prev_vout:i.prev_vout,script_sig:Buffer.alloc(0),sequence:i.sequence})),outputs:tx.outputs.map(o=>({amount:o.amount,script_pubkey:Buffer.from(o.script_pubkey)})),locktime:tx.locktime||0}; if(inputIndex<tmp.inputs.length) tmp.inputs[inputIndex].script_sig=Buffer.from(scriptPubKey); const bytes=serTx(tmp); const domain=Buffer.from('PHX/sighash/v1','utf8'); return sha256d(Buffer.concat([domain,bytes]));}
function signInput(tx,inputIndex,scriptPubKey,key){const sh=sighashV1(tx,inputIndex,scriptPubKey); const sig=signMsg(sh,key); tx.inputs[inputIndex].script_sig=Buffer.concat([sig,key.pub]);}
function appendU64LE(o,v){const b=Buffer.alloc(8);b.writeBigUInt64LE(BigInt.asUintN(64,BigInt(v)));o.push(b);} 
function appendU32LE(o,v){const b=Buffer.alloc(4);b.writeUInt32LE(v>>>0);o.push(b);} 
function appendStr(o,s){const b=Buffer.from(String(s),'utf8');appendU64LE(o,b.length);o.push(b);} 
function signingMessage(c,bits){const o=[]; appendStr(o,'PHXATT1'); appendStr(o,c.network_tag); appendStr(o,'v1'); appendStr(o,'block_commitment'); appendU32LE(o,c.height); o.push(Buffer.from(c.prev_hash)); o.push(Buffer.from(c.merkle_noncoinbase_root)); appendStr(o,c.pool_id); appendStr(o,c.pool_reward_address); appendU64LE(o,c.slot_id); appendU64LE(o,c.attested_weight); appendU64LE(o,c.epoch); appendStr(o,c.certificate_hash_hex); appendStr(o,c.evidence_hash_hex); appendStr(o,c.snapshot_id_hex); o.push(Buffer.from(c.worker_contribution_root)); appendU32LE(o,bits); return cat(o);} 
function commitmentScriptSig(c){let s='PHXATT1|'+c.network_tag+'|'+c.height+'|'+bh(c.prev_hash)+'|'+bh(c.merkle_noncoinbase_root)+'|'+c.pool_id+'|'+c.pool_reward_address+'|'+c.slot_id+'|'+c.attested_weight+'|'+c.active_miners+'|'+c.epoch+'|'+c.certificate_hash_hex+'|'+c.evidence_hash_hex+'|'+c.snapshot_id_hex+'|'+bh(c.worker_contribution_root); s+='|'+c.signatures.length; for(const sig of c.signatures) s+='|'+sig.pub+':'+sig.sig; return Buffer.from(s,'utf8');}

// bech32/bech32m decode (minimal) for p2wpkh/p2tr addresses
const CHARSET='qpzry9x8gf2tvdw0s3jn54khce6mua7l';
function bech32Polymod(values){const GEN=[0x3b6a57b2,0x26508e6d,0x1ea119fa,0x3d4233dd,0x2a1462b3]; let chk=1; for(const v of values){const top=chk>>>25; chk=((chk&0x1ffffff)<<5)^v; for(let i=0;i<5;i++) if((top>>>i)&1) chk^=GEN[i];} return chk;}
function bech32HrpExpand(hrp){const ret=[]; for(let i=0;i<hrp.length;i++) ret.push(hrp.charCodeAt(i)>>>5); ret.push(0); for(let i=0;i<hrp.length;i++) ret.push(hrp.charCodeAt(i)&31); return ret;}
function bech32VerifyChecksum(hrp,data,enc){const c=bech32Polymod(bech32HrpExpand(hrp).concat(data)); return enc==='bech32m'?c===0x2bc830a3:c===1;}
function bech32Decode(addr){addr=addr.toLowerCase(); const pos=addr.lastIndexOf('1'); if(pos<1) throw new Error('bech32'); const hrp=addr.slice(0,pos); const data=[]; for(let i=pos+1;i<addr.length;i++){const v=CHARSET.indexOf(addr[i]); if(v<0) throw new Error('bech32 char'); data.push(v);} const enc=bech32VerifyChecksum(hrp,data,'bech32m')?'bech32m':(bech32VerifyChecksum(hrp,data,'bech32')?'bech32':null); if(!enc) throw new Error('bech32 checksum'); return {hrp,data:data.slice(0,-6),enc};}
function convertBits(data,from,to,pad){let acc=0,bits=0; const ret=[]; const maxv=(1<<to)-1; for(const v of data){if(v<0||(v>>from)) return null; acc=(acc<<from)|v; bits+=from; while(bits>=to){bits-=to; ret.push((acc>>bits)&maxv);} } if(pad){ if(bits>0) ret.push((acc<<(to-bits))&maxv);} else if(bits>=from||((acc<<(to-bits))&maxv)) return null; return Buffer.from(ret);}
function spkForAddr(addr,expectedHrp){
  // Node's script_pubkey_for_address: decode payload (32-byte pubkey), return OP_1 PUSH32 sha256(pubkey)
  const dec=bech32Decode(addr);
  if(dec.hrp!==expectedHrp) throw new Error('hrp mismatch '+dec.hrp+'!='+expectedHrp);
  const witver=dec.data[0];
  const prog=convertBits(dec.data.slice(1),5,8,false);
  if(!prog || prog.length!==32) throw new Error('unsupported address payload');
  if(witver!==0) throw new Error('unsupported witness version '+witver);
  const h=sha256(prog);
  return Buffer.concat([Buffer.from([0x01,0x20]),h]);
}

async function rpc(url,token,method,params){const body=JSON.stringify({jsonrpc:'1.0',id:'r',method,params:params||{},token}); const r=await fetch(url,{method:'POST',headers:{'content-type':'application/json'},body}); const j=await r.json(); if(j.error) throw new Error(method+': '+JSON.stringify(j.error)); return j.result;}
async function rpcRaw(url,token,method,params){const body=JSON.stringify({jsonrpc:'1.0',id:'r',method,params:params||{},token}); const r=await fetch(url,{method:'POST',headers:{'content-type':'application/json'},body}); return await r.json();}
function arg(name,def){const i=process.argv.indexOf('--'+name); return i>=0?process.argv[i+1]:def;}
function sleep(ms){return new Promise(r=>setTimeout(r,ms));}
function now(){return Date.now();}
function iso(){return new Date().toISOString();}

async function postJson(url,body,timeoutMs=4000){const ctrl=new AbortController(); const t=setTimeout(()=>ctrl.abort(),timeoutMs); try{ const r=await fetch(url,{method:'POST',headers:{'content-type':'application/json'},body:JSON.stringify(body),signal:ctrl.signal}); const txt=await r.text(); try{return JSON.parse(txt);}catch(_){return {ok:false,error:'bad json',raw:txt.slice(0,200)};} } finally{clearTimeout(t);} }
async function getJson(url,timeoutMs=4000){const ctrl=new AbortController(); const t=setTimeout(()=>ctrl.abort(),timeoutMs); try{ const r=await fetch(url,{signal:ctrl.signal}); return await r.json(); } finally{clearTimeout(t);} }

function percentile(arr,p){ if(!arr.length) return 0; const s=[...arr].sort((a,b)=>a-b); const i=Math.min(s.length-1, Math.floor(p*(s.length-1))); return s[i]; }
function avg(arr){ return arr.length?arr.reduce((a,b)=>a+b,0)/arr.length:0; }

async function signViaHttp(endpoint, req, timeoutMs){
  const t0=now();
  try{
    const r=await postJson(endpoint, req, timeoutMs);
    return {ok:!!r.ok, r, ms: now()-t0, endpoint};
  }catch(e){
    return {ok:false, error:String(e.message||e), ms: now()-t0, endpoint};
  }
}

async function registerEvidence(poolApi, adminToken, payload){
  const headers={'content-type':'application/json'}; if(adminToken) headers['x-admin-token']=adminToken;
  const r=await fetch(poolApi.replace(/\/$/,'') + '/api/admin/local/block-evidence',{method:'POST',headers,body:JSON.stringify(payload)});
  const txt=await r.text(); try{return JSON.parse(txt);}catch(_){return {ok:false,error:'bad json',raw:txt.slice(0,200)};}
}

async function getSnapshot(poolApi, poolId){
  // real pool path: read P_live snapshot from poi-pool
  try{
    const s=await getJson(poolApi.replace(/\/$/,'') + '/api/poi/power/snapshot', 5000);
    if(s && s.ok) return {ok:true, snapshot:s};
  }catch(_){ }
  // fallback: compute from /api/poi/power
  try{
    const p=await getJson(poolApi.replace(/\/$/,'') + '/api/poi/power', 5000);
    const total = Number(p.total_p_live || 0);
    const attestedWeight = Math.floor(total * 1000);
    return {ok:true, snapshot:{ok:true, pool_id:poolId, attested_weight:attestedWeight, total_p_live:total, worker_contribution_root:'0'.repeat(64), leaves:[], leaves_count:0, fallback:true}};
  }catch(e){
    return {ok:false, error:String(e.message||e)};
  }
}

async function main(){
  const rpcUrl=arg('rpc','http://127.0.0.1:19840');
  const rpcToken=arg('token','');
  const nodeBRpc=arg('rpc_b','http://127.0.0.1:19841');
  const nodeBToken=arg('token_b',rpcToken);
  const durationSec=Number(arg('duration_sec','3600'));
  const intervalMs=Number(arg('interval_ms','2000'));
  const outDir=arg('out_dir','/tmp/cross-vps-1h');
  const hrp=arg('hrp','rphx');
  const network=arg('network','regtest');
  const signerEndpoints=(arg('signers','http://127.0.0.1:19091/sign,http://127.0.0.1:19092/sign,http://127.0.0.1:19093/sign,http://127.0.0.1:19094/sign')).split(',').map(s=>s.trim()).filter(Boolean);
  const threshold=Number(arg('threshold','3'));
  const tunnelPidFile=arg('tunnel_pid_file','');
  const tunnelRestartCmd=arg('tunnel_restart_cmd',''); // shell command to restart tunnel
  const sshVps=arg('ssh_vps',''); // e.g. "ssh -i ... root@10.129.215.230"
  const vpsSignerPidFiles=arg('vps_signer_pid_files',''); // comma separated remote pid file paths
  const vpsSignerStartCmds=arg('vps_signer_start_cmds',''); // separated by ;;
  const adminToken=arg('admin_token','');
  const adminTokenFile=arg('admin_token_file','');
  const pools=[
    {id:arg('pool1_id','pool-vps-1'), reward:arg('pool1_reward',''), api:arg('pool1_api','http://127.0.0.1:18081'), seed:arg('pool1_seed','a1'), enabled:true, registerDone:false, firstCoinbaseTxid:null, firstCoinbaseAmount:0n, blocks:0},
    {id:arg('pool2_id','pool-vps-2'), reward:arg('pool2_reward',''), api:arg('pool2_api','http://127.0.0.1:18082'), seed:arg('pool2_seed','a2'), enabled:true, registerDone:false, firstCoinbaseTxid:null, firstCoinbaseAmount:0n, blocks:0},
  ];
  for(const p of pools){ if(!p.reward) throw new Error('missing reward for '+p.id); p.rewardSpk=spkForAddr(p.reward,hrp); p.key=keyFromSeed(p.seed); p.keySpk=p2pkScript(p.key.pub); p.firstCoinbaseHeight=0; }
  let adminTok = adminToken;
  if(!adminTok && adminTokenFile){ try{ adminTok=fs.readFileSync(adminTokenFile,'utf8').trim(); }catch(_){ } }

  fs.mkdirSync(outDir,{recursive:true});
  const logPath=outDir+'/events.log';
  const summaryPath=outDir+'/summary.json';
  const log=(obj)=>{ obj.ts=iso(); fs.appendFileSync(logPath, JSON.stringify(obj)+'\n'); console.log(JSON.stringify(obj)); };

  const state={started_at:iso(), duration_sec:durationSec, interval_ms:intervalMs, ok:false, blocks_accepted:0, blocks_rejected:0, blocks_by_pool:{}, orphan_count:0, errors:[], perturbations:[], signer_latency:{}, last_heights:{a:0,b:0}, last_tips:{a:'',b:''}};
  for(const p of pools) state.blocks_by_pool[p.id]=0;

  let stop=false;
  process.on('SIGTERM',()=>{ stop=true; });
  process.on('SIGINT',()=>{ stop=true; });

  // helpers
  const rpcA=(m,p)=>rpc(rpcUrl,rpcToken,m,p);
  const rpcB=(m,p)=>rpc(nodeBRpc,nodeBToken,m,p);
  const getHeight=async(url,token)=>{ const r=await rpcRaw(url,token,'getblockcount',{}); if(r.error) throw r.error; const v=r.result; return Number(typeof v==='object'?(v.block_count??v.height??0):v); };
  const getTip=async(url,token)=>{
    const r=await rpcRaw(url,token,'getbestblockhash',{});
    if(!r.error){
      const v=r.result;
      const h=String(typeof v==='object'&&v!==null?(v.hash??v.bestblockhash??v.blockhash??''): (v??''));
      if(h && h!=='undefined' && h!=='null') return h;
    }
    // fallback: getblockhash at height
    const h=await getHeight(url,token);
    const r2=await rpcRaw(url,token,'getblockhash',{height:h});
    if(r2.error) throw r2.error;
    const v2=r2.result;
    return String(typeof v2==='object'&&v2!==null?(v2.blockhash??v2.hash??''):(v2??''));
  };
  const ssh=(cmd)=>{ const full = (!sshVps || sshVps==='local') ? cmd : (sshVps+' '+JSON.stringify(cmd)); const r=spawnSync('bash',['-lc', full],{encoding:'utf8',timeout:15000}); return {ok:r.status===0,stdout:(r.stdout||'').trim(),stderr:(r.stderr||'').trim(),status:r.status}; };

  // initial chain state
  let tipHeight=await getHeight(rpcUrl,rpcToken);
  let prevHash=hx((JSON.parse((await rpcA('getpooltemplate',{})).template_json||'{}')).previousblockhash);
  if(prevHash.length!==32) throw new Error('bad prev hash');

  const startMs=now();
  const endMs=startMs + durationSec*1000;
  let nextDue=startMs;
  let poolIdx=0;
  const intervals=[];
  let lastAcceptedMs=null;
  let lastReportMs=startMs;
  let reportBuckets=[]; // per-block records since last report
  const allSignerLat={};

  // perturbation schedule
  const perts=[
    {name:'signer1_down_5m', atSec:15*60, done:false, active:false, endSec:20*60},
    {name:'signer2_down_2m', atSec:30*60, done:false, active:false, endSec:32*60},
    {name:'pool2_down_5m',   atSec:40*60, done:false, active:false, endSec:45*60},
    {name:'tunnel_down_30s', atSec:50*60, done:false, active:false, endSec:50*60+30},
  ];

  function vpsPidPath(signerIdx){ // 1-based
    const dir=arg('vps_run_dir','');
    if(!dir) return '';
    return dir+`/signer${signerIdx}.pid`;
  }
  function vpsSignerStart(signerIdx){
    const dir=arg('vps_run_dir','');
    const base='/root/phx-vps-regtest';
    const port=19090+signerIdx;
    const key=`${base}/signer${signerIdx}/key.seed.hex`;
    const st=`${dir}/signer${signerIdx}.state.jsonl`;
    const log=`${dir}/signer${signerIdx}.log`;
    const pidf=`${dir}/signer${signerIdx}.pid`;
    return `nohup env PORT=${port} HOST=127.0.0.1 PHX_VERIFIER_KEY_FILE=${key} PHX_VERIFIER_SIGNER_STATE=${st} PHX_SIGNER_BATCH_MS=20 node ${base}/signer-http.js ${port} >> ${log} 2>&1 & echo $! > ${pidf}`;
  }
  function stopRemoteSigner(i){
    const pf=vpsPidPath(i); if(!pf) return {ok:false,error:'no pid path'};
    const r=ssh(`if [ -f ${pf} ]; then pid=$(cat ${pf}); if kill -0 $pid 2>/dev/null; then kill $pid; echo STOPPED:$pid; else echo DEAD:$pid; fi; else echo NOPID; fi`);
    log({event:'signer_stop',signer:i,...r}); return r;
  }
  function startRemoteSigner(i){
    const pf=vpsPidPath(i); if(!pf) return {ok:false,error:'no pid path'};
    // only start if not running
    const chk=ssh(`if [ -f ${pf} ]; then pid=$(cat ${pf}); if kill -0 $pid 2>/dev/null; then echo RUNNING:$pid; exit 0; fi; fi; ${vpsSignerStart(i)}; echo STARTED; sleep 0.2; cat ${pf}`);
    log({event:'signer_start',signer:i,...chk}); return chk;
  }

  function stopTunnel(){
    if(!tunnelPidFile) return {ok:false,error:'no tunnel pid file'};
    try{ const pid=fs.readFileSync(tunnelPidFile,'utf8').trim(); process.kill(Number(pid),'SIGTERM'); log({event:'tunnel_stop',pid}); return {ok:true,pid}; }
    catch(e){ log({event:'tunnel_stop_error',error:String(e.message||e)}); return {ok:false,error:String(e.message||e)}; }
  }
  function startTunnel(){
    if(!tunnelRestartCmd) return {ok:false,error:'no tunnel_restart_cmd'};
    const r=spawnSync('bash',['-lc',tunnelRestartCmd],{encoding:'utf8',timeout:20000});
    log({event:'tunnel_start',status:r.status,stdout:(r.stdout||'').trim().slice(0,200),stderr:(r.stderr||'').trim().slice(0,200)});
    return {ok:r.status===0};
  }

  async function applyPerturbations(elapsedSec){
    for(const p of perts){
      if(!p.done && !p.active && elapsedSec >= p.atSec){
        p.active=true; p.started_at=iso(); state.perturbations.push({name:p.name,action:'start',at_sec:elapsedSec,ts:iso()});
        if(p.name==='signer1_down_5m'){ stopRemoteSigner(1); }
        if(p.name==='signer2_down_2m'){ stopRemoteSigner(1); stopRemoteSigner(2); }
        if(p.name==='pool2_down_5m'){ pools[1].enabled=false; log({event:'pool_disabled',pool:pools[1].id}); const cmd=arg('pool2_stop_cmd',''); if(cmd){ const r=spawnSync('bash',['-lc',cmd],{encoding:'utf8',timeout:15000}); log({event:'pool2_stop_cmd',status:r.status,stdout:(r.stdout||'').trim().slice(0,200)}); } }
        if(p.name==='tunnel_down_30s'){ const cmd=arg('tunnel_stop_cmd',''); if(cmd){ const r=spawnSync('bash',['-lc',cmd],{encoding:'utf8',timeout:15000}); log({event:'tunnel_stop_cmd',status:r.status,stdout:(r.stdout||'').trim().slice(0,200)}); } else { stopTunnel(); } }
        log({event:'perturbation_start',name:p.name,elapsed_sec:elapsedSec});
      }
      if(p.active && elapsedSec >= p.endSec){
        p.active=false; p.done=true; p.ended_at=iso(); state.perturbations.push({name:p.name,action:'end',at_sec:elapsedSec,ts:iso()});
        if(p.name==='signer1_down_5m'){ startRemoteSigner(1); }
        if(p.name==='signer2_down_2m'){ startRemoteSigner(1); startRemoteSigner(2); }
        if(p.name==='pool2_down_5m'){ const cmd=arg('pool2_start_cmd',''); if(cmd){ const r=spawnSync('bash',['-lc',cmd],{encoding:'utf8',timeout:20000}); log({event:'pool2_start_cmd',status:r.status,stdout:(r.stdout||'').trim().slice(0,200)}); } pools[1].enabled=true; log({event:'pool_enabled',pool:pools[1].id}); }
        if(p.name==='tunnel_down_30s'){ const cmd=arg('tunnel_start_cmd',''); if(cmd){ const r=spawnSync('bash',['-lc',cmd],{encoding:'utf8',timeout:20000}); log({event:'tunnel_start_cmd',status:r.status,stdout:(r.stdout||'').trim().slice(0,200)}); } else { startTunnel(); } await sleep(2000); }
        log({event:'perturbation_end',name:p.name,elapsed_sec:elapsedSec});
      }
    }
  }

  async function produceOne(pool){
    const t0=now();
    // 1. read P_live snapshot from real pool API
    const snapRes = await getSnapshot(pool.api, pool.id);
    if(!snapRes.ok) throw new Error('snapshot_failed:'+snapRes.error);
    const snap = snapRes.snapshot;
    const attestedWeight = Number(snap.attested_weight || Math.floor(Number(snap.total_p_live||0)*1000) || 0);
    const wcrHex = String(snap.worker_contribution_root || '0'.repeat(64)).padStart(64,'0');

    // 2. getpooltemplate from node A (VPS)
    const tmplR = await rpcA('getpooltemplate',{});
    const tmpl = JSON.parse(tmplR.template_json || '{}');
    const height = Number(tmpl.height || (tipHeight+1));
    const prev = hx(tmpl.previousblockhash);
    const bits = (typeof tmpl.bits_u32 === 'number') ? tmpl.bits_u32 : parseInt(String(tmpl.bits||'207fffff').replace(/^0x/,''),16);
    const merkleNonCoinbase = hx(tmpl.merkle_noncoinbase_root || '0'.repeat(64));
    const tTemplate = now();

    // 3. build optional self-register tx FIRST (so noncb root is known before signing)
    const COINBASE_MATURITY=100;
    const extraTxs=[];
    if(!pool.registerDone && pool.firstCoinbaseTxid && pool.firstCoinbaseHeight>0 && height >= pool.firstCoinbaseHeight + COINBASE_MATURITY){
      const regTx={version:1,kind:0,inputs:[{prev_txid:Buffer.from(pool.firstCoinbaseTxid),prev_vout:0,script_sig:Buffer.alloc(0),sequence:0xFFFFFFFF}],outputs:[],locktime:0};
      const payload=`PHXPOOL1|register|${pool.id}|${pool.reward}|||0|1|pool|`;
      regTx.outputs.push({amount:1n,script_pubkey:Buffer.concat([Buffer.from([0x6a]),Buffer.from(payload,'utf8')])});
      const fee=1000n;
      const change=pool.firstCoinbaseAmount - fee - 1n;
      if(change < 0n) throw new Error('insufficient coinbase for register');
      regTx.outputs.push({amount:change,script_pubkey:pool.keySpk});
      signInput(regTx,0,pool.rewardSpk,pool.key);
      extraTxs.push(regTx);
    }
    const actualNoncb = merkleRoot(extraTxs.map(t=>txid(t)));

    // 4. build commitment request (with actual noncb root)
    const c={
      network_tag:network,
      height,
      prev_hash:prev,
      merkle_noncoinbase_root:actualNoncb,
      pool_id:pool.id,
      pool_reward_address:pool.reward,
      slot_id:height,
      attested_weight:attestedWeight,
      active_miners:4,
      epoch:0,
      certificate_hash_hex:'0'.repeat(64),
      evidence_hash_hex:'0'.repeat(64),
      snapshot_id_hex:'0'.repeat(64),
      worker_contribution_root:hx(wcrHex),
      signatures:[]
    };
    const req={
      network:network,
      height,
      prev_hash:bh(prev),
      merkle_noncoinbase_root:bh(actualNoncb),
      pool_id:pool.id,
      pool_reward_address:pool.reward,
      slot_id:height,
      attested_weight:attestedWeight,
      epoch:0,
      certificate_hash_hex:'0'.repeat(64),
      evidence_hash_hex:'0'.repeat(64),
      snapshot_id_hex:'0'.repeat(64),
      worker_contribution_root:wcrHex,
      bits
    };

    // 5. ask committee signers (VPS via tunnel) - parallel
    const signResults = await Promise.all(signerEndpoints.map((ep,i)=>signViaHttp(ep, req, 6000).then(sr=>({i:i+1,ep,sr}))));
    const perSigner=[];
    for(const {i,ep,sr} of signResults){
      perSigner.push({i,ms:sr.ms,ok:sr.ok,error:sr.error||(sr.r&&sr.r.error)||undefined});
      if(sr.ok && sr.r && sr.r.signature_hex && sr.r.verifier_pubkey){
        c.signatures.push({pub:String(sr.r.verifier_pubkey).toLowerCase(), sig:String(sr.r.signature_hex).toLowerCase()});
      }
    }
    const tSigned=now();
    if(c.signatures.length < threshold){
      return {ok:false,stage:'sign',height,error:`quorum_not_met ${c.signatures.length}/${threshold}`,perSigner,snapshot:{total_p_live:snap.total_p_live,attested_weight:attestedWeight,wcr:wcrHex,leaves_count:snap.leaves_count}};
    }
    const finalC=c; const finalPerSigner=perSigner; const finalTSigned=tSigned;
    const commitment=commitmentScriptSig(finalC);
    const coin={version:1,kind:1,inputs:[{prev_txid:Buffer.alloc(32,0),prev_vout:0xFFFFFFFF,script_sig:commitment,sequence:0xFFFFFFFF}],outputs:[],locktime:0};
    const subsidy=BigInt(tmpl.coinbasevalue||0);
    const verifierShare=BigInt(tmpl.verifier_reward_atoms||0);
    const minerShare=BigInt(tmpl.contributor_reward_atoms|| (subsidy-verifierShare));
    coin.outputs.push({amount:minerShare,script_pubkey:pool.rewardSpk});
    if(!tmpl.verifier_payout_to_incentive_pool){
      const vspk=spkForAddr(String(tmpl.verifier_payout_address||pool.reward),hrp);
      coin.outputs.push({amount:verifierShare + BigInt(tmpl.incentive_pool_release_atoms||0),script_pubkey:vspk});
    }
    const allTxs=[coin,...extraTxs];
    const mr=merkleRoot(allTxs.map(t=>txid(t)));
    const header={version:1,prev_hash:prev,merkle_root:mr,timestamp:BigInt(Math.floor(Date.now()/1000)),height,nonce:0,bits};
    const block={header,txs:allTxs};
    const raw=serBlock(block);
    const tAssembled=now();

    // 6. submitblock to node A (VPS)
    const submitRes = await rpcRaw(rpcUrl,rpcToken,'submitblock',{hex:bh(raw)});
    const tSubmitA=now();
    if(submitRes.error || (submitRes.result && submitRes.result.status==='rejected')){
      const err = submitRes.error ? JSON.stringify(submitRes.error) : JSON.stringify(submitRes.result);
      return {ok:false,stage:'submit',height,error:err,perSigner:finalPerSigner,snapshot:{total_p_live:snap.total_p_live,attested_weight:attestedWeight,wcr:wcrHex,leaves_count:snap.leaves_count}};
    }

    // 7. B sync checked by periodic report (avoid tunnel RTT in block critical path)
    let bSynced=null; let bSyncMs=0;

    // update state
    prevHash=blockHash(header);
    tipHeight=height;
    pool.blocks++;
    state.blocks_by_pool[pool.id]=(state.blocks_by_pool[pool.id]||0)+1;
    if(!pool.firstCoinbaseTxid){ pool.firstCoinbaseTxid=txid(coin); pool.firstCoinbaseAmount=minerShare; pool.firstCoinbaseHeight=height; }
    if(extraTxs.length>0) pool.registerDone=true;

    const leavesArr = snap.worker_contribution_leaves || snap.leaves || [];
    return {ok:true,height,hash:bh(blockHash(header)),pool:pool.id,perSigner:finalPerSigner,template_ms:tTemplate-t0,sign_ms:finalTSigned-tTemplate,assemble_ms:tAssembled-finalTSigned,submit_a_ms:tSubmitA-tAssembled,b_sync_ms:bSyncMs,b_synced:bSynced,snapshot:{total_p_live:snap.total_p_live,attested_weight:attestedWeight,wcr:wcrHex,leaves_count:snap.leaves_count||leavesArr.length,worker_count:leavesArr.length,leaves:leavesArr},register_included:extraTxs.length>0};
  }

  async function writeSummary(extra={}){
    state.ended_at=iso();
    state.last_heights={a:state.last_heights.a,b:state.last_heights.b};
    try{
      const ha=await getHeight(rpcUrl,rpcToken).catch(()=>null);
      const hb=await getHeight(nodeBRpc,nodeBToken).catch(()=>null);
      const ta=await getTip(rpcUrl,rpcToken).catch(()=>null);
      const tb=await getTip(nodeBRpc,nodeBToken).catch(()=>null);
      state.last_heights={a:ha,b:hb};
      state.last_tips={a:ta,b:tb};
      state.tips_same = (ta && tb) ? ta===tb : null;
    }catch(_){ }
    state.interval_avg_ms = intervals.length?avg(intervals):null;
    state.interval_p50_ms = intervals.length?percentile(intervals,0.5):null;
    state.interval_p95_ms = intervals.length?percentile(intervals,0.95):null;
    state.interval_max_ms = intervals.length?Math.max(...intervals):null;
    state.interval_min_ms = intervals.length?Math.min(...intervals):null;
    state.interval_count = intervals.length;
    Object.assign(state, extra);
    fs.writeFileSync(summaryPath, JSON.stringify(state,null,2));
  }

  async function report(elapsedSec, force){
    try{
      const ha=await getHeight(rpcUrl,rpcToken).catch(()=>null);
      const hb=await getHeight(nodeBRpc,nodeBToken).catch(()=>null);
      const ta=await getTip(rpcUrl,rpcToken).catch(()=>null);
      const tb=await getTip(nodeBRpc,nodeBToken).catch(()=>null);
      state.last_heights={a:ha,b:hb}; state.last_tips={a:ta,b:tb};
      const b = reportBuckets;
      const ints=b.filter(x=>typeof x.interval_ms==='number').map(x=>x.interval_ms);
      const signerLat={};
      for(const r of b){ for(const s of (r.perSigner||[])){ const k='s'+s.i; signerLat[k]=signerLat[k]||[]; if(typeof s.ms==='number') signerLat[k].push(s.ms); } }
      const signerAvg={}; for(const k of Object.keys(signerLat)) signerAvg[k]={avg_ms:avg(signerLat[k]),max_ms:Math.max(...signerLat[k]),count:signerLat[k].length};
      const snap=b.filter(x=>x.snapshot).slice(-1)[0]?.snapshot || null;
      const rep={
        event:'report', elapsed_sec:Math.floor(elapsedSec), height_a:ha, height_b:hb, tip_a:ta, tip_b:tb, tips_same: (ta&&tb)?ta===tb:null,
        blocks_accepted:state.blocks_accepted, blocks_rejected:state.blocks_rejected,
        blocks_by_pool:{...state.blocks_by_pool},
        interval_avg_ms: ints.length?avg(ints):null, interval_p95_ms: ints.length?percentile(ints,0.95):null, interval_max_ms: ints.length?Math.max(...ints):null,
        signer_latency_ms: signerAvg,
        total_p_live: snap? snap.total_p_live : null,
        last_attested_weight: snap? snap.attested_weight : null,
        last_wcr: snap? snap.wcr : null,
        errors_since_last: b.filter(x=>!x.ok).length,
      };
      log(rep);
      reportBuckets=[];
      lastReportMs=now();
      await writeSummary();
    }catch(e){
      log({event:'report_error',error:String(e.message||e)});
    }
  }

  log({event:'start',rpc:rpcUrl,node_b:nodeBRpc,duration_sec:durationSec,interval_ms:intervalMs,pools:pools.map(p=>({id:p.id,reward:p.reward,api:p.api})),signers:signerEndpoints,threshold});

  try{
    while(!stop && now() < endMs){
      const loopStart=now();
      const elapsedSec=(loopStart-startMs)/1000;
      await applyPerturbations(elapsedSec);

      // pick pool (alternate; if disabled pick other; if both disabled skip)
      let pool=null;
      let pickedIdx=-1;
      for(let k=0;k<pools.length;k++){
        const idx=(poolIdx+k)%pools.length;
        const cand=pools[idx];
        if(cand.enabled){ pool=cand; pickedIdx=idx; break; }
      }
      if(!pool){
        log({event:'no_pool_enabled',elapsed_sec:Math.floor(elapsedSec)});
        await sleep(intervalMs);
        continue;
      }

      let rec;
      try{
        rec = await produceOne(pool);
      }catch(e){
        rec={ok:false,stage:'exception',error:String(e.message||e),pool:pool.id};
      }
      const acceptedAt=now();
      if(rec.ok){
        const interval = lastAcceptedMs? (acceptedAt-lastAcceptedMs) : intervalMs;
        rec.interval_ms = interval;
        intervals.push(interval);
        lastAcceptedMs=acceptedAt;
        state.blocks_accepted++;
        poolIdx = (pickedIdx+1)%pools.length; // alternate only after accepted
        // register evidence to pool (best-effort) so /api/poi/block/<hash>/contributions works
        let evidenceRes=null;
        try{
          evidenceRes = await registerEvidence(pool.api, adminTok, {height:rec.height, hash:rec.hash, coin_id:0, workers:(rec.snapshot?.leaves||[]), pool_reward_address:pool.reward, signer_count:(rec.perSigner||[]).filter(x=>x.ok).length, commitment_raw:null});
        }catch(e){ evidenceRes={ok:false,error:String(e.message||e)}; }
        if(evidenceRes && evidenceRes.ok){ /* good */ } else { state.errors.push({ts:iso(),pool:pool.id,stage:'evidence',error:String(evidenceRes&&(evidenceRes.error||evidenceRes.raw)||'unknown').slice(0,200)}); if(state.errors.length>200) state.errors=state.errors.slice(-200); }
        log({event:'block_accepted',height:rec.height,hash:rec.hash,pool:rec.pool,interval_ms:interval,template_ms:rec.template_ms,sign_ms:rec.sign_ms,submit_a_ms:rec.submit_a_ms,b_sync_ms:rec.b_sync_ms,b_synced:rec.b_synced,attested_weight:rec.snapshot?.attested_weight,total_p_live:rec.snapshot?.total_p_live,wcr:rec.snapshot?.wcr,leaves_count:rec.snapshot?.leaves_count,register_included:rec.register_included,perSigner:rec.perSigner,evidence_ok:!!(evidenceRes&&evidenceRes.ok),evidence_root:(evidenceRes&&evidenceRes.worker_contribution_root)||null});
      } else {
        state.blocks_rejected++;
        state.errors.push({ts:iso(),pool:pool.id,stage:rec.stage,error:String(rec.error||'').slice(0,300)});
        if(state.errors.length>200) state.errors=state.errors.slice(-200);
        log({event:'block_failed',pool:pool.id,stage:rec.stage,height:rec.height,error:String(rec.error||'').slice(0,500),perSigner:rec.perSigner,snapshot:rec.snapshot});
        // refresh tip in case chain moved / stale prev
        try{ tipHeight=await getHeight(rpcUrl,rpcToken); prevHash=hx((JSON.parse((await rpcA('getpooltemplate',{})).template_json||'{}')).previousblockhash); }catch(_){ }
      }
      reportBuckets.push(rec);

      // 5-min report
      if(now() - lastReportMs >= 5*60*1000){
        await report(elapsedSec,false);
      }

      // cadence
      nextDue += intervalMs;
      const wait = nextDue - now();
      if(wait > 0) await sleep(wait);
      else if(wait < -intervalMs*5) nextDue = now(); // don't spiral
    }

    await report((now()-startMs)/1000,true);
    await writeSummary({finished_reason: stop?'stopped':'duration_complete'});
    log({event:'done',reason: stop?'stopped':'duration_complete'});
  } catch(e){
    state.fatal_error=String(e.stack||e.message||e);
    log({event:'fatal',error:state.fatal_error});
    await writeSummary({finished_reason:'fatal'});
    throw e;
  } finally {
    try{ await writeSummary(); }catch(_){ }
  }
}

main().catch(e=>{ console.error(e.stack||String(e)); process.exit(1); });
