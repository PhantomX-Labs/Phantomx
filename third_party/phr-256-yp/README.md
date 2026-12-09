# PHR-256-YP (vendored)

YesPower-style, memory-hard proof-of-work hash used for PhantomX CPU mining.

- Upstream source: `poi-pool/algorithm/phr-256-yp` (same reference implementation).
- Files: `phr_yp.cpp`, `phr_yp.h` (unmodified copy).
- Digest: 32-byte big-endian; target comparison is big-endian.
- Used only after CPU mining activation (`cpu_mining_active`).

Keep this copy in sync with the pool helper and cross-check with shared test
vectors; any divergence changes consensus.
