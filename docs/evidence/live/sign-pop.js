'use strict';
const pv = require('/home/ubuntu/Documents/GitHub/MiningPool/lib/poi-verification.js');
const secret = process.argv[2];
const payload = process.argv[3];
const {privateKey} = pv.privateKeyFromSecretHex(secret);
const crypto = require('crypto');
process.stdout.write(crypto.sign(null, Buffer.from(payload, 'hex'), privateKey).toString('hex') + '\n');
