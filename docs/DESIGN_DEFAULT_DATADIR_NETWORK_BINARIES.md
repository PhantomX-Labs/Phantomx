# Design: Default Datadir, `phantomx.conf`, and Network via Config

- Status: Design draft (not implemented)
- Date: 2026-11-25
- Scope: `phantomxd`, `phantomx-cli`, `phantomx-qt`, `phantomx-wallet`

## 1. Goal

Simplify running PhantomX to match common coin conventions:

- Users should not have to provide `--datadir`.
- Data and config have easy-to-find default locations.
- `phantomx.conf` is created automatically on first run.
- Build produces only 4 binaries; the network is selected via config (`testnet=1` / `regtest=1`) or CLI arguments.

## 2. Non-goals

- Merge aggregator/verifier/pool domain logic into one module.
- Change the P2P wire format, consensus, or chain DB structure.
- Remove `--datadir` / `--config`; both remain overrides.

## 3. Design Decisions

### 3.1 Default datadir per network

The default follows the common coin pattern: data lives in the user directory, separated per network to prevent mixing. The network is selected by config/arguments, while the binaries stay the same.

| Network | Linux | Windows | macOS (optional) |
|---|---|---|---|
| Mainnet | `~/.phantomx/` | `%APPDATA%\PhantomX\` | `~/Library/Application Support/PhantomX/` |
| Testnet | `~/.phantomx/testnet/` | `%APPDATA%\PhantomX\testnet\` | `~/Library/Application Support/PhantomX/testnet/` |
| Regtest | `~/.phantomx/regtest/` | `%APPDATA%\PhantomX\regtest\` | `~/Library/Application Support/PhantomX/regtest/` |

Notes:

- `~` is resolved from `$HOME`. If `$HOME` is empty, fall back to the current working directory and log a warning.
- Windows uses `%APPDATA%`; fall back to `%USERPROFILE%\AppData\Roaming\PhantomX` when the env var is absent.
- For Linux root, the default is **not** `./`. Use the root home (`/root/.phantomx`) or a service policy such as `/var/lib/phantomx`. Initial recommendation: follow the resolved home; systemd deployments document `--datadir /var/lib/phantomx`.
- `--datadir <path>` always wins and bypasses the default.
- If `testnet=1` or `regtest=1` is active, the default datadir automatically moves to the matching network subdirectory unless `--datadir` was set explicitly.

### 3.2 Datadir layout

```text
<datadir>/
  phantomx.conf
  chain.db
  bft_wal.bin
  logs/
  wallet/
    wallet.keystore
  poi/            (optional, when the PoI service is active)
  pool/           (optional, when the pool service is active)
```

The same binaries use their respective network default datadirs, never a shared datadir.

### 3.3 Network selection

The network is selected with this precedence:

1. CLI arguments: `--regtest` or `--testnet` (if supported)
2. Config: `regtest=1` or `testnet=1`
3. Default: `mainnet`

Rules:

- `regtest=1` and `testnet=1` must not be active together; if both are active, startup fails with a clear config error.
- `chain=main|testnet|regtest` may be added as a more explicit alias, but Bitcoin-style `testnet/regtest` remains supported.
- When the network is not mainnet, UI/CLI/RPC/logs must clearly display the active network to prevent wrong-network usage.

### 3.4 Auto-create `phantomx.conf`

At startup:

1. Resolve the effective network (CLI/config/default).
2. Resolve the effective datadir from the network.
3. `create_directories(datadir)`.
4. If `<datadir>/phantomx.conf` does not exist, write a commented `phantomx.conf` template as a reference.
5. Load the config.
6. Apply precedence: **CLI args > config file > internal defaults**.

Rules:

- Never overwrite an existing config.
- All template entries are commented so the daemon does not read or activate them; the daemon uses internal defaults until the user uncomments an option.
- Linux: file permission `0600` when possible.
- `rpcpassword`/`rpctoken` in the template may be filled with random values on first creation (still commented), so the user has a ready secret when enabling RPC.
- Log the path of the created config, but never log secret values.

### 3.5 `phantomx.conf` format

Use Bitcoin-style key=value, one key per line, with `#` for comments. The `Config::load_file` parser already supports JSON with key=value fallback; full compatibility for `.conf` must be ensured.

Initial template (all configuration lines are commented so the daemon does not read them immediately; the user uncomments and changes only what is needed):

```conf
# PhantomX configuration
# This file is created automatically. All options are commented out (#) so they are not active by default.
# Remove the # at the beginning of a line to enable that option.

# =========================
# Network
# =========================
# Choose one. Default: mainnet.
#testnet=1
#regtest=1

# =========================
# Service
# =========================
#server=1
#listen=1

# =========================
# RPC
# =========================
#rpcbind=0.0.0.0
#rpcport=8741          # mainnet; testnet/regtest use their network-specific ports
#rpcallowip=127.0.0.1
#rpcuser=phantomxrpc
#rpcpassword=__AUTO_GENERATED__
#rpctoken=__AUTO_GENERATED__

# =========================
# P2P
# =========================
#port=18444            # mainnet; testnet/regtest use their network-specific ports

# =========================
# Logging
# =========================
#loglevel=info
```

> Security note: `rpcbind=0.0.0.0` opens RPC on all interfaces. Do not enable it without proper `rpcallowip`/firewall/auth. The safe internal default remains `127.0.0.1`.

Planned keys (internal defaults; the template writes them as comments):

| Key | Type | Internal default | Template example | Notes |
|---|---|---|---|---|
| `testnet` | bool/int | `0` | `#testnet=1` | Enable testnet. Must not be combined with `regtest=1`. |
| `regtest` | bool/int | `0` | `#regtest=1` | Enable regtest. Must not be combined with `testnet=1`. |
| `chain` | string | `main` | - | Optional alias: `main`, `testnet`, `regtest`. |
| `server` | bool/int | `1` | `#server=1` | Enable the RPC server. |
| `listen` | bool/int | `1` | `#listen=1` | Enable P2P listen. |
| `rpcbind` | string | `0.0.0.0`* | `#rpcbind=0.0.0.0` | *User request: default bind all interfaces. High security risk; `rpcallowip`/firewall must restrict it. Safe alternative: `127.0.0.1`. |
| `rpcport` | int | network-specific | `#rpcport=8741` | Mainnet/testnet/regtest differ. |
| `rpcuser` | string | `phantomxrpc` | `#rpcuser=phantomxrpc` | For user/pass-style auth (target). |
| `rpcpassword` | string | random | `#rpcpassword=__AUTO_GENERATED__` | Secret; auto-generated when the template is created. |
| `rpctoken` | string | random/optional | `#rpctoken=__AUTO_GENERATED__` | Compatibility with the current auth token. |
| `rpcallowip` | string/list | `127.0.0.1` | `#rpcallowip=127.0.0.1` | Must be enforced in the RPC layer. |
| `port` | int | network-specific | `#port=18444` | P2P port. |
| `datadir` | path | default resolved | - | Optional; CLI `--datadir` still overrides. |
| `loglevel` | string | `info` | `#loglevel=info` | debug/info/warn/error. |

### 3.6 Binaries produced

Build produces only 4 binaries:

```text
phantomxd
phantomx-cli
phantomx-qt
phantomx-wallet
```

The network is not determined by binary name, but by config/arguments:

- Mainnet: default, or `testnet=0` and `regtest=0`
- Testnet: `testnet=1`
- Regtest: `regtest=1`

Example:

```conf
# ~/.phantomx/testnet/phantomx.conf
testnet=1
server=1
rpcbind=127.0.0.1
rpcallowip=127.0.0.1
```

### 3.7 Per-network defaults

| Network | Config selector | Default datadir | Default RPC port | Default P2P port |
|---|---|---|---:|---:|
| Mainnet | default | `~/.phantomx` | 8741* | 18444* |
| Testnet | `testnet=1` | `~/.phantomx/testnet` | 18741* | 28444* |
| Regtest | `regtest=1` | `~/.phantomx/regtest` | 18841* | 38444* |

\* Final port values must be locked when implementation matches existing repo/config conventions.

`phantomx-cli` default `--rpc` follows the active network from the config it reads. `phantomx-wallet` and `phantomx-qt` use the matching network datadir/wallet.

## 4. Component Impact

### 4.1 Common path/config

New/adjusted files:

- `include/phantomx/common/paths.hpp`
- `src/common/paths.cpp`
- `include/phantomx/common/config.hpp`
- `src/common/config.cpp`

Responsibilities:

- Resolve home/appdata.
- Resolve the per-network default datadir.
- Create the config template when missing.
- Parse key=value `.conf` safely.
- Provide a helper to mask secrets in logs.

### 4.2 Daemon

- `src/daemon/main.cpp`
- `src/rpc/http_server.cpp` / `src/rpc/rpc.cpp` if `rpcallowip` is needed.

Changes:

- Replace the default `--datadir .phantomx` with the resolved default.
- Select the network from `testnet/regtest/chain` in config or CLI arguments.
- Auto-create `phantomx.conf`.
- Read `testnet/regtest/chain/rpcbind/rpcport/rpcallowip/rpctoken/rpcpassword/port/listen/loglevel`.
- Enforce `rpcallowip` before processing RPC requests.

### 4.3 CLI

- `apps/phantomx-cli/main.cpp`

Changes:

- Default RPC endpoint from the active network.
- Can read `testnet/regtest/rpcport/rpctoken/rpcpassword` from the default-datadir `phantomx.conf` when arguments are not given.
- Make the remote HTTP RPC client the main path; keep in-process mode only for dev/debug if retained.

### 4.4 Wallet / Qt

- `apps/phantomx-wallet/main.cpp`
- `src/wallet/main.cpp`
- `apps/phantomx-qt/*`

Changes:

- Default datadir/wallet to `<datadir>/wallet`.
- Network-aware defaults based on config/arguments, not binary name.
- Never write seed/private key to logs.

### 4.5 Build/install

- `CMakeLists.txt`
- `apps/phantomx-qt/CMakeLists.txt`

Changes:

- Keep the 4 primary binary targets, without network suffixes.
- `--version` shows binary name, version, and active network at runtime.
- Simple install/packaging: 4 binaries + config/docs.

## 5. Compatibility and Migration

- Old `--datadir` keeps working.
- If old data exists in `./.phantomx` (CWD) and the new default datadir does not exist:
  - Recommendation: show a warning + migration instructions; never auto-move silently.
- New `phantomx.conf` never overwrites existing config.
- Old JSON config remains supported where possible; `.conf` becomes the new default.

## 6. Security

- The config template is written with all options commented; the daemon uses internal defaults until the user explicitly enables an option.
- The internal `rpcbind` default requested is `0.0.0.0`. This is **risky** if RPC is publicly exposed. Implementation must still enforce `rpcallowip`, auth token/password, and clear firewall documentation. Consider the safe default `127.0.0.1` if no public need exists.
- `rpcallowip` defaults to localhost only.
- RPC secrets are auto-generated randomly; file permissions are restricted (`0600` on Linux when possible).
- Never log `rpcpassword`, `rpctoken`, seed, or private key.
- Separate the datadir per network to prevent wrong chain/db usage.
- Document root/service deployment with a separate user and system datadir.

## 7. Testing

### Unit

- Path resolver: Linux home, empty HOME, Windows APPDATA, `--datadir` override.
- Config generator: create file when missing, no overwrite, permissions.
- Config parser: key=value, comments, spaces, empty values, `rpcallowip` list.

### Integration

- `phantomxd` without arguments creates the default mainnet datadir + `phantomx.conf`.
- `phantomxd` with `testnet=1` in config writes to the testnet datadir and uses testnet ports.
- `phantomxd` with `regtest=1` in config writes to the regtest datadir and uses regtest ports.
- CLI reads the default network config and connects to the daemon RPC.
- `rpcallowip` rejects a non-allowed IP.
- `testnet=1` and `regtest=1` together produce a clear config error.

### Build/smoke

- CMake configure/build produces 4 binaries.
- `--help`/`--version` shows the binary name; runtime shows the active network.
- Smoke-run the daemon with temp HOME/APPDATA for mainnet/testnet/regtest.

## 8. Risks

- **Mixed network data** if the default datadir is wrong: mitigate with network-aware paths and tests.
- **Breaking behavior** for users relying on `.phantomx` in CWD: mitigate with a migration warning.
- **RPC exposure** if `rpcallowip` is not enforced: mitigate with enforcement + tests.
- **Wrong network selected** because binaries are the same: mitigate with active-network log/banner, separate network datadirs, and an error on `testnet/regtest` conflict.
- **Old/incomplete config**: mitigate with auto-create template, key validation, and safe defaults.

## 9. Implementation Order

1. Common: `paths` + config template/generator + tests.
2. Daemon: default datadir/config auto-create + RPC config enforcement.
3. CLI: remote RPC client/config discovery per network.
4. Wallet/Qt: network-aware datadir and defaults.
5. CMake: ensure 4 primary binaries + install/help/version.
6. Docs: README, run guides, config reference, migration notes.
7. Verification: build, unit/integration, smoke.

## 10. Decisions Requiring Confirmation

1. Official mainnet/testnet/regtest ports for P2P and RPC.
2. Default when run as root: root home or `/var/lib/phantomx`.
3. Whether `rpcallowip` supports CIDR/subnets or only a single IP/IP list.
4. Whether old JSON config remains fully supported, or `.conf` becomes the primary format with JSON legacy only.
5. Whether network selection via config (`testnet=1/regtest=1`) is sufficient, or CLI flags `--testnet/--regtest` are still needed as convenient overrides.
6. Security confirmation for the internal `rpcbind` default `0.0.0.0`: keep as requested, or use the safe default `127.0.0.1` with a `0.0.0.0` example in the template.
