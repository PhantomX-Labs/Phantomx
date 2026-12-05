#!/usr/bin/env python3
"""Minimal P2P harness: handshake then send one raw block message to a peer.
Used for regtest negative-consensus tests (no production use)."""
import argparse, socket, struct, hashlib, time, sys

def sha256d(b: bytes) -> bytes:
    return hashlib.sha256(hashlib.sha256(b).digest()).digest()

def checksum(payload: bytes) -> int:
    d = sha256d(payload)
    return struct.unpack('<I', d[:4])[0]

def enc_msg(magic: int, mtype: int, payload: bytes) -> bytes:
    hdr = struct.pack('<IBBII', magic, mtype, 0, len(payload), checksum(payload))
    return hdr + payload

def enc_lp_string(s: str) -> bytes:
    b = s.encode()
    return struct.pack('<I', len(b)) + b

def enc_hello(magic: int, protocol: int, nonce: int, ts: int, genesis: bytes, agent: str, listen_port: int) -> bytes:
    p = struct.pack('<IIQQ', magic, protocol, nonce, ts)
    p += genesis
    p += enc_lp_string(agent)
    p += struct.pack('<I', listen_port)
    return p

def read_exact(sock: socket.socket, n: int) -> bytes:
    buf = b''
    while len(buf) < n:
        chunk = sock.recv(n - len(buf))
        if not chunk:
            raise RuntimeError('connection closed')
        buf += chunk
    return buf

def read_msg(sock: socket.socket, expected_magic: int):
    hdr = read_exact(sock, 14)
    magic, mtype, _res, plen, csum = struct.unpack('<IBBII', hdr)
    if magic != expected_magic:
        raise RuntimeError(f'magic mismatch {hex(magic)}')
    payload = read_exact(sock, plen) if plen else b''
    if checksum(payload) != csum:
        raise RuntimeError('checksum mismatch')
    return mtype, payload

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--host', default='127.0.0.1')
    ap.add_argument('--port', type=int, required=True)
    ap.add_argument('--magic', default='0x52505801')
    ap.add_argument('--genesis-hex', required=True)
    ap.add_argument('--block-hex', required=True)
    ap.add_argument('--listen-port', type=int, default=19999)
    ap.add_argument('--agent', default='p2p-negative-harness/1')
    ap.add_argument('--wait', type=float, default=2.0)
    args = ap.parse_args()

    magic = int(args.magic, 0)
    genesis = bytes.fromhex(args.genesis_hex)
    if len(genesis) != 32:
        raise SystemExit('genesis must be 32 bytes')
    block = bytes.fromhex(args.block_hex)

    s = socket.create_connection((args.host, args.port), timeout=5)
    s.settimeout(5)
    try:
        hello = enc_hello(magic, 1, 12345, int(time.time()), genesis, args.agent, args.listen_port)
        s.sendall(enc_msg(magic, 1, hello))  # kHello
        # read hello ack
        mtype, _ = read_msg(s, magic)
        print(f'handshake_ok type={mtype}')
        # send block (kBlock = 9)
        s.sendall(enc_msg(magic, 9, block))
        print('block_sent')
        # keep connection briefly so peer can process and we can observe ban/disconnect
        deadline = time.time() + args.wait
        while time.time() < deadline:
            try:
                s.settimeout(0.5)
                mtype, payload = read_msg(s, magic)
                print(f'recv type={mtype} len={len(payload)}')
            except socket.timeout:
                continue
            except Exception as e:
                print(f'recv_end {e}')
                break
    finally:
        s.close()

if __name__ == '__main__':
    main()
