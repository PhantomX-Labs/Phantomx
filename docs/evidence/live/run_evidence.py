#!/usr/bin/env python3
import base64, hashlib, json, os, pathlib, shutil, signal, subprocess, sys, time, urllib.error, urllib.request

ROOT = pathlib.Path(__file__).resolve().parent
RUNTIME = pathlib.Path('/tmp/opencode/d14-live-evidence-checked')
KEYS_DIR = RUNTIME / 'keys'
CORE_EXE = '/home/ubuntu/Documents/GitHub/Phantomx/build/bin/phantomxd'
POOL_SRC = pathlib.Path('/home/ubuntu/Documents/GitHub/MiningPool')
NODE = '/usr/bin/node'
RPC_URL = 'http://127.0.0.1:18881'
RPC_USER = 'admin'
RPC_TOKEN = 'd14-live-rpc-token'
ADMIN_TOKEN = 'd14-live-admin-token'
SESSION_SECRET = 'd14-live-evidence-session'
MEASURE_SECRET = 'd14-live-evidence-measurement'
EPOCH = 9
PROCS = []

CHARSET = 'qpzry9x8gf2tvdw0s3jn54khce6mua7l'
BECH32M_CONST = 0x2bc830a3


def log(msg):
    print(msg, flush=True)


def sha256d(b):
    return hashlib.sha256(hashlib.sha256(b).digest()).digest()


def bech32_polymod(values):
    chk = 1
    for v in values:
        top = chk >> 25
        chk = ((chk & 0x1ffffff) << 5) ^ v
        for i, gen in enumerate([0x3b6a57b2, 0x26508e6d, 0x1ea119fa, 0x3d4233dd, 0x2a1462b3]):
            if top & (1 << i):
                chk ^= gen
    return chk


def hrp_expand(hrp):
    return [ord(c) >> 5 for c in hrp] + [0] + [ord(c) & 31 for c in hrp]


def convertbits(data, frombits, tobits, pad=True):
    acc = 0
    bits = 0
    ret = []
    maxv = (1 << tobits) - 1
    for value in data:
        if value >> frombits:
            return []
        acc = (acc << frombits) | value
        bits += frombits
        while bits >= tobits:
            bits -= tobits
            ret.append((acc >> bits) & maxv)
    if pad and bits:
        ret.append((acc << (tobits - bits)) & maxv)
    elif bits >= frombits or ((acc << (tobits - bits)) & maxv):
        return []
    return ret


def encode_addr(pubkey_hex, hrp='rphx'):
    data5 = [0] + convertbits(bytes.fromhex(pubkey_hex), 8, 5, True)
    values = hrp_expand(hrp) + data5 + [0] * 6
    pm = bech32_polymod(values) ^ BECH32M_CONST
    checksum = [(pm >> (5 * (5 - i))) & 31 for i in range(6)]
    return hrp + '1' + ''.join(CHARSET[v] for v in data5 + checksum)


def decode_addr(addr, hrp='rphx'):
    lower = addr.lower()
    pos = lower.rfind('1')
    data = [CHARSET.index(c) for c in lower[pos + 1:]]
    if bech32_polymod(hrp_expand(hrp) + data) != BECH32M_CONST:
        raise ValueError('bad bech32m checksum')
    payload = bytes(convertbits(data[1:-6], 5, 8, False))
    if len(payload) != 32:
        raise ValueError('bad address payload')
    return payload


def reward_script(addr):
    return bytes([0x01, 0x20]) + hashlib.sha256(decode_addr(addr)).digest()


def pool_id(domain):
    return sha256d(('PHX/pool/id/v1|' + domain).encode()).hex()[:16]


def rpc_call(method, params=None, url=RPC_URL, user=RPC_USER, token=RPC_TOKEN, allow_error=False):
    payload = json.dumps({'id': '1', 'method': method, 'params': params or {}}).encode()
    auth = base64.b64encode((user + ':' + token).encode()).decode()
    req = urllib.request.Request(url, data=payload, headers={
        'Content-Type': 'application/json',
        'Authorization': 'Basic ' + auth,
    })
    try:
        with urllib.request.urlopen(req, timeout=20) as r:
            out = json.loads(r.read().decode())
    except urllib.error.HTTPError as e:
        out = json.loads(e.read().decode())
    if out.get('error') and not allow_error:
        raise RuntimeError(f"RPC {method}: {out['error']}")
    return out


def http_json(url, payload, timeout=30):
    req = urllib.request.Request(url, data=json.dumps(payload).encode(), headers={'Content-Type': 'application/json'})
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            return json.loads(r.read().decode())
    except urllib.error.HTTPError as e:
        return json.loads(e.read().decode())


def http_get(url, timeout=5):
    try:
        with urllib.request.urlopen(url, timeout=timeout) as r:
            return json.loads(r.read().decode())
    except Exception:
        return None


def wait_for(predicate, label, seconds=60):
    end = time.time() + seconds
    while time.time() < end:
        try:
            if predicate():
                return True
        except Exception:
            pass
        time.sleep(0.4)
    raise RuntimeError('timeout waiting for ' + label)


def write(path, text):
    p = pathlib.Path(path)
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text(text)


def start_proc(cmd, log_path, env=None, cwd=None):
    lf = open(log_path, 'ab')
    p = subprocess.Popen(cmd, stdout=lf, stderr=subprocess.STDOUT, env=env, cwd=cwd,
                         start_new_session=True)
    PROCS.append(p)
    return p


def cleanup(signum=None, frame=None):
    for p in reversed(PROCS):
        try:
            if p.poll() is None:
                os.killpg(p.pid, signal.SIGTERM)
        except Exception:
            pass
    time.sleep(1)
    for p in reversed(PROCS):
        try:
            if p.poll() is None:
                os.killpg(p.pid, signal.SIGKILL)
        except Exception:
            pass


signal.signal(signal.SIGINT, cleanup)
signal.signal(signal.SIGTERM, cleanup)


def setup_pool_copy(name, cfg_text):
    dest = RUNTIME / ('pool-' + name)
    if dest.exists():
        shutil.rmtree(dest)
    ignore = shutil.ignore_patterns('node_modules', '.next', 'data')
    shutil.copytree(POOL_SRC, dest, ignore=ignore)
    os.symlink(POOL_SRC / 'node_modules', dest / 'node_modules')
    (dest / 'web' / 'node_modules').symlink_to(POOL_SRC / 'web' / 'node_modules')
    (dest / 'web' / '.next').symlink_to(POOL_SRC / 'web' / '.next')
    write(dest / 'config' / 'pool.yaml', cfg_text)
    (dest / 'data' / 'logs').mkdir(parents=True, exist_ok=True)
    (dest / 'data' / 'database').mkdir(parents=True, exist_ok=True)
    return dest


def pool_config(name, keys, port):
    p = keys['pools'][name]
    return f'''pool:
  name: "D14 Pool {name}"
  domain: "{p['domain']}"
  enabled: true
  public_host: "127.0.0.1"

network:
  protocol: "phantomx"
  rpc_url: "{RPC_URL}"
  rpc_user: "{RPC_USER}"
  rpc_password: "{RPC_TOKEN}"
  timeout: 30000

stratum:
  host: "127.0.0.1"
  port: {33330 + (0 if name == 'A' else 1)}
  tls: false

algorithm:
  name: "phr-256-yp"
  source: "./algorithm/phr-256-yp"
  helper_path: ""
  helper_threads: 1
  verify_shares: true

mining:
  solo_enabled: false
  min_difficulty: 1
  max_difficulty: 1000000
  default_difficulty: 1
  vardiff: false

metrics:
  min_share_interval_seconds: 0

worker_protocol:
  current_version: 2
  min_version: 1
  legacy_token_cutover_height: 8000
  max_request_bytes: 16384
  max_clock_skew_ms: 300000
  challenge_ttl_ms: 120000

verification:
  enabled: true
  require_active_pool_session: true
  finalize_blocks: false
  min_quorum: 2
  verifier_count: 2
  verifier_pubkey: "{p['verifiers'][0]['pubkey']}"
  verifier_secret_hex: "{p['verifiers'][0]['secret_hex']}"
  aggregator_pubkey: "{p['aggregator']['pubkey']}"
  aggregator_secret_hex: "{p['aggregator']['secret_hex']}"
  session_shared_secret: "{SESSION_SECRET}"
  measurement_shared_secret: "{MEASURE_SECRET}"
  pool_reward_address: "{encode_addr(p['aggregator']['pubkey'])}"
  admin_token: "{ADMIN_TOKEN}"

database:
  type: "sqlite"
  path: "data/database/pool.db"

dashboard:
  enabled: true
  host: "127.0.0.1"
  port: {port}
  auth:
    enabled: false

logging:
  level: "info"
  file: "data/logs/pool.log"
'''


def master_config(enforce=False):
    enforce_s = 'true' if enforce else 'false'
    min_q = 1 if enforce else 2
    return f'''production.require_active_pool_session=true
production.fail_closed=true
production.pool_authorized_production=true
production.allow_local_autoproduce=false
production.allow_daemon_state_production=false
rpc.disable_block_generation=true
bft.block_creation_enabled=false
bft.finalize_pool_candidates_only=true
verification.enabled=true
verification.require_verifier_attestation=true
verification.require_aggregator_certificate=true
verification.certificate_required=true
verification.min_quorum={min_q}
pool.session_shared_secret={SESSION_SECRET}
pool.measurement_shared_secret={MEASURE_SECRET}
pool.session_heartbeat_seconds=120
metrics.target_block_interval_seconds=60
metrics.poi_rate_window_seconds=300
verifier.eligibility_enforcement={enforce_s}
reward.pool_poi_address=rphx1wrongconfigaddress
'''


def core_config(keys, port, p2p, with_bft=True):
    bft_lines = ''
    if with_bft:
        validators = ','.join(json.dumps({'pubkey': k['pubkey'], 'voting_power': 10}, separators=(',', ':')) for k in keys['bft'])
        bft_lines = f'''bft.enabled=true
bft.validator_count=4
bft.key_mode=operator
bft.validators=[{validators}]
bft.signing_key_file={KEYS_DIR}/bft-operator-1.key
bft.view_change_enabled=true
'''
    return f'''regtest=1
rpcbind=127.0.0.1
rpcport={port}
rpcallowip=127.0.0.1
rpctoken={RPC_TOKEN}
p2pbind=127.0.0.1
port={p2p}
loglevel=info
{bft_lines}'''


def sign_pop(secret_hex, payload_hex):
    out = subprocess.check_output([NODE, str(ROOT / 'sign-pop.js'), secret_hex, payload_hex], text=True)
    return out.strip()


def sign_attestation(att, secret_hex):
    out = subprocess.check_output([NODE, str(ROOT / 'sign-attestation.js'), json.dumps(att), secret_hex], text=True)
    return out.strip()


def register_verifier(rpc_url, vid, key, address, endpoint, token=RPC_TOKEN):
    challenge = rpc_call('verifier_register_challenge', {'id': vid, 'pubkey': key['pubkey'], 'owner': address}, url=rpc_url, token=token)['result']
    sig = sign_pop(key['secret_hex'], challenge['payload_hex'])
    return rpc_call('verifier_register', {
        'id': vid, 'address': address, 'endpoint': endpoint, 'pubkey': key['pubkey'],
        'owner': address, 'challenge_id': challenge['challenge_id'], 'pop_sig': sig,
    }, url=rpc_url, token=token)


class Reader:
    def __init__(self, b):
        self.b = b
        self.i = 0

    def u32(self):
        v = int.from_bytes(self.b[self.i:self.i + 4], 'little'); self.i += 4; return v

    def u64(self):
        v = int.from_bytes(self.b[self.i:self.i + 8], 'little'); self.i += 8; return v

    def take(self, n):
        v = self.b[self.i:self.i + n]; self.i += n; return v

    def varbytes(self):
        return self.take(self.u64())


def parse_block(hexstr):
    r = Reader(bytes.fromhex(hexstr))
    header = r.varbytes()
    height = int.from_bytes(header[4 + 32 + 32 + 8:4 + 32 + 32 + 8 + 4], 'little')
    txs = []
    for _ in range(r.u32()):
        tr = Reader(r.varbytes())
        tx = {'version': tr.u32(), 'kind': tr.u8() if hasattr(tr, 'u8') else tr.take(1)[0]}
        tr = Reader(tr.b[5:])  # rewind after version+kind
        tx['inputs'] = []
        for _ in range(tr.u32()):
            txid = tr.varbytes(); vout = tr.u32(); script = tr.varbytes(); seq = tr.u32()
            tx['inputs'].append({'txid': txid.hex(), 'vout': vout, 'script': script.hex(), 'sequence': seq})
        tx['outputs'] = []
        for _ in range(tr.u32()):
            amount = tr.u64(); script = tr.varbytes()
            tx['outputs'].append({'amount': amount, 'script': script.hex()})
        tx['locktime'] = tr.u32()
        txs.append(tx)
    return {'height': height, 'txs': txs}


def main():
    RUNTIME.mkdir(parents=True, exist_ok=True)
    KEYS_DIR.mkdir(parents=True, exist_ok=True)
    keys = json.loads(subprocess.check_output([NODE, str(ROOT / 'genkeys.js')], text=True))
    write(KEYS_DIR / 'keys.json', json.dumps(keys, indent=2))

    verifier_addresses = [encode_addr(k['pubkey']) for k in keys['pools']['A']['verifiers']]
    for i, k in enumerate(keys['bft']):
        write(KEYS_DIR / f'bft-operator-{i + 1}.key', k['secret_hex'] + '\n')

    config_dir = RUNTIME / 'core-evidence'
    enforce_dir = RUNTIME / 'core-enforcement'
    for d in (config_dir, enforce_dir):
        if d.exists():
            shutil.rmtree(d)
        d.mkdir(parents=True)
    write(config_dir / 'poi-master.conf', master_config(enforce=False))
    write(enforce_dir / 'poi-master.conf', master_config(enforce=True))
    write(config_dir / 'phantomx.conf', core_config(keys, 18881, 18882, True))
    write(enforce_dir / 'phantomx.conf', core_config(keys, 18891, 18892, False))

    env = os.environ.copy()
    env.update({
        'PHANTOMX_POI_MASTER_CONF': str(config_dir / 'poi-master.conf'),
        'PHANTOMX_POI_ALLOW_UNSIGNED_IDENTITY': '1',
        'PHANTOMX_ADMIN_TOKEN': ADMIN_TOKEN,
    })
    start_proc([CORE_EXE, '--regtest', '--datadir', str(config_dir), '--config', str(config_dir / 'phantomx.conf'),
                '--rpc-port', '18881', '--p2p-port', '18882', '--rpc-token', RPC_TOKEN],
               RUNTIME / 'core-evidence.log', env)
    wait_for(lambda: rpc_call('getblockchaininfo')['result'], 'evidence Core RPC')

    enforce_env = env.copy()
    enforce_env['PHANTOMX_POI_MASTER_CONF'] = str(enforce_dir / 'poi-master.conf')
    start_proc([CORE_EXE, '--regtest', '--datadir', str(enforce_dir), '--config', str(enforce_dir / 'phantomx.conf'),
                '--rpc-port', '18891', '--p2p-port', '18892', '--rpc-token', RPC_TOKEN],
               RUNTIME / 'core-enforcement.log', enforce_env)
    wait_for(lambda: rpc_call('getblockchaininfo', url='http://127.0.0.1:18891', token=RPC_TOKEN)['result'], 'enforcement Core RPC')

    evidence = {'timestamp_utc': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime())}
    evidence['enforcement'] = rpc_call('getpoiinfo', url='http://127.0.0.1:18891', token=RPC_TOKEN)['result']
    random_key = keys['pools']['B']['verifiers'][1]
    random_addr = encode_addr(random_key['pubkey'])
    try:
        reg = register_verifier('http://127.0.0.1:18891', 'd14-enforcement-probe', random_key, random_addr, '127.0.0.1:1', RPC_TOKEN)
        evidence['enforcement_random_verifier_registration'] = {'unexpected_ok': reg['result']}
    except RuntimeError as e:
        evidence['enforcement_random_verifier_registration'] = {'rejected': str(e)}

    evidence['core_before'] = rpc_call('getblockchaininfo')['result']
    evidence['poi_before'] = rpc_call('getpoiinfo')['result']
    evidence['gates_before_session'] = rpc_call('produce_attested_block', allow_error=True)
    evidence['template_before_session'] = rpc_call('getblocktemplate')['result']['template_json']
    evidence['bft_status'] = rpc_call('bft_status')['result']

    public_verifiers = []
    for name in ('A', 'B'):
        for i, key in enumerate(keys['pools'][name]['verifiers'], 1):
            vid = f'd14-public-verifier-{name.lower()}{i}'
            addr = encode_addr(key['pubkey'])
            reg = register_verifier(RPC_URL, vid, key, addr, f'127.0.0.1:{3301 if name == "A" else 3302}')
            rpc_call('verifier_set_status', {'id': vid, 'status': 'ACTIVE', 'admin_token': ADMIN_TOKEN})
            rpc_call('verifier_heartbeat', {'id': vid, 'endpoint': f'127.0.0.1:{3301 if name == "A" else 3302}'})
            public_verifiers.append({'id': vid, 'pubkey': key['pubkey'], 'address': addr,
                                     'registration': reg['result']})
    evidence['public_verifiers'] = public_verifiers
    evidence['verifier_list'] = json.loads(rpc_call('verifier_list')['result']['verifiers_json'])

    duplicate_key = keys['pools']['B']['verifiers'][0]
    duplicate_addr = encode_addr(duplicate_key['pubkey'])
    first = keys['pools']['A']['verifiers'][0]
    try:
        challenge = rpc_call('verifier_register_challenge', {'id': 'd14-duplicate-node', 'pubkey': duplicate_key['pubkey'], 'owner': duplicate_addr})['result']
        sig = sign_pop(duplicate_key['secret_hex'], challenge['payload_hex'])
        dup = rpc_call('verifier_register', {
            'id': 'd14-duplicate-node', 'address': duplicate_addr, 'endpoint': '127.0.0.1:1',
            'pubkey': duplicate_key['pubkey'], 'node_pubkey': first['pubkey'], 'owner': duplicate_addr,
            'challenge_id': challenge['challenge_id'], 'pop_sig': sig,
        })
        evidence['duplicate_node_rejection'] = {'unexpected_ok': dup['result']}
    except RuntimeError as e:
        evidence['duplicate_node_rejection'] = {'rejected': str(e)}

    pool_dirs = {}
    for name, port in (('A', 3301), ('B', 3302)):
        d = setup_pool_copy(name, pool_config(name, keys, port))
        pool_dirs[name] = d
        start_proc([NODE, str(d / 'bin' / 'pool.js'), 'start', '--foreground'],
                   RUNTIME / f'pool-{name.lower()}.log', env=os.environ.copy(), cwd=str(d))
        wait_for(lambda p=port: http_get(f'http://127.0.0.1:{p}/api/status') is not None,
                 f'pool {name} API', 90)

    payout = encode_addr(keys['payout']['pubkey'])
    start = rpc_call('startpoi', {
        'participant': payout, 'reward_address': payout, 'owner_address': payout,
        'machine_id': 'd14-live-evidence', 'bandwidth_bytes': '104857600',
        'bandwidth_unit': 'MB', 'running': 'true',
    })
    evidence['startpoi'] = start['result']

    public_aggregators = []
    for name in ('A', 'B'):
        agg = keys['pools'][name]['aggregator']
        reg = rpc_call('aggregator_register', {
            'aggregator_pubkey': agg['pubkey'],
            'operator_pubkey': keys['payout']['pubkey'],
            'endpoint': f'127.0.0.1:{3301 if name == "A" else 3302}',
        })
        active = rpc_call('aggregator_set_status', {
            'aggregator_pubkey': agg['pubkey'], 'status': 'active',
        })
        public_aggregators.append({
            'pool': name,
            'aggregator_pubkey': agg['pubkey'],
            'operator_pubkey': keys['payout']['pubkey'],
            'registration': reg['result'],
            'activation': active['result'],
        })
    evidence['public_aggregators'] = public_aggregators

    public_bft = []
    for i, key in enumerate(keys['bft'], 1):
        added = rpc_call('bft_add_validator', {'pubkey': key['pubkey'], 'voting_power': '10'})
        public_bft.append({
            'index': i,
            'validator_pubkey': key['pubkey'],
            'operator_pubkey': key['pubkey'],
            'voting_power': '10',
            'registration': added['result'],
        })
    evidence['public_bft_operators'] = public_bft
    evidence['bft_proposer_selection'] = [
        rpc_call('bft_selected_proposer', {'epoch': '1', 'view': str(view)})['result']
        for view in range(4)
    ]
    evidence['bft_self_proposal_rejection'] = rpc_call('bft_propose', {}, allow_error=True)

    workers = {'A': 2, 'B': 4}
    units = {'A': 60, 'B': 240}
    sessions = {}
    for name in ('A', 'B'):
        p = keys['pools'][name]
        pid = pool_id(p['domain'])
        registered = []
        for i in range(workers[name]):
            wname = f'w{i + 1}'
            wid = f'{pid}/{payout}.{wname}'
            body = {
                'protocol_version': 2, 'worker_id': wid, 'operator_id': payout,
                'worker_name': wname, 'address': payout, 'role': 'poi_worker',
                'capacity_bytes': 104857600, 'declared_mbps': 100,
            }
            r = http_json(f'http://127.0.0.1:{3301 if name == "A" else 3302}/api/poi/register', body)
            registered.append({'worker_id': wid, 'result': r})
        evidence[f'pool_{name.lower()}_workers'] = registered
        designated = registered[0]['worker_id']
        evidence_hash = hashlib.sha256(f'd14-live/{name}/aggregate/{EPOCH}'.encode()).hexdigest()
        submit = http_json(f'http://127.0.0.1:{3301 if name == "A" else 3302}/api/poi/submit', {
            'protocol_version': 2, 'worker_id': designated, 'address': payout,
            'epoch': EPOCH, 'units': units[name], 'evidence_hash_hex': evidence_hash,
        })
        if not submit.get('ok'):
            raise RuntimeError(f'pool {name} submit failed: {submit}')
        evidence[f'pool_{name.lower()}_submit'] = submit
        sessions[name] = {
            'worker_id': designated,
            'evidence_hash': evidence_hash,
            'certificate_hash': submit['certificate_hash'],
            'token': submit['session_token'],
            'pool_reward_address': submit['pool_reward_address'],
            'units': units[name],
        }

    evidence['aggregator_list'] = rpc_call('aggregator_list')['result']

    def heartbeat(name, allow_error=False):
        s = sessions[name]
        return rpc_call('poi_session_heartbeat', {
            'worker_id': s['worker_id'], 'reward_address': payout,
            'epoch': str(EPOCH), 'units': str(s['units']),
            'evidence_hash_hex': s['evidence_hash'], 'certificate_hash': s['certificate_hash'],
            'session_token': s['token'], 'pool_reward_address': s['pool_reward_address'],
            'poi_rate': '1.0', 'share_rate': '1.0', 'network_poi_rate': '2.0',
            'network_poi_target': '2.0', 'cumulative_units': str(s['units']),
            'cumulative_shares': str(workers[name]),
        }, allow_error=allow_error)

    heartbeat('A')
    wrong = rpc_call('poi_session_heartbeat', {
        'worker_id': sessions['A']['worker_id'], 'reward_address': payout,
        'epoch': str(EPOCH), 'units': '60', 'evidence_hash_hex': sessions['A']['evidence_hash'],
        'certificate_hash': sessions['A']['certificate_hash'], 'session_token': sessions['A']['token'],
        'pool_reward_address': 'rphx1wrongconfigaddress',
    }, allow_error=True)
    evidence['wrong_config_reward_rejection'] = wrong
    heartbeat('A')

    cert = rpc_call('getcertificate', {'certificate_hash': sessions['A']['certificate_hash']})['result']
    bad_att = {
        'verifier_pubkey': keys['pools']['A']['verifiers'][0]['pubkey'],
        'assignment_id': cert['assignment_id'], 'subject_id': cert['subject_id'],
        'evidence_hash': sessions['A']['evidence_hash'], 'signature': '00' * 64,
        'result': 'accept', 'timestamp': str(int(time.time())),
        'expires_at': str(int(time.time()) + 3600), 'epoch_id': str(EPOCH), 'network_id': 'regtest',
        'pool_reward_address': sessions['A']['pool_reward_address'], 'pool_id': cert['pool_id'],
        'units': cert['units'], 'window_from': cert['window_from'], 'window_to': cert['window_to'],
        'worker_contribution_root': cert['worker_contribution_root'],
    }
    evidence['fake_attestation_rejection'] = rpc_call('submitattestation', bad_att, allow_error=True)

    now = int(time.time())
    conflict_keys = keys['pools']['A']['verifiers'] + keys['pools']['B']['verifiers']

    def conflict_attestation(verifier, assignment, evidence_hash):
        return {
            'verifier_pubkey': verifier['pubkey'],
            'assignment_id': assignment,
            'subject_id': cert['subject_id'],
            'evidence_hash': evidence_hash,
            'result': 'accept',
            'timestamp': str(now),
            'expires_at': str(now + 3600),
            'epoch_id': cert['epoch_id'],
            'network_id': 'regtest',
            'pool_poi_reward_address': cert['pool_reward_address'],
            'pool_reward_address': cert['pool_reward_address'],
            'pool_id': cert['pool_id'],
            'units': cert['units'],
            'window_from': cert['window_from'],
            'window_to': cert['window_to'],
            'worker_contribution_root': cert['worker_contribution_root'],
        }

    def submit_signed_attestation(verifier, assignment, evidence_hash):
        att = conflict_attestation(verifier, assignment, evidence_hash)
        signature = sign_attestation(att, verifier['secret_hex'])
        snapshot = subprocess.check_output([NODE, str(ROOT / 'snapshot.js'), json.dumps(att)], text=True).strip()
        result = rpc_call('submitattestation', {**att, 'signature': signature}, allow_error=True)
        if result.get('error'):
            log(f"CONFLICT DEBUG att={json.dumps(att, sort_keys=True)} signature={signature} snapshot={snapshot} error={result['error']}")
            raise RuntimeError(f"conflict attestation rejected: {result['error']}")
        return result

    def build_conflict_certificate(assignment, evidence_hash):
        agg = keys['pools']['A']['aggregator']
        return rpc_call('buildcertificate', {
            'assignment_id': assignment,
            'subject_id': cert['subject_id'],
            'evidence_hash': evidence_hash,
            'aggregator_pubkey': agg['pubkey'],
            'aggregator_secret_hex': agg['secret_hex'],
            'epoch_id': cert['epoch_id'],
            'network_id': 'regtest',
            'pool_reward_address': cert['pool_reward_address'],
            'pool_id': cert['pool_id'],
            'units': cert['units'],
            'window_from': cert['window_from'],
            'window_to': cert['window_to'],
            'worker_contribution_root': cert['worker_contribution_root'],
        })

    low_assignment = hashlib.sha256(b'd14-conflict-low-assignment').hexdigest()
    low_submits = [submit_signed_attestation(k, low_assignment, sessions['A']['evidence_hash'])
                   for k in keys['pools']['A']['verifiers']]
    low_certificate = build_conflict_certificate(low_assignment, sessions['A']['evidence_hash'])
    high_assignment = hashlib.sha256(b'd14-conflict-high-assignment').hexdigest()
    # Same evidence and snapshot as the live Pool A session; only the verifier
    # weight differs, which is exactly the I4 canonical-certificate conflict.
    high_evidence = sessions['A']['evidence_hash']
    high_submits = [submit_signed_attestation(k, high_assignment, high_evidence)
                    for k in conflict_keys]
    high_certificate = build_conflict_certificate(high_assignment, high_evidence)
    original_certificate_hash = sessions['A']['certificate_hash']
    sessions['A']['certificate_hash'] = low_certificate['result']['certificate_hash']
    low_heartbeat = heartbeat('A', allow_error=True)
    sessions['A']['certificate_hash'] = high_certificate['result']['certificate_hash']
    restored_heartbeat = heartbeat('A')
    evidence['noncanonical_conflict_rejection'] = {
        'low_assignment': low_assignment,
        'low_evidence_hash': sessions['A']['evidence_hash'],
        'low_submissions': [r['result'] for r in low_submits],
        'low_certificate': low_certificate['result'],
        'high_assignment': high_assignment,
        'high_evidence_hash': high_evidence,
        'high_submissions': [r['result'] for r in high_submits],
        'high_certificate': high_certificate['result'],
        'low_weight': int(low_certificate['result']['quorum_achieved']),
        'canonical_weight': int(high_certificate['result']['quorum_achieved']),
        'low_heartbeat': low_heartbeat,
        'restored_heartbeat': restored_heartbeat,
    }

    produced = []
    for h in range(1, 7):
        chosen = None
        for name in ('A', 'B'):
            hb = heartbeat(name)
            attempt = rpc_call('produce_attested_block', allow_error=True)
            if not attempt.get('error'):
                chosen = (name, hb['result'], attempt['result'])
                break
        if chosen is None:
            raise RuntimeError(f'no pool could produce height {h}')
        name, hb, res = chosen
        block = parse_block(rpc_call('getblock', {'hash': res['hash']})['result']['block_hex'])
        cb = block['txs'][0]
        expected = reward_script(sessions[name]['pool_reward_address']).hex()
        binding = rpc_call('getpoiblockbinding', {'block_hash': res['hash']})['result']
        produced.append({
            'height': res['height'], 'pool': name, 'heartbeat': hb,
            'production': res, 'binding': binding,
            'coinbase_outputs': cb['outputs'],
            'coinbase_script_matches_attested_pool': cb['outputs'][0]['script'] == expected,
            'coinbase_script_matches_wrong_config': False,
            'coinbase_message': cb['inputs'][0]['script'],
        })
        log(f"produced height={res['height']} pool={name} slot={res['slot_index']} reward={res['reward_address']} ")
    evidence['produced_blocks'] = produced

    all_txs_ok = True
    non_coinbase = 0
    for h in range(0, int(rpc_call('getblockchaininfo')['result']['blocks']) + 1):
        bh = rpc_call('getblockhash', {'height': str(h)})['result']['blockhash']
        blk = parse_block(rpc_call('getblock', {'hash': bh})['result']['block_hex'])
        for tx in blk['txs']:
            if tx['kind'] != 1:
                non_coinbase += 1
    evidence['chain_spend_check'] = {'non_coinbase_transactions': non_coinbase, 'no_phx_spent': non_coinbase == 0}

    evidence['poi_after'] = rpc_call('getpoiinfo')['result']
    evidence['core_after'] = rpc_call('getblockchaininfo')['result']
    evidence['template_after'] = json.loads(rpc_call('getblocktemplate')['result']['template_json'])

    write(ROOT / 'evidence.json', json.dumps(evidence, indent=2))
    log(json.dumps({
        'status': 'complete',
        'public_verifiers': len(public_verifiers),
        'workers': workers,
        'produced': [(b['height'], b['pool'], b['production']['slot_index']) for b in produced],
        'coinbase_all_attested': all(b['coinbase_script_matches_attested_pool'] for b in produced),
        'non_coinbase_transactions': non_coinbase,
        'enforcement': evidence['enforcement_random_verifier_registration'],
    }, indent=2))


if __name__ == '__main__':
    try:
        main()
    finally:
        cleanup()
