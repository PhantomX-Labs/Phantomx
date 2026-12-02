# PHANTOMX_MANAGED_CA_REPORT

## Status: BLOCKED_EXTERNAL (MANAGED_CA_NOT_CONFIGURED)

## Current state
- Self-managed mTLS functional across security services/pool. Cross-host mTLS handshakes previously validated.
- No managed CA: no automated issuance/renewal, no CRL/OCSP revocation propagation, no CA rotation evidence, no RBAC-bound cert identity lifecycle.

## Tests executed
- None against real managed CA in this phase.

## Required for closure
- Managed CA adapter/service: issuance, identity binding, renewal, expiration monitoring, revocation, CRL/OCSP propagation, CA rotation, trust bundle management.
- Tests: valid/expired/revoked/wrong identity/unauthorized/CA rotation/renewal/revocation propagation/restart/CA outage. Fail-closed when revocation info unavailable for security-sensitive ops.
- Provisioning inputs: CA provider/API, auth credentials, cert templates/profiles, identity-role mapping, renewal window, revocation endpoint, trust bundle distribution.

## Not claimed
Self-managed mTLS is not managed CA.
