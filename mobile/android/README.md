# PhantomX Android Wallet (Foundation)

Light-client architecture. This directory contains a foundation skeleton; production app must connect to trusted/configured PhantomX RPC and storage APIs, validate responses, and use Android Keystore for key material.

## Security
- Keys/seeds stored via Android Keystore-backed encryption; no plaintext seed storage.
- No private key/seed transmission.
- Validate transaction and RPC responses; handle malicious RPC data.
- Secure backup/export flows must be explicit and encrypted.

## Build from Ubuntu

Requirements: JDK 17, Android SDK (platform 35, build-tools 35.0.0), Gradle wrapper (included).

```bash
# One-time toolchain setup (if not already installed)
sudo apt-get install -y openjdk-17-jdk
export ANDROID_HOME=/opt/android-sdk   # or your SDK location
export JAVA_HOME=/usr/lib/jvm/java-17-openjdk-amd64

# Point Gradle at the SDK (local.properties is gitignored)
echo "sdk.dir=$ANDROID_HOME" > local.properties

# Build debug and release APKs
./gradlew :app:assembleDebug :app:assembleRelease

# Outputs
#   app/build/outputs/apk/debug/app-debug.apk
#   app/build/outputs/apk/release/app-release.apk
```

Toolchain used for verification: JDK 17, Gradle 8.9, AGP 8.7.3, Kotlin 2.0.21,
compileSdk 35, build-tools 35.0.0, minSdk 26.

## Release signing

Release signing reads `keystore.properties` from this directory (gitignored, never commit it):

```properties
storeFile=/absolute/path/to/phantomx-release.jks
storePassword=<store password>
keyAlias=phantomx
keyPassword=<key password>
```

Without `keystore.properties` the release APK is built unsigned. Verify the
signature with:

```bash
$ANDROID_HOME/build-tools/35.0.0/apksigner verify --print-certs \
  app/build/outputs/apk/release/app-release.apk
```

## Emulator smoke test

```bash
# One-time AVD setup
sdkmanager --install "emulator" "system-images;android-35;google_apis;x86_64"
echo no | avdmanager create avd -n phantomx_test \
  -k "system-images;android-35;google_apis;x86_64" -d pixel_6

# Boot (KVM required for usable speed)
$ANDROID_HOME/emulator/emulator -avd phantomx_test -no-window -no-audio \
  -gpu swiftshader_indirect -no-snapshot &

adb wait-for-device
adb install -r app/build/outputs/apk/debug/app-debug.apk
adb shell am start -n org.phantomx.wallet/.MainActivity
adb logcat -d | grep -iE "phantomx|FATAL|AndroidRuntime"
```
