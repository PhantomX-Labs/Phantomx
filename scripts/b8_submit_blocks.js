#!/usr/bin/env node
const crypto=require('crypto');
const {execSync}=require('child_process');
function hx(h){h=String(h||'').trim().toLowerCase(); if(h.startsWith('0x'))h=h.slice(2); if(h.length%2===1)h='0'+h; if(!/^[0-9a-f]*$/.test(h))throw new Error('bad hex:'+h.slice(0,20)); return Buffer.from(h,'hex');}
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
function spkForAddr(addr,hrp){return hx(execSync(`/tmp/addr2spk ${addr} ${hrp}`).toString().trim());}
function p2pkScript(pub){const h=sha256(pub); return Buffer.concat([Buffer.from([0x01,0x20]),h]);}
function sighashV1(tx,inputIndex,scriptPubKey){
  const tmp={version:tx.version,kind:tx.kind,inputs:tx.inputs.map(i=>({prev_txid:Buffer.from(i.prev_txid),prev_vout:i.prev_vout,script_sig:Buffer.alloc(0),sequence:i.sequence})),outputs:tx.outputs.map(o=>({amount:o.amount,script_pubkey:Buffer.from(o.script_pubkey)})),locktime:tx.locktime||0};
  if(inputIndex<tmp.inputs.length) tmp.inputs[inputIndex].script_sig=Buffer.from(scriptPubKey);
  const bytes=serTx(tmp); const domain=Buffer.from('PHX/sighash/v1','utf8');
  return sha256d(Buffer.concat([domain,bytes]));
}
function signInput(tx,inputIndex,scriptPubKey,key){
  const sh=sighashV1(tx,inputIndex,scriptPubKey); const sig=signMsg(sh,key); tx.inputs[inputIndex].script_sig=Buffer.concat([sig,key.pub]);
}
function appendU64LE(o,v){const b=Buffer.alloc(8);b.writeBigUInt64LE(BigInt.asUintN(64,BigInt(v)));o.push(b);} 
function appendU32LE(o,v){const b=Buffer.alloc(4);b.writeUInt32LE(v>>>0);o.push(b);} 
function appendStr(o,s){const b=Buffer.from(String(s),'utf8');appendU64LE(o,b.length);o.push(b);} 
function signingMessage(c,bits){const o=[]; appendStr(o,'PHXATT1'); appendStr(o,c.network_tag); appendStr(o,'v1'); appendStr(o,'block_commitment'); appendU32LE(o,c.height); o.push(Buffer.from(c.prev_hash)); o.push(Buffer.from(c.merkle_noncoinbase_root)); appendStr(o,c.pool_id); appendStr(o,c.pool_reward_address); appendU64LE(o,c.slot_id); appendU64LE(o,c.attested_weight); appendU64LE(o,c.epoch); appendStr(o,c.certificate_hash_hex); appendStr(o,c.evidence_hash_hex); appendStr(o,c.snapshot_id_hex); o.push(Buffer.from(c.worker_contribution_root)); appendU32LE(o,bits); return cat(o);} 
function commitmentScriptSig(c){let s='PHXATT1|'+c.network_tag+'|'+c.height+'|'+bh(c.prev_hash)+'|'+bh(c.merkle_noncoinbase_root)+'|'+c.pool_id+'|'+c.pool_reward_address+'|'+c.slot_id+'|'+c.attested_weight+'|'+c.active_miners+'|'+c.epoch+'|'+c.certificate_hash_hex+'|'+c.evidence_hash_hex+'|'+c.snapshot_id_hex+'|'+bh(c.worker_contribution_root); s+='|'+c.signatures.length; for(const sig of c.signatures) s+='|'+sig.pub+':'+sig.sig; return Buffer.from(s,'utf8');}
async function rpc(url,token,method,params){const body=JSON.stringify({jsonrpc:'1.0',id:'b8',method,params:params||{},token}); const r=await fetch(url,{method:'POST',headers:{'content-type':'application/json'},body}); const j=await r.json(); if(j.error) throw new Error(method+': '+JSON.stringify(j.error)); return j.result;}
function arg(name,def){const i=process.argv.indexOf('--'+name); return i>=0?process.argv[i+1]:def;}
function nowNs(){return process.hrtime.bigint();}
function ms(a,b){return Number(b-a)/1e6;}


async function main(){
  const rpcUrl=arg('rpc','http://127.0.0.1:18740'); const rpcUrl2=arg('rpc2',''); const token=arg('token',''); const count=Number(arg('count','5'));
  const poolId=arg('pool_id','pool-e2e-1'); const hrp=arg('hrp','rphx'); const network=arg('network','regtest');
  const seeds=(arg('seeds','01,02,03,04')).split(',').map(s=>s.trim());
  const signers=seeds.map(s=>keyFromSeed(s));
  const bits=Number(arg('bits','545259519'));
  const fundSeed=arg('fund_seed','09');
  const fundKey=keyFromSeed(fundSeed);
  const delayMs=Number(arg('sign_delay_ms','0'));
  const intervalMsArg=Number(arg('interval_ms','0'));
  const deadIdx=(arg('dead_signers','')).split(',').filter(Boolean).map(x=>Number(x));
  const outFile=arg('out','');

  let tip=Number((await rpc(rpcUrl,token,'getblockcount',{})).block_count ?? (await rpc(rpcUrl,token,'getblockcount',{})) );
  // normalize
  if(Number.isNaN(tip)){
    const tr=await rpc(rpcUrl,token,'getblockcount',{}); tip=Number(typeof tr==='object'?(tr.block_count??tr.height??0):tr);
  }
  const tmpl0=JSON.parse((await rpc(rpcUrl,token,'getpooltemplate',{})).template_json||'{}');
  let prev=hx(tmpl0.previousblockhash);
  const reward=arg('reward_address', tmpl0.coinbase_reward_address || tmpl0.pool_reward_address || 'rphx1qm4lgf5qs4mfg5stwj284p3xqntq0jj50tv6x2jqk30wmv8xmwf3sxjyl3w');
  const rewardSpk=spkForAddr(reward,hrp);
  const fundSpk=p2pkScript(fundKey.pub);

  const results=[]; const timings=[];
  let firstCoinbaseTxid=null; let firstCoinbaseAmount=0n;
  const includeRegisterAt=Number(arg('register_at','0'));
  let prevAcceptedAt=Date.now();

  for(let n=0;n<count;n++){
    const height=tip+1+n;
    const t0=nowNs();
    const tmpl=JSON.parse((await rpc(rpcUrl,token,'getpooltemplate',{})).template_json||'{}');
    const tTemplate=nowNs();
    const vaddr=tmpl.verifier_payout_address||reward;
    const vspk=spkForAddr(vaddr,hrp);
    const merkleNonCoinbase=Buffer.alloc(32,0);
    const extraTxs=[];
    if(includeRegisterAt>0 && height===includeRegisterAt && firstCoinbaseTxid){
      const regTx={version:1,kind:0,inputs:[{prev_txid:Buffer.from(firstCoinbaseTxid),prev_vout:0,script_sig:Buffer.alloc(0),sequence:0xFFFFFFFF}],outputs:[],locktime:0};
      const payload=`PHXPOOL1|register|${poolId}|${reward}|||0|1|pool|`;
      regTx.outputs.push({amount:1n,script_pubkey:Buffer.concat([Buffer.from([0x6a]),Buffer.from(payload,'utf8')])});
      const fee=1000n;
      regTx.outputs.push({amount:firstCoinbaseAmount-fee-1n,script_pubkey:fundSpk});
      signInput(regTx,0,fundSpk,fundKey);
      extraTxs.push(regTx);
    }
    const noncbRoot=merkleRoot(extraTxs.map(t=>txid(t)));
    const tSnapshot=nowNs();
    const c={network_tag:network,height,prev_hash:prev,merkle_noncoinbase_root:noncbRoot,pool_id:poolId,pool_reward_address:reward,slot_id:height,attested_weight:100,active_miners:4,epoch:0,certificate_hash_hex:'0'.repeat(64),evidence_hash_hex:'0'.repeat(64),snapshot_id_hex:'0'.repeat(64),worker_contribution_root:Buffer.alloc(32,0),signatures:[]};
    const msg=signingMessage(c,bits);
    const perSigner=[];
    for(let i=0;i<signers.length;i++){
      if(deadIdx.includes(i)) { perSigner.push({i,ms:0,dead:true}); continue; }
      const ts0=nowNs();
      if(delayMs>0 && i===0) { const until=Date.now()+delayMs; while(Date.now()<until){} }
      const sig=signMsg(msg,signers[i]);
      const ts1=nowNs();
      c.signatures.push({pub:signers[i].pubHex,sig:bh(sig)});
      perSigner.push({i,ms:ms(ts0,ts1),dead:false});
      if(c.signatures.length>=3) break; // quorum enough
    }
    const tSigned=nowNs();
    const commitment=commitmentScriptSig(c);
    const coin={version:1,kind:1,inputs:[{prev_txid:Buffer.alloc(32,0),prev_vout:0xFFFFFFFF,script_sig:commitment,sequence:0xFFFFFFFF}],outputs:[],locktime:0};
    const subsidy=BigInt(tmpl.coinbasevalue||0);
    const verifierShare=BigInt(tmpl.verifier_reward_atoms||0);
    const minerShare=BigInt(tmpl.contributor_reward_atoms|| (subsidy-verifierShare));
    coin.outputs.push({amount:minerShare,script_pubkey:rewardSpk});
    if(!tmpl.verifier_payout_to_incentive_pool){
      coin.outputs.push({amount:verifierShare + BigInt(tmpl.incentive_pool_release_atoms||0),script_pubkey:vspk});
    }
    // when to_incentive_pool is true, verifier share is credited to incentive pool (no output)
    const allTxs=[coin,...extraTxs];
    const mr=merkleRoot(allTxs.map(t=>txid(t)));
    const header={version:1,prev_hash:prev,merkle_root:mr,timestamp:BigInt(Math.floor(Date.now()/1000)),height,nonce:0,bits};
    const block={header,txs:allTxs};
    const raw=serBlock(block);
    const tAssembled=nowNs();
    const res=await rpc(rpcUrl,token,'submitblock',{hex:bh(raw)});
    const tAcceptedA=nowNs();
    let res2=null; let tAcceptedB=tAcceptedA;
    if(rpcUrl2){ try { res2=await rpc(rpcUrl2,token,'submitblock',{hex:bh(raw)}); tAcceptedB=nowNs(); } catch(e) { res2={status:'error',error:String(e.message||e)}; tAcceptedB=nowNs(); } }
    const acceptedAt=Date.now();
    const intervalMs=acceptedAt-prevAcceptedAt;
    prevAcceptedAt=acceptedAt;
    const rec={height,hash:bh(blockHash(header)),status:res.status||res.result||'unknown',status_b:res2?(res2.status||res2.result||'unknown'):'skip',error:res.error||''};
    results.push(rec);
    timings.push({height,interval_ms:intervalMs,template_ms:ms(t0,tTemplate),snapshot_ms:ms(tTemplate,tSnapshot),sign_ms:ms(tSnapshot,tSigned),assemble_ms:ms(tSigned,tAssembled),submit_a_ms:ms(tAssembled,tAcceptedA),submit_b_ms:rpcUrl2?ms(tAcceptedA,tAcceptedB):0,total_ms:ms(t0,tAcceptedB),per_signer:perSigner});
    if((res.status||'')!=='accepted' && res.accepted!==true) { console.error(JSON.stringify({height,commitment:c,tmpl_keys:Object.keys(tmpl||{})})); console.log(JSON.stringify({ok:false,results,tmpl,res,timings})); process.exit(2); }
    if(height===1){ firstCoinbaseTxid=txid(coin); firstCoinbaseAmount=minerShare; }
    prev=blockHash(header);
    if(intervalMsArg>0 && n < count-1) await new Promise(r=>setTimeout(r, intervalMsArg));
  }
  const out={ok:true,count:results.length,results,timings};
  if(outFile) require('fs').writeFileSync(outFile, JSON.stringify(out));
  console.log(JSON.stringify({ok:true,count:results.length,first:results[0],last:results[results.length-1],timing_sample:timings[timings.length-1]}));
}


main().catch(e=>{ console.error(e.stack||e.message); process.exit(1); });
