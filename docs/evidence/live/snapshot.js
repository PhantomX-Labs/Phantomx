'use strict';
const pv = require('/home/ubuntu/Documents/GitHub/MiningPool/lib/poi-verification.js');
const att = JSON.parse(process.argv[2]);
process.stdout.write(pv.snapshotId(att) + '\t' + pv.canonicalSnapshotJson(att) + '\n');
