'use strict';
const pv = require('/home/ubuntu/Documents/GitHub/MiningPool/lib/poi-verification.js');
const att = JSON.parse(process.argv[2]);
const secret = process.argv[3];
process.stdout.write(pv.signAttestation(att, secret) + '\n');
