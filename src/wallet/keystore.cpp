#include "phantomx/wallet/keystore.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <span>
#include <sstream>
#include <system_error>

#include <sodium.h>

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

namespace phantomx::wallet {

namespace {

constexpr const char* kDefaultAccount = "default";

bool is_label_char(char c) {
  return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' || c == '-' || c == '.';
}

std::string to_hex_bytes(std::span<const std::uint8_t> bytes) {
  static const char* kHex = "0123456789abcdef";
  std::string out;
  out.resize(bytes.size() * 2);
  for (std::size_t i = 0; i < bytes.size(); ++i) {
    out[i * 2] = kHex[(bytes[i] >> 4) & 0x0f];
    out[i * 2 + 1] = kHex[bytes[i] & 0x0f];
  }
  return out;
}

bool from_hex_bytes(const std::string& hex, std::vector<std::uint8_t>& out) {
  if (hex.size() % 2 != 0) return false;
  out.clear();
  out.reserve(hex.size() / 2);
  auto nibble = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  };
  for (std::size_t i = 0; i < hex.size(); i += 2) {
    const int hi = nibble(hex[i]);
    const int lo = nibble(hex[i + 1]);
    if (hi < 0 || lo < 0) return false;
    out.push_back(static_cast<std::uint8_t>((hi << 4) | lo));
  }
  return true;
}

// Passphrase source for encrypted keystores: env value or a 600-mode file.
std::optional<std::string> wallet_passphrase() {
  if (const char* env = std::getenv("PHANTOMX_WALLET_PASSPHRASE"); env != nullptr && *env != '\0') {
    return std::string(env);
  }
  const char* file = std::getenv("PHANTOMX_WALLET_PASSPHRASE_FILE");
  if (file == nullptr || *file == '\0') return std::nullopt;
#if !defined(_WIN32)
  struct stat st {};
  if (::stat(file, &st) != 0 || (st.st_mode & (S_IRWXG | S_IRWXO)) != 0) {
    return std::nullopt; // refuse group/world-readable passphrase files
  }
#endif
  std::ifstream in(file, std::ios::binary);
  if (!in) return std::nullopt;
  std::string pass((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  while (!pass.empty() && (pass.back() == '\n' || pass.back() == '\r')) pass.pop_back();
  if (pass.empty()) return std::nullopt;
  return pass;
}

Result<std::string> encrypt_keystore_body(const std::string& plaintext, const std::string& pass) {
  if (sodium_init() < 0) return MakeError(ErrorCode::kInternalError, "libsodium initialization failed");
  std::vector<std::uint8_t> salt(crypto_pwhash_SALTBYTES);
  std::vector<std::uint8_t> nonce(crypto_secretbox_NONCEBYTES);
  std::array<std::uint8_t, crypto_secretbox_KEYBYTES> key{};
  randombytes_buf(salt.data(), salt.size());
  randombytes_buf(nonce.data(), nonce.size());
  if (crypto_pwhash(key.data(), key.size(), pass.c_str(), pass.size(), salt.data(),
                    crypto_pwhash_OPSLIMIT_INTERACTIVE, crypto_pwhash_MEMLIMIT_INTERACTIVE,
                    crypto_pwhash_ALG_ARGON2ID13) != 0) {
    return MakeError(ErrorCode::kInternalError, "keystore key derivation failed");
  }
  std::vector<std::uint8_t> cipher(plaintext.size() + crypto_secretbox_MACBYTES);
  crypto_secretbox_easy(cipher.data(),
                        reinterpret_cast<const unsigned char*>(plaintext.data()),
                        plaintext.size(), nonce.data(), key.data());
  sodium_memzero(key.data(), key.size());
  std::ostringstream out;
  out << "version=3\n"
      << "kdf=argon2id\n"
      << "cipher=xsalsa20-poly1305\n"
      << "salt=" << to_hex_bytes(salt) << "\n"
      << "nonce=" << to_hex_bytes(nonce) << "\n"
      << "ciphertext=" << to_hex_bytes(cipher) << "\n";
  return out.str();
}

Result<std::string> decrypt_keystore_body(const std::string& salt_hex, const std::string& nonce_hex,
                                          const std::string& cipher_hex, const std::string& pass) {
  if (sodium_init() < 0) return MakeError(ErrorCode::kInternalError, "libsodium initialization failed");
  std::vector<std::uint8_t> salt, nonce, cipher;
  if (!from_hex_bytes(salt_hex, salt) || salt.size() != crypto_pwhash_SALTBYTES ||
      !from_hex_bytes(nonce_hex, nonce) || nonce.size() != crypto_secretbox_NONCEBYTES ||
      !from_hex_bytes(cipher_hex, cipher) || cipher.size() < crypto_secretbox_MACBYTES) {
    return MakeError(ErrorCode::kInvalidArgument, "encrypted keystore is malformed");
  }
  std::array<std::uint8_t, crypto_secretbox_KEYBYTES> key{};
  if (crypto_pwhash(key.data(), key.size(), pass.c_str(), pass.size(), salt.data(),
                    crypto_pwhash_OPSLIMIT_INTERACTIVE, crypto_pwhash_MEMLIMIT_INTERACTIVE,
                    crypto_pwhash_ALG_ARGON2ID13) != 0) {
    return MakeError(ErrorCode::kInternalError, "keystore key derivation failed");
  }
  std::vector<std::uint8_t> plain(cipher.size() - crypto_secretbox_MACBYTES);
  const int rc = crypto_secretbox_open_easy(plain.data(), cipher.data(), cipher.size(), nonce.data(), key.data());
  sodium_memzero(key.data(), key.size());
  if (rc != 0) {
    return MakeError(ErrorCode::kUnauthorized,
                     "keystore decryption failed (wrong passphrase or tampered file)");
  }
  return std::string(plain.begin(), plain.end());
}

}  // namespace

bool Keystore::valid_label(const std::string& label) {
  if (label.empty() || label.size() > 64) return false;
  return std::all_of(label.begin(), label.end(), is_label_char);
}

Result<void> Keystore::generate(crypto::KeyRole role) {
  auto kp = crypto::generate_keypair(role);
  if (!kp.ok()) return kp.error();
  keys_[static_cast<std::uint8_t>(role)] = kp.value();
  if (role == crypto::KeyRole::kWalletSigning) {
    accounts_[kDefaultAccount] = kp.value();
  }
  return Result<void>{};
}

Result<void> Keystore::import_secret_hex(crypto::KeyRole role, std::string_view secret_hex) {
  auto sec = crypto::parse_secret_key_hex(secret_hex);
  if (!sec.ok()) return sec.error();
  // Derive public key by using libsodium's secret key format (last 32 bytes are pubkey in crypto_sign).
  crypto::KeyPair kp;
  kp.role = role;
  kp.sec = sec.value();
  std::copy(kp.sec.bytes.end() - 32, kp.sec.bytes.end(), kp.pub.bytes.begin());
  keys_[static_cast<std::uint8_t>(role)] = kp;
  if (role == crypto::KeyRole::kWalletSigning) {
    accounts_[kDefaultAccount] = kp;
  }
  return Result<void>{};
}

bool Keystore::has(crypto::KeyRole role) const {
  if (role == crypto::KeyRole::kWalletSigning && !accounts_.empty()) return true;
  return keys_.find(static_cast<std::uint8_t>(role)) != keys_.end();
}

std::optional<crypto::KeyPair> Keystore::get(crypto::KeyRole role) const {
  if (role == crypto::KeyRole::kWalletSigning) {
    auto it = accounts_.find(kDefaultAccount);
    if (it != accounts_.end()) return it->second;
    if (!accounts_.empty()) return accounts_.begin()->second;
  }
  auto it = keys_.find(static_cast<std::uint8_t>(role));
  if (it == keys_.end()) return std::nullopt;
  return it->second;
}

Result<void> Keystore::generate_account(const std::string& label) {
  if (!valid_label(label)) return MakeError(ErrorCode::kInvalidArgument, "invalid account label: " + label);
  auto kp = crypto::generate_keypair(crypto::KeyRole::kWalletSigning);
  if (!kp.ok()) return kp.error();
  accounts_[label] = kp.value();
  if (label == kDefaultAccount) {
    keys_[static_cast<std::uint8_t>(crypto::KeyRole::kWalletSigning)] = kp.value();
  }
  return Result<void>{};
}

Result<void> Keystore::import_account(const std::string& label, std::string_view secret_hex) {
  if (!valid_label(label)) return MakeError(ErrorCode::kInvalidArgument, "invalid account label: " + label);
  auto sec = crypto::parse_secret_key_hex(secret_hex);
  if (!sec.ok()) return sec.error();
  crypto::KeyPair kp;
  kp.role = crypto::KeyRole::kWalletSigning;
  kp.sec = sec.value();
  std::copy(kp.sec.bytes.end() - 32, kp.sec.bytes.end(), kp.pub.bytes.begin());
  accounts_[label] = kp;
  if (label == kDefaultAccount) {
    keys_[static_cast<std::uint8_t>(crypto::KeyRole::kWalletSigning)] = kp;
  }
  return Result<void>{};
}

bool Keystore::has_account(const std::string& label) const {
  return accounts_.find(label) != accounts_.end();
}

std::optional<crypto::KeyPair> Keystore::get_account(const std::string& label) const {
  auto it = accounts_.find(label);
  if (it == accounts_.end()) return std::nullopt;
  return it->second;
}

std::vector<std::string> Keystore::account_labels() const {
  std::vector<std::string> labels;
  labels.reserve(accounts_.size());
  for (const auto& [label, _] : accounts_) labels.push_back(label);
  return labels;
}

std::vector<WalletAccount> Keystore::accounts() const {
  std::vector<WalletAccount> out;
  out.reserve(accounts_.size());
  for (const auto& [label, kp] : accounts_) out.push_back(WalletAccount{label, kp});
  return out;
}

Result<void> Keystore::save(const std::filesystem::path& path) const {
  std::ostringstream body;
  body << "version=2\n";
  for (const auto& [label, kp] : accounts_) {
    body << "account." << label << ".public=" << crypto::serialize_public_key_hex(kp.pub) << "\n";
    body << "account." << label << ".secret=" << crypto::serialize_secret_key_hex(kp.sec) << "\n";
  }
  for (const auto& [role_u8, kp] : keys_) {
    const auto role = static_cast<crypto::KeyRole>(role_u8);
    if (role == crypto::KeyRole::kWalletSigning) continue;
    body << crypto::to_string(role) << ".role=" << static_cast<int>(role_u8) << "\n";
    body << crypto::to_string(role) << ".public=" << crypto::serialize_public_key_hex(kp.pub) << "\n";
    body << crypto::to_string(role) << ".secret=" << crypto::serialize_secret_key_hex(kp.sec) << "\n";
  }
  auto def = accounts_.find(kDefaultAccount);
  if (def == accounts_.end() && !accounts_.empty()) def = accounts_.begin();
  if (def != accounts_.end()) {
    const auto& kp = def->second;
    body << "wallet_signing.role=" << static_cast<int>(crypto::KeyRole::kWalletSigning) << "\n";
    body << "wallet_signing.public=" << crypto::serialize_public_key_hex(kp.pub) << "\n";
    body << "wallet_signing.secret=" << crypto::serialize_secret_key_hex(kp.sec) << "\n";
  }

  std::string content;
  const auto pass = wallet_passphrase();
  if (pass.has_value()) {
    auto encrypted = encrypt_keystore_body(body.str(), *pass);
    if (!encrypted.ok()) return encrypted.error();
    content = "# PhantomX keystore (encrypted; passphrase from PHANTOMX_WALLET_PASSPHRASE[_FILE]).\n" +
              encrypted.value();
  } else {
    content = "# PhantomX keystore (plaintext secret keys). Protect this file.\n" + body.str();
  }

  const auto tmp = path.string() + ".tmp";
  {
    std::ofstream out(tmp, std::ios::trunc);
    if (!out.is_open()) return MakeError(ErrorCode::kIoError, "unable to open temporary keystore for writing");
    out << content;
    out.flush();
    if (!out.good()) return MakeError(ErrorCode::kIoError, "unable to write keystore");
  }
#if !defined(_WIN32)
  if (::chmod(tmp.c_str(), S_IRUSR | S_IWUSR) != 0) {
    std::error_code ec; std::filesystem::remove(tmp, ec);
    return MakeError(ErrorCode::kIoError, "unable to protect temporary keystore");
  }
#endif
  std::error_code ec;
  std::filesystem::rename(tmp, path, ec);
  if (ec) {
    std::filesystem::remove(tmp, ec);
    return MakeError(ErrorCode::kIoError, "unable to replace keystore");
  }
#if !defined(_WIN32)
  ::chmod(path.string().c_str(), S_IRUSR | S_IWUSR);
#endif
  return Result<void>{};
}

Result<Keystore> Keystore::load(const std::filesystem::path& path) {
  std::ifstream in(path);
  if (!in.is_open()) return MakeError(ErrorCode::kIoError, "unable to open keystore for reading");
  std::string salt_hex;
  std::string nonce_hex;
  std::string cipher_hex;
  bool encrypted = false;
  std::ostringstream plain_body;
  std::string line;
  while (std::getline(in, line)) {
    if (line.empty() || line[0] == '#') continue;
    const auto eq = line.find('=');
    if (eq == std::string::npos) continue;
    const auto key = line.substr(0, eq);
    const auto value = line.substr(eq + 1);
    if (key == "salt") { salt_hex = value; encrypted = true; continue; }
    if (key == "nonce") { nonce_hex = value; encrypted = true; continue; }
    if (key == "ciphertext") { cipher_hex = value; encrypted = true; continue; }
    if (key == "version" || key == "kdf" || key == "cipher") continue;
    plain_body << line << "\n";
  }

  std::istringstream body;
  if (encrypted) {
    const auto pass = wallet_passphrase();
    if (!pass.has_value()) {
      return MakeError(ErrorCode::kUnauthorized,
                       "encrypted keystore requires PHANTOMX_WALLET_PASSPHRASE or PHANTOMX_WALLET_PASSPHRASE_FILE");
    }
    auto decrypted = decrypt_keystore_body(salt_hex, nonce_hex, cipher_hex, *pass);
    if (!decrypted.ok()) return decrypted.error();
    body.str(decrypted.value());
  } else {
    body.str(plain_body.str());
  }

  Keystore ks;
  while (std::getline(body, line)) {
    if (line.empty()) continue;
    auto eq = line.find('=');
    if (eq == std::string::npos) continue;
    auto key = line.substr(0, eq);
    auto value = line.substr(eq + 1);

    // New format: account.<label>.secret=...
    if (key.rfind("account.", 0) == 0) {
      const auto rest = key.substr(8);  // after "account."
      auto dot = rest.rfind('.');
      if (dot == std::string::npos) continue;
      const auto label = rest.substr(0, dot);
      const auto field = rest.substr(dot + 1);
      if (field != "secret") continue;
      auto imported = ks.import_account(label, value);
      if (!imported.ok()) return imported.error();
      continue;
    }

    // Legacy format: <role_name>.secret=...
    auto dot = key.rfind('.');
    if (dot == std::string::npos) continue;
    auto role_name = key.substr(0, dot);
    auto field = key.substr(dot + 1);
    if (field != "secret") continue;
    crypto::KeyRole role = crypto::KeyRole::kWalletSigning;
    if (role_name == "wallet_signing") role = crypto::KeyRole::kWalletSigning;
    else if (role_name == "node_identity") role = crypto::KeyRole::kNodeIdentity;
    else if (role_name == "verifier_identity") role = crypto::KeyRole::kVerifierIdentity;
    else continue;
    auto imported = ks.import_secret_hex(role, value);
    if (!imported.ok()) return imported.error();
  }
  // Ensure default account exists if legacy key was loaded.
  if (ks.accounts_.empty()) {
    auto it = ks.keys_.find(static_cast<std::uint8_t>(crypto::KeyRole::kWalletSigning));
    if (it != ks.keys_.end()) ks.accounts_[kDefaultAccount] = it->second;
  }
  return ks;
}

}  // namespace phantomx::wallet