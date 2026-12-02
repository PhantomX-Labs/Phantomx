# PHANTOMX_HSM_CUSTODY_REPORT

## Status: BLOCKED_EXTERNAL (HSM_NOT_CONFIGURED)

## Current state
- PKCS#11 signing code path exists in policy-authority (SoftHSM previously passed per docs). VPS production currently uses file/env-based keys/tokens.
- No production HSM/KMS: no non-exportable key generation ceremony, protected PIN delivery, rotation/revocation evidence, role separation, sensitive-op audit.

## Tests executed
- None against real HSM/KMS in this phase (no infrastructure/credentials).

## Required for closure
- HSM/KMS with non-exportable keys; PKCS#11/KMS integration in production.
- Key generation/provisioning/rotation/versioning/revocation; role separation; admin approval; sensitive-op audit; recovery/backup policy.
- No plaintext private keys in source/logs; no silent fallback to file-based signing.
- Provisioning inputs: HSM/KMS type, slot/token/partition, PKCS#11 lib path, key labels/IDs, PIN/secret delivery mechanism, rotation policy, audit export.

## Not claimed
No HSM integration claimed without real HSM operations.
