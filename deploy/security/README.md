# Node/pool host wiring for external security services

Use this together with
`phantomx-security-services/deploy/README.md`. The security services run on a
**separate host** (VPS B) and are reachable only through a WireGuard tunnel. The
PhantomX node (`phantomxd`) does not call them; only `poi-pool` has a client.

## Topology

- VPS A: `phantomxd` + `poi-pool`, WireGuard address `10.66.0.11`.
- VPS B: `phantomx-audit-sink`, `phantomx-policy-authority`,
  `phantomx-stake-verifier`, WireGuard address `10.66.0.10`.
- Public exposure: node RPC/P2P/stratum as required; security services **no**
  public ports (only UDP 51820 on VPS B).

## Pool configuration

Copy the block from `pool.security.yaml.example` into the active pool config and
replace the trusted key with the value from
`GET http://10.66.0.10:8788/v1/policy/pubkey`.

Startup order matters:

1. Bring up WireGuard on both hosts.
2. Start the security services and verify `/healthz` over `wg0`.
3. Publish policy version 1 with `policy-authority`.
4. Set `require_policy_authority: true` and restart `poi-pool`.
5. Keep `require_stake_verifier` and `require_audit_sink` false until a real
   authoritative stake backend exists and audit delivery is implemented.

## Node configuration (important)

`phantomxd` has no HTTP client for these services. Its
`anti_sybil.stake_verifier_mode` only selects which **submitted stake records**
are trusted; it does not contact `stake-verifier`. Leave it at `none` unless an
authoritative record source is actually integrated. Do not expose fake status by
setting `rpc` without that integration.

Keep production node policy aligned as before:

- `verification.require_verifier_attestation=true`,
  `verifier.eligibility_enforcement=true` where policy requires it.
- `anti_sybil.require_verified_identity_remote=true`,
  `anti_sybil.require_full_signed_identity_remote=true`.
- `verifier.auto_activate=0` unless explicitly controlled.
- No `PHANTOMX_POI_ALLOW_UNSIGNED_IDENTITY=1` on public networks.

## Verify from VPS A

```bash
wg show
curl -fsS http://10.66.0.10:8787/healthz
curl -fsS http://10.66.0.10:8788/v1/policy/latest
curl -fsS http://10.66.0.10:8789/healthz
```

Verify the policy signature through the same client `poi-pool` uses (run from
the `poi-pool` checkout on VPS A):

```bash
POLICY_PUBKEY="$(curl -fsS http://10.66.0.10:8788/v1/policy/pubkey | node -e 'let s="";process.stdin.on("data",d=>s+=d).on("end",()=>console.log(JSON.parse(s).data.public_key_hex))')"
node -e '
const s = require("./lib/security-services");
const cfg = {security_services: {
  enabled: true,
  policy_authority_url: "http://10.66.0.10:8788",
  policy_trusted_pubkey_hex: process.env.POLICY_PUBKEY,
  timeout_ms: 5000,
}};
s.fetchSignedPolicy(cfg)
  .then((p) => console.log("policy ok:", p.policy_id, "v" + p.version))
  .catch((e) => { console.error("policy fail-closed:", e.message); process.exit(1); });
'
```

`/v1/policy/latest` must return a signed envelope with a monotonic version. If
the tunnel is down and `require_policy_authority=true`, pool startup must fail
closed rather than silently disabling the check.

The security host itself can be validated in isolation with
`phantomx-security-services/scripts/smoke-loopback.sh`; it starts temporary
loopback instances and checks health, policy signing, fail-closed stake, and the
audit hash chain without touching the systemd units.

## Integration status

- Signed policy: fetched and signature-verified by `poi-pool` at startup, then
  stored; enforcement by admission logic is **not implemented yet**.
- Stake verification: client helper exists, but no pool flow calls it and the
  service has no authoritative backend; default result is `BLOCKED`.
- Audit sink: client helper exists, but no producer delivers events yet.

Treat this deployment as readiness infrastructure until those producers and
enforcement paths are completed and tested. Do not claim production anti-sybil
closure based on running the services alone.
