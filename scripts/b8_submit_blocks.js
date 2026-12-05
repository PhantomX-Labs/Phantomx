#!/usr/bin/env node
const crypto=require('crypto');
const {execSync}=require('child_process');
function hx(h){h=String(h||'').trim().toLowerCase(); if(h.startsWith('0x'))h=h.slice(2); if(!/^[0-9a-f]*$/.test(h))throw new Error('bad hex'); return Buffer.from(h,'hex');}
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
function keyFromSeed(seedHex){const seed=hx(seedHex.padStart(64,'0')); const priv=crypto.createPrivateKey({key:Buffer.concat([Buffer.from('302e020100300506032b657004220420','hex'),seed]),format:'der',type:'pkcs8'}); const pub=crypto.createPublicKey(priv).export({format:'der',type:'spki'}).subarray(-32); return {priv,pub,pubHex:bh(pub)};}
function signMsg(msg,key){return Buffer.from(crypto.sign(null,Buffer.from(msg),key.priv));}
function appendU64LE(o,v){const b=Buffer.alloc(8);b.writeBigUInt64LE(BigInt.asUintN(64,BigInt(v)));o.push(b);} 
function appendU32LE(o,v){const b=Buffer.alloc(4);b.writeUInt32LE(v>>>0);o.push(b);} 
function appendStr(o,s){const b=Buffer.from(String(s),'utf8');appendU64LE(o,b.length);o.push(b);} 
function signingMessage(c,bits){const o=[]; appendStr(o,'PHXATT1'); appendStr(o,c.network_tag); appendStr(o,'v1'); appendStr(o,'block_commitment'); appendU32LE(o,c.height); o.push(Buffer.from(c.prev_hash)); o.push(Buffer.from(c.merkle_noncoinbase_root)); appendStr(o,c.pool_id); appendStr(o,c.pool_reward_address); appendU64LE(o,c.slot_id); appendU64LE(o,c.attested_weight); appendU64LE(o,c.epoch); appendStr(o,c.certificate_hash_hex); appendStr(o,c.evidence_hash_hex); appendStr(o,c.snapshot_id_hex); o.push(Buffer.from(c.worker_contribution_root)); appendU32LE(o,bits); return cat(o);} 
function commitmentScriptSig(c){let s='PHXATT1|'+c.network_tag+'|'+c.height+'|'+bh(c.prev_hash)+'|'+bh(c.merkle_noncoinbase_root)+'|'+c.pool_id+'|'+c.pool_reward_address+'|'+c.slot_id+'|'+c.attested_weight+'|'+c.active_miners+'|'+c.epoch+'|'+c.certificate_hash_hex+'|'+c.evidence_hash_hex+'|'+c.snapshot_id_hex+'|'+bh(c.worker_contribution_root); s+='|'+c.signatures.length; for(const sig of c.signatures) s+='|'+sig.pub+':'+sig.sig; return Buffer.from(s,'utf8');}
async function rpc(url,token,method,params){const body=JSON.stringify({jsonrpc:'1.0',id:'b8',method,params:params||{},token}); const r=await fetch(url,{method:'POST',headers:{'content-type':'application/json'},body}); const j=await r.json(); if(j.error) throw new Error(method+': '+JSON.stringify(j.error)); return j.result;}
function arg(name,def){const i=process.argv.indexOf('--'+name); return i>=0?process.argv[i+1]:def;}
function spkForAddr(addr,hrp){return hx(execSync(`/tmp/addr2spk ${addr} ${hrp}`).toString().trim());}
async function main(){
  const rpcUrl=arg('rpc','http://127.0.0.1:18740'); const token=arg('token',''); const count=Number(arg('count','5'));
  const poolId=arg('pool_id','pool-e2e-1'); const hrp=arg('hrp','rphx'); const network=arg('network','regtest');
  const seeds=(arg('seeds','01,02,03,04')).split(',').map(s=>s.trim());
  const signers=seeds.map(s=>keyFromSeed(s));
  const bits=0x207fffff;
  let tip=Number(await rpc(rpcUrl,token,'getblockcount',{}));
  const tipHashHex=await rpc(rpcUrl,token,'getblockhash',{height:tip});
  let prev=hx(tipHashHex);
  // reward address from template
  const tmpl0=await rpc(rpcUrl,token,'getblocktemplate',{});
  const reward=arg('reward_address', tmpl0.coinbase_reward_address||'');
  if(!reward) throw new Error('no reward address');
  const rewardSpk=spkForAddr(reward,hrp);
  const results=[];
  for(let n=0;n<count;n++){
    const height=tip+1+n;
    const tmpl=await rpc(rpcUrl,token,'getblocktemplate',{});
    const vaddr=tmpl.verifier_payout_address||reward;
    const vspk=spkForAddr(vaddr,hrp);
    const merkleNonCoinbase=Buffer.alloc(32,0);
    const c={network_tag:network,height,prev_hash:prev,merkle_noncoinbase_root:merkleNonCoinbase,pool_id:poolId,pool_reward_address:reward,slot_id:height,attested_weight:100,active_miners:4,epoch:0,certificate_hash_hex:'0'.repeat(64),evidence_hash_hex:'0'.repeat(64),snapshot_id_hex:'0'.repeat(64),worker_contribution_root:Buffer.alloc(32,0),signatures:[]};
    const msg=signingMessage(c,bits);
    for(let i=0;i<3;i++){ const sig=signMsg(msg,signers[i]); c.signatures.push({pub:signers[i].pubHex,sig:bh(sig)}); }
    const commitment=commitmentScriptSig(c);
    const coin={version:1,kind:1,inputs:[{prev_txid:Buffer.alloc(32,0),prev_vout:0xFFFFFFFF,script_sig:commitment,sequence:0xFFFFFFFF}],outputs:[],locktime:0};
    // subsidy: use regtest amounts (genesis special handled by chain; for h>0 use 5000 PHX = 500000000000 atoms? need actual)
    // get from template
    const subsidy=BigInt(tmpl.coinbasevalue||tmpl.coinbase_value||0);
    const split=tmpl.coinbase_split||{};
    const verifierShare=BigInt(split.verifier_reward_atoms||0);
    const minerShare=BigInt(split.miner_subsidy_atoms|| (subsidy-verifierShare));
    coin.outputs.push({amount:minerShare,script_pubkey:rewardSpk});
    coin.outputs.push({amount:verifierShare,script_pubkey:vspk});
    const mr=merkleRoot([txid(coin)]);
    const header={version:1,prev_hash:prev,merkle_root:mr,timestamp:BigInt(1800000000+height),height,nonce:0,bits};
    const block={header,txs:[coin]};
    const raw=serBlock(block);
    const res=await rpc(rpcUrl,token,'submitblock',{hex:bh(raw)});
    results.push({height,hash:bh(blockHash(header)),status:res.status||'unknown',error:res.error||''});
    if((res.status||'')!=='accepted') { console.log(JSON.stringify({ok:false,results})); process.exit(2); }
    prev=blockHash(header);
  }
  console.log(JSON.stringify({ok:true,results}));
}
main().catch(e=>{ console.error(e.message); process.exit(1); });
