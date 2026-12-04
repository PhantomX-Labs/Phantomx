# Pool-only consensus hardening (R0-R3, P1-P2)

Status: **DISETUJUI (design) — implementasi Tahap 3 (test dulu, regtest) menyusul**.

Dokumen ini menjawab temuan audit: `validate_block_structure/validate_block/connect_block_in_tx` (`src/blockchain/chain.cpp`) saat ini **tidak** memeriksa PoW maupun attestation pool; `mine_one()` (`src/rpc/node_handlers.cpp`) melakukan PoW dengan `bits = consensus::kRegtestPowBits` (`0x207fffff`) tetapi consensus tidak memvalidasinya. Fork choice (`ChainDatabase::consider_block_for_reorg`) memilih chainwork dari field `bits` lalu tie-break hash lebih kecil. Akibatnya node yang dimodifikasi bisa memalsukan `bits`/chainwork dan/atau mem-bypass gate RPC pool.

Tujuan: perbaikan terkecil di level konsensus dengan memakai ulang komponen yang sudah ada (Ed25519 verify, slot allocation), tanpa memperkenalkan jalur produksi lokal baru.

## Keputusan owner (mengikat)

1. **Threshold R1: 3-of-4**. Empat pubkey verifier Ed25519 per jaringan ditanam di chainparams. Regtest: 4 keypair test deterministik khusus test (fixture repo test, bukan kunci produksi). Testnet: slot 4 pubkey disiapkan (diisi owner kemudian), **jangan generate kunci produksi di repo**. Mainnet: disabled/kosong.
2. **Activation height**: regtest = kecil & bisa dikonfigurasi untuk test. Testnet = `height_testnet_saat_ini + 20_000` (**angka pasti dicatat saat deploy planning; query live belum tersedia di sesi ini**). Mainnet = kosong/disabled.
3. **`bits` konsensus**: `0x207fffff` di semua jaringan setelah activation. Blok dengan bits lain invalid.
4. **Model bukti R1**: tanda tangan verifier langsung atas commitment blok (**self-contained**). `validate_block*` hanya memakai data di blok + daftar pubkey/threshold di chainparams. **Tidak boleh membaca** DB aggregator, `verifiers.json`, session, atau state lokal lain. Pemeriksaan slot/allocation/cert dilakukan verifier SEBELUM menandatangani, bukan saat validasi konsensus.
5. **`active_miners`**: observability saja, bukan aturan validitas.
6. **Payout verifier post-activation**: deterministik dari daftar verifier chainparams (`height % n`), tanpa state lokal.
7. **Auth heartbeat P1**: keypair Ed25519 per worker.

Tambahan wajib: A-E (lihat R1/R2/P1).

## Tahap 1 — Audit singkat (fakta kode)

### a) Format/isi `verify_session_certificate()` (siapa penanda tangan, algoritma, field)
- Lokasi: lambda `verify_session_certificate` di `src/rpc/node_handlers.cpp` (~L3214; dipakai `poi_session_heartbeat`, `produce_attested_block`, `submitblock`, restore session, `select_attested_allocation`).
- Verifikasi aggregator certificate dari `AggregationEngine` (`include/phantomx/aggregator/aggregator.hpp`, state `aggregator_state*.json`/`aggregator.db`).
- Cek: cert ada, `result==Accept`, `version>=2`, epoch cocok, expiry/issued-at, evidence hash cocok, pool_id/`units>=kMinVerifiedShares`, `snapshot_id == snapshot_id_for(cert)`, `pool_poi_reward_address` cocok, `aggp->verify_certificate(cert)` (aggregator Ed25519), reward address valid network, quorum min verifiers unik (`minQuorum`), verifier eligible/registered (registry) dan anti self-attestation, canonical cert per `(epoch,snapshot_id)`.
- Algoritma: Ed25519 (`verify_attestation_signature`, `verify_certificate_signature`). Pool mirror (`poi-pool/lib/poi-verification.js`, domain `PHX/verifier/attest/v1`, PKCS8/SPKI).
- Field cert terikat: version, network_id, epoch_id, assignment_id, subject_id, subject_type, evidence_hash, pool_poi_reward_address, pool_id, units, window_from/to, worker_contribution_root, snapshot_id, certificate_id, verifier_set, attestation_hashes, attestations, quorum, issued/expiry, aggregator_pubkey/signature.

### b) `select_attested_allocation` / I5 (input, deterministik?)
- Lokasi: `src/rpc/node_handlers.cpp` (~L3373). Input: epoch, height, preferred_certificate_hash.
- Filter cert eligible; pilih kandidat terbaik per pool (votes desc, cert hash); verify cert; bangun `PoolAllocationInput`; `allocate_slots(inputs, epoch, height, kEpochSlots=100, floor=2.0, cap=0.70)` (`src/consensus/slot_allocation.cpp`). Slot = `height % proposer_order.size()`.
- Deterministik hanya bila input sama; saat ini bergantung state lokal aggregator/verifier registry (non-self-contained).

### c) Lokasi key verifier/aggregator & quorum
- Verifier registry: `verifiers.json` di POI state dir (`node_handlers.cpp`). Secret operasional pool: `verifier_secret_hex`/`aggregator_secret_hex` (pool config/env; `poi-verification.js`).
- Bootstrap verifier identity fixed di genesis (`include/phantomx/blockchain/genesis.hpp`, `src/blockchain/genesis.cpp`; override diabaikan).
- Quorum saat ini: `verification.min_quorum` (`g_poi_master.minQuorum`, default 1) + `verifier_quorum_at_height(...)`.

### d) Double-sign height sama?
- **Belum dicegah lintas hash.** `poi_submit_attestation` key finality = `block_hash_hex`; duplicate/replay hanya dalam hash sama. Verifier bisa attest hash berbeda pada height sama.

Temuan pendukung: `mine_one()` hardcode `bits=kRegtestPowBits` dan PoW loop ada; `validate_block_structure/validate_block/connect_block_in_tx` (`chain.cpp`) tidak cek PoW; reorg pakai chainwork dari bits + tie-break hash kecil.

## Tahap 2 — Desain

### R0. Kunci nilai `bits` (anti chainwork palsu)

**Aturan (>= activation height):**
- `validate_block_structure()`/`validate_block()` menolak block jika `header.bits != kConsensusBits` (`0x207fffff`) untuk network yang diaktifkan.
- `connect_block_in_tx()`/reorg hanya menerima bits konstanta. `mine_one()` menulis bits konstanta yang sama.
- Konstanta satu sumber (`include/phantomx/consensus/pow.hpp` / chainparams helper).

**Efek:** bobot kerja per blok sama; chainwork tidak bisa dipalsukan lewat bits.

**File:** `src/blockchain/chain.cpp`, `src/rpc/node_handlers.cpp`, `include/phantomx/consensus/pow.hpp` (atau helper), tests. (~40-80 LOC + tests)

### R1. Blok hanya valid jika ditandatangani quorum verifier (pool only)

**Self-contained (keputusan #4, A):** `validate_block*` hanya baca data blok + chainparams (pubkey list + threshold + activation + bits). Dilarang membaca DB aggregator, `verifiers.json`, session, state lokal.

**Chainparams verifier set (keputusan #1,#2):**
- Struktur: `std::array/verctor<Pubkey32>` 4 pubkey + `threshold=3` + `activation_height` per network.
- Validasi startup/config: tolak `m <= n/2` (keputusan B) dan tolak n==0/m==0/m>n/duplikat pubkey.
- Regtest: 4 keypair test deterministik fixture test saja. Testnet: slot 4 pubkey placeholder (diisi owner). Mainnet: disabled.

**Commitment coinbase script_sig (versioned, post-activation):**
- Prefix: `PHXATT1|` (ASCII).
- Field kanonik (length-prefixed / delimiter tunggal yang tidak ambigu): `network_tag`, `height`, `prev_hash_hex`, `merkle_noncoinbase_root_hex`, `pool_reward_address`, `slot_id`, `attested_weight` (u64/leksikografis desimal tetap), `active_miners` (observability, tidak dipakai validitas), `epoch`, `certificate_hash_hex`/`evidence_hash_hex`/`snapshot_id_hex` (binding audit), `signer_count`, lalu urutan `signer_pubkey_hex:sig_hex`.
- `active_miners` boleh ada tapi **tidak masuk aturan validitas** (keputusan #5).

**Message yang ditandatangani (E - domain separation):**
- Tag: `PHXATT1|<network>|v1|block_commitment`
- Body kanonik mencakup: network, height, prev_hash, merkle_noncoinbase_root, pool_reward_address, slot_id, attested_weight, epoch, certificate_hash/evidence_hash/snapshot_id, bits.
- Tidak mencakup field mutable/non-deterministik (`active_miners` boleh di commitment tapi dikecualikan dari signature body atau diikutkan dengan aturan tetap; pilihan implementasi: **dikecualikan dari signed body** agar observability tidak memengaruhi validity). 
- Signature: Ed25519 per verifier atas hash/message canonical.

**Circular merkle:**
- `merkle_noncoinbase_root` = merkle root txid transaksi non-coinbase; jika kosong gunakan sentinel hash nol 32-byte terdefinisi.
- `header.merkle_root` tetap merkle root normal semua tx (termasuk coinbase) untuk format blok existing; commitment mengikat `merkle_noncoinbase_root` (bukan final header merkle yang memuat signature).

**Validasi konsensus post-activation (`validate_block_structure/validate_block/connect_block_in_tx`):**
1. Bits == `0x207fffff` (R0).
2. Parse `PHXATT1` dari coinbase input[0].script_sig; versi/format valid.
3. `network_tag` cocok network aktif (E).
4. Height/prev_hash commitment cocok header.
5. `merkle_noncoinbase_root` cocok hasil hitung dari tx non-coinbase.
6. Coinbase output[0] membayar `pool_reward_address` dari commitment (HRP network). Reward split 90/10 memakai rule existing; payout verifier ditentukan deterministik `height % verifier_count` dari chainparams (keputusan #6), bukan registry lokal.
7. Kumpulkan signature: tolak pubkey di luar chainparams set; dedupe pubkey (duplikat dihitung satu, B); verifikasi Ed25519; jumlah pubkey unik valid >= 3.
8. `active_miners` diabaikan untuk validity.
9. Tidak ada baca aggregator DB / verifiers.json / session.

**Verifikasi slot/allocation/cert (keputusan #4):** dilakukan verifier/pool SEBELUM menandatangani (off-consensus). Konsensus hanya memverifikasi quorum signature atas commitment yang sudah ditandatangani.

**Reuse:** `phantomx::crypto::ed25519_verify`, hash/hex helpers, reward split helpers, `allocate_slots` (di sisi verifier/pool signing), parser util.

**File:** `src/blockchain/chain.cpp`, `src/rpc/node_handlers.cpp` (mine_one build commitment), helper baru `include/phantomx/consensus/block_attestation.hpp` + `src/consensus/block_attestation.cpp` (parse/serialize/verify), chainparams/genesis, tests. (~250-450 LOC + tests)

### R2. Konflik dua blok di height yang sama

**A. Anti double-sign persisten (C):**
- Verifier menyimpan `(height -> block_hash, signature metadata)` di disk (JSON/SQLite kecil di state verifier) dengan penulisan atomik + fsync **sebelum** mengembalikan signature.
- Saat start/restart, load state; tolak signing untuk height yang sudah ditandatangani jika hash berbeda.
- Berlaku di proses verifier terpisah (A).

**B. Bukti double-sign (D):**
- Evidence: dua signature valid dari pubkey sama atas message `PHXATT1|<network>|...` untuk height sama tapi `block_hash/merkle_noncoinbase_root` berbeda.
- Simpan + log evidence; RPC read-only untuk melihat evidence. Pencabutan verifier manual via upgrade chainparams (tanpa slashing otomatis).

**C. Tie-break reorg (saat chainwork sama):**
- Parse `attested_weight` dari commitment blok (valid post-activation). 
- Urutan: `attested_weight` lebih besar menang; jika sama hash blok lebih kecil menang (D02 existing).
- Simpan/parse deterministik; fallback pra-activation = perilaku lama.

**File:** `src/blockchain/chain.cpp` (compare + parse weight/index), verifier signing service/state (A/C), `src/rpc/node_handlers.cpp` (RPC evidence), tests.

### R3. Aktivasi

- Param per network: `pool_only_activation_height` (opsional digabung dengan bits gate). 
- `height < activation`: aturan lama.
- `height >= activation`: R0+R1+R2 wajib.
- Regtest: configurable small height for tests. Testnet: `current + 20000` (angka pasti saat planning deploy; belum diisi di code). Mainnet: disabled/empty.
- Dampak: upgrade terkoordinasi node/pool/verifier sebelum activation.

### A. Pemisahan kunci verifier (wajib)

- `verifier_secret_hex` **dilarang** dipakai oleh pool runtime. Pool config tanpa verifier key tetap berjalan.
- Verifier signing berjalan sebagai **proses terpisah** (service/script) dengan kunci sendiri (`VERIFIER_SIGNING_KEY`/file path env khusus verifier, bukan pool.yaml).
- Alur:
  1. Pool membangun `SigningRequest` (canonical JSON): network, height, prev_hash, merkle_noncoinbase_root, pool_reward_address, slot_id, attested_weight, epoch, cert_hash/evidence_hash/snapshot_id, bits, request_id.
  2. Pool kirim ke verifier signer via endpoint lokal/internal (HTTP unix/tcp localhost atau stdin/stdout command) dengan auth channel internal.
  3. Verifier cek policy (slot/allocation/cert quorum/anti-double-sign state), tanda tangani message canonical, fsync state anti-double-sign, balas `SigningResponse` {request_id, verifier_pubkey, signature_hex, signed_height, block_hash_binding}.
  4. Pool mengumpulkan >=3 signature unik lalu menerbitkan block.
- Pool tidak pernah melihat private key verifier.

**File:** `poi-pool/lib/*` (hapus ketergantungan verifier_secret_hex), service/verifier signer baru (repo terpisah/`poi-pool/bin` atau `scripts/` sesuai struktur), config/docs/tests.

### P1. Protokol thin-miner (pool layer)

- Probe awal server-side penuh (speedtest existing); ukuran/durasi didokumentasikan dari config aktual.
- Heartbeat challenge-response: server nonce+expiry, worker balas `worker_id, ts_ms, nonce, pubkey, signature` (Ed25519 per worker, keputusan #7) atas canonical payload; <1KB; interval tetap (existing 10s/heartbeat window).
- Spot-check probe kecil acak tak terprediksi; gagal => reverify/down-weight.
- Semua client (Qt/terminal/ESP32/NAS/browser/gateway).

### P2. Boost (pool layer)

- Label client metadata only, no reward effect.
- Boost hanya compute-challenge server-verified, batas waktu, `boost <= 0.15`.
- Cap per IP publik /24 (IPv4) / /64 (IPv6); integrasi anti_sybil.
- Simpan base/boost/effective/cap_reason.

## Test wajib (Tahap 3)

Konsensus (regtest):
- bits != `0x207fffff` ditolak (post-activation).
- tanpa commitment/tanda tangan quorum ditolak.
- 2-of-4 ditolak; 3-of-4 diterima; duplikat satu key dihitung satu.
- signature key tidak terdaftar / di bawah threshold ditolak.
- tag jaringan lain ditolak (E).
- header/merkle/height/reward/slot/weight diubah setelah ditandatangani ditolak.
- coinbase bayar alamat selain pool_reward_address yang ditandatangani ditolak.
- slot tidak sesuai alokasi canonical? (di R1 slot adalah bagian commitment yang ditandatangani; signature diverifikasi atas commitment. Test: slot/field modified => signature invalid.)
- verifier menolak hash kedua di height sama, termasuk setelah restart proses verifier.
- `validate_block` berhasil di node tanpa DB aggregator/verifiers.json/session (self-contained).
- chainparams m <= n/2 ditolak saat startup.
- tie-break deterministik: `attested_weight` lebih besar menang, lalu hash lebih kecil.
- blok sebelum activation height tetap valid dengan aturan lama.

Pool:
- pool berjalan tanpa `verifier_secret_hex` di config.
- spoof label client tidak mengubah reward.
- banyak worker satu IP/subnet terkena cap.
- boost <= 15%.

## Batasan pelaksanaan

- Jangan ubah perilaku testnet/mainnet sebelum activation height.
- Kerjakan semua di regtest. Laporkan hasil test (lulus/gagal) + daftar file yang diubah sebelum langkah deploy ke testnet.
- Jika keputusan bertentangan dengan kode yang ada: **BERHENTI dan laporkan**.
