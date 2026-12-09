#!/usr/bin/env python3
"""Verify a PhantomX anti-sybil local audit hash chain (JSONL).

Each line is one audit event. The chain is:
  seq starts at 1 and is consecutive,
  prev_hash is the previous event_hash (64 zeros for the first event),
  event_hash = sha256d(seq|ts|context|node_key|operator_key|endpoint|risk_score|signals|decision|prev_hash).

Exit code 0 and {"ok":true,...} on success; non-zero and {"ok":false,"error":...}
on any tampering, truncation, or discontinuity.
"""
import hashlib
import json
import sys


def sha256d(data: bytes) -> bytes:
    return hashlib.sha256(hashlib.sha256(data).digest()).digest()


def material(e: dict) -> str:
    return "|".join(
        [
            str(int(e.get("seq", 0))),
            str(int(e.get("ts", 0))),
            str(e.get("context", "")),
            str(e.get("node_key", "")),
            str(e.get("operator_key", "")),
            str(e.get("endpoint", "")),
            str(int(e.get("risk_score", 0))),
            str(e.get("signals", "")),
            str(e.get("decision", "")),
            str(e.get("prev_hash", "") or "0" * 64),
        ]
    )


def verify(path: str) -> dict:
    expected_seq = 1
    expected_prev = "0" * 64
    events = 0
    head = ""
    with open(path, "rb") as f:
        raw = f.read()
    if raw and not raw.endswith(b"\n"):
        return {"ok": False, "error": "truncated trailing record"}
    for lineno, line in enumerate(raw.splitlines(), 1):
        if not line.strip():
            continue
        try:
            e = json.loads(line)
        except Exception as exc:
            return {"ok": False, "error": f"invalid JSON at line {lineno}: {exc}"}
        if int(e.get("seq", 0)) != expected_seq:
            return {"ok": False, "error": f"seq discontinuity at line {lineno}"}
        if str(e.get("prev_hash", "")) != expected_prev:
            return {"ok": False, "error": f"prev_hash mismatch at line {lineno}"}
        expected_hash = sha256d(material(e).encode()).hex()
        if str(e.get("event_hash", "")) != expected_hash:
            return {"ok": False, "error": f"event_hash mismatch at line {lineno}"}
        expected_prev = expected_hash
        expected_seq += 1
        events += 1
        head = expected_hash
    return {"ok": True, "events": events, "head_hash": head}


def main() -> int:
    if len(sys.argv) != 2:
        print(json.dumps({"ok": False, "error": "usage: audit_chain_verify.py <audit.jsonl>"}))
        return 2
    result = verify(sys.argv[1])
    print(json.dumps(result))
    return 0 if result.get("ok") else 1


if __name__ == "__main__":
    sys.exit(main())
