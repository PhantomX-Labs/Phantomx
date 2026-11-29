'use strict';
const crypto = require('crypto');
const pv = require('/home/ubuntu/Documents/GitHub/MiningPool/lib/poi-verification.js');

function seed(label) {
  return crypto.createHash('sha256').update('d14-live-evidence/' + label).digest();
}
const ED25519_PKCS8_PREFIX = Buffer.from('302e020100300506032b657004220420', 'hex');
function privateKeyFromSeed(s) {
  const privateKey = crypto.createPrivateKey({
    key: Buffer.concat([ED25519_PKCS8_PREFIX, s]),
    format: 'der',
    type: 'pkcs8',
  });
  const publicKey = crypto.createPublicKey(privateKey).export({format: 'der', type: 'spki'}).subarray(-32);
  return {privateKey, publicKeyHex: publicKey.toString('hex')};
}
function pair(label) {
  const s = seed(label);
  const derived = privateKeyFromSeed(s);
  return {
    label,
    seed: s.toString('hex'),
    pubkey: derived.publicKeyHex,
    secret_hex: Buffer.concat([s, Buffer.from(derived.publicKeyHex, 'hex')]).toString('hex'),
  };
}
function verifierSet(primary, count) {
  return pv.verifierKeys({verification: {
    verifier_secret_hex: primary.secret_hex,
    verifier_pubkey: primary.pubkey,
    verifier_count: count,
  }}).map((k, i) => ({
    index: i + 1,
    pubkey: k.pubkey,
    secret_hex: k.secretHex,
    seed: k.seed.toString('hex'),
  }));
}
const out = {
  pools: {
    A: {
      domain: 'd14-pool-a.test',
      verifiers: verifierSet(pair('pool-a/verifier'), 2),
      aggregator: pair('pool-a/aggregator'),
    },
    B: {
      domain: 'd14-pool-b.test',
      verifiers: verifierSet(pair('pool-b/verifier'), 2),
      aggregator: pair('pool-b/aggregator'),
    },
  },
  bft: [1, 2, 3, 4].map((i) => pair('bft/operator-' + i)),
  payout: pair('worker/payout'),
};
process.stdout.write(JSON.stringify(out, null, 2) + '\n');
