# PhantomX iOS Wallet (Foundation)

Light-client architecture. This directory contains a foundation skeleton; production app must use Keychain/Secure Enclave where available, validate RPC/storage responses, and never transmit private keys or seed phrases.

## Security
- iOS Keychain/Secure Enclave for key protection; no plaintext seed storage.
- No private key/seed transmission.
- Validate RPC/storage responses; protect against malicious RPC.
- Secure encrypted backup flows only.

## Project

- SwiftUI app with the same screens as the Android wallet: Onboarding
  (create/import with one-time 64-byte hex backup), Overview, Receive (QR),
  Send (QR scan, fee presets, review sheet), History, and Settings.
- Keys: Ed25519 via CryptoKit, stored as a 64-byte libsodium-compatible
  secret (seed || public key) in the Keychain.
- Addresses: bech32m with the network HRP, P2PK-Ed25519 v1 locking script.
- Transactions: v1 serialization, `PHX/sighash/v1` sighash, Ed25519 input
  signatures, submitted through the node's `sendrawtransaction`.

## Build

Xcode project is generated with [XcodeGen](https://github.com/yonaskolb/XcodeGen)
from `project.yml`. Building requires macOS with Xcode:

```bash
brew install xcodegen
xcodegen generate
xcodebuild -project PhantomXWallet.xcodeproj -scheme PhantomXWallet \
  -destination 'generic/platform=iOS Simulator' CODE_SIGNING_ALLOWED=NO build
```

CI (`.github/workflows/mobile.yml`) builds both mobile targets: Android on
Ubuntu and iOS on a macOS runner.
