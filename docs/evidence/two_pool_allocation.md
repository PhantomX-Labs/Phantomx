# Deterministic Two-Pool Allocation Evidence

This is the deterministic allocation portion of the D14 gate. It does **not** claim the full regtest gate has passed; it only proves that the fixed I5 constants produce the required weighted-but-sublinear distribution and never stall.

## Command

```bash
cmake --build build --target phantomx_unit_tests -j4
./build/tests/phantomx_unit_tests
```

## Recorded output

```text
EVIDENCE pool_a(2 workers, 60 shares) slots=36 pool_b(4 workers, 240 shares) slots=64 exact_b_share_ratio=0.80
EVIDENCE 100 epochs: pool_a_blocks=3600 pool_b_blocks=6400 pool_b_block_ratio=0.64 exact_share_ratio=0.80
168 passed, 0 failed, 168 total
```

## Interpretation

- Pool A (2 workers, 60 attested shares) receives 36 of 100 slots.
- Pool B (4 workers, 240 attested shares) receives 64 of 100 slots.
- Pool B wins more blocks, but its 64% block ratio is below its exact 80% share ratio.
- Pool A still receives a material share of blocks.
- Over 100 epochs all 10,000 slots are assigned: no cap-induced stall.
- Same-height conflict resolves to the higher-attested pool; ties resolve by canonical `pool_id`.
- Unattested pools are excluded.
- Proposer order is deterministic for the same `(epoch, height, pool_id, slot)` input.

## Live completion

The two live independent pools, 2-vs-4-worker certificate flow, public verifier/aggregator/BFT operator registration, Core attested reward binding, coinbase inspection, and negative tests are recorded in [`live/README.md`](live/README.md) with machine-readable output in [`live/evidence.json`](live/evidence.json). This evidence alone is not owner acceptance.
