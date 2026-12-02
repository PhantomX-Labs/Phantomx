# PHANTOMX_FINALITY_ENFORCEMENT_AUDIT

## Status
ANALYSIS_ONLY - NO CODE/CONSENSUS CHANGE.

## Scope
Audit of `finalized_height`, `finalized_hash`, `getfinalityinfo`, PoI/BFT finality, checkpoint validation, and stake verifier finality checks.

## Source-backed findings

### 1. Chain DB finality metadata
- `disconnect_block` reads `finalized_height` metadata and refuses disconnect when `tip.height <= finalized_height` unless `allow_finalized=true` (`src/blockchain/chain.cpp` ~766-774). This is an enforcement point for manual/tip disconnect.
- `apply_block_internal` does **not** check `finalized_height/finalized_hash`. It only enforces tip extension. There is no reorg logic, so fork-below-finality cannot occur today through reorg path, but there is also no explicit consensus guard for future reorg engine.
- `trigger_resync` clears `finalized_height/finalized_hash` among other metadata during resync reset (`src/blockchain/chain.cpp` ~981).
- `BlockIndexEntry` comment says `active = false; // on active/finalized chain path` (`include/phantomx/blockchain/chain.hpp`), but active/finalized semantics are not fully enforced as consensus finality.

### 2. PoI finality (node handlers, in-memory + metadata)
- Node handlers maintain in-memory PoI finality: `g_poi_finalized_height`, `g_poi_finalized_hash`, `g_poi_finality_quorum`, `g_poi_block_finality` (`src/rpc/node_handlers.cpp`).
- On PoI attestation/finality updates, code sets in-memory finalized and writes chain metadata: `chain.set_metadata("finalized_height", ...)`, `chain.set_metadata("finalized_hash", ...)` (e.g. around 2763-2766).
- `load_poi_attestations`/state load restores these values. This is node/runtime state, partly persisted to metadata.

### 3. BFT finality
- BFT finality certificate types/encode/decode exist (`src/network/protocol.cpp`, `src/consensus/bft.cpp`, `src/network/node.cpp`).
- `getfinalityinfo` reports BFT metadata from chain `finalized_height/finalized_hash` if ahead of PoI in-memory (`src/rpc/node_handlers.cpp` 5994+).
- `apply_block_internal`/block validation do not consult BFT finality certificates. BFT block handling in P2P stores BFT blocks but applies ordinary tip-extend blocks; BFT apply/finality enforcement is not visible as chain-consensus reorg guard in inspected chain.cpp.

### 4. getfinalityinfo
- RPC reporting endpoint. Computes/returns finalized height/hash from PoI in-memory and/or chain metadata, quorum, attestation info, status. It does **not** enforce consensus; it reports state.

### 5. Stake verifier finality
- `phantomx-stake-verifier` (phantomx-rpc backend) can require finality (`require_finality`), fetches `getfinalityinfo` and compares tx height/finality. If finality unavailable and required, fails closed (`BlockedByExternalDependency`/`authoritative=false` depending on case). This is verifier-side policy, dependent on RPC reporting.

### 6. Checkpoint validation
- Chain has checkpoint descriptor/status/verify/replay and resync_required behavior (`chain.hpp/cpp`). Checkpoint mismatch can trigger resync/reset-to-genesis protections. Checkpoints are not the same as BFT/PoI finality; they are trusted checkpoint verification/resync controls.

## Conclusion
- **Finality is partially enforced, mostly as metadata/reporting with limited chain guards.**
- Enforced in code today: `disconnect_block` refuses tip disconnect at/below `finalized_height` metadata (unless override). Resync clears finalized metadata.
- Not enforced as full consensus finality: `apply_block_internal` does not reject blocks/forks conflicting with finalized chain; no reorg engine exists yet; PoI finality is largely node-handler in-memory/metadata state; `getfinalityinfo` is reporting. BFT finality enforcement in chain apply path not evidenced in inspected chain.cpp.
- **Do not treat metadata finality as complete consensus enforcement.** Before RC2 reorg, finality boundary must be explicitly defined and enforced in fork-choice/reorg engine.

## Risks
- Adding reorg without finality guard could disconnect finalized blocks if guard missed.
- In-memory PoI finality may diverge from persisted metadata on crash unless carefully reconciled.
- Stake verifier relying on getfinalityinfo inherits reporting-layer limitations.

## Owner decisions required
- What is authoritative finality source (PoI, BFT, checkpoint, hybrid)?
- Is finality consensus-enforced or advisory until enforced?
- Max depth/finality interaction for reorg.
- Behavior when finality data unavailable/conflicting.
