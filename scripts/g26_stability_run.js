#!/usr/bin/env node
// G26 1-hour stability: 2 pools alternating, 4-signer committee, 2 nodes, 2s cadence.
// Logs every 5 minutes. Perturbations: min ~20 disable 1 signer 5 min; min ~40 disable 1 pool 5 min.
const crypto=require('crypto');
const fs=require('fs');
const {spawn}=require('child_process');

function arg(name,def){ const a=process.argv; const i=a.indexOf('--'+name); if(i===-1) return def; return a[i+1] ?? def; }
function argBool(name){ return process.argv.includes('--'+name); }
const rpc1=arg('rpc','http://127.0.0.1:19240');
const rpc2=arg('rpc2','http://127.0.0.1:19241');
const token=arg('token','t');
const poolIds=(arg('pool_ids','pool-g26-a,pool-g26-b')).split(',').map(s=>s.trim()).filter(Boolean);
const hrp=arg('hrp','rphx');
const network=arg('network','regtest');
const seeds=(arg('seeds','01,02,03,04')).split(',').map(s=>s.trim()).filter(Boolean);
const fundSeed=arg('fund_seed','09');
const intervalMs=Number(arg('interval_ms','2000'));
const durationS=Number(arg('duration_s','3600'));
const logJsonl=arg('log_jsonl','/tmp/g26.jsonl');
const logTxt=arg('log_txt','/tmp/g26.log');
const signerPidFile=arg('signer_pid_file',''); // pid file of one signer to perturb
const perturbSignerAtS=Number(arg('perturb_signer_at_s','1200')); // 20 min
const perturbSignerDurS=Number(arg('perturb_signer_dur_s','300'));
const perturbPoolAtS=Number(arg('perturb_pool_at_s','2400')); // 40 min
const perturbPoolDurS=Number(arg('perturb_pool_dur_s','300'));

const ALPH='qpzry9x8gf2tvdw0s3jn54khce6mua7l';
const hex2b=h=>Buffer.from(h,'hex');
function bech32Polymod(values){ const GEN=[0x3b6a57b2,0x26508e6d,0x1ea119fa,0x3d4233dd,0x2a1462b3]; let chk=1; for(const v of values){ const top=chk>>>25; chk=((chk&0x1ffffff)<<5)^v; for(let i=0;i<5;i++) if((top>>>i)&1) chk^=GEN[i]; } return chk; }
function bech32HrpExpand(hrp){ const ret=[]; for(let i=0;i<hrp.length;i++) ret.push(hrp.charCodeAt(i)>>>5); ret.push(0); for(let i=0;i<hrp.length;i++) ret.push(hrp.charCodeAt(i)&31); return ret; }
function bech32CreateChecksum(hrp,data){ const values=bech32HrpExpand(hrp).concat(data).concat([0,0,0,0,0,0]); const mod=bech32Polymod(values)^1; const ret=[]; for(let p=0;p<6;p++) ret.push((mod>>>(5*(5-p)))&31); return ret; }
function convertBits(data,from,to,pad){ let acc=0,bits=0; const ret=[]; const maxv=(1<<to)-1; for(const value of data){ if(value<0||(value>>from)!==0) return null; acc=(acc<<from)|value; bits+=from; while(bits>=to){ bits-=to; ret.push((acc>>>bits)&maxv); } } if(pad){ if(bits>0) ret.push((acc<<(to-bits))&maxv); } else if(bits>=from||((acc<<(to-bits))&maxv)) return null; return ret; }
function bech32Encode(hrp,witver,prog){ const data=[witver].concat(convertBits(Array.from(prog),8,5,true)); return hrp+'1'+data.concat(bech32CreateChecksum(hrp,data)).map(d=>ALPH[d]).join(''); }
function bech32Decode(addr){ const pos=addr.lastIndexOf('1'); const hrp=addr.slice(0,pos).toLowerCase(); const data=[]; for(let i=pos+1;i<addr.length;i++) data.push(ALPH.indexOf(addr[i].toLowerCase())); const words=data.slice(0,-6); const witver=words[0]; const prog=Buffer.from(convertBits(words.slice(1),5,8,false)); return {hrp,witver,prog}; }
function sha256(b){ return crypto.createHash('sha256').update(b).digest(); }
function dsha256(b){ return sha256(sha256(b)); }
function merkleRoot(txids){ if(txids.length===0) return Buffer.alloc(32); let layer=txids.map(h=>Buffer.from(h,'hex').reverse()); while(layer.length>1){ if(layer.length%2===1) layer.push(layer[layer.length-1]); const next=[]; for(let i=0;i<layer.length;i+=2) next.push(dsha256(Buffer.concat([layer[i],layer[i+1]]))); layer=next; } return layer[0].reverse(); }
function txid(buf){ return dsha256(buf).reverse().toString('hex'); }
function varint(n){ if(n<0xfd) return Buffer.from([n]); if(n<=0xffff){ const b=Buffer.alloc(3); b[0]=0xfd; b.writeUInt16LE(n,1); return b; } const b=Buffer.alloc(5); b[0]=0xfe; b.writeUInt32LE(n,1); return b; }
function pushData(buf){ if(buf.length<=75) return Buffer.concat([Buffer.from([buf.length]),buf]); const b=Buffer.alloc(2+buf.length); b[0]=76; b[1]=buf.length; buf.copy(b,2); return b; }
function buildCoinbase(height,payScript,rewardAtoms,extraOutputs,extraNonces=[]){
  const h=Buffer.alloc(4); h.writeUInt32LE(height,0);
  const sig=Buffer.concat([pushData(h),pushData(Buffer.from('g26','utf8')),...extraNonces.map(n=>pushData(Buffer.from(n,'hex')))]);
  const outs=[...extraOutputs];
  outs.push({amount:BigInt(rewardAtoms),script:payScript});
  const outCount=Buffer.from([outs.length]);
  const outBufs=outs.map(o=>{ const b=Buffer.alloc(8); b.writeBigUInt64LE(BigInt(o.amount)); return Buffer.concat([b,varint(o.script.length),o.script]); });
  return Buffer.concat([Buffer.from([0x02,0x00,0x00,0x00,0x01]), Buffer.alloc(32), Buffer.from('ffffffff','hex'), varint(sig.length), sig, Buffer.from('ffffffff','hex'), outCount, ...outBufs, Buffer.from([0x00,0x00,0x00,0x00])]);
}
function witprogToScript(witver,prog){ return Buffer.concat([Buffer.from([0x00+witver]),pushData(prog)]); }
function keypairFromSeedHex(seedHex){ const seed=hex2b(seedHex.padStart(64,'0')); const priv=crypto.createPrivateKey({key:Buffer.concat([Buffer.from('302e020100300506032b657004220420','hex'),seed]),format:'der',type:'pkcs8'}); const pub=crypto.createPublicKey(priv).export({format:'der',type:'spki'}).subarray(-32); return {seed,pub,priv}; }
function signHex(seedHex,msg){ const {priv}=keypairFromSeedHex(seedHex); return crypto.sign(null,msg,priv).toString('hex'); }
function msg(snapshotId,prevHash,height){
  return Buffer.concat([Buffer.from('PHX-POI-ATTEST:','utf8'), hex2b(snapshotId), hex2b(prevHash), (()=>{const b=Buffer.alloc(4); b.writeUInt32LE(height>>>0,0); return b;})()]);
}
async function rpc(url,method,params){
  const r=await fetch(url,{method:'POST',headers:{'content-type':'application/json','authorization':'Bearer '+token},body:JSON.stringify({jsonrpc:'2.0',id:1,method,params})});
  const j=await r.json();
  if(j.error) throw new Error(method+': '+(j.error.message||JSON.stringify(j.error)));
  return j.result;
}
async function getTip(url){ const c=await rpc(url,'getblockcount',{}); const count=Number(c.block_count ?? c.count ?? c); const h=await rpc(url,'getblockhash',{height:count}); return {height:count, hash:(h.blockhash||h.hash||h)}; }
function appendJsonl(obj){ fs.appendFileSync(logJsonl, JSON.stringify(obj)+'\n'); }
function logLine(s){ const line=`[${new Date().toISOString()}] ${s}`; console.log(line); fs.appendFileSync(logTxt, line+'\n'); }
function pct(arr,p){ if(!arr.length) return 0; const a=[...arr].sort((x,y)=>x-y); return a[Math.min(a.length-1,Math.floor(p*(a.length-1)))] ; }
function avg(arr){ return arr.length?arr.reduce((a,b)=>a+b,0)/arr.length:0; }

async function main(){
  const poolAddrs = poolIds.map((id,i)=>({id,addr:bech32Encode(hrp,0,sha256(Buffer.from('g26-'+id)))}));
  const fund={seed:fundSeed,addr:bech32Encode(hrp,0,sha256(Buffer.from('g26-fund')))};
  const extraNonces=[Buffer.alloc(32,0x11).toString('hex')]; // to vary coinbase

  // fund
  let funded=false;
  try{ await rpc(rpc1,'wallet_load',{}); const tr=await rpc(rpc1,'wallet_send',{address:fund.addr,amount:100,fee:0}); if(tr && (tr.txid||tr.tx_hash)) funded=true; logLine('funded '+fund.addr); }catch(e){ logLine('fund skip: '+e.message); }

  const start=Date.now();
  const end=start+durationS*1000;
  let n=0, ok=0, fail=0, poolIdx=0;
  let prev = await getTip(rpc1);
  let prevAcceptedAt=Date.now();
  const recentIntervals=[];
  const windowIntervals=[];
  let lastLog=start;
  let signerKilled=false, poolDisabled=false;
  let disabledPool=null;
  const errors=[];

  logLine(`START duration=${durationS}s interval=${intervalMs}ms pools=${poolIds.join(',')} seeds=${seeds.length}`);

  while(Date.now() < end){
    const elapsedS=Math.floor((Date.now()-start)/1000);

    // perturbation: signer
    if(!signerKilled && signerPidFile && elapsedS>=perturbSignerAtS){
      try{ const pid=Number(fs.readFileSync(signerPidFile,'utf8').trim()); process.kill(pid,'SIGSTOP'); signerKilled=true; logLine(`PERTURB signer SIGSTOP pid=${pid} at ${elapsedS}s`); }catch(e){ logLine(`PERTURB signer stop failed: ${e.message}`); signerKilled=true; }
    }
    if(signerKilled && elapsedS>=perturbSignerAtS+perturbSignerDurS && signerPidFile){
      try{ const pid=Number(fs.readFileSync(signerPidFile,'utf8').trim()); process.kill(pid,'SIGCONT'); logLine(`PERTURB signer SIGCONT pid=${pid} at ${elapsedS}s`); }catch(e){ logLine(`PERTURB signer cont failed: ${e.message}`); }
      signerPidFile && (signerKilled='done');
    }

    // perturbation: pool disable (skip one pool for window)
    if(!poolDisabled && elapsedS>=perturbPoolAtS){ disabledPool=poolIds[1]||poolIds[0]; poolDisabled=true; logLine(`PERTURB pool disable ${disabledPool} at ${elapsedS}s`); }
    if(poolDisabled===true && elapsedS>=perturbPoolAtS+perturbPoolDurS){ logLine(`PERTURB pool re-enable ${disabledPool} at ${elapsedS}s`); disabledPool=null; poolDisabled='done'; }

    // choose pool
    let pool=poolAddrs[poolIdx % poolAddrs.length];
    let guard=0;
    while(disabledPool && pool.id===disabledPool && guard<poolAddrs.length){ poolIdx++; pool=poolAddrs[poolIdx % poolAddrs.length]; guard++; }
    poolIdx++;

    const targetPrevHash = prev.hash;
    const t0=Date.now();
    try{
      const tpl=await rpc(rpc1,'getpooltemplate',{pool_id:pool.id});
      if((tpl.prev_block_hash||tpl.prev_hash||'').toLowerCase() !== targetPrevHash.toLowerCase()){
        // resync prev
        prev = await getTip(rpc1); prevAcceptedAt=Date.now(); await new Promise(r=>setTimeout(r,200)); continue;
      }
      const height=Number(tpl.height);
      const snapshotId=tpl.expected_snapshot_id;
      const bits=Number(tpl.bits);
      const nowTpl=Number(tpl.timestamp_min||0);
      const tplTs = BigInt(nowTpl>0?nowTpl:Math.floor(Date.now()/1000));
      const m=msg(snapshotId,targetPrevHash,height);
      let good=0; const quorum=Number(tpl.required_quorum||5);
      for(let i=0;i<seeds.length;i++){
        try{ signHex(seeds[i], m); good++; }catch(_){ }
      }
      if(good < quorum) throw new Error(`local sign quorum ${good}/${quorum}`);
      // build attestation using actual signer keys
      const attestations=[];
      for(let i=0;i<seeds.length;i++){
        const kp=keypairFromSeedHex(seeds[i]);
        attestations.push({verifier_pubkey:kp.pub.toString('hex'), signature:crypto.sign(null,m,kp.priv).toString('hex')});
      }
      // coinbase
      const net = tpl.network||network;
      const rewardAtoms=BigInt(tpl.miner_share_atoms||'100000000000');
      const extraOutputs=[];
      const invPool=String(tpl.incentive_pool_address||'').trim();
      const invAtoms=BigInt(tpl.incentive_pool_atoms||'0');
      if(invAtoms>0n && invPool){ const d=bech32Decode(invPool); extraOutputs.push({amount:invAtoms, script:witprogToScript(d.witver,d.prog)}); }
      const verAddr=String(tpl.verifier_address||'').trim();
      const verAtoms=BigInt(tpl.verifier_reward_atoms||'0');
      if(verAddr && verAtoms>=0n){ try{ const d=bech32Decode(verAddr); extraOutputs.push({amount:verAtoms, script:witprogToScript(d.witver,d.prog)});}catch(_){} }
      const extraNoncesLocal=[];
      // varint + snapshot_id bytes as first nonce push (matches helper)
      extraNoncesLocal.push(Buffer.from(snapshotId,'hex').toString('hex'));
      // Actually build proper extra nonce: varint(len)+bytes
      // replicate helper
      const snapBytes=hex2b(snapshotId);
      const nonce1=Buffer.concat([Buffer.from([snapBytes.length]),snapBytes]).toString('hex');
      const coinbase=(()=>{
        const {witver,prog}=bech32Decode(pool.addr);
        const payScript=witprogToScript(witver,prog);
        const h=Buffer.alloc(4); h.writeUInt32LE(height,0);
        const sig=Buffer.concat([pushData(h),pushData(Buffer.from('g26','utf8')),pushData(Buffer.from(nonce1,'hex'))]);
        const outs=[...extraOutputs];
        outs.push({amount:BigInt(rewardAtoms),script:payScript});
        const outCount=Buffer.from([outs.length]);
        const outBufs=outs.map(o=>{ const b=Buffer.alloc(8); b.writeBigUInt64LE(BigInt(o.amount)); return Buffer.concat([b,varint(o.script.length),o.script]); });
        return Buffer.concat([Buffer.from([0x02,0x00,0x00,0x00,0x01]), Buffer.alloc(32), Buffer.from('ffffffff','hex'), varint(sig.length), sig, Buffer.from('ffffffff','hex'), outCount, ...outBufs, Buffer.from([0x00,0x00,0x00,0x00])]);
      })();
      // But wait - buildCoinbase in helper uses varint+pushData style differently. Easier to just shell out to helper for 1 block.
      throw new Error('USE_HELPER');
    }catch(e){
      if(e.message!=='USE_HELPER'){
        fail++; errors.push({at:new Date().toISOString(),height:prev.height+1,pool:pool.id,err:String(e.message).slice(0,120)});
        logLine(`ERR n=${n+1} pool=${pool.id} ${String(e.message).slice(0,160)}`);
      }
    }
    // fallback: use helper for actual block submission (correct construction)
    try{
      const POOL = pool.id;
      const args=['scripts/b8_submit_blocks.js','--rpc',rpc1,'--rpc2',rpc2,'--token',token,'--count','1','--pool_id',POOL,'--hrp',hrp,'--network',network,'--seeds',seeds.join(','),'--fund_seed',fundSeed,'--interval_ms','0'];
      const out=await new Promise((resolve,reject)=>{
        const p=spawn(process.execPath,args,{cwd:process.cwd(),stdio:['ignore','pipe','pipe']});
        let so='',se=''; p.stdout.on('data',d=>so+=d); p.stderr.on('data',d=>se+=d);
        p.on('close',c=> c===0?resolve(so):reject(new Error(se||so||('exit '+c))));
      });
      const j=JSON.parse(out.trim().split('\n').filter(Boolean).pop());
      n++;
      const accepted = j && j.last && j.last.status==='accepted';
      const acceptedB = j && j.last && j.last.status_b==='accepted';
      if(accepted){ ok++; prev={height:j.last.height, hash:j.last.hash}; }
      else { fail++; errors.push({at:new Date().toISOString(),height:j?.last?.height,pool:POOL,err:j?.last?.error||'rejected'}); }
      const now=Date.now();
      const interval = now - prevAcceptedAt; prevAcceptedAt=now;
      recentIntervals.push(interval); if(recentIntervals.length>300) recentIntervals.shift();
      windowIntervals.push(interval);
      appendJsonl({ts:new Date().toISOString(),n,height:j?.last?.height,pool:POOL,status:j?.last?.status,status_b:j?.last?.status_b,interval_ms:interval,elapsed_s:Math.floor((now-start)/1000)});
      if(!accepted || !acceptedB) logLine(`BAD n=${n} pool=${POOL} status=${j?.last?.status} b=${j?.last?.status_b} err=${j?.last?.error||''}`);
    }catch(e){
      n++; fail++; errors.push({at:new Date().toISOString(),pool:pool.id,err:String(e.message).slice(0,160)});
      logLine(`ERR n=${n} pool=${pool.id} ${String(e.message).slice(0,160)}`);
    }

    // periodic 5-min log
    if(Date.now()-lastLog >= 300000){
      try{
        const tA=await getTip(rpc1); const tB=await getTip(rpc2);
        const a=avg(windowIntervals), p95v=pct(windowIntervals,0.95), mx=Math.max(0,...windowIntervals);
        logLine(`5MIN elapsed=${Math.floor((Date.now()-start)/1000)}s n=${n} ok=${ok} fail=${fail} hA=${tA.height} hB=${tB.height} tipSame=${tA.hash===tB.hash} avgMs=${a.toFixed(1)} p95Ms=${p95v} maxMs=${mx} errs=${errors.length}`);
        windowIntervals.length=0;
      }catch(e){ logLine(`5MIN log error: ${e.message}`); }
      lastLog=Date.now();
    }

    // pace
    const sleep = intervalMs - (Date.now() - t0);
    if(sleep>0) await new Promise(r=>setTimeout(r,sleep));
  }

  // final
  let tA={height:0,hash:''}, tB={height:0,hash:''};
  try{ tA=await getTip(rpc1); tB=await getTip(rpc2);}catch(_){ }
  const a=avg(recentIntervals), p95v=pct(recentIntervals,0.95), mx=Math.max(0,...recentIntervals);
  const summary={ok:fail===0,duration_s:Math.floor((Date.now()-start)/1000),n,ok_count:ok,fail,tipA:tA,tipB:tB,tipSame:tA.hash===tB.hash,interval_avg_ms:a,interval_p95_ms:p95v,interval_max_ms:mx,errors:errors.slice(-20)};
  fs.writeFileSync(logTxt.replace(/\.log$/,'.summary.json'), JSON.stringify(summary,null,2));
  logLine(`DONE ${JSON.stringify(summary)}`);
  if(fail>0) process.exit(1);
}
main().catch(e=>{ logLine('FATAL '+e.message); console.error(e); process.exit(1); });
