# PhantomX RPC Authorization Matrix (Audit Snapshot)

Status: **PARTIAL**. Generated from `src/rpc/node_handlers.cpp` dispatch registry (108 `register_method` calls). This is a security-audit artifact, not a claim of full production hardening.

## Legend

- **Auth**: `RPC` = RPC server auth/token; `Role` = `rpc_role_allowed` admin/operator/auditor env token; `Domain` = signature/PoP/session/challenge/domain validation; `None/Local` = no explicit role gate observed.
- **AS/Challenge**: anti-sybil/challenge enforcement when configured.
- **Consensus-sensitive**: can affect consensus/protocol/validation path; must not gain unsafe external dependency.

| RPC | Category | R/W | Auth | AS/Challenge | Audit | Rate limit | Consensus-sensitive | Notes |
|---|---|---:|---|---:|---:|---:|---:|---|
| getnodeinfo | read | R | RPC | N/A | No | RPC | No |  |
| getsubsystems | read/ops | R | RPC | N/A | No | No | No | Reports unified subsystem and anti-sybil status; no secrets. |
| pool_service_status | read/ops | R | RPC | N/A | No | No | No | Embedded pool subsystem status. |
| verifier_service_status | read/ops | R | RPC | N/A | No | No | No | Embedded verifier status; includes auto_activate flag. |
| getnetworkinfo | read | R | RPC | N/A | No | RPC | No |  |
| getblockchaininfo | read | R | RPC | N/A | No | RPC | No |  |
| getbestblockhash/getblockcount/getblockhash/getblock/getchaintips | read | R | RPC | N/A | No | RPC | No |  |
| gettransaction/getrawtransaction/gettxout/getrawmempool/getmempoolinfo | read | R | RPC | N/A | No | RPC | No |  |
| getpeerinfo/getconnectioncount | read | R | RPC | N/A | No | RPC | No |  |
| getnewaddress/getbalance/getutxos/listtransactions | wallet | R | RPC | N/A | No | RPC | No |  |
| sendtoaddress/sendmany/sendrawtransaction | wallet | W | RPC | N/A | No | RPC | No | Tx validation unchanged. |
| backupwallet | admin | W | Role admin | N/A | No | No | No | Privileged export. |
| verifier_register_challenge | verifier | R/W | Domain | No | No | No | No | Challenge issuance flow. |
| verifier_register | verifier | W | Domain PoP/signature | Partial | No | No | No |  |
| verifier_heartbeat | verifier | W | Domain | Partial | No | No | No |  |
| verifier_set_status | admin/verifier | W | Role admin/operator | N/A | No | No | No |  |
| verifier_list/verifier_rolling/getverifierinfo/getverifierassignment/getverification | verifier/read | R | RPC | N/A | No | No | No |  |
| poi_submit_attestation | PoI | W | Domain signature | AS/challenge when configured | Reject audit | No | No |  |
| setpoiquorum | admin | W | Role admin | N/A | No | No | No | Finality-sensitive. |
| generatetoaddress/generateblock | admin/regtest | W | Policy/height gated; no role gate | N/A | No | No | Yes (block gen) | Regtest/policy gated; review prod exposure. |
| produce_attested_block | admin/pool | W | Session/cert checks | Domain | No | No | Yes | Pool-authorized path. |
| getmininginfo/getblocktemplate | mining/read | R | RPC | N/A | No | RPC | Yes | Read/template only. |
| submitblock | consensus ingress | W | RPC + block validation | N/A | No | No | Yes | Must accept valid blocks; no AS dependency. |
| pool_register_worker | pool | W | Domain/AS | AS+challenge when configured | Reject audit | No | No | g_pool_mu serialized. |
| pool_submit_share | pool | W | Domain/AS | AS+challenge when configured | Reject audit | No | No | g_pool_mu serialized. |
| submitpoievidence | PoI/pool | W | Domain/AS | AS+challenge when configured | Reject audit | No | No | g_pool_mu serialized. |
| pool_record_payout | pool/admin | W | Role admin/operator + AS | AS state/caps | Reject audit | No | No | Idempotency key, quarantined fail-closed. |
| pool_getdashboard/pool_getworker/getpoolinfo/getpoolworkers/getpoolrewards | pool/read | R | RPC | N/A | No | No | No |  |
| getantisibylstatus/getantisybilaudit/getantisybilrecords | anti-sybil/read | R | Role for audit/records; status public? | N/A | N/A | No | No | Audit/records role-gated. |
| anti_sybil_register_identity | anti-sybil | W | Domain signature + optional/required ownership proof | AS | Audit | No | No | Flat `ownership_*` fields; proof required when configured. |
| anti_sybil_verify_identity / anti_sybil_prove_ownership | anti-sybil | W | Domain signature / ownership proof | AS | Audit on reject | No | No | Prove attaches/refreshes proof for a registered identity. |
| anti_sybil_suspend/unsuspend/set_policy/revoke/set_stake | anti-sybil/admin | W | Role admin/operator | N/A | Audit | No | No |  |
| getcheckpointstatus/verifycheckpoints | read/admin | R/W? | RPC | N/A | No | No | No | verifycheckpoints mutates verification state? review. |
| addnode/disconnectnode | admin/network | W | Role admin/operator | N/A | No | No | No |  |
| getpoiinfo/getpoiscore/getparticipant/poicapacitysubmit | PoI | R/W | poicapacitysubmit AS-gated | AS+challenge on submit | Reject audit | No | No |  |
| poi_session_heartbeat/poi_measurement_attest | PoI | W | Domain/session + AS | AS+challenge when configured | Reject audit | No | No |  |
| poi_measurement_withdraw | PoI | W | Signature | No | No | No | No |  |
| poi_session_clear | admin/PoI | W | Role admin/operator | N/A | No | No | No |  |
| startpoi/stoppoi | PoI/admin | W | AS/challenge on start; stop all role-gated | AS+challenge when configured | Reject audit | No | No |  |
| poi_challenge_issue/verify | PoI/challenge | R/W | Domain signature | Rate/bound/in-process replay | verify audit | Issue 5s/4096 bound | No | Restart replay NOT GUARANTEED. |
| poi_heartbeat | PoI | W | Domain/AS | AS+challenge when configured | Reject audit | Heartbeat interval | No |  |
| aggregator_* | aggregator | R/W | Most mutating Role admin/operator; open_dispute allows auditor | N/A | No | No | No | Review full auth matrix. |
| submitattestation/buildcertificate/getaggregation/getcertificate/verifycertificate | aggregator | R/W | Mutating Role admin/operator | N/A | No | No | No |  |
| getvalidatorinfo/getconsensusinfo/getfinalityinfo/getpoiblockbinding/getquorumcertificate | read | R | RPC | N/A | No | No | No |  |
| bft_status/bft_beacon/bft_local_pubkey/bft_selected_proposer | BFT read | R | RPC | N/A | No | No | No |  |
| bft_submit_vote | BFT protocol | W | **Protocol signature/validator validation** | N/A | No | No | Yes | **No admin-token RBAC by design**. |
| bft_pacemaker_tick | BFT admin/control | W | Role admin/operator | N/A | No | No | Yes (control) |  |
| bft_add_validator | BFT admin | W | Role admin | N/A | No | No | Yes (control) |  |
| bft_propose | BFT admin/control | W | Role admin/operator + proposer checks | N/A | No | No | Yes (control) | Do not block legitimate validator automation. |
| getblockreward/getrewardinfo/getepochrewards | read | R | RPC | N/A | No | No | No |  |

## Key Gaps

- Not all 108 endpoints individually expanded with full evidence; this is an audit snapshot.
- No global auth rate limiting / lockout.
- Challenge replay protection is in-process only; restart/multi-node NOT GUARANTEED.
- PhantomX RPC transport mTLS NOT IMPLEMENTED. The separate security services have native mTLS, with cross-host ZeroTier handshakes validated; external immutable audit delivery is NOT IMPLEMENTED. Signed distributed policy is provided to `poi-pool`; authoritative on-chain stake verification remains BLOCKED.
- Payout durability is snapshot-file with fsync+rename, not transactional WAL; fault-injection not proven.
