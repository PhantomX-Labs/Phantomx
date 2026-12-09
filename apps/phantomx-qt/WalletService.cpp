#include "WalletService.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <span>
#include <unordered_map>

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QMetaObject>
#include <QPointer>
#include <thread>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonParseError>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSettings>
#include <QSysInfo>
#include <QTextStream>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>

#include "phantomx/blockchain/genesis.hpp"
#include "phantomx/common/config.hpp"
#include "phantomx/common/crypto.hpp"
#include "phantomx/common/paths.hpp"
#include "phantomx/common/serialization.hpp"
#include "phantomx/common/types.hpp"
#include "phantomx/consensus/cpu_mining.hpp"
#include "phantomx/consensus/mining.hpp"
#include "phantomx/database/sqlite_db.hpp"
#include "phantomx/primitives/bech32m.hpp"
#include "phantomx/primitives/block.hpp"
#include "phantomx/primitives/hash.hpp"
#include "phantomx/primitives/merkle.hpp"
#include "phantomx/primitives/transaction.hpp"
#include "phantomx/utxo/tx_builder.hpp"
#include "phantomx/utxo/validation.hpp"
#include "phantomx/wallet/keystore.hpp"

#include <jansson.h>

namespace {

QString errText(const phantomx::Error& e) { return QString::fromStdString(e.to_string()); }
QString toQString(const std::string& s) { return QString::fromStdString(s); }
QString variantText(const QVariant& value, const QString& fallback = QString()) {
  const QString s = value.toString();
  return s.isEmpty() ? fallback : s;
}
double variantNumber(const QVariant& value, double fallback = -1.0) {
  bool ok = false;
  const double n = value.toDouble(&ok);
  return ok && std::isfinite(n) ? n : fallback;
}
// Core getpoiinfo returns strings. Keep the authoritative value verbatim and
// fall back to an explicit sentinel so the UI can never display a stale value.
QString coreField(const std::unordered_map<std::string, std::string>& result, const char* key) {
  const auto it = result.find(key);
  if (it == result.end() || it->second.empty()) return QStringLiteral("not_available");
  return QString::fromStdString(it->second);
}

quint64 unitMultiplier(const QString& unit) {
  const auto u = unit.trimmed().toUpper();
  if (u == "TB") return 1024ULL * 1024ULL * 1024ULL * 1024ULL;
  if (u == "GB") return 1024ULL * 1024ULL * 1024ULL;
  return 1024ULL * 1024ULL; // MB default
}

// Approved thin-worker wire version. New clients never send auth_token and
// must send this version on every pool request.
constexpr int kWorkerProtocolVersion = 2;

bool validWorkerNameChar(QChar ch) {
  return (ch >= QLatin1Char('a') && ch <= QLatin1Char('z')) ||
         (ch >= QLatin1Char('A') && ch <= QLatin1Char('Z')) ||
         (ch >= QLatin1Char('0') && ch <= QLatin1Char('9')) ||
         ch == QLatin1Char('.') || ch == QLatin1Char('_') || ch == QLatin1Char('-');
}

QString normalizeWorkerName(const QString& value) {
  QString out;
  for (const QChar ch : value.trimmed()) {
    if (out.size() >= 64) break;
    out.append(validWorkerNameChar(ch) ? ch : QLatin1Char('-'));
  }
  if (out.isEmpty()) return QStringLiteral("qt-wallet");
  return out;
}

bool isLoopbackHost(const QString& host) {
  const QString h = host.trimmed().toLower();
  return h == QStringLiteral("localhost") || h == QStringLiteral("127.0.0.1") ||
         h == QStringLiteral("::1") || h == QStringLiteral("[::1]") || h.endsWith(QStringLiteral(".local"));
}

QString defaultNodeRpcForNetwork(phantomx::Network n) {
  return QString("http://127.0.0.1:%1").arg(phantomx::default_rpc_port(n));
}

struct LocalWalletAccount {
  QString label;
  std::vector<std::uint8_t> script_pubkey;
};

struct LocalHistoryTx {
  phantomx::Transaction tx;
  phantomx::Hash256Bytes id{};
  std::uint32_t height = 0;
};

// Rebuild sent and received rows from active local blocks. The UTXO table only
// holds unspent outputs, so it cannot show a send once its inputs are spent.
QVariantList localHistoryFromBlocks(phantomx::db::SqliteDb& db,
                                    const std::vector<LocalWalletAccount>& accounts) {
  QVariantList rows;
  auto st = db.prepare("SELECT height, block_blob FROM blocks WHERE active=1 ORDER BY height ASC");
  if (!st.ok()) return rows;
  std::vector<LocalHistoryTx> sources;
  while (true) {
    auto row = st.value().step();
    if (!row.ok() || !row.value()) break;
    auto block = phantomx::deserialize_block(st.value().column_blob(1));
    if (!block.ok()) continue;
    const std::uint32_t height = st.value().column_u32(0);
    for (const auto& tx : block.value().transactions) {
      sources.push_back(LocalHistoryTx{tx, phantomx::txid(tx), height});
    }
  }

  std::unordered_map<std::string, std::vector<phantomx::TxOut>> outputs_by_txid;
  for (const auto& src : sources) {
    outputs_by_txid[phantomx::to_hex(src.id)] = src.tx.outputs;
  }

  for (const auto& src : sources) {
    std::uint64_t total_in = 0;
    std::uint64_t total_out = 0;
    for (const auto& in : src.tx.inputs) {
      auto it = outputs_by_txid.find(phantomx::to_hex(in.prevout.txid));
      if (it == outputs_by_txid.end() || in.prevout.vout >= it->second.size()) continue;
      total_in += it->second[in.prevout.vout].amount_atoms;
    }
    for (const auto& out : src.tx.outputs) total_out += out.amount_atoms;
    const std::uint64_t fee = total_in > total_out ? total_in - total_out : 0;

    for (const auto& account : accounts) {
      bool owns_input = false;
      bool owns_output = false;
      std::uint64_t owned_in = 0;
      std::uint64_t owned_out = 0;
      std::uint32_t first_vout = 0;
      bool have_vout = false;
      for (const auto& in : src.tx.inputs) {
        auto it = outputs_by_txid.find(phantomx::to_hex(in.prevout.txid));
        if (it == outputs_by_txid.end() || in.prevout.vout >= it->second.size()) continue;
        const auto& prev = it->second[in.prevout.vout];
        if (prev.script_pubkey != account.script_pubkey) continue;
        owns_input = true;
        owned_in += prev.amount_atoms;
        if (!have_vout) { first_vout = in.prevout.vout; have_vout = true; }
      }
      for (std::uint32_t i = 0; i < src.tx.outputs.size(); ++i) {
        const auto& out = src.tx.outputs[i];
        if (out.script_pubkey != account.script_pubkey) continue;
        owns_output = true;
        owned_out += out.amount_atoms;
        if (!have_vout) { first_vout = i; have_vout = true; }
      }
      if (!owns_input && !owns_output) continue;
      const bool sent = owned_in >= owned_out;

      QVariantMap m;
      m["txid"] = toQString(phantomx::to_hex(src.id));
      m["vout"] = first_vout;
      m["amount_atoms"] = static_cast<qulonglong>(sent ? owned_in - owned_out : owned_out - owned_in);
      m["fee_atoms"] = static_cast<qulonglong>(fee);
      m["height"] = src.height;
      m["spent"] = sent;
      m["in_mempool"] = false;
      m["account"] = account.label;
      rows.push_back(m);
    }
  }
  return rows;
}

using HeightSample = std::pair<qint64, std::uint32_t>;

void pruneSamples(std::deque<HeightSample>& samples, qint64 now, qint64 windowMs, std::size_t maxSamples) {
  while (samples.size() > maxSamples) samples.pop_front();
  while (!samples.empty() && (now - samples.front().first) > windowMs) samples.pop_front();
}

double rollingBlocksPerSecond(const std::deque<HeightSample>& samples, qint64 minSpanMs) {
  if (samples.size() < 2) return -1.0;
  const auto& first = samples.front();
  const auto& last = samples.back();
  const qint64 dt = last.first - first.first;
  if (dt < minSpanMs) return -1.0;
  const qint64 dh = last.second >= first.second ? static_cast<qint64>(last.second - first.second) : 0;
  if (dh <= 0) return -1.0;
  return static_cast<double>(dh) * 1000.0 / static_cast<double>(dt);
}

}  // namespace

quint64 MiningSettings::bandwidthBytes() const { return bandwidthValue * unitMultiplier(bandwidthUnit); }
QString MiningSettings::displayLimit() const { return QString::number(bandwidthValue) + " " + bandwidthUnit.toUpper(); }
double MiningSettings::declaredMbps() const {
  const double value = static_cast<double>(bandwidthValue);
  const auto u = bandwidthUnit.trimmed().toUpper();
  if (u == "TB") return value * 8.0 * 1024.0 * 1024.0;
  if (u == "GB") return value * 8.0 * 1024.0;
  return value * 8.0;
}

WalletService::WalletService(QObject* parent) : QObject(parent) {
  (void)phantomx::crypto::init();
  pool_network_ = new QNetworkAccessManager(this);
  initFromDefaults();
  rebuildWallet();
  (void)ensureWallet();
  pool_worker_id_ = poolWorkerId();
  if (mining_.enabled) {
    (void)startPoi();
    startPoolShareTimer();
  }
  if (QGuiApplication::instance()) {
    QObject::connect(QGuiApplication::instance(), &QGuiApplication::aboutToQuit, this, [this]() {
      stopPoolShareTimer();
      if (!pool_worker_id_.isEmpty()) (void)markPoolWorkerOffline();
    });
  }
  audit("startup", QStringLiteral("network=%1 datadir=%2 rpc=%3 pool=%4 worker=%5")
                       .arg(network_, datadir_, node_rpc_, mining_.poolApiUrl, pool_worker_id_));
}

void WalletService::initFromDefaults() {
  const auto n = phantomx::Network::kTestnet;
  network_ = QString::fromStdString(std::string(phantomx::network_name(n)));
  datadir_ = QString::fromStdString(phantomx::default_datadir(n).string());
  config_path_ = QString::fromStdString(phantomx::default_config_path(phantomx::default_datadir(n)).string());
  node_rpc_ = defaultNodeRpcForNetwork(n);
  loadConfig();
  applyNetworkDefaults();
}

void WalletService::loadConfig(bool preserve_network) {
  QSettings s(QString::fromStdString((std::filesystem::path(datadir_.toStdString()) / "qt-wallet.ini").string()), QSettings::IniFormat);
  mining_.enabled = s.value("mining/enabled", false).toBool();
  mining_.bandwidthValue = s.value("mining/bandwidthValue", 100).toULongLong();
  mining_.bandwidthUnit = s.value("mining/bandwidthUnit", "MB").toString().toUpper();
  // Domain is the only persisted pool choice. Migrate a legacy poolApiUrl to
  // the domain field once; the token is never loaded or used.
  const QString legacyPoolUrl = s.value("mining/poolApiUrl", "").toString().trimmed();
  mining_.domain = s.value("mining/domain", "").toString().trimmed();
  if (mining_.domain.isEmpty() && !legacyPoolUrl.isEmpty()) {
    const QUrl legacy(legacyPoolUrl);
    mining_.domain = legacy.isValid() && !legacy.host().isEmpty()
                         ? legacy.host() + (legacy.port() > 0 ? QStringLiteral(":") + QString::number(legacy.port()) : QString())
                         : legacyPoolUrl;
  }
  if (mining_.domain.isEmpty()) mining_.domain = QStringLiteral("127.0.0.1:3000");
  mining_.poolApiUrl = poolApiUrlForDomain(mining_.domain);
  mining_.workerName = normalizeWorkerName(s.value("mining/workerName", "qt-wallet").toString());
  if (mining_.bandwidthUnit != "MB" && mining_.bandwidthUnit != "GB" && mining_.bandwidthUnit != "TB") mining_.bandwidthUnit = "MB";
  if (mining_.bandwidthValue == 0) mining_.bandwidthValue = 1;
  poi_running_ = mining_.enabled;
  treasury_address_ = s.value("wallet/treasury_address", "").toString().trimmed();
  auto_sweep_treasury_ = s.value("wallet/auto_sweep_treasury", false).toBool();
  const QString savedRpc = s.value("node/rpc", "").toString().trimmed();

  const auto cfgPath = std::filesystem::path(config_path_.toStdString());
  if (!std::filesystem::exists(cfgPath)) {
    if (!savedRpc.isEmpty()) node_rpc_ = savedRpc;
    return;
  }
  auto loaded = phantomx::Config::load_file(cfgPath);
  if (!loaded.ok()) {
    if (!savedRpc.isEmpty()) node_rpc_ = savedRpc;
    return;
  }
  const auto& cfg = loaded.value();
  auto testnet = cfg.get("testnet");
  auto regtest = cfg.get("regtest");
  auto chain = cfg.get("chain");
  const bool conf_has_network = testnet.has_value() || regtest.has_value() || chain.has_value();
  auto nr = phantomx::resolve_network(false, false, testnet, regtest, chain);
  if (!preserve_network) {
    if (conf_has_network && nr.ok()) {
      network_ = QString::fromStdString(std::string(phantomx::network_name(nr.value())));
      datadir_ = QString::fromStdString(phantomx::default_datadir(nr.value()).string());
      config_path_ = QString::fromStdString(phantomx::default_config_path(phantomx::default_datadir(nr.value())).string());
    } else {
      const auto savedNet = s.value("network/name", "").toString().trimmed();
      if (!savedNet.isEmpty()) {
        auto sn = phantomx::network_from_string(savedNet.toStdString());
        if (sn.has_value()) {
          network_ = QString::fromStdString(std::string(phantomx::network_name(*sn)));
          datadir_ = QString::fromStdString(phantomx::default_datadir(*sn).string());
          config_path_ = QString::fromStdString(phantomx::default_config_path(phantomx::default_datadir(*sn)).string());
        }
      }
    }
  }
  auto rp = cfg.get("rpcport");
  auto rb = cfg.get("rpcbind");
  const auto host = rb.has_value() && *rb != "0.0.0.0" ? QString::fromStdString(*rb) : QStringLiteral("127.0.0.1");
  if (rp.has_value()) node_rpc_ = QString("http://%1:%2").arg(host, QString::fromStdString(*rp));
  if (!savedRpc.isEmpty()) node_rpc_ = savedRpc;
  if (auto rt = cfg.get("rpctoken"); rt.has_value() && !rt->empty()) rpc_token_ = QString::fromStdString(*rt);
  else if (auto pw = cfg.get("rpcpassword"); pw.has_value() && !pw->empty()) rpc_token_ = QString::fromStdString(*pw);
  if (auto tr = cfg.get("treasury"); tr.has_value() && treasury_address_.isEmpty()) treasury_address_ = QString::fromStdString(*tr);
  if (auto pd = cfg.get("poi_domain"); pd.has_value() && mining_.domain.isEmpty()) mining_.domain = QString::fromStdString(*pd);
}

void WalletService::applyNetworkDefaults() {
  auto n = phantomx::network_from_string(network_.toStdString());
  if (!n.has_value()) n = phantomx::Network::kTestnet;
  if (datadir_.isEmpty()) datadir_ = QString::fromStdString(phantomx::default_datadir(*n).string());
  if (config_path_.isEmpty()) config_path_ = QString::fromStdString(phantomx::default_config_path(std::filesystem::path(datadir_.toStdString())).string());
  if (node_rpc_.isEmpty()) node_rpc_ = defaultNodeRpcForNetwork(*n);
}

void WalletService::rebuildWallet() {
  applyNetworkDefaults();
  const auto keystore = std::filesystem::path(keystorePath().toStdString());
  std::error_code ec;
  std::filesystem::create_directories(keystore.parent_path(), ec);
  wallet_ = phantomx::wallet::Wallet(keystore.string(), node_rpc_.toStdString());
  wallet_.set_network(network_.toStdString());
  wallet_.set_rpc_token(rpc_token_.toStdString());
  (void)wallet_.open();
  emit walletChanged();
  emit networkChanged();
}

QString WalletService::keystorePath() const {
  return QString::fromStdString((std::filesystem::path(datadir_.toStdString()) / "wallet" / "wallet.keystore").string());
}

bool WalletService::ensureWallet(QString* error) {
  if (wallet_.has_wallet()) return true;
  const auto p = std::filesystem::path(keystorePath().toStdString());
  if (std::filesystem::exists(p)) {
    // Keystore exists but no key loaded - try open, don't auto-overwrite.
    auto opened = wallet_.open();
    if (opened.ok() && wallet_.has_wallet()) { emit walletChanged(); return true; }
    if (error) *error = opened.ok() ? tr("Keystore exists but no wallet key found.") : errText(opened.error());
    return false;
  }
  auto created = wallet_.create();
  if (!created.ok()) {
    if (error) *error = errText(created.error());
    emit message(errText(created.error()), true);
    return false;
  }
  auto_created_wallet_ = true;
  audit("auto_create_wallet", QString::fromStdString(p.string()));
  emit message(tr("Default wallet created automatically. Please backup your keystore."), false);
  emit walletChanged();
  return true;
}

void WalletService::setNetwork(const QString& network) {
  const auto n = phantomx::network_from_string(network.toStdString());
  if (!n.has_value()) return;
  network_ = QString::fromStdString(std::string(phantomx::network_name(*n)));
  datadir_ = QString::fromStdString(phantomx::default_datadir(*n).string());
  config_path_ = QString::fromStdString(phantomx::default_config_path(phantomx::default_datadir(*n)).string());
  node_rpc_ = defaultNodeRpcForNetwork(*n);
  sync_samples_.clear();
  wallet_scan_samples_.clear();
  wallet_scan_available_ = false;
  wallet_scan_syncing_ = false;
  wallet_scan_blocks_per_second_ = -1.0;
  wallet_scan_eta_seconds_ = -1;
  node_blocks_per_second_ = -1.0;
  node_eta_seconds_ = -1;

  wallet_scan_samples_.clear();
  wallet_scan_available_ = false;
  wallet_scan_syncing_ = false;
  wallet_scan_blocks_per_second_ = -1.0;
  wallet_scan_eta_seconds_ = -1;
  node_blocks_per_second_ = -1.0;
  node_eta_seconds_ = -1;

  {
    QSettings s(QString::fromStdString((std::filesystem::path(datadir_.toStdString()) / "qt-wallet.ini").string()), QSettings::IniFormat);
    s.setValue("network/name", network_);
    s.remove("node/rpc");
  }
  {
    const auto mainIni = phantomx::default_datadir(phantomx::Network::kMainnet) / "qt-wallet.ini";
    QSettings s(QString::fromStdString(mainIni.string()), QSettings::IniFormat);
    s.setValue("network/name", network_);
  }
  loadConfig(true);
  applyNetworkDefaults();
  rebuildWallet();
  (void)ensureWallet();
  audit("set_network", network_);
}

void WalletService::setNodeRpc(const QString& rpc) {
  const QString trimmed = rpc.trimmed();
  if (trimmed.isEmpty() || node_rpc_ == trimmed) return;
  node_rpc_ = trimmed;
  std::error_code ec;
  std::filesystem::create_directories(std::filesystem::path(datadir_.toStdString()), ec);
  QSettings s(QString::fromStdString((std::filesystem::path(datadir_.toStdString()) / "qt-wallet.ini").string()), QSettings::IniFormat);
  s.setValue("node/rpc", node_rpc_);
  s.sync();
  rebuildWallet();
  (void)ensureWallet();
  audit("set_rpc", node_rpc_);
}

void WalletService::setDatadir(const QString& datadir) {
  if (datadir.trimmed().isEmpty() || datadir_ == datadir.trimmed()) return;
  datadir_ = datadir.trimmed();
  config_path_ = QString::fromStdString((std::filesystem::path(datadir_.toStdString()) / "phantomx.conf").string());
  sync_samples_.clear();
  wallet_scan_samples_.clear();
  wallet_scan_available_ = false;
  wallet_scan_syncing_ = false;
  wallet_scan_blocks_per_second_ = -1.0;
  wallet_scan_eta_seconds_ = -1;
  node_blocks_per_second_ = -1.0;
  node_eta_seconds_ = -1;

  wallet_scan_samples_.clear();
  wallet_scan_available_ = false;
  wallet_scan_syncing_ = false;
  wallet_scan_blocks_per_second_ = -1.0;
  wallet_scan_eta_seconds_ = -1;
  node_blocks_per_second_ = -1.0;
  node_eta_seconds_ = -1;

  loadConfig();
  rebuildWallet();
  (void)ensureWallet();
  audit("set_datadir", datadir_);
}

bool WalletService::createWallet(QString* error) {
  rebuildWallet();
  auto created = wallet_.create();
  if (!created.ok()) { if (error) *error = errText(created.error()); emit message(errText(created.error()), true); return false; }
  auto_created_wallet_ = false;
  emit message(tr("Wallet created. Back up your keystore."), false);
  audit("create_wallet", QString::fromStdString(wallet_.keystore_path().string()));
  emit walletChanged();
  return true;
}

bool WalletService::loadWallet(QString* error) {
  rebuildWallet();
  auto opened = wallet_.open();
  if (!opened.ok()) { if (error) *error = errText(opened.error()); emit message(errText(opened.error()), true); return false; }
  if (!wallet_.has_wallet()) { if (error) *error = tr("No wallet key found in keystore."); emit message(*error, true); return false; }
  emit message(tr("Wallet loaded."), false);
  audit("load_wallet", QString::fromStdString(wallet_.keystore_path().string()));
  emit walletChanged();
  return true;
}

bool WalletService::importWallet(const QString& secret_hex, QString* error) {
  rebuildWallet();
  auto imported = wallet_.import_secret(secret_hex.trimmed().toStdString());
  if (!imported.ok()) { if (error) *error = errText(imported.error()); emit message(errText(imported.error()), true); return false; }
  auto_created_wallet_ = false;
  emit message(tr("Wallet imported. Secret key stays local."), false);
  audit("import_wallet", QString::fromStdString(wallet_.keystore_path().string()));
  emit walletChanged();
  return true;
}

bool WalletService::importWalletFile(const QString& sourcePath, QString* error) {
  const QString trimmed = sourcePath.trimmed();
  if (trimmed.isEmpty()) {
    if (error) *error = tr("Keystore file path is empty.");
    return false;
  }

  const std::filesystem::path src(trimmed.toStdString());
  std::error_code ec;
  if (!std::filesystem::is_regular_file(src, ec)) {
    const QString msg = tr("Keystore file not found: %1").arg(trimmed);
    if (error) *error = msg;
    emit message(msg, true);
    return false;
  }

  // Validate before replacing the active keystore so a bad file cannot destroy it.
  auto checked = phantomx::wallet::Keystore::load(src);
  if (!checked.ok()) {
    const QString msg = errText(checked.error());
    if (error) *error = msg;
    emit message(msg, true);
    return false;
  }

  rebuildWallet();
  const auto dest = wallet_.keystore_path();
  bool sameFile = false;
  if (std::filesystem::exists(dest, ec)) {
    std::error_code eq;
    sameFile = std::filesystem::equivalent(src, dest, eq) && !eq;
  }

  if (!sameFile) {
    if (dest.has_parent_path()) {
      std::filesystem::create_directories(dest.parent_path(), ec);
      if (ec) {
        const QString msg = tr("Unable to create keystore directory: %1").arg(QString::fromStdString(ec.message()));
        if (error) *error = msg;
        emit message(msg, true);
        return false;
      }
    }
    std::filesystem::copy_file(src, dest, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
      const QString msg = tr("Keystore import failed: %1").arg(QString::fromStdString(ec.message()));
      if (error) *error = msg;
      emit message(msg, true);
      return false;
    }
  }

  auto opened = wallet_.open();
  if (!opened.ok()) {
    const QString msg = errText(opened.error());
    if (error) *error = msg;
    emit message(msg, true);
    return false;
  }
  if (!wallet_.has_wallet()) {
    const QString msg = tr("No wallet key found in the selected keystore.");
    if (error) *error = msg;
    emit message(msg, true);
    return false;
  }

  auto_created_wallet_ = false;
  emit message(tr("Keystore file imported. Secret keys stay local."), false);
  audit("import_wallet_file", QString::fromStdString(dest.string()));
  emit walletChanged();
  return true;
}

bool WalletService::backupWallet(const QString& destinationPath, QString* error) {
  if (destinationPath.trimmed().isEmpty()) { if (error) *error = tr("Backup path is empty."); return false; }
  auto r = wallet_.backup(std::filesystem::path(destinationPath.toStdString()));
  if (!r.ok()) { if (error) *error = errText(r.error()); emit message(errText(r.error()), true); return false; }
  audit("backup_wallet", destinationPath);
  emit message(tr("Wallet backup saved."), false);
  return true;
}

QStringList WalletService::accountLabels() const {
  QStringList out;
  for (const auto& l : wallet_.account_labels()) out << toQString(l);
  if (out.isEmpty() && wallet_.has_wallet()) out << "default";
  return out;
}

QString WalletService::addressFor(const QString& label) const {
  const auto a = wallet_.address_for(label.toStdString());
  return a.empty() ? address() : toQString(a);
}

QString WalletService::auditPath() const {
  return QString::fromStdString((std::filesystem::path(datadir_.toStdString()) / "wallet" / "audit.md").string());
}

void WalletService::audit(const QString& action, const QString& details) const {
  std::error_code ec;
  const auto p = std::filesystem::path(auditPath().toStdString());
  std::filesystem::create_directories(p.parent_path(), ec);
  QFile f(auditPath());
  if (!f.open(QFile::Append | QFile::Text)) return;
  QTextStream out(&f);
  out << QDateTime::currentDateTimeUtc().toString("yyyy-MM-dd HH:mm:ss 'UTC'") << " | " << action;
  if (!details.isEmpty()) out << " | " << details;
  out << "\n";
}

phantomx::Result<phantomx::rpc::RpcResponse> WalletService::nodeCall(const std::string& method,
                                                                       std::unordered_map<std::string, std::string> params) const {
  auto r = wallet_.call_rpc(method, std::move(params));
  audit("rpc_call", QString("%1 ok=%2").arg(toQString(method), r.ok() ? "true" : "false"));
  return r;
}

void WalletService::updateSyncEstimate() {
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  node_height_ = chain_height_;
  network_height_ = header_height_;

  const std::uint32_t previousHeight = sync_samples_.empty() ? chain_height_ : sync_samples_.back().second;
  if (last_node_block_ms_ == 0 || chain_height_ > previousHeight) last_node_block_ms_ = now;
  if (node_online_) last_successful_sync_ms_ = now;

  sync_samples_.push_back({now, chain_height_});
  pruneSamples(sync_samples_, now, 60 * 1000, 60);
  const double rate = rollingBlocksPerSecond(sync_samples_, 30 * 1000);

  if (network_height_ <= node_height_) {
    syncing_ = false;
    sync_progress_ = node_online_ ? 1.0 : 0.0;
    eta_minutes_ = node_online_ ? 0 : -1;
    node_blocks_per_second_ = rate;
    node_eta_seconds_ = -1;
    return;
  }

  syncing_ = true;
  sync_progress_ = static_cast<double>(node_height_) / static_cast<double>(network_height_);
  if (sync_progress_ > 1.0) sync_progress_ = 1.0;
  node_blocks_per_second_ = rate;
  const std::uint64_t remaining = network_height_ - node_height_;
  node_eta_seconds_ = rate > 0.0 ? static_cast<qint64>(static_cast<double>(remaining) / rate) : -1;
  eta_minutes_ = node_eta_seconds_ >= 0 ? static_cast<int>((node_eta_seconds_ + 30000) / 60000) : -1;
}

void WalletService::updateWalletScanEstimate() {
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  wallet_scan_target_height_ = chain_height_;
  if (!node_online_ || !hasWallet()) {
    wallet_scan_available_ = false;
    wallet_scan_syncing_ = false;
    wallet_scan_blocks_per_second_ = -1.0;
    wallet_scan_eta_seconds_ = -1;
    return;
  }

  auto history = wallet_.history();
  if (!history.ok()) {
    wallet_scan_available_ = false;
    wallet_scan_syncing_ = false;
    wallet_scan_blocks_per_second_ = -1.0;
    wallet_scan_eta_seconds_ = -1;
    return;
  }

  std::uint32_t indexedHeight = 0;
  for (const auto& tx : history.value()) indexedHeight = std::max(indexedHeight, tx.height);
  // A checkpoint mismatch invalidates wallet history: force a full scan from
  // genesis instead of trusting the previously indexed height.
  if (resync_required_) indexedHeight = 0;
  wallet_scan_height_ = indexedHeight;
  wallet_scan_available_ = true;
  last_wallet_scan_ms_ = now;

  wallet_scan_samples_.push_back({now, wallet_scan_height_});
  pruneSamples(wallet_scan_samples_, now, 60 * 1000, 60);
  wallet_scan_blocks_per_second_ = rollingBlocksPerSecond(wallet_scan_samples_, 30 * 1000);

  wallet_scan_syncing_ = wallet_scan_target_height_ > wallet_scan_height_;
  const std::uint64_t remaining = wallet_scan_syncing_ ? wallet_scan_target_height_ - wallet_scan_height_ : 0;
  wallet_scan_eta_seconds_ = wallet_scan_blocks_per_second_ > 0.0
      ? static_cast<qint64>(static_cast<double>(remaining) / wallet_scan_blocks_per_second_)
      : -1;
}

void WalletService::loadLocalChainFallback() {
  using_local_data_ = false;
  data_source_note_.clear();
  local_tx_history_.clear();

  const auto dbPath = std::filesystem::path(datadir_.toStdString()) / "chain.db";
  std::error_code ec;
  if (!std::filesystem::exists(dbPath, ec) || ec) {
    data_source_note_ = tr("Node offline; local chain.db not found.");
    return;
  }

  auto dbRes = phantomx::db::SqliteDb::open_readonly(dbPath);
  if (!dbRes.ok()) {
    data_source_note_ = tr("Node offline; unable to read local chain: %1").arg(errText(dbRes.error()));
    return;
  }
  auto db = std::move(dbRes.value());

  // Tip height from metadata.
  std::uint32_t localHeight = 0;
  auto tipStmt = db.prepare("SELECT value FROM metadata WHERE key='tip_height'");
  if (tipStmt.ok()) {
    auto row = tipStmt.value().step();
    if (row.ok() && row.value()) {
      try { localHeight = static_cast<std::uint32_t>(std::stoul(tipStmt.value().column_text(0))); } catch (...) {}
    }
  }
  if (localHeight == 0) {
    auto hStmt = db.prepare("SELECT MAX(height) FROM blocks WHERE active=1");
    if (hStmt.ok()) {
      auto row = hStmt.value().step();
      if (row.ok() && row.value() && !hStmt.value().column_is_null(0)) {
        localHeight = static_cast<std::uint32_t>(hStmt.value().column_int64(0));
      }
    }
  }

  auto resyncStmt = db.prepare("SELECT value FROM metadata WHERE key='resync_required'");
  if (resyncStmt.ok()) {
    auto row = resyncStmt.value().step();
    if (row.ok() && row.value() && resyncStmt.value().column_text(0) == std::string("true")) {
      resync_required_ = true;
      checkpoint_state_ = QStringLiteral("resync_required");
    }
  }
  auto reasonStmt = db.prepare("SELECT value FROM metadata WHERE key='resync_reason'");
  if (reasonStmt.ok()) {
    auto row = reasonStmt.value().step();
    if (row.ok() && row.value()) resync_reason_ = QString::fromStdString(reasonStmt.value().column_text(0));
  }

  // Build script_pubkeys for wallet accounts.
  std::vector<LocalWalletAccount> accounts;
  for (const auto& info : wallet_.accounts()) {
    std::vector<std::uint8_t> pub;
    if (!phantomx::from_hex(info.public_key_hex, pub) || pub.size() != 32) continue;
    LocalWalletAccount a;
    a.label = QString::fromStdString(info.label);
    a.script_pubkey = phantomx::script_pubkey_for_pubkey(pub);
    accounts.push_back(std::move(a));
  }
  // Fallback to default key if accounts() is empty.
  if (accounts.empty() && wallet_.has_wallet()) {
    const auto pkHex = wallet_.public_key_hex();
    std::vector<std::uint8_t> pub;
    if (phantomx::from_hex(pkHex, pub) && pub.size() == 32) {
      LocalWalletAccount a;
      a.label = QStringLiteral("default");
      a.script_pubkey = phantomx::script_pubkey_for_pubkey(pub);
      accounts.push_back(std::move(a));
    }
  }

  std::uint64_t bal = 0;
  for (const auto& account : accounts) {
    auto st = db.prepare("SELECT amount FROM utxos WHERE script_pubkey=?");
    if (!st.ok()) continue;
    auto bnd = st.value().bind_blob(1, std::span<const std::uint8_t>(account.script_pubkey.data(), account.script_pubkey.size()));
    if (!bnd.ok()) continue;
    while (true) {
      auto row = st.value().step();
      if (!row.ok() || !row.value()) break;
      bal += st.value().column_u64(0);
    }
  }

  QVariantList txs = localHistoryFromBlocks(db, accounts);
  // Sort by height desc, then txid.
  std::stable_sort(txs.begin(), txs.end(), [](const QVariant& a, const QVariant& b) {
    const auto am = a.toMap();
    const auto bm = b.toMap();
    const bool a_pending = am.value("in_mempool").toBool();
    const bool b_pending = bm.value("in_mempool").toBool();
    if (a_pending != b_pending) return a_pending;
    const auto ah = am.value("height").toUInt();
    const auto bh = bm.value("height").toUInt();
    if (ah != bh) return ah > bh;
    return am.value("txid").toString() > bm.value("txid").toString();
  });
  if (txs.size() > 200) txs = txs.mid(0, 200);

  chain_height_ = std::max(chain_height_, localHeight);
  header_height_ = std::max(header_height_, chain_height_);
  node_height_ = chain_height_;
  network_height_ = 0;  // No peer target is available while offline.
  node_blocks_per_second_ = -1.0;
  node_eta_seconds_ = -1;
  wallet_scan_blocks_per_second_ = -1.0;
  wallet_scan_eta_seconds_ = -1;
  balance_atoms_ = bal;
  spendable_balance_atoms_ = bal;
  immature_balance_atoms_ = 0; // local fallback cannot reliably determine maturity
  local_tx_history_ = txs;
  using_local_data_ = true;
  sync_progress_ = localHeight > 0 ? 1.0 : 0.0; // unknown live sync; local data is available
  syncing_ = false;
  eta_minutes_ = -1;
  data_source_note_ = tr("Node offline - showing local blockchain data (height %1, %2 UTXO).")
                          .arg(localHeight)
                          .arg(txs.size());
}

QVariantMap WalletService::refreshNodeStatus() {
  QVariantMap out;
  out["online"] = node_online_;
  out["using_local_data"] = using_local_data_;
  out["data_source_note"] = data_source_note_;
  out["height"] = chain_height_;
  out["headers"] = header_height_;
  out["connections"] = connection_count_;
  out["balance_atoms"] = static_cast<qulonglong>(balance_atoms_);
  out["syncing"] = syncing_;
  out["sync_progress"] = sync_progress_;
  out["eta_minutes"] = eta_minutes_;
  out["node_height"] = node_height_;
  out["network_height"] = network_height_;
  out["node_blocks_per_second"] = node_blocks_per_second_;
  out["node_eta_seconds"] = node_eta_seconds_;
  out["last_node_block_ms"] = last_node_block_ms_;
  out["last_successful_sync_ms"] = last_successful_sync_ms_;
  out["wallet_scan_height"] = wallet_scan_height_;
  out["wallet_scan_target_height"] = wallet_scan_target_height_;
  out["wallet_blocks_per_second"] = wallet_scan_blocks_per_second_;
  out["wallet_eta_seconds"] = wallet_scan_eta_seconds_;
  out["last_wallet_scan_ms"] = last_wallet_scan_ms_;
  out["wallet_scan_available"] = wallet_scan_available_;
  out["resync_required"] = resync_required_;
  out["checkpoint_state"] = checkpoint_state_;
  out["resync_reason"] = resync_reason_;
  out["error"] = rpc_error_;

  bool expected = false;
  if (!refresh_in_progress_.compare_exchange_strong(expected, true)) return out;

  const QString nodeRpc = node_rpc_;
  const QString rpcToken = rpc_token_;
  const QString network = network_;
  QStringList accountPubkeys;
  for (const auto& acc : wallet_.accounts()) accountPubkeys.push_back(QString::fromStdString(acc.public_key_hex));

  QPointer<WalletService> self(this);
  std::thread([self, nodeRpc, rpcToken, network, accountPubkeys]() {
    try {
      struct ResultData {
        bool online = false;
        uint32_t chainHeight = 0;
        uint32_t headerHeight = 0;
        uint32_t connectionCount = 0;
        uint64_t spendableBalance = 0;
        uint64_t immatureBalance = 0;
        bool resyncRequired = false;
        QString checkpointState = QStringLiteral("disabled");
        QString resyncReason;
        QString rpcError;
        qint64 lastNodeBlockMs = 0;
      } r;

      phantomx::wallet::Wallet w({}, nodeRpc.toStdString());
      w.set_network(network.toStdString());
      w.set_rpc_token(rpcToken.toStdString());

      auto h = w.chain_height();
      auto c = w.connection_count();
      r.online = h.ok();
      r.chainHeight = h.ok() ? h.value() : 0;
      r.connectionCount = c.ok() ? c.value() : 0;
      if (!h.ok()) r.rpcError = errText(h.error());

      r.headerHeight = r.chainHeight;
      auto bc = w.call_rpc("getblockchaininfo", {});
      if (bc.ok()) {
        r.online = true;
        r.rpcError.clear();
        const auto& rr = bc.value().result;
        try {
          if (auto it = rr.find("headers"); it != rr.end()) r.headerHeight = static_cast<uint32_t>(std::stoul(it->second));
          if (auto it = rr.find("blocks"); it != rr.end()) r.chainHeight = std::max(r.chainHeight, static_cast<uint32_t>(std::stoul(it->second)));
          if (auto it = rr.find("blocktime"); it != rr.end()) {
            const auto seconds = std::stoull(it->second);
            if (seconds > 0) r.lastNodeBlockMs = static_cast<qint64>(seconds) * 1000;
          }
          if (auto it = rr.find("resync_required"); it != rr.end()) r.resyncRequired = it->second == "true";
          if (auto it = rr.find("assumeutxo_state"); it != rr.end()) r.checkpointState = QString::fromStdString(it->second);
          if (auto it = rr.find("assumeutxo_reason"); it != rr.end()) r.resyncReason = QString::fromStdString(it->second);
        } catch (...) {}
      }
      if (r.headerHeight < r.chainHeight) r.headerHeight = r.chainHeight;

      bool balanceOk = accountPubkeys.empty();
      if (r.online) {
        for (const auto& pub : accountPubkeys) {
          std::unordered_map<std::string, std::string> params;
          params["public_key_hex"] = pub.toStdString();
          auto resp = w.call_rpc("getbalance", params);
          if (!resp.ok()) continue;
          balanceOk = true;
          const auto& rr = resp.value().result;
          uint64_t spendable = 0;
          uint64_t immature = 0;
          if (auto it = rr.find("spendable_atoms"); it != rr.end()) { try { spendable = static_cast<uint64_t>(std::stoull(it->second)); } catch (...) {} }
          else if (auto it2 = rr.find("atoms"); it2 != rr.end()) { try { spendable = static_cast<uint64_t>(std::stoull(it2->second)); } catch (...) {} }
          if (auto it = rr.find("immature_atoms"); it != rr.end()) { try { immature = static_cast<uint64_t>(std::stoull(it->second)); } catch (...) {} }
          r.spendableBalance += spendable;
          r.immatureBalance += immature;
        }
      }

      QMetaObject::invokeMethod(self.data(), [self, r, balanceOk]() {
        if (!self) return;
        self->rpc_error_ = r.rpcError;
        self->resync_required_ = r.resyncRequired;
        self->checkpoint_state_ = r.checkpointState;
        self->resync_reason_ = r.resyncReason;

        if (r.online) {
          self->rpc_fail_streak_ = 0;
          self->node_online_ = true;
          self->chain_height_ = r.chainHeight;
          self->connection_count_ = r.connectionCount;
          self->header_height_ = r.headerHeight;
          if (r.lastNodeBlockMs > 0) self->last_node_block_ms_ = r.lastNodeBlockMs;
          if (balanceOk) {
            self->spendable_balance_atoms_ = r.spendableBalance;
            self->immature_balance_atoms_ = r.immatureBalance;
            self->balance_atoms_ = r.spendableBalance + r.immatureBalance;
          }
          self->using_local_data_ = false;
          self->data_source_note_.clear();
          self->local_tx_history_.clear();
          self->updateSyncEstimate();
          self->updateWalletScanEstimate();
          self->maybeAutoSweep();
        } else {
          // Debounce transient RPC failures to avoid red/yellow flicker and balance reset.
          ++self->rpc_fail_streak_;
          if (self->rpc_fail_streak_ >= 3 || !self->node_online_) {
            self->node_online_ = false;
            self->chain_height_ = r.chainHeight;
            self->connection_count_ = r.connectionCount;
            self->header_height_ = r.headerHeight;
            if (balanceOk) {
              self->spendable_balance_atoms_ = r.spendableBalance;
              self->immature_balance_atoms_ = r.immatureBalance;
              self->balance_atoms_ = r.spendableBalance + r.immatureBalance;
            }
            self->loadLocalChainFallback();
          }
          // else keep previous online/balances/heights on transient failure
        }

        self->refresh_in_progress_.store(false);
        emit self->rpcStatusChanged();
        emit self->walletChanged();
      }, Qt::QueuedConnection);
    } catch (...) {
      if (auto* obj = self.data()) {
        QMetaObject::invokeMethod(obj, [self]() {
          if (self) self->refresh_in_progress_.store(false);
        }, Qt::QueuedConnection);
      }
    }
  }).detach();

  return out;
}

QVariantMap WalletService::sendToAddress(const QString& destination, quint64 amountAtoms, quint64 feeAtoms) {
  QVariantMap out;
  out["ok"] = false;
  auto r = wallet_.send(destination.trimmed().toStdString(), static_cast<std::uint64_t>(amountAtoms), static_cast<std::uint64_t>(feeAtoms));
  if (!r.ok()) {
    out["error"] = errText(r.error());
    emit message(out["error"].toString(), true);
    return out;
  }
  out["ok"] = true;
  out["txid"] = toQString(r.value());
  emit message(tr("Transaction sent: %1").arg(out["txid"].toString()), false);
  audit("send", QString("to=%1 amount=%2 fee=%3 txid=%4").arg(destination).arg(amountAtoms).arg(feeAtoms).arg(out["txid"].toString()));
  refreshNodeStatus();
  return out;
}

QVariantList WalletService::transactionHistory() {
  if (!node_online_ && using_local_data_) return local_tx_history_;
  const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
  const bool stale = !(tx_history_cache_ms_ > 0 && nowMs - tx_history_cache_ms_ < 5000);
  if (stale) {
    bool expected = false;
    if (tx_history_refreshing_.compare_exchange_strong(expected, true)) {
      QPointer<WalletService> self(this);
      const QString nodeRpc = node_rpc_;
      const QString rpcToken = rpc_token_;
      const QString network = network_;
      std::thread([self, nodeRpc, rpcToken, network]() {
        QVariantList list;
        bool ok = false;
        try {
          phantomx::wallet::Wallet w({}, nodeRpc.toStdString());
          w.set_network(network.toStdString());
          w.set_rpc_token(rpcToken.toStdString());
          auto h = w.history();
          ok = h.ok();
          if (ok) {
            for (const auto& tx : h.value()) {
              QVariantMap m;
              m["txid"] = toQString(tx.txid);
              m["vout"] = tx.vout;
              m["amount_atoms"] = static_cast<qulonglong>(tx.amount_atoms);
              m["fee_atoms"] = static_cast<qulonglong>(tx.fee_atoms);
              m["height"] = tx.height;
              m["spent"] = tx.spent;
              m["in_mempool"] = tx.in_mempool;
              m["account"] = toQString(tx.account);
              list.push_back(m);
            }
          }
        } catch (...) {
          ok = false;
        }
        QMetaObject::invokeMethod(self.data(), [self, list = std::move(list), ok]() {
          if (!self) return;
          self->tx_history_refreshing_.store(false);
          if (ok) {
            self->tx_history_cache_ = list;
            self->tx_history_cache_ms_ = QDateTime::currentMSecsSinceEpoch();
            emit self->walletChanged();
          }
          // On failure keep previous cache; a later refresh will retry.
        }, Qt::QueuedConnection);
      }).detach();
    }
  }
  return tx_history_cache_;
}

void WalletService::setMiningSettings(const MiningSettings& settings) {
  const bool wasEnabled = mining_.enabled;
  const QString previousWorkerId = pool_worker_id_;
  const QString previousPoolUrl = mining_.poolApiUrl;
  const quint64 previousBandwidthBytes = mining_.bandwidthBytes();
  const QString previousDomain = poolDomain();

  mining_ = settings;
  if (mining_.bandwidthUnit != "MB" && mining_.bandwidthUnit != "GB" && mining_.bandwidthUnit != "TB") mining_.bandwidthUnit = "MB";
  if (mining_.bandwidthValue == 0) mining_.bandwidthValue = 1;
  mining_.domain = poolDomain();
  mining_.poolApiUrl = poolApiUrlForDomain(mining_.domain);
  mining_.workerName = normalizeWorkerName(mining_.workerName);

  pool_worker_id_ = poolWorkerId();
  poi_running_ = mining_.enabled;
  // Bandwidth and domain are both node-side scoring inputs and pool-side
  // registration metadata. Detect the change before the registration branch so
  // a running worker re-announces its real capacity to the pool as well.
  const bool nodeScoringChanged = mining_.enabled &&
      (mining_.bandwidthBytes() != previousBandwidthBytes || mining_.domain != previousDomain);
  saveMiningConfig();

  const bool poolSwitched = mining_.poolApiUrl != previousPoolUrl || pool_worker_id_ != previousWorkerId;
  if (!mining_.enabled && wasEnabled) {
    (void)markPoolWorkerOffline(previousWorkerId.isEmpty() ? pool_worker_id_ : previousWorkerId, previousPoolUrl);
    clearPoolSessionState();
  }
  if (mining_.enabled) {
    if (poolSwitched && !previousWorkerId.isEmpty()) {
      // Offline the OLD pool, then drop cached state. D10 makes the worker ID
      // pool-scoped, so a domain change can never reuse a previous session.
      (void)markPoolWorkerOffline(previousWorkerId, previousPoolUrl);
      clearPoolSessionState();
    }
    if (poolSwitched || nodeScoringChanged) (void)registerPoolWorker();
    startPoolShareTimer();
    // A declared limit is not measured throughput. Run an informational
    // LibreSpeed-compatible probe so the wallet can show both values honestly.
    QTimer::singleShot(0, this, [this]() { runPoolMeasurement(); });
  } else {
    stopPoolShareTimer();
  }

  // Bandwidth and domain are node-side scoring inputs. Applying them while PoI
  // is already running must update the daemon participant immediately;
  // otherwise getpoiinfo keeps scoring the previous bandwidth while the wallet
  // shows the new setting. A fresh startpoi call is identity-bound and keeps
  // the existing pool session authorization.
  if (nodeScoringChanged) {
    ++mining_generation_;
    const auto updated = nodeCall("startpoi", poiStartParams());
    audit("poi_settings_node", updated.ok()
                                   ? QStringLiteral("updated limit=%1").arg(mining_.displayLimit())
                                   : QStringLiteral("update_failed limit=%1 error=%2")
                                         .arg(mining_.displayLimit(), errText(updated.error())));
  }

  audit("poi_settings", QStringLiteral("enabled=%1 limit=%2 domain=%3 worker=%4")
                            .arg(mining_.enabled ? "true" : "false", mining_.displayLimit(), mining_.domain, pool_worker_id_));
  emit miningChanged();
}

QString WalletService::poolDomain() const {
  QString domain = mining_.domain.trimmed();
  if (!domain.isEmpty()) return domain;
  // Legacy migration only: old configurations stored a URL instead of a
  // domain. Derive the authority so the domain remains the single input.
  const QUrl legacy(mining_.poolApiUrl.trimmed());
  if (legacy.isValid() && !legacy.host().isEmpty()) {
    domain = legacy.host();
    if (legacy.port() > 0) domain += QStringLiteral(":") + QString::number(legacy.port());
    return domain;
  }
  return QStringLiteral("127.0.0.1:3000");
}

QString WalletService::poolApiUrlForDomain(const QString& poolDomain) const {
  QString input = poolDomain.trimmed();
  if (input.isEmpty()) input = QStringLiteral("127.0.0.1:3000");
  QString explicitScheme;
  QString authority = input;
  if (authority.contains(QStringLiteral("://"))) {
    const QUrl parsed(authority);
    if (parsed.isValid() && !parsed.host().isEmpty()) {
      explicitScheme = parsed.scheme().toLower();
      authority = parsed.host();
      if (parsed.port() > 0) authority += QStringLiteral(":") + QString::number(parsed.port());
    }
  }
  int port = 443;
  const auto colon = authority.lastIndexOf(QLatin1Char(':'));
  if (colon > 0 && authority.mid(colon + 1).toInt() > 0) {
    port = authority.mid(colon + 1).toInt();
    authority = authority.left(colon);
  }
  const bool loopback = isLoopbackHost(authority);
  QString scheme = explicitScheme;
  if (scheme != QStringLiteral("http") && scheme != QStringLiteral("https")) {
    scheme = loopback ? QStringLiteral("http") : QStringLiteral("https");
  }
  if (loopback && port == 443 && scheme == QStringLiteral("http")) port = 3000;
  if (explicitScheme.isEmpty() && !loopback && scheme == QStringLiteral("https")) {
    // keep explicit/derived port
  }
  return scheme + QStringLiteral("://") + authority + QStringLiteral(":") + QString::number(port);
}

QString WalletService::poolIdForDomain(const QString& poolDomain) {
  // Canonical pool ID: first 8 bytes of SHA256d("PHX/pool/id/v1|host:port").
  // The domain is the only identity input; scheme, path, and worker data never
  // change it, and no secret or registry is involved.
  QString authority = poolDomain.trimmed();
  QUrl parsed(authority.contains(QStringLiteral("://")) ? authority : QStringLiteral("http://") + authority);
  if (parsed.isValid() && !parsed.host().isEmpty()) {
    authority = parsed.host().toLower();
    const int port = parsed.port() > 0 ? parsed.port() : 80;
    authority += QStringLiteral(":") + QString::number(port);
  }
  const QByteArray material = (QStringLiteral("PHX/pool/id/v1|") + authority).toUtf8();
  const QByteArray once = QCryptographicHash::hash(material, QCryptographicHash::Sha256);
  const QByteArray twice = QCryptographicHash::hash(once, QCryptographicHash::Sha256);
  return QString::fromLatin1(twice.left(8).toHex());
}

QString WalletService::poolWorkerId() const {
  // D10: scope every worker by pool so the same name/address in two pools is
  // two separate ledger identities instead of a collision.
  const QString poolId = poolIdForDomain(poolDomain());
  const QString reward = address().trimmed().isEmpty() ? QStringLiteral("local") : address().trimmed();
  return poolId + QStringLiteral("/") + reward + QStringLiteral(".") + mining_.workerName;
}

void WalletService::clearPoolSessionState() {
  // D11: never let a stale pool session, rate, or local counter survive a
  // domain/worker change. Invalidate in-flight HTTP work as well.
  ++mining_generation_;
  pool_status_ = QStringLiteral("Not connected");
  pool_last_error_.clear();
  pool_shares_ = 0;
  pool_units_ = 0;
  pool_last_seen_ms_ = 0;
  pool_last_refresh_ms_ = 0;
  pool_last_measurement_ms_ = 0;
  pool_session_authorized_ = false;
  pool_session_status_ = QStringLiteral("Not authorized");
  pool_session_error_.clear();
  pool_session_token_.clear();
  pool_certificate_hash_.clear();
  pool_evidence_hash_.clear();
  pool_reward_address_.clear();
  pool_session_epoch_ = 0;
  pool_poi_rate_ = 0.0;
  pool_share_rate_ = 0.0;
  pool_network_poi_rate_ = 0.0;
  pool_network_poi_target_ = 0.0;
  local_cumulative_units_ = 0;
  local_cumulative_shares_ = 0;
}

int WalletService::scoreMilli(const QString& value) {
  QString clean = value.trimmed();
  if (clean.isEmpty() || clean == QStringLiteral("Not Available")) return 0;
  if (clean.endsWith('%')) clean.chop(1);
  bool ok = false;
  const double percent = clean.toDouble(&ok);
  if (!ok || !std::isfinite(percent) || percent < 0.0) return 0;
  const long long milli = std::lround(percent * 1000.0);
  return static_cast<int>(std::clamp<long long>(milli, 0, 100000));
}

QVariantMap WalletService::poolRequest(const QString& method, const QString& path, const QJsonObject& body,
                                       const QString& baseUrl) {
  QVariantMap out;
  out["ok"] = false;
  if (!pool_network_) pool_network_ = new QNetworkAccessManager(this);

  QString base = baseUrl.trimmed().isEmpty() ? mining_.poolApiUrl.trimmed() : baseUrl.trimmed();
  while (base.endsWith('/')) base.chop(1);
  QUrl url(base + path);
  if (!url.isValid() || url.host().isEmpty() || (url.scheme() != QStringLiteral("http") && url.scheme() != QStringLiteral("https"))) {
    out["error"] = tr("Invalid pool API URL");
    return out;
  }

  QNetworkRequest request(url);
  request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
  QByteArray payload;
  if (method != QStringLiteral("GET")) payload = QJsonDocument(body).toJson(QJsonDocument::Compact);

  QNetworkReply* reply = method == QStringLiteral("GET") ? pool_network_->get(request) : pool_network_->post(request, payload);
  QEventLoop loop;
  QTimer timeout;
  timeout.setSingleShot(true);
  QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
  QObject::connect(&timeout, &QTimer::timeout, &loop, [reply, &loop]() {
    reply->abort();
    loop.quit();
  });
  timeout.start(30000);
  loop.exec();
  if (timeout.isActive()) timeout.stop();

  const QByteArray raw = reply->readAll();
  const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
  out["http_status"] = status;
  const QString replyError = reply->error() != QNetworkReply::NoError ? reply->errorString() : QString();

  QJsonParseError parseError;
  const QJsonDocument doc = QJsonDocument::fromJson(raw, &parseError);
  if (parseError.error == QJsonParseError::NoError && doc.isObject()) {
    const QJsonObject obj = doc.object();
    out["body"] = obj.toVariantMap();
    const bool ok = obj.value(QStringLiteral("ok")).toBool(true);
    out["ok"] = ok;
    if (!ok) out["error"] = obj.value(QStringLiteral("error")).toString(replyError.isEmpty() ? tr("Pool request rejected") : replyError);
    reply->deleteLater();
    return out;
  }

  if (!replyError.isEmpty()) {
    out["error"] = replyError;
    reply->deleteLater();
    return out;
  }

  out["error"] = parseError.error != QJsonParseError::NoError ? parseError.errorString() : tr("Pool API returned invalid JSON");
  reply->deleteLater();
  return out;
}

QVariantMap WalletService::registerPoolWorker() {
  pool_worker_id_ = poolWorkerId();
  const QString reward = address().trimmed().isEmpty() ? QStringLiteral("local") : address().trimmed();

  QJsonObject meta;
  meta[QStringLiteral("pool_domain")] = mining_.domain;
  meta[QStringLiteral("bandwidth_limit")] = mining_.displayLimit();
  meta[QStringLiteral("declared_mbps")] = mining_.declaredMbps();
  meta[QStringLiteral("network")] = network();
  // Capability advertisement only (no reward/consensus change). Pure PoI devices
  // (ESP32/NAS/router) remain fully supported with accelerator=none.
  meta[QStringLiteral("device_class")] = QStringLiteral("desktop");
  meta[QStringLiteral("accelerator")] = QStringLiteral("none");
  meta[QStringLiteral("cpu_boost_enabled")] = false;

  QJsonObject body;
  body[QStringLiteral("protocol_version")] = kWorkerProtocolVersion;
  body[QStringLiteral("pool_id")] = poolIdForDomain(mining_.domain);
  body[QStringLiteral("pool_domain")] = mining_.domain;
  body[QStringLiteral("worker_id")] = pool_worker_id_;
  body[QStringLiteral("operator_id")] = reward;
  body[QStringLiteral("role")] = QStringLiteral("poi_worker");
  body[QStringLiteral("worker_name")] = mining_.workerName;
  body[QStringLiteral("address")] = reward;
  body[QStringLiteral("capacity_bytes")] = static_cast<qint64>(mining_.bandwidthBytes());
  body[QStringLiteral("declared_mbps")] = mining_.declaredMbps();
  body[QStringLiteral("meta")] = meta;

  const QVariantMap out = poolRequest(QStringLiteral("POST"), QStringLiteral("/api/poi/register"), body);
  if (out.value(QStringLiteral("ok")).toBool()) {
    pool_status_ = QStringLiteral("Registered");
    pool_last_error_.clear();
    audit(QStringLiteral("pool_register"), pool_worker_id_ + QStringLiteral(" address=") + reward +
                                               QStringLiteral(" capacity=") + mining_.displayLimit());
  } else {
    pool_status_ = QStringLiteral("Register failed");
    pool_last_error_ = out.value(QStringLiteral("error")).toString();
    emit message(tr("PoI pool registration failed: %1").arg(pool_last_error_), true);
  }
  emit miningChanged();
  return out;
}

std::unordered_map<std::string, std::string> WalletService::poiStartParams() const {
  std::unordered_map<std::string, std::string> params{{"bandwidth_bytes", std::to_string(mining_.bandwidthBytes())},
                                                      {"bandwidth_value", std::to_string(mining_.bandwidthValue)},
                                                      {"bandwidth_unit", mining_.bandwidthUnit.toStdString()}};
  if (!mining_.domain.trimmed().isEmpty()) params["domain"] = mining_.domain.trimmed().toStdString();
  const auto reward = address().trimmed();
  if (!reward.isEmpty()) {
    params["reward_address"] = reward.toStdString();
    params["owner_address"] = reward.toStdString();
  }
  for (const auto& [key, value] : poiIdentityParams(reward)) params[key] = value;
  return params;
}

std::unordered_map<std::string, std::string> WalletService::poiIdentityParams(const QString& reward) const {
  std::unordered_map<std::string, std::string> params;
  const std::string participant = reward.isEmpty() ? "local" : reward.toStdString();
  const std::string machine = QSysInfo::machineHostName().toStdString();
  params["participant"] = participant;
  params["machine_id"] = machine;
  if (auto kp = wallet_.key_pair(); kp.has_value()) {
    const auto ts = static_cast<std::uint64_t>(std::time(nullptr));
    const std::string message = "PHX/poi/identity/v1|" + reward.toStdString() + "|" + machine + "|" + participant + "|" + std::to_string(ts);
    auto signature = phantomx::crypto::sign(
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(message.data()), message.size()), kp->sec);
    if (signature.ok()) {
      params["identity_pubkey"] = phantomx::crypto::serialize_public_key_hex(kp->pub);
      params["identity_sig"] = phantomx::crypto::serialize_signature_hex(signature.value());
      params["identity_ts"] = std::to_string(ts);
    }
  }
  return params;
}

bool WalletService::staleGeneration(quint64 generation) const {
  return generation != mining_generation_ || !mining_.enabled;
}

QVariantMap WalletService::submitPoolShare() {
  QVariantMap out;
  out["ok"] = false;
  const quint64 generation = mining_generation_;
  if (!mining_.enabled || pool_worker_id_.isEmpty()) {
    out["error"] = tr("PoI pool worker is not registered");
    return out;
  }
  bool expected = false;
  if (!pool_share_submitting_.compare_exchange_strong(expected, true)) {
    out["error"] = QStringLiteral("in_progress");
    return out;
  }

  const QString workerId = pool_worker_id_;
  const QString poolApi = mining_.poolApiUrl.trimmed();
  const QString rewardAddr = address().trimmed();
  const QString domain = mining_.domain;
  const QString rpc = node_rpc_;
  const QString tok = rpc_token_;
  const QString net = network_;
  QPointer<WalletService> self(this);

  std::thread([self, generation, workerId, poolApi, rewardAddr, domain, rpc, tok, net]() {
    auto finish = [self](const std::function<void(WalletService&)>& fn) {
      QMetaObject::invokeMethod(self.data(), [self, fn]() {
        if (!self) return;
        fn(*self);
        self->pool_share_submitting_.store(false);
        emit self->miningChanged();
      }, Qt::QueuedConnection);
    };
    try {
    auto fail = [&](const QString& status, const QString& err, bool unauth = false) {
      finish([status, err, unauth](WalletService& s) {
        // Keep last known good status on transient failures to avoid UI flicker/reset.
        const bool transientNet = err.contains(QStringLiteral("Timeout"), Qt::CaseInsensitive) ||
                                  err.contains(QStringLiteral("timed out"), Qt::CaseInsensitive) ||
                                  err.contains(QStringLiteral("Operation canceled"), Qt::CaseInsensitive) ||
                                  err.contains(QStringLiteral("Connection refused"), Qt::CaseInsensitive) ||
                                  err.contains(QStringLiteral("temporarily unavailable"), Qt::CaseInsensitive);
        const bool keepSession = s.pool_session_authorized_ ||
                                 s.pool_status_ == QStringLiteral("Session authorized") ||
                                 s.pool_status_ == QStringLiteral("Registered");
        if (keepSession) {
          // keep status; only surface non-transient errors
          if (!transientNet) s.pool_last_error_ = err;
        } else {
          s.pool_status_ = status;
          s.pool_last_error_ = err;
        }
        if (unauth) {
          s.pool_session_authorized_ = false;
          s.pool_session_status_ = QStringLiteral("Not authorized");
          if (!err.isEmpty()) s.pool_last_error_ = err;
        }
      });
    };

    // Temp wallet for RPC in background thread
    phantomx::wallet::Wallet w({}, rpc.toStdString());
    w.set_network(net.toStdString());
    w.set_rpc_token(tok.toStdString());

    auto info = w.call_rpc("getpoiinfo", {});
    if (!info.ok()) { fail(QStringLiteral("PoI RPC unavailable"), errText(info.error()), false); return; }
    const auto& r = info.value().result;
    auto field = [&r](const char* key) -> QString {
      const auto it = r.find(key);
      return it == r.end() ? QString() : QString::fromStdString(it->second);
    };
    bool parsed = false;
    int epoch = field("epoch").toInt(&parsed);
    if (!parsed || epoch < 0) epoch = 1;
    int score = field("score").toInt(&parsed);
    if (!parsed || score <= 0) score = 1;

    QString evidence = field("last_block_hash");
    if (evidence.isEmpty() || evidence == QStringLiteral("Not Available")) {
      auto best = w.call_rpc("getbestblockhash", {});
      if (best.ok()) {
        const auto it = best.value().result.find("best_block_hash");
        if (it != best.value().result.end()) evidence = QString::fromStdString(it->second);
      }
    }
    if (evidence.isEmpty() || evidence == QStringLiteral("Not Available")) evidence = QStringLiteral("not_available");

    const qint64 stamp = QDateTime::currentMSecsSinceEpoch();
    const QString material = evidence + QStringLiteral("|") + QString::number(epoch) + QStringLiteral("|") +
                             QString::number(score) + QStringLiteral("|") + QString::number(stamp) + QStringLiteral("|") + workerId;
    const QString digest = QString::fromLatin1(QCryptographicHash::hash(material.toUtf8(), QCryptographicHash::Sha256).toHex());

    QJsonObject body;
    body[QStringLiteral("protocol_version")] = kWorkerProtocolVersion;
    body[QStringLiteral("pool_id")] = poolIdForDomain(domain);
    body[QStringLiteral("worker_id")] = workerId;
    body[QStringLiteral("role")] = QStringLiteral("poi_worker");
    body[QStringLiteral("epoch")] = epoch;
    body[QStringLiteral("units")] = score;
    body[QStringLiteral("evidence_hash_hex")] = digest;
    body[QStringLiteral("bandwidth_milli")] = scoreMilli(field("score_bandwidth"));
    body[QStringLiteral("uptime_milli")] = scoreMilli(field("score_uptime"));
    body[QStringLiteral("latency_milli")] = scoreMilli(field("score_latency"));
    body[QStringLiteral("relay_milli")] = scoreMilli(field("score_relay"));
    body[QStringLiteral("score_milli")] = std::clamp(score * 1000, 0, 100000);

    // HTTP POST to pool (background thread, own NAM)
    QString base = poolApi;
    while (base.endsWith('/')) base.chop(1);
    QUrl url(base + QStringLiteral("/api/poi/submit"));
    QVariantMap responseBody;
    QString httpErr;
    bool httpOk = false;
    if (!url.isValid() || (url.scheme() != QStringLiteral("http") && url.scheme() != QStringLiteral("https"))) {
      httpErr = QStringLiteral("Invalid pool API URL");
    } else {
      QNetworkAccessManager nam;
      QNetworkRequest request(url);
      request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
      QNetworkReply* reply = nam.post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
      QEventLoop loop;
      QTimer timeout; timeout.setSingleShot(true);
      QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
      QObject::connect(&timeout, &QTimer::timeout, &loop, [reply, &loop]() { reply->abort(); loop.quit(); });
      timeout.start(30000);
      loop.exec();
      const QByteArray raw = reply->readAll();
      const QString replyError = reply->error() != QNetworkReply::NoError ? reply->errorString() : QString();
      QJsonParseError pe;
      const QJsonDocument doc = QJsonDocument::fromJson(raw, &pe);
      if (pe.error == QJsonParseError::NoError && doc.isObject()) {
        responseBody = doc.object().toVariantMap();
        httpOk = responseBody.contains(QStringLiteral("ok")) ? responseBody.value(QStringLiteral("ok")).toBool() : true;
        if (!httpOk) {
          const QString e = responseBody.value(QStringLiteral("error")).toString();
          httpErr = e.isEmpty() ? (replyError.isEmpty() ? QStringLiteral("Pool request rejected") : replyError) : e;
        }
      } else if (!replyError.isEmpty()) {
        httpErr = replyError;
      } else {
        httpErr = QStringLiteral("Pool API returned invalid JSON");
      }
      reply->deleteLater();
    }

    if (!httpOk) { fail(QStringLiteral("Submit failed"), httpErr, false); return; }

    // Authorize session via RPC in background
    const QString token = responseBody.value(QStringLiteral("session_token")).toString().trimmed();
    const QString certificate = responseBody.value(QStringLiteral("certificate_hash")).toString().trimmed();
    const QString poolReward = responseBody.value(QStringLiteral("pool_reward_address")).toString().trimmed();
    bool authorized = false;
    QString authStatus = QStringLiteral("Not authorized");
    QString authErr;
    if (!token.isEmpty() && !certificate.isEmpty() && !poolReward.isEmpty()) {
      auto numeric = [](const QVariant& value) -> std::string {
        bool ok = false; const double n = value.toDouble(&ok);
        return ok && std::isfinite(n) ? std::to_string(n) : std::string{"0"};
      };
      auto whole = [](const QVariant& value) -> std::string {
        bool ok = false; const qulonglong n = value.toULongLong(&ok);
        return ok ? std::to_string(n) : std::string{"0"};
      };
      std::unordered_map<std::string, std::string> params;
      params["worker_id"] = workerId.toStdString();
      params["reward_address"] = rewardAddr.toStdString();
      params["epoch"] = std::to_string(epoch);
      params["units"] = numeric(static_cast<double>(score));
      params["evidence_hash_hex"] = digest.toStdString();
      params["session_token"] = token.toStdString();
      params["certificate_hash"] = certificate.toStdString();
      params["pool_reward_address"] = poolReward.toStdString();
      params["poi_rate"] = numeric(responseBody.value(QStringLiteral("poi_rate")));
      params["share_rate"] = numeric(responseBody.value(QStringLiteral("share_rate")));
      params["network_poi_rate"] = numeric(responseBody.value(QStringLiteral("network_poi_rate")));
      params["network_poi_target"] = numeric(responseBody.value(QStringLiteral("network_poi_target")));
      params["cumulative_units"] = whole(responseBody.value(QStringLiteral("cumulative_units")));
      params["cumulative_shares"] = whole(responseBody.value(QStringLiteral("cumulative_shares")));
      auto auth = w.call_rpc("poi_session_heartbeat", params);
      const std::string ns = (auth.ok() && auth.value().result.count("status")) ? auth.value().result.at("status") : "";
      authorized = ns == "authorized" || ns == "not_required";
      if (authorized) authStatus = ns == "not_required" ? QStringLiteral("Not required") : QStringLiteral("Authorized");
      else authErr = auth.ok() ? QStringLiteral("Node did not authorize the pool session") : errText(auth.error());
    } else {
      authErr = QStringLiteral("Pool session certificate missing fields");
    }

    // Best-effort CPU boost challenge (PoI verify flow) so P_display/P_live include boost.
    // Runs in this background thread; never affects share submission result.
    try {
      QNetworkAccessManager nam2;
      auto postJson = [&](const QString& path, const QJsonObject& obj) -> QJsonObject {
        QUrl u(base + path);
        QNetworkRequest req(u);
        req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        QNetworkReply* rep = nam2.post(req, QJsonDocument(obj).toJson(QJsonDocument::Compact));
        QEventLoop loop2; QTimer to2; to2.setSingleShot(true);
        QObject::connect(rep, &QNetworkReply::finished, &loop2, &QEventLoop::quit);
        QObject::connect(&to2, &QTimer::timeout, &loop2, [&]() { rep->abort(); loop2.quit(); });
        to2.start(30000);
        loop2.exec();
        const QByteArray raw = rep->readAll();
        rep->deleteLater();
        const auto doc = QJsonDocument::fromJson(raw);
        return doc.isObject() ? doc.object() : QJsonObject{};
      };
      QJsonObject startBody;
      startBody[QStringLiteral("worker_id")] = workerId;
      startBody[QStringLiteral("address")] = rewardAddr;
      startBody[QStringLiteral("coin_id")] = QStringLiteral("PHX");
      startBody[QStringLiteral("max_bytes_hint")] = 1048576;
      const QJsonObject started = postJson(QStringLiteral("/api/poi/verify/start"), startBody);
      if (started.value(QStringLiteral("ok")).toBool()) {
        const QString vid = started.value(QStringLiteral("verification_id")).toString();
        const QJsonObject chal = started.value(QStringLiteral("cpu_challenge")).toObject();
        const QJsonArray subs = chal.value(QStringLiteral("subchallenges")).toArray();
        const qint64 t0 = QDateTime::currentMSecsSinceEpoch();
        QJsonArray solutions;
        for (const auto& sv : subs) {
          const QJsonObject so = sv.toObject();
          const QString seed = so.value(QStringLiteral("seed")).toString();
          const int rounds = so.value(QStringLiteral("rounds")).toInt(20000);
          QByteArray x = seed.toUtf8();
          for (int r = 0; r < rounds; ++r) x = QCryptographicHash::hash(x, QCryptographicHash::Sha256);
          solutions.append(QString::fromLatin1(x.toHex()));
        }
        const qint64 elapsed = std::max<qint64>(1, QDateTime::currentMSecsSinceEpoch() - t0);
        QJsonObject probeBody;
        probeBody[QStringLiteral("verification_id")] = vid;
        // Use pool-observed measured values for this worker (real probe), not declared config.
        double dl = 0.0, ul = 0.0, rtt = 0.0;
        try {
          QUrl wu(base + QStringLiteral("/api/poi/worker?worker_id=") + QString::fromUtf8(QUrl::toPercentEncoding(workerId)));
          QNetworkRequest wreq(wu);
          QNetworkReply* wrep = nam2.get(wreq);
          QEventLoop wloop; QTimer wto; wto.setSingleShot(true);
          QObject::connect(wrep, &QNetworkReply::finished, &wloop, &QEventLoop::quit);
          QObject::connect(&wto, &QTimer::timeout, &wloop, [&]() { wrep->abort(); wloop.quit(); });
          wto.start(15000);
          wloop.exec();
          const auto wdoc = QJsonDocument::fromJson(wrep->readAll());
          wrep->deleteLater();
          const QJsonObject wj = wdoc.object().value(QStringLiteral("worker")).toObject();
          dl = wj.value(QStringLiteral("measured_download_mbps")).toDouble();
          ul = wj.value(QStringLiteral("measured_upload_mbps")).toDouble();
          rtt = wj.value(QStringLiteral("measured_rtt_ms")).toDouble();
        } catch (...) {}
        probeBody[QStringLiteral("download_mbps")] = dl;
        probeBody[QStringLiteral("upload_mbps")] = ul;
        probeBody[QStringLiteral("latency_ms")] = rtt > 0 ? rtt : 50.0;
        postJson(QStringLiteral("/api/poi/verify/probe"), probeBody);
        QJsonObject subBody;
        subBody[QStringLiteral("verification_id")] = vid;
        subBody[QStringLiteral("solutions")] = solutions;
        subBody[QStringLiteral("elapsed_ms")] = static_cast<double>(elapsed);
        const QJsonObject vr = postJson(QStringLiteral("/api/poi/verify/submit"), subBody);
        if (vr.value(QStringLiteral("ok")).toBool()) {
          // Store boost result for UI visibility via pool_status/last_error not needed; verification DB is the source.
        }
      }
    } catch (...) {
      // non-fatal: boost challenge is best-effort
    }

    finish([=](WalletService& s) mutable {
      if (s.mining_generation_ != generation) return;
      s.pool_last_seen_ms_ = stamp;
      ++s.pool_shares_;
      s.pool_units_ += static_cast<qulonglong>(score);
      s.pool_evidence_hash_ = digest;
      s.pool_reward_address_ = rewardAddr;
      s.pool_session_epoch_ = epoch;
      s.pool_session_token_ = token;
      s.pool_certificate_hash_ = certificate;
      s.pool_poi_rate_ = responseBody.value(QStringLiteral("poi_rate")).toDouble();
      s.pool_share_rate_ = responseBody.value(QStringLiteral("share_rate")).toDouble();
      s.pool_network_poi_rate_ = responseBody.value(QStringLiteral("network_poi_rate")).toDouble();
      s.pool_network_poi_target_ = responseBody.value(QStringLiteral("network_poi_target")).toDouble();
      ++s.local_cumulative_shares_;
      s.local_cumulative_units_ += static_cast<qulonglong>(score);
      s.pool_session_authorized_ = authorized;
      s.pool_session_status_ = authStatus;
      s.pool_session_error_ = authErr;
      if (authorized) {
        s.pool_status_ = QStringLiteral("Session authorized");
        s.pool_last_error_.clear();
      } else {
        // Pool accepted the share; keep status honest if node heartbeat did not confirm.
        s.pool_status_ = QStringLiteral("Share accepted");
        s.pool_last_error_ = authErr;
      }
    });
    } catch (const std::exception& e) {
      finish([msg = QString::fromStdString(e.what())](WalletService& s) {
        s.pool_status_ = QStringLiteral("Share submit error");
        s.pool_last_error_ = msg;
      });
    } catch (...) {
      finish([](WalletService& s) {
        s.pool_status_ = QStringLiteral("Share submit error");
        s.pool_last_error_ = QStringLiteral("unknown error");
      });
    }
  }).detach();

  out["ok"] = true;
  out["status"] = QStringLiteral("submitting");
  return out;
}

QVariantMap WalletService::authorizePoolSession(const QVariantMap& submitResult, int epoch,
                                                 const QString& evidenceHash, double units) {
  QVariantMap out;
  out[QStringLiteral("ok")] = false;
  out[QStringLiteral("status")] = pool_session_status_;
  const quint64 generation = mining_generation_;
  if (staleGeneration(generation)) {
    pool_session_status_ = QStringLiteral("Not authorized");
    pool_session_error_ = tr("PoI stopped before the pool session was authorized");
    out[QStringLiteral("status")] = pool_session_status_;
    out[QStringLiteral("error")] = pool_session_error_;
    return out;
  }

  const auto body = submitResult.value(QStringLiteral("body")).toMap();
  const QString token = body.value(QStringLiteral("session_token")).toString().trimmed();
  const QString certificate = body.value(QStringLiteral("certificate_hash")).toString().trimmed();
  const QString poolReward = body.value(QStringLiteral("pool_reward_address")).toString().trimmed();
  if (token.isEmpty() || certificate.isEmpty() || poolReward.isEmpty()) {
    pool_session_authorized_ = false;
    pool_session_status_ = QStringLiteral("Verification unavailable");
    pool_session_error_ = tr("Pool did not return a session token, verifier certificate, and attested pool reward address");
    out[QStringLiteral("status")] = pool_session_status_;
    out[QStringLiteral("error")] = pool_session_error_;
    return out;
  }

  auto numeric = [](const QVariant& value) -> std::string {
    bool ok = false;
    const double number = value.toDouble(&ok);
    return ok && std::isfinite(number) ? std::to_string(number) : std::string{"0"};
  };
  auto whole = [](const QVariant& value) -> std::string {
    bool ok = false;
    const qulonglong number = value.toULongLong(&ok);
    return ok ? std::to_string(number) : std::string{"0"};
  };

  std::unordered_map<std::string, std::string> params;
  params["worker_id"] = pool_worker_id_.toStdString();
  params["reward_address"] = address().trimmed().toStdString();
  params["epoch"] = std::to_string(epoch);
  params["units"] = numeric(units);
  params["evidence_hash_hex"] = evidenceHash.toStdString();
  params["session_token"] = token.toStdString();
  params["certificate_hash"] = certificate.toStdString();
  params["pool_reward_address"] = poolReward.toStdString();
  params["poi_rate"] = numeric(body.value(QStringLiteral("poi_rate")));
  params["share_rate"] = numeric(body.value(QStringLiteral("share_rate")));
  params["network_poi_rate"] = numeric(body.value(QStringLiteral("network_poi_rate")));
  params["network_poi_target"] = numeric(body.value(QStringLiteral("network_poi_target")));
  params["cumulative_units"] = whole(body.value(QStringLiteral("cumulative_units")));
  params["cumulative_shares"] = whole(body.value(QStringLiteral("cumulative_shares")));

  if (staleGeneration(generation)) {
    pool_session_authorized_ = false;
    pool_session_status_ = QStringLiteral("Not authorized");
    pool_session_error_ = tr("PoI stopped while the pool session was being authorized");
    out[QStringLiteral("status")] = pool_session_status_;
    out[QStringLiteral("error")] = pool_session_error_;
    emit miningChanged();
    return out;
  }
  const auto result = nodeCall("poi_session_heartbeat", params);
  if (staleGeneration(generation)) {
    pool_session_authorized_ = false;
    pool_session_status_ = QStringLiteral("Not authorized");
    pool_session_error_ = tr("PoI stopped during pool session authorization");
    out[QStringLiteral("status")] = pool_session_status_;
    out[QStringLiteral("error")] = pool_session_error_;
    emit miningChanged();
    return out;
  }
  const std::string nodeStatus = (result.ok() && result.value().result.count("status"))
      ? result.value().result.at("status") : "";
  const bool authorized = nodeStatus == "authorized" || nodeStatus == "not_required";
  if (!result.ok() || nodeStatus.empty() || !authorized) {
    pool_session_authorized_ = false;
    pool_session_status_ = QStringLiteral("Not authorized");
    pool_session_error_ = result.ok() ? tr("Node did not authorize the pool session")
                                      : errText(result.error());
    audit(QStringLiteral("pool_session_unauthorized"), pool_worker_id_ + QStringLiteral(" error=") + pool_session_error_);
    out[QStringLiteral("status")] = pool_session_status_;
    out[QStringLiteral("error")] = pool_session_error_;
    emit miningChanged();
    return out;
  }

  pool_session_authorized_ = true;
  pool_session_status_ = nodeStatus == "not_required" ? QStringLiteral("Not required") : QStringLiteral("Authorized");
  pool_session_error_.clear();
  audit(QStringLiteral("pool_session_authorized"),
        pool_worker_id_ + QStringLiteral(" epoch=") + QString::number(epoch) +
            QStringLiteral(" certificate=") + certificate);
  out[QStringLiteral("ok")] = true;
  out[QStringLiteral("status")] = pool_session_status_;
  out[QStringLiteral("certificate_hash")] = certificate;
  emit miningChanged();
  return out;
}

QVariantMap WalletService::markPoolWorkerOffline(const QString& workerId, const QString& baseUrl) {
  const QString wid = workerId.trimmed().isEmpty() ? pool_worker_id_ : workerId.trimmed();
  if (wid.isEmpty()) return {};

  QJsonObject body;
  body[QStringLiteral("protocol_version")] = kWorkerProtocolVersion;
  body[QStringLiteral("worker_id")] = wid;
  const QVariantMap out = poolRequest(QStringLiteral("POST"), QStringLiteral("/api/poi/offline"), body, baseUrl);
  if (out.value(QStringLiteral("ok")).toBool()) {
    pool_status_ = QStringLiteral("Offline");
    pool_last_error_.clear();
    audit(QStringLiteral("pool_offline"), wid);
  } else {
    pool_status_ = QStringLiteral("Offline request failed");
    pool_last_error_ = out.value(QStringLiteral("error")).toString();
  }
  emit miningChanged();
  return out;
}

QVariantMap WalletService::measurePoolThroughput() {
  QVariantMap out;
  out[QStringLiteral("ok")] = false;
  if (!pool_network_) pool_network_ = new QNetworkAccessManager(this);

  QString base = mining_.poolApiUrl.trimmed();
  while (base.endsWith('/')) base.chop(1);
  QUrl check(base + QStringLiteral("/api/speedtest/config"));
  if (!check.isValid() || check.host().isEmpty() ||
      (check.scheme() != QStringLiteral("http") && check.scheme() != QStringLiteral("https"))) {
    out[QStringLiteral("error")] = tr("Invalid pool API URL");
    return out;
  }

  const quint64 generation = mining_generation_;
  auto requestUrl = [&base](const QString& path) {
    QUrl url(base + path);
    QUrlQuery query(url.query());
    query.addQueryItem(QStringLiteral("nonce"), QString::number(QDateTime::currentMSecsSinceEpoch()));
    url.setQuery(query);
    return url;
  };
  auto waitForReply = [this](QNetworkReply* reply, int timeoutMs, QByteArray* body) {
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QObject::connect(&timeout, &QTimer::timeout, &loop, [reply, &loop]() {
      reply->abort();
      loop.quit();
    });
    timeout.start(timeoutMs);
    loop.exec();
    if (timeout.isActive()) timeout.stop();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const bool ok = reply->error() == QNetworkReply::NoError && status >= 200 && status < 300;
    if (body && ok) *body = reply->readAll();
    reply->deleteLater();
    return ok;
  };
  auto makeRequest = [](const QUrl& url) {
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("PhantomX-PoI-Speedtest/1.0"));
    return request;
  };

  QJsonObject sessionBody;
  sessionBody[QStringLiteral("protocol_version")] = kWorkerProtocolVersion;
  sessionBody[QStringLiteral("worker_id")] = pool_worker_id_;
  const QVariantMap sessionOut = poolRequest(QStringLiteral("POST"), QStringLiteral("/api/speedtest/session"), sessionBody);
  if (!sessionOut.value(QStringLiteral("ok")).toBool()) {
    out[QStringLiteral("error")] = variantText(sessionOut.value(QStringLiteral("error")), tr("Unable to create measurement session"));
    return out;
  }
  const QVariantMap sessionMap = sessionOut.value(QStringLiteral("body")).toMap();
  const QString sessionId = sessionMap.value(QStringLiteral("session_id")).toString();
  const QString sessionWorker = sessionMap.value(QStringLiteral("worker_id")).toString();
  if (sessionId.isEmpty() || sessionWorker != pool_worker_id_ || staleGeneration(generation)) {
    out[QStringLiteral("error")] = tr("Measurement session was not created for this worker");
    return out;
  }

  constexpr qint64 kTargetPhaseMs = 1200;
  constexpr int kMaxRequestsPerPhase = 64;
  constexpr qint64 kMaxPhaseBytes = 64LL * 1024 * 1024;

  // Download: count bytes actually delivered by the pool probe. The pool
  // independently records the same bytes and computes the reported Mbps.
  qint64 downloadBytes = 0;
  int downloadRequests = 0;
  QByteArray downloadProofChain;
  qint64 phaseStart = QDateTime::currentMSecsSinceEpoch();
  while (QDateTime::currentMSecsSinceEpoch() - phaseStart < kTargetPhaseMs &&
         downloadRequests < kMaxRequestsPerPhase && downloadBytes < kMaxPhaseBytes) {
    QNetworkRequest request = makeRequest(requestUrl(QStringLiteral("/api/speedtest/garbage?session=%1&ckSize=1")
                                                         .arg(QString::fromUtf8(QUrl::toPercentEncoding(sessionId)))));
    QByteArray body;
    if (!waitForReply(pool_network_->get(request), 8000, &body)) {
      out[QStringLiteral("error")] = tr("Download probe failed");
      return out;
    }
    // Prove actual receipt of the pool-generated random bytes. The pool stores
    // the same per-response hashes and verifies this chain at finish.
    downloadProofChain.append(QCryptographicHash::hash(body, QCryptographicHash::Sha256).toHex());
    downloadBytes += body.size();
    ++downloadRequests;
    if (staleGeneration(generation)) {
      out[QStringLiteral("error")] = tr("PoI stopped during measurement");
      return out;
    }
  }
  const qint64 downloadMs = QDateTime::currentMSecsSinceEpoch() - phaseStart;
  if (downloadBytes < 128 * 1024 || downloadMs < 50) {
    out[QStringLiteral("error")] = tr("Download probe did not transfer enough data");
    return out;
  }

  // Upload: the pool counts discarded request bodies on its own socket.
  const QByteArray payload(1024 * 1024, static_cast<char>(0x5a));
  qint64 uploadBytes = 0;
  int uploadRequests = 0;
  phaseStart = QDateTime::currentMSecsSinceEpoch();
  while (QDateTime::currentMSecsSinceEpoch() - phaseStart < kTargetPhaseMs &&
         uploadRequests < kMaxRequestsPerPhase && uploadBytes < kMaxPhaseBytes) {
    QNetworkRequest request = makeRequest(requestUrl(QStringLiteral("/api/speedtest/empty?session=%1")
                                                         .arg(QString::fromUtf8(QUrl::toPercentEncoding(sessionId)))));
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/octet-stream"));
    if (!waitForReply(pool_network_->post(request, payload), 8000, nullptr)) {
      out[QStringLiteral("error")] = tr("Upload probe failed");
      return out;
    }
    uploadBytes += payload.size();
    ++uploadRequests;
    if (staleGeneration(generation)) {
      out[QStringLiteral("error")] = tr("PoI stopped during measurement");
      return out;
    }
  }
  const qint64 uploadMs = QDateTime::currentMSecsSinceEpoch() - phaseStart;
  if (uploadBytes < 128 * 1024 || uploadMs < 50) {
    out[QStringLiteral("error")] = tr("Upload probe did not transfer enough data");
    return out;
  }

  // RTT and jitter are measured by the pool with an issued/echoed token. The
  // wallet never supplies these values, so they cannot be self-reported.
  const QString pingPath = QStringLiteral("/api/speedtest/ping?session=%1")
                               .arg(QString::fromUtf8(QUrl::toPercentEncoding(sessionId)));
  for (int i = 0; i < 3; ++i) {
    QNetworkRequest request = makeRequest(requestUrl(pingPath));
    QByteArray pingBody;
    if (!waitForReply(pool_network_->get(request), 5000, &pingBody)) continue;
    QJsonParseError parseError;
    const QJsonDocument pingDoc = QJsonDocument::fromJson(pingBody, &parseError);
    if (parseError.error != QJsonParseError::NoError || !pingDoc.isObject()) continue;
    const QString token = pingDoc.object().value(QStringLiteral("ping_token")).toString();
    if (token.isEmpty()) continue;
    QJsonObject echo;
    echo[QStringLiteral("ping_token")] = token;
    const QVariantMap echoOut = poolRequest(QStringLiteral("POST"), pingPath, echo);
    if (!echoOut.value(QStringLiteral("ok")).toBool()) continue;
    if (staleGeneration(generation)) {
      out[QStringLiteral("error")] = tr("PoI stopped during measurement");
      return out;
    }
  }

  QJsonObject finish;
  finish[QStringLiteral("protocol_version")] = kWorkerProtocolVersion;
  finish[QStringLiteral("session_id")] = sessionId;
  finish[QStringLiteral("worker_id")] = pool_worker_id_;
  finish[QStringLiteral("download_proof")] =
      QString::fromLatin1(QCryptographicHash::hash(downloadProofChain, QCryptographicHash::Sha256).toHex());
  const QVariantMap finishOut = poolRequest(QStringLiteral("POST"), QStringLiteral("/api/speedtest/finish"), finish);
  if (!finishOut.value(QStringLiteral("ok")).toBool()) {
    out[QStringLiteral("error")] = variantText(finishOut.value(QStringLiteral("error")), tr("Unable to finish measurement"));
    return out;
  }

  out[QStringLiteral("ok")] = true;
  out[QStringLiteral("body")] = finishOut.value(QStringLiteral("body"));
  return out;
}

void WalletService::runPoolMeasurement() {
  const quint64 generation = mining_generation_;
  if (staleGeneration(generation) || pool_worker_id_.isEmpty() || pool_measurement_running_) return;
  // The pool needs an accepted PoI share epoch before it can attest a measured
  // rate to Core. Skip until the share timer has produced one instead of
  // logging a guaranteed first-run failure.
  if (pool_shares_ <= 0) return;

  // After a successful verification, avoid repeating full bandwidth probes.
  // PoI uses an initial verified measurement; steady-state keeps lightweight
  // heartbeats/shares and remeasures only periodically or when measurement is stale/failed.
  const qint64 now_ms = QDateTime::currentMSecsSinceEpoch();
  const bool verified_recently =
      pool_last_measurement_ms_ > 0 && measurement_status_ == QStringLiteral("measured") &&
      (now_ms - pool_last_measurement_ms_) < 30LL * 60LL * 1000LL;
  if (verified_recently) return;
  const bool failed_recently =
      pool_last_measurement_ms_ > 0 && measurement_status_ == QStringLiteral("failed") &&
      (now_ms - pool_last_measurement_ms_) < 5LL * 60LL * 1000LL;
  if (failed_recently) return;

  pool_measurement_running_ = true;

  const QVariantMap result = measurePoolThroughput();
  if (staleGeneration(generation)) {
    pool_measurement_running_ = false;
    return;
  }
  const QVariantMap body = result.value(QStringLiteral("body")).toMap();
  const double dl = variantNumber(body.value(QStringLiteral("measured_download_mbps")));
  const double ul = variantNumber(body.value(QStringLiteral("measured_upload_mbps")));
  const bool verified = result.value(QStringLiteral("ok")).toBool() &&
      body.value(QStringLiteral("value_source")).toString() == QStringLiteral("pool_observed") &&
      body.value(QStringLiteral("download_proof_verified")).toBool() && dl > 0.0 && ul > 0.0;
  if (verified) {
    measured_download_mbps_ = dl;
    measured_upload_mbps_ = ul;
    measured_rtt_ms_ = variantNumber(body.value(QStringLiteral("measured_rtt_ms")));
    measured_jitter_ms_ = variantNumber(body.value(QStringLiteral("measured_jitter_ms")));
    measurement_status_ = QStringLiteral("measured");
    measurement_warning_ = body.value(QStringLiteral("declaration_warning")).toString();
    measurement_error_.clear();
    pool_last_measurement_ms_ = QDateTime::currentMSecsSinceEpoch();
    audit(QStringLiteral("pool_speedtest"), QStringLiteral("download=%1 Mbps upload=%2 Mbps check=%3 source=%4")
                                                .arg(measured_download_mbps_, 0, 'f', 2)
                                                .arg(measured_upload_mbps_, 0, 'f', 2)
                                                .arg(body.value(QStringLiteral("declaration_status")).toString())
                                                .arg(body.value(QStringLiteral("rtt_source")).toString()));
  } else {
    measured_download_mbps_ = -1.0;
    measured_upload_mbps_ = -1.0;
    measured_rtt_ms_ = -1.0;
    measured_jitter_ms_ = -1.0;
    measurement_status_ = QStringLiteral("failed");
    measurement_warning_.clear();
    measurement_error_ = variantText(result.value(QStringLiteral("error")),
                                     tr("Pool measurement was not verified"));
    pool_last_measurement_ms_ = QDateTime::currentMSecsSinceEpoch();
    audit(QStringLiteral("pool_speedtest_failed"), measurement_error_);
  }
  pool_measurement_running_ = false;
  emit miningChanged();
}

void WalletService::refreshPoolStatus() {
  if (!mining_.enabled) {
    measured_download_mbps_ = -1.0;
    measured_upload_mbps_ = -1.0;
    measured_rtt_ms_ = -1.0;
    measured_jitter_ms_ = -1.0;
    measurement_status_ = QStringLiteral("not_available");
    measurement_warning_.clear();
    measurement_error_.clear();
  }
  if (pool_worker_id_.isEmpty()) return;
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  if (pool_last_refresh_ms_ > 0 && now - pool_last_refresh_ms_ < 60000) return;
  pool_last_refresh_ms_ = now;

  bool expected = false;
  if (!pool_status_refreshing_.compare_exchange_strong(expected, true)) return;

  const QString poolApi = mining_.poolApiUrl.trimmed();
  const QString workerId = pool_worker_id_;
  const bool miningEnabled = mining_.enabled;
  const bool poiRunning = poi_running_;
  const bool sessionAuthorized = pool_session_authorized_;
  const bool measurementRunning = pool_measurement_running_;

  QPointer<WalletService> self(this);
  std::thread([self, poolApi, workerId, miningEnabled, poiRunning, sessionAuthorized, measurementRunning]() {
    try {
      QString base = poolApi;
      while (base.endsWith('/')) base.chop(1);
      QUrl url(base + QStringLiteral("/api/poi/worker?worker_id=") + QString::fromUtf8(QUrl::toPercentEncoding(workerId)));
      QVariantMap body;
      QString err;
      if (!url.isValid() || url.host().isEmpty() || (url.scheme() != QStringLiteral("http") && url.scheme() != QStringLiteral("https"))) {
        err = QStringLiteral("Invalid pool API URL");
      } else {
        QNetworkAccessManager nam;
        QNetworkRequest request(url);
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        QNetworkReply* reply = nam.get(request);
        QEventLoop loop;
        QTimer timeout;
        timeout.setSingleShot(true);
        QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        QObject::connect(&timeout, &QTimer::timeout, &loop, [reply, &loop]() { reply->abort(); loop.quit(); });
        timeout.start(15000);
        loop.exec();
        const QByteArray raw = reply->readAll();
        const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply->error() != QNetworkReply::NoError) {
          // Fresh pool / before first registration: worker not found is a normal state, not a pool outage.
          if (httpStatus == 404) {
            QJsonParseError pe2;
            const auto doc2 = QJsonDocument::fromJson(raw, &pe2);
            const auto m = (pe2.error == QJsonParseError::NoError && doc2.isObject()) ? doc2.object().toVariantMap() : QVariantMap{};
            const QString msg = m.value(QStringLiteral("error")).toString();
            if (msg.contains(QStringLiteral("worker not found"), Qt::CaseInsensitive) || m.contains(QStringLiteral("poi_rate"))) {
              err = QStringLiteral("__NOT_REGISTERED__");
            } else {
              err = reply->errorString();
            }
          } else {
            err = reply->errorString();
          }
        } else {
          QJsonParseError pe;
          const auto doc = QJsonDocument::fromJson(raw, &pe);
          if (pe.error == QJsonParseError::NoError && doc.isObject()) body = doc.object().toVariantMap();
          else err = QStringLiteral("Invalid JSON");
        }
        reply->deleteLater();
      }

      QMetaObject::invokeMethod(self.data(), [self, body, err, miningEnabled, poiRunning, sessionAuthorized, measurementRunning]() {
        if (!self) return;
        self->pool_status_refreshing_.store(false);
        if (!err.isEmpty()) {
          if (err == QStringLiteral("__NOT_REGISTERED__")) {
            self->pool_status_ = QStringLiteral("Not registered");
            self->pool_last_error_.clear();
            // Keep local measured probe values; pool just has no worker record yet.
            return;
          }
          const bool transientNet = err.contains(QStringLiteral("Timeout"), Qt::CaseInsensitive) ||
                                    err.contains(QStringLiteral("timed out"), Qt::CaseInsensitive) ||
                                    err.contains(QStringLiteral("Operation canceled"), Qt::CaseInsensitive) ||
                                    err.contains(QStringLiteral("Connection refused"), Qt::CaseInsensitive) ||
                                    err.contains(QStringLiteral("temporarily unavailable"), Qt::CaseInsensitive);
          const bool keepSession = self->pool_session_authorized_ ||
                                   self->pool_status_ == QStringLiteral("Session authorized") ||
                                   self->pool_status_ == QStringLiteral("Registered");
          if (keepSession && transientNet) {
            // transient blip: keep authorized status, don't surface sticky error
            return;
          }
          if (keepSession) {
            self->pool_last_error_ = err;
            return;
          }
          self->pool_status_ = QStringLiteral("Pool API unavailable");
          self->pool_last_error_ = err;
          return;
        }
        const QVariantMap worker = body.value(QStringLiteral("worker")).toMap();
        const QVariantMap totals = body.value(QStringLiteral("totals")).toMap();
        if (!worker.isEmpty()) {
          const bool active = worker.value(QStringLiteral("active")).toBool();
          self->pool_status_ = !active ? QStringLiteral("Offline")
                                       : (sessionAuthorized ? QStringLiteral("Session authorized")
                                                            : QStringLiteral("Online"));
          self->pool_last_seen_ms_ = worker.value(QStringLiteral("last_seen")).toLongLong();
          self->pool_last_error_.clear();
          const QString storedStatus = worker.value(QStringLiteral("measurement_status")).toString();
          const qint64 storedTs = worker.value(QStringLiteral("measurement_ts")).toLongLong();
          const double storedDl = variantNumber(worker.value(QStringLiteral("measured_download_mbps")));
          const double storedUl = variantNumber(worker.value(QStringLiteral("measured_upload_mbps")));
          constexpr qint64 kMeasurementFreshMs = 180LL * 1000;
          const bool fresh = storedStatus == QStringLiteral("measured") && storedTs > 0 &&
              QDateTime::currentMSecsSinceEpoch() - storedTs <= kMeasurementFreshMs &&
              storedDl > 0.0 && storedUl > 0.0 && miningEnabled && poiRunning;
          if (!measurementRunning) {
            if (fresh) {
              self->measurement_status_ = QStringLiteral("measured");
              self->measured_download_mbps_ = storedDl;
              self->measured_upload_mbps_ = storedUl;
              self->measured_rtt_ms_ = variantNumber(worker.value(QStringLiteral("measured_rtt_ms")));
              self->measured_jitter_ms_ = variantNumber(worker.value(QStringLiteral("measured_jitter_ms")));
              self->measurement_warning_ = worker.value(QStringLiteral("declaration_warning")).toString();
              self->measurement_error_.clear();
            } else {
              self->measured_download_mbps_ = -1.0;
              self->measured_upload_mbps_ = -1.0;
              self->measured_rtt_ms_ = -1.0;
              self->measured_jitter_ms_ = -1.0;
              self->measurement_warning_.clear();
              self->measurement_error_.clear();
              if (!storedStatus.isEmpty()) {
                self->measurement_status_ = storedStatus == QStringLiteral("measured")
                                                ? QStringLiteral("not_available")
                                                : storedStatus;
              }
            }
          }
        }
        if (!totals.isEmpty() && miningEnabled) {
          self->pool_shares_ = totals.value(QStringLiteral("shares")).toInt();
          self->pool_units_ = totals.value(QStringLiteral("units")).toULongLong();
        }
        // Rates/cumulative: prefer worker-specific fields from /api/poi/worker, then totals/body.
        const QVariantMap rateSrc = !worker.isEmpty() ? worker : body;
        const auto pickNum = [&](const QString& k) -> double {
          if (rateSrc.contains(k)) return rateSrc.value(k).toDouble();
          if (totals.contains(k)) return totals.value(k).toDouble();
          return body.value(k).toDouble();
        };
        const auto pickU64 = [&](const QString& k) -> qulonglong {
          if (rateSrc.contains(k)) return rateSrc.value(k).toULongLong();
          if (totals.contains(k)) return totals.value(k).toULongLong();
          return body.value(k).toULongLong();
        };
        if (miningEnabled) {
          const double poiRate = pickNum(QStringLiteral("poi_rate"));
          const double shareRate = pickNum(QStringLiteral("share_rate"));
          if (poiRate > 0.0 || shareRate > 0.0 || self->pool_poi_rate_ <= 0.0) self->pool_poi_rate_ = poiRate;
          if (poiRate > 0.0 || shareRate > 0.0 || self->pool_share_rate_ <= 0.0) self->pool_share_rate_ = shareRate;
          const qulonglong cumUnits = pickU64(QStringLiteral("cumulative_units"));
          const qulonglong cumShares = pickU64(QStringLiteral("cumulative_shares"));
          if (cumShares > 0) self->local_cumulative_shares_ = cumShares;
          if (cumUnits > 0) self->local_cumulative_units_ = cumUnits;
        }
        const double netRate = pickNum(QStringLiteral("network_poi_rate"));
        const double netTarget = pickNum(QStringLiteral("network_poi_target"));
        if (netRate > 0.0) self->pool_network_poi_rate_ = netRate;
        if (netTarget > 0.0) self->pool_network_poi_target_ = netTarget;
        emit self->miningChanged();
      }, Qt::QueuedConnection);
    } catch (...) {
      if (auto* obj = self.data()) {
        QMetaObject::invokeMethod(obj, [self]() {
          if (self) self->pool_status_refreshing_.store(false);
        }, Qt::QueuedConnection);
      }
    }
  }).detach();
}

void WalletService::startPoolShareTimer() {
  if (!pool_share_timer_) {
    pool_share_timer_ = new QTimer(this);
    pool_share_timer_->setSingleShot(false);
    QObject::connect(pool_share_timer_, &QTimer::timeout, this, [this]() { (void)submitPoolShare(); });
  }
  if (!pool_share_timer_->isActive()) pool_share_timer_->start(60000);

  // Re-probe the pool on the same 60 s cadence as share submission so the
  // informational probe values keep changing with current network conditions.
  // The declared limit is never used as a live speed; only pool-counted bytes
  // become an attested sample.
  if (!pool_measurement_timer_) {
    pool_measurement_timer_ = new QTimer(this);
    pool_measurement_timer_->setSingleShot(false);
    QObject::connect(pool_measurement_timer_, &QTimer::timeout, this, [this]() { runPoolMeasurement(); });
  }
  if (!pool_measurement_timer_->isActive()) pool_measurement_timer_->start(60000);
}

void WalletService::stopPoolShareTimer() {
  if (pool_share_timer_ && pool_share_timer_->isActive()) pool_share_timer_->stop();
  if (pool_measurement_timer_ && pool_measurement_timer_->isActive()) pool_measurement_timer_->stop();
}

void WalletService::saveMiningConfig() const {
  std::error_code ec;
  std::filesystem::create_directories(std::filesystem::path(datadir_.toStdString()), ec);
  QSettings s(QString::fromStdString((std::filesystem::path(datadir_.toStdString()) / "qt-wallet.ini").string()), QSettings::IniFormat);
  s.setValue("mining/enabled", mining_.enabled);
  s.setValue("mining/bandwidthValue", static_cast<qulonglong>(mining_.bandwidthValue));
  s.setValue("mining/bandwidthUnit", mining_.bandwidthUnit.toUpper());
  s.setValue("mining/domain", mining_.domain.trimmed());
  s.setValue("mining/workerName", mining_.workerName.trimmed());
  // Legacy keys are removed so a switched pool can never inherit old state.
  s.remove("mining/poolApiUrl");
  s.remove("mining/poolAuthToken");
  s.setValue("wallet/treasury_address", treasury_address_);
  s.setValue("wallet/auto_sweep_treasury", auto_sweep_treasury_);
  s.sync();
}

QVariantMap WalletService::startPoi() {
  ++mining_generation_;
  MiningSettings s = mining_;
  s.enabled = true;
  setMiningSettings(s);
  auto r = nodeCall("startpoi", poiStartParams());
  QVariantMap out;
  if (r.ok()) {
    poi_running_ = true;
    mining_.enabled = true;
    saveMiningConfig();
    out["ok"] = true;
    out["status"] = QString::fromStdString(r.value().result.count("status") ? r.value().result.at("status") : "running");
    out["backend_supported"] = true;
    emit message(tr("PoI started."), false);
  } else {
    // Keep local intent; backend control unavailable.
    poi_running_ = mining_.enabled;
    out["ok"] = false;
    out["backend_supported"] = false;
    out["error"] = errText(r.error());
    out["status"] = "Not Available";
    emit message(tr("PoI start RPC not available; setting saved locally."), true);
  }

  const QVariantMap registered = registerPoolWorker();
  out["pool_registered"] = registered.value(QStringLiteral("ok")).toBool();
  out["pool_worker_id"] = pool_worker_id_;
  out["pool_status"] = pool_status_;
  // A Start is not a contribution. The share is submitted only after a full
  // contribution interval, so rapid Start/Stop cycles cannot mint accounting
  // entries or authorize a production session by themselves.
  out["pool_share_submitted"] = false;
  out["pool_session_authorized"] = false;
  out["session_status"] = QStringLiteral("Pending contribution interval");
  if (!out["pool_registered"].toBool()) out["pool_error"] = registered.value(QStringLiteral("error")).toString();
  emit miningChanged();
  return out;
}

QVariantMap WalletService::stopPoi() {
  ++mining_generation_;
  MiningSettings s = mining_;
  s.enabled = false;
  setMiningSettings(s);
  // Stop is participant-scoped and identity-bound, matching startpoi. An
  // unauthenticated empty call is rejected for wallets with a reward address.
  auto params = poiIdentityParams(address().trimmed());
  const auto reward = address().trimmed();
  if (!reward.isEmpty()) {
    params["reward_address"] = reward.toStdString();
    params["owner_address"] = reward.toStdString();
  }
  auto r = nodeCall("stoppoi", params);
  QVariantMap out;
  if (r.ok()) {
    poi_running_ = false;
    mining_.enabled = false;
    saveMiningConfig();
    out["ok"] = true;
    out["status"] = QString::fromStdString(r.value().result.count("status") ? r.value().result.at("status") : "stopped");
    out["backend_supported"] = true;
    emit message(tr("PoI stopped."), false);
  } else {
    poi_running_ = false;
    out["ok"] = false;
    out["backend_supported"] = false;
    out["error"] = errText(r.error());
    out["status"] = "Not Available";
    emit message(tr("PoI stop RPC not available; setting saved locally."), true);
  }
  emit miningChanged();
  return out;
}

QVariantMap WalletService::mineCpuBlock() {
  QVariantMap out;
  auto mode = nodeCall("getpoiinfo", {});
  if (!mode.ok()) {
    out["ok"] = false;
    out["error"] = errText(mode.error());
    return out;
  }
  const auto& mres = mode.value().result;
  const auto active_it = mres.find("cpu_mining_active");
  if (active_it == mres.end() || active_it->second != "true") {
    out["ok"] = false;
    out["error"] = QStringLiteral("CPU mining is not active at this height");
    return out;
  }
  auto tmpl_r = nodeCall("getpooltemplate", {});
  if (!tmpl_r.ok()) {
    out["ok"] = false;
    out["error"] = errText(tmpl_r.error());
    return out;
  }
  const auto& t = tmpl_r.value().result;
  auto field = [&t](const char* key) -> QString {
    const auto it = t.find(key);
    return it == t.end() ? QString() : QString::fromStdString(it->second);
  };
  const auto height = field("height").toULongLong();
  const auto prev_hex = field("previousblockhash");
  const auto bits = static_cast<std::uint32_t>(field("bits_u32").toULongLong());
  const auto subsidy = field("coinbasevalue").toULongLong();
  const auto timestamp_min = field("timestamp_min").toULongLong();
  const auto reward = address().trimmed();
  const auto net_opt = phantomx::network_from_string(network_.toStdString());
  if (!net_opt.has_value()) {
    out["ok"] = false;
    out["error"] = QStringLiteral("unknown network: %1").arg(network_);
    return out;
  }
  const auto net = *net_opt;
  if (height == 0 || prev_hex.isEmpty() || bits == 0 || subsidy == 0 || reward.isEmpty()) {
    out["ok"] = false;
    out["error"] = QStringLiteral("pool template or wallet address is incomplete");
    return out;
  }

  phantomx::Transaction coinbase;
  coinbase.version = phantomx::kTxVersionV1;
  coinbase.kind = phantomx::kTxKindCoinbase;
  phantomx::TxIn in;
  in.prevout.txid = phantomx::Hash256Bytes{};
  in.prevout.vout = 0xFFFFFFFFu;
  in.sequence = 0xFFFFFFFFu;
  const std::string cbmsg = "PHXQT-" + std::to_string(height);
  in.script_sig.assign(cbmsg.begin(), cbmsg.end());
  coinbase.inputs.push_back(in);
  auto spk = phantomx::script_pubkey_for_address(reward.toStdString(), phantomx::address_hrp(net));
  if (!spk.ok()) {
    out["ok"] = false;
    out["error"] = errText(spk.error());
    return out;
  }
  phantomx::TxOut coin_out;
  coin_out.amount_atoms = subsidy;
  coin_out.script_pubkey = spk.value();
  coinbase.outputs.push_back(coin_out);
  coinbase.locktime = 0;

  phantomx::Block block;
  block.header.version = phantomx::kBlockVersionV1;
  std::vector<std::uint8_t> prev_bytes;
  if (!phantomx::from_hex(prev_hex.toStdString(), prev_bytes) || prev_bytes.size() != 32) {
    out["ok"] = false;
    out["error"] = QStringLiteral("invalid previous block hash from template");
    return out;
  }
  std::copy(prev_bytes.begin(), prev_bytes.end(), block.header.prev_hash.begin());
  const auto now = static_cast<std::uint64_t>(std::time(nullptr));
  block.header.timestamp = std::max<std::uint64_t>(now, static_cast<std::uint64_t>(timestamp_min));
  block.header.height = static_cast<std::uint32_t>(height);
  block.header.bits = bits;
  block.transactions.push_back(coinbase);
  std::vector<phantomx::Hash256Bytes> ids{phantomx::txid(coinbase)};
  block.header.merkle_root = phantomx::merkle_root(std::move(ids));

  auto nonce = phantomx::consensus::find_cpu_nonce(block.header, net);
  if (!nonce.ok()) {
    out["ok"] = false;
    out["error"] = errText(nonce.error());
    return out;
  }
  block.header.nonce = nonce.value();
  const auto raw = phantomx::serialize_block(block);
  const auto hex = phantomx::to_hex(std::span<const std::uint8_t>(raw.data(), raw.size()));
  auto submitted = nodeCall("submitblock", {{"hex", hex}});
  const auto hash = phantomx::block_hash(block.header);
  out["hash"] = QString::fromStdString(phantomx::to_hex(std::span<const std::uint8_t>(hash.data(), hash.size())));
  out["height"] = static_cast<qulonglong>(height);
  out["nonce"] = static_cast<uint>(nonce.value());
  if (!submitted.ok()) {
    out["ok"] = false;
    out["error"] = errText(submitted.error());
    emit message(tr("CPU mining submit failed: %1").arg(out["error"].toString()), true);
    return out;
  }
  out["ok"] = true;
  out["status"] = QStringLiteral("accepted");
  emit message(tr("CPU block mined at height %1").arg(height), false);
  return out;
}

void WalletService::refreshCpuMiningMode() {
  auto info = nodeCall("getpoiinfo", {});
  if (!info.ok()) return;
  const auto& r = info.value().result;
  const auto it = r.find("cpu_mining_active");
  cpu_mining_active_ = (it != r.end() && it->second == "true");
}

QVariantMap WalletService::miningStatus() {
  const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
  if (mining_status_cache_ms_ == 0 || nowMs - mining_status_cache_ms_ >= 8000) refreshCpuMiningMode();
  if (mining_status_cache_ms_ > 0 && nowMs - mining_status_cache_ms_ < 8000 && !mining_status_cache_.isEmpty()) {
    return mining_status_cache_;
  }
  refreshPoolStatus();
  QVariantMap out;
  out["enabled"] = mining_.enabled;
  out["running"] = poi_running_;
  out["bandwidth_value"] = static_cast<qulonglong>(mining_.bandwidthValue);
  out["bandwidth_unit"] = mining_.bandwidthUnit;
  out["bandwidth_bytes"] = static_cast<qulonglong>(mining_.bandwidthBytes());
  out["display_limit"] = mining_.displayLimit();
  out["declared_mbps"] = mining_.declaredMbps();
  // Local, informational LibreSpeed-style probe results. These are not the
  // authoritative PoI values; the Core verified fields are merged below.
  out["measured_download_mbps"] = measured_download_mbps_ >= 0.0 ? measured_download_mbps_ : QVariant();
  out["measured_upload_mbps"] = measured_upload_mbps_ >= 0.0 ? measured_upload_mbps_ : QVariant();
  out["measured_rtt_ms"] = measured_rtt_ms_ >= 0.0 ? measured_rtt_ms_ : QVariant();
  out["measured_jitter_ms"] = measured_jitter_ms_ >= 0.0 ? measured_jitter_ms_ : QVariant();
  out["local_probe_status"] = measurement_status_;
  out["capacity_warning"] = measurement_warning_;
  out["measurement_error"] = measurement_error_;
  out["domain"] = mining_.domain;
  out["pool_api_url"] = mining_.poolApiUrl;
  out["pool_worker_name"] = mining_.workerName;
  out["pool_worker_id"] = pool_worker_id_;
  out["pool_status"] = pool_status_;
  out["pool_error"] = pool_last_error_;
  const bool activeSession = mining_.enabled && poi_running_;
  out["pool_shares"] = activeSession ? pool_shares_ : 0;
  out["pool_units"] = activeSession ? static_cast<qulonglong>(pool_units_) : 0;
  out["pool_last_seen_ms"] = pool_last_seen_ms_;
  out["pool_session_authorized"] = pool_session_authorized_;
  out["pool_session_status"] = pool_session_status_;
  out["pool_session_error"] = pool_session_error_;
  out["pool_session_epoch"] = pool_session_epoch_;
  out["pool_certificate_hash"] = pool_certificate_hash_;
  out["poi_contribution_rate"] = activeSession ? pool_poi_rate_ : 0.0;
  out["share_rate"] = activeSession ? pool_share_rate_ : 0.0;
  out["network_poi_rate"] = pool_network_poi_rate_;
  out["network_poi_target"] = pool_network_poi_target_;
  out["cumulative_units"] = local_cumulative_units_;
  out["cumulative_shares"] = local_cumulative_shares_;
  out["cumulative_units_as_speed"] = QStringLiteral("false");
  out["cumulative_source"] = QStringLiteral("local_wallet_accounting");

  // Initialise the authoritative Core fields with explicit unavailable values.
  // A stopped worker, a failed getpoiinfo call, or a missing field must never
  // leave a previously verified value visible in the QML model.
  const QString unavailable = QStringLiteral("not_available");
  const auto clearVerifiedFields = [&out, &unavailable]() {
    out["poi_power_bytes_per_sec"] = unavailable;
    out["poi_power_display"] = unavailable;
    out["measured_download_bytes_per_sec"] = unavailable;
    out["measured_download_display"] = unavailable;
    out["measured_upload_bytes_per_sec"] = unavailable;
    out["measured_upload_display"] = unavailable;
    out["measurement_availability"] = unavailable;
    out["measurement_status"] = unavailable;
    out["measurement_source"] = unavailable;
    out["measurement_age_seconds"] = unavailable;
    out["measurement_sample_at_ms"] = unavailable;
    out["measurement_sample_count"] = unavailable;
    out["measurement_reason"] = unavailable;
    // Declared capacity and threshold are configuration only, never PoI Power
    // or a live speed. They are cleared too until Core reports verified data.
    out["declared_capacity_bytes"] = unavailable;
    out["declared_capacity_display"] = unavailable;
    out["poi_threshold_bytes"] = unavailable;
    out["poi_threshold_display"] = unavailable;
    out["cumulative_visibility"] = QStringLiteral("internal");
  };
  clearVerifiedFields();
  out["node_online"] = node_online_;
  out["connected_peers"] = connection_count_;
  out["backend_supported"] = false;
  out["backend_note"] = tr("Node PoI control uses RPC. Worker registration and share accounting use the MiningPool HTTP API at %1.").arg(mining_.poolApiUrl);
  auto mergePoiInfo = [&](const std::unordered_map<std::string, std::string>& res, bool ok) {
    if (ok) {
      out["poi_available"] = true;
      out["backend_supported"] = true;
      const bool coreVerified = activeSession &&
          coreField(res, "measurement_status") == QStringLiteral("pool_verified");
      if (coreVerified) {
        out["poi_power_bytes_per_sec"] = coreField(res, "poi_power_bytes_per_sec");
        out["poi_power_display"] = coreField(res, "poi_power_display");
        out["measured_download_bytes_per_sec"] = coreField(res, "measured_download_bytes_per_sec");
        out["measured_download_display"] = coreField(res, "measured_download_display");
        out["measured_upload_bytes_per_sec"] = coreField(res, "measured_upload_bytes_per_sec");
        out["measured_upload_display"] = coreField(res, "measured_upload_display");
        out["measurement_availability"] = coreField(res, "measurement_availability");
        out["measurement_status"] = QStringLiteral("pool_verified");
        out["measurement_source"] = coreField(res, "measurement_source");
        out["measurement_age_seconds"] = coreField(res, "measurement_age_seconds");
        out["measurement_sample_at_ms"] = coreField(res, "measurement_sample_at_ms");
        out["measurement_sample_count"] = coreField(res, "measurement_sample_count");
        out["measurement_reason"] = coreField(res, "measurement_reason");
        out["declared_capacity_bytes"] = coreField(res, "declared_capacity_bytes");
        out["declared_capacity_display"] = coreField(res, "declared_capacity_display");
        out["poi_threshold_bytes"] = coreField(res, "poi_threshold_bytes");
        out["poi_threshold_display"] = coreField(res, "poi_threshold_display");
        out["cumulative_visibility"] = coreField(res, "cumulative_visibility");
      }
      out["poi_status"] = QString::fromStdString(res.count("status") ? res.at("status") : "ok");
      out["poi_score"] = QString::fromStdString(res.count("score") ? res.at("score") : "Not Available");
      out["poi_epoch"] = QString::fromStdString(res.count("epoch") ? res.at("epoch") : "Not Available");
      out["poi_active_miners"] = QString::fromStdString(res.count("active_miners") ? res.at("active_miners") : "Not Available");
      out["poi_target_block_interval_ms"] = QString::fromStdString(res.count("target_block_interval_ms") ? res.at("target_block_interval_ms") : "Not Available");
      out["poi_score_partial"] = QString::fromStdString(res.count("score_partial") ? res.at("score_partial") : "false");
      out["poi_score_bandwidth"] = QString::fromStdString(res.count("score_bandwidth") ? res.at("score_bandwidth") : "Not Available");
      out["poi_score_latency"] = QString::fromStdString(res.count("score_latency") ? res.at("score_latency") : "Not Available");
      out["poi_score_uptime"] = QString::fromStdString(res.count("score_uptime") ? res.at("score_uptime") : "Not Available");
      out["poi_score_relay"] = QString::fromStdString(res.count("score_relay") ? res.at("score_relay") : "Not Available");
      out["poi_score_network"] = QString::fromStdString(res.count("score_network") ? res.at("score_network") : "Not Available");
      out["poi_latency_ms"] = QString::fromStdString(res.count("latency_ms") ? res.at("latency_ms") : "Not Available");
      out["poi_relay_ratio"] = QString::fromStdString(res.count("relay_ratio") ? res.at("relay_ratio") : "Not Available");
      out["poi_uptime_ratio"] = QString::fromStdString(res.count("uptime_ratio") ? res.at("uptime_ratio") : "Not Available");
      out["poi_network_bandwidth_mbps"] = QString::fromStdString(res.count("poi_network_bandwidth_mbps") ? res.at("poi_network_bandwidth_mbps") : "Not Available");
      out["poi_network_bandwidth_display"] = QString::fromStdString(res.count("poi_network_bandwidth_display") ? res.at("poi_network_bandwidth_display") : "Not Available");
      out["poi_bandwidth_unit"] = QString::fromStdString(res.count("poi_bandwidth_unit") ? res.at("poi_bandwidth_unit") : "Mbps");
      out["poi_total_verified_capacity_mbps"] = QString::fromStdString(res.count("total_verified_capacity_mbps") ? res.at("total_verified_capacity_mbps") : "Not Available");
      out["poi_difficulty"] = QString::fromStdString(res.count("difficulty") ? res.at("difficulty") : "Not Available");
      out["poi_verifiers_total"] = QString::fromStdString(res.count("verifiers_total") ? res.at("verifiers_total") : "Not Available");
      out["poi_verifiers_online"] = QString::fromStdString(res.count("verifiers_online") ? res.at("verifiers_online") : "Not Available");
      out["poi_finalized_height"] = QString::fromStdString(res.count("finalized_height") ? res.at("finalized_height") : "Not Available");
      out["poi_finalized_hash"] = QString::fromStdString(res.count("finalized_hash") ? res.at("finalized_hash") : "Not Available");
      out["poi_finality_status"] = QString::fromStdString(res.count("finality_status") ? res.at("finality_status") : "Not Available");
      out["poi_finality_quorum"] = QString::fromStdString(res.count("finality_quorum") ? res.at("finality_quorum") : "Not Available");
      out["poi_aggregator_cert_hash"] = QString::fromStdString(res.count("aggregator_cert_hash") ? res.at("aggregator_cert_hash") : "Not Available");
      out["poi_aggregator_verified"] = QString::fromStdString(res.count("aggregator_verified") ? res.at("aggregator_verified") : "false");
      out["poi_bft_finalized"] = QString::fromStdString(res.count("bft_finalized") ? res.at("bft_finalized") : "false");
      out["poi_bft_finalized_height"] = QString::fromStdString(res.count("bft_finalized_height") ? res.at("bft_finalized_height") : "Not Available");
      out["poi_bft_finalized_hash"] = QString::fromStdString(res.count("bft_finalized_hash") ? res.at("bft_finalized_hash") : "Not Available");
      out["score_formula_version"] = QString::fromStdString(res.count("score_formula_version") ? res.at("score_formula_version") : "Not Available");
      out["score_weights"] = QString::fromStdString(res.count("score_weights") ? res.at("score_weights") : "Not Available");
      auto nodeField = [&res](const char* key) -> QString {
        const auto it = res.find(key);
        return it == res.end() ? QStringLiteral("Not Available") : QString::fromStdString(it->second);
      };
      out["node_pool_session_required"] = nodeField("pool_session_required");
      out["node_fail_closed"] = nodeField("fail_closed");
      out["node_pool_session_authorized"] = nodeField("pool_session_authorized");
      out["node_producer_mode"] = nodeField("producer_mode");
      out["node_finality_model"] = nodeField("finality_model");
      out["node_finality_status"] = nodeField("finality_status");
      out["node_aggregator_finalized"] = nodeField("aggregator_finalized");
      out["node_bft_role"] = nodeField("bft_role");
      out["node_poi_contribution_rate"] = nodeField("poi_contribution_rate");
      out["node_network_poi_rate"] = nodeField("network_poi_rate");
      out["node_network_poi_target"] = nodeField("network_poi_target");
      out["node_cumulative_units"] = nodeField("cumulative_units");
      out["node_cumulative_shares"] = nodeField("cumulative_shares");
      if (res.count("pool_session_authorized") != 0) {
        pool_session_authorized_ = res.at("pool_session_authorized") == "true";
        pool_session_status_ = pool_session_authorized_ ? QStringLiteral("Authorized")
                                                        : QStringLiteral("Not authorized");
      }
    } else {
      out["poi_available"] = false;
      out["poi_status"] = "Not Available";
      out["poi_score"] = "Not Available";
      out["poi_epoch"] = "Not Available";
    }
  };

  // Non-blocking: merge cached POI info on GUI thread, refresh in background.
  {
    std::lock_guard<std::mutex> lk(poi_info_mu_);
    if (cached_poi_info_ok_ || !cached_poi_info_.empty()) mergePoiInfo(cached_poi_info_, cached_poi_info_ok_);
  }
  bool expectedRefresh = false;
  if (mining_status_refreshing_.compare_exchange_strong(expectedRefresh, true)) {
    QPointer<WalletService> self(this);
    auto rpc = node_rpc_;
    auto tok = rpc_token_;
    auto net = network_;
    std::thread([self, rpc, tok, net]() {
      phantomx::wallet::Wallet w({}, rpc.toStdString());
      w.set_network(net.toStdString());
      w.set_rpc_token(tok.toStdString());
      auto r = w.call_rpc("getpoiinfo", {});
      std::unordered_map<std::string, std::string> res;
      bool ok = r.ok();
      if (ok) res = r.value().result;
      QMetaObject::invokeMethod(self.data(), [self, res = std::move(res), ok]() mutable {
        if (!self) return;
        {
          std::lock_guard<std::mutex> lk(self->poi_info_mu_);
          if (ok) {
            // Keep last verified measurement on transient node flip to not_available,
            // as long as session is still authorized/running.
            auto newMs = res.find("measurement_status");
            const bool newVerified = (newMs != res.end() && newMs->second == "pool_verified");
            auto oldMs = self->cached_poi_info_.find("measurement_status");
            const bool oldVerified = self->cached_poi_info_ok_ && oldMs != self->cached_poi_info_.end() && oldMs->second == "pool_verified";
            auto sess = res.find("pool_session_authorized");
            const bool sessAuth = (sess != res.end() && sess->second == "true");
            if (!newVerified && oldVerified && sessAuth) {
              for (const char* k : {"measurement_status","measurement_availability","measurement_source","measurement_age_seconds","measurement_sample_at_ms","measurement_sample_count","measurement_reason","measured_download_bytes_per_sec","measured_download_display","measured_upload_bytes_per_sec","measured_upload_display","poi_power_bytes_per_sec","poi_power_display","declared_capacity_bytes","declared_capacity_display","poi_threshold_bytes","poi_threshold_display","cumulative_visibility"}) {
                auto it = self->cached_poi_info_.find(k);
                if (it != self->cached_poi_info_.end()) res[k] = it->second;
              }
            }
            self->cached_poi_info_ = std::move(res);
            self->cached_poi_info_ok_ = true;
          } else if (!self->cached_poi_info_ok_) {
            self->cached_poi_info_.clear();
            self->cached_poi_info_ok_ = false;
          }
          // on transient failure keep last good cache
        }
        self->mining_status_refreshing_.store(false);
        if (ok) self->mining_status_cache_ms_ = 0; // rebuild with fresh data
      }, Qt::QueuedConnection);
    }).detach();
  }
  mining_status_cache_ = out;
  mining_status_cache_ms_ = QDateTime::currentMSecsSinceEpoch();
  return out;
}

QString WalletService::generateNewAddress(const QString& label, QString* error) {
  if (!ensureWallet(error)) return {};
  QString lbl = label.trimmed();
  if (lbl.isEmpty()) lbl = QString("address_%1").arg(accountLabels().size() + 1);
  auto r = wallet_.create_account(lbl.toStdString());
  if (!r.ok()) { if (error) *error = errText(r.error()); emit message(errText(r.error()), true); return {}; }
  const auto addr = addressFor(lbl);
  audit("generate_address", QString("label=%1").arg(lbl));
  emit walletChanged();
  return addr;
}

QString WalletService::treasuryAddress() const {
  if (!treasury_address_.isEmpty()) return treasury_address_;
  return address();
}

void WalletService::setTreasuryAddress(const QString& address) {
  treasury_address_ = address.trimmed();
  saveMiningConfig();
  audit("set_treasury", treasury_address_);
  emit walletChanged();
}

void WalletService::setAutoSweepToTreasury(bool enabled) {
  auto_sweep_treasury_ = enabled;
  saveMiningConfig();
  audit("set_auto_sweep_treasury", enabled ? "true" : "false");
}

void WalletService::maybeAutoSweep() {
  if (!auto_sweep_treasury_ || !node_online_ || !wallet_.has_wallet()) return;
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  if (now - last_sweep_ms_ < 60000) return; // cooldown
  const QString treasury = treasuryAddress().trimmed();
  if (treasury.isEmpty()) return;

  auto net = phantomx::network_from_string(network_.toStdString());
  if (!net.has_value()) net = phantomx::Network::kTestnet;
  auto dest = phantomx::script_pubkey_for_address(treasury.toStdString(), phantomx::address_hrp(*net));
  if (!dest.ok()) return;

  const auto labels = wallet_.account_labels();
  for (const auto& lbl : labels) {
    const auto addr = wallet_.address_for(lbl);
    if (QString::fromStdString(addr) == treasury) continue;
    auto kp = wallet_.key_pair_for(lbl);
    if (!kp.has_value()) continue;
    const auto pubhex = phantomx::crypto::serialize_public_key_hex(kp->pub);
    auto r = nodeCall("getutxos", {{"public_key_hex", pubhex}});
    if (!r.ok()) continue;
    auto it = r.value().result.find("utxos_json");
    if (it == r.value().result.end()) continue;

    json_error_t jerr{};
    json_t* arr = json_loads(it->second.c_str(), 0, &jerr);
    if (arr == nullptr || !json_is_array(arr)) { json_decref(arr); continue; }

    phantomx::TransactionBuilder builder;
    std::uint64_t total_in = 0;
    for (size_t i = 0; i < json_array_size(arr); ++i) {
      json_t* obj = json_array_get(arr, i);
      const json_t* txid = json_object_get(obj, "txid");
      const json_t* vout = json_object_get(obj, "vout");
      const json_t* amount = json_object_get(obj, "amount");
      const json_t* script = json_object_get(obj, "script_pubkey_hex");
      if (!txid || !json_is_string(txid) || !script || !json_is_string(script)) continue;
      std::vector<std::uint8_t> txid_bytes;
      if (!phantomx::from_hex(json_string_value(txid), txid_bytes) || txid_bytes.size() != 32) continue;
      phantomx::Hash256Bytes id{};
      std::copy(txid_bytes.begin(), txid_bytes.end(), id.begin());
      phantomx::UtxoEntry entry;
      if (json_is_string(amount)) entry.amount_atoms = std::stoull(json_string_value(amount));
      else if (json_is_number(amount)) entry.amount_atoms = static_cast<std::uint64_t>(json_integer_value(amount));
      if (!phantomx::from_hex(json_string_value(script), entry.script_pubkey)) continue;
      const uint32_t vo = json_is_number(vout) ? static_cast<uint32_t>(json_integer_value(vout)) : 0;
      builder.add_input(phantomx::BuilderInput{phantomx::OutPoint{id, vo}, entry, kp->sec, kp->pub});
      total_in += entry.amount_atoms;
    }
    json_decref(arr);

    const std::uint64_t fee = 1000ULL;
    if (total_in <= fee + 1000ULL) continue; // too small/dust
    builder.add_output(phantomx::BuilderOutput{total_in - fee, dest.value()});
    auto tx = builder.build_and_sign();
    if (!tx.ok()) continue;
    std::unordered_map<std::string, std::string> params;
    params["hex"] = phantomx::to_hex(phantomx::serialize_transaction(tx.value()));
    auto sendResp = nodeCall("sendrawtransaction", params);
    if (sendResp.ok()) {
      last_sweep_ms_ = now;
      audit("auto_sweep", QString("from=%1 to=%2 amount=%3").arg(QString::fromStdString(lbl), treasury).arg(total_in - fee));
      emit message(tr("Auto-sweep to treasury: %1 atoms").arg(total_in - fee), false);
      break; // one sweep per cycle
    }
  }
}

QVariantList WalletService::getPeerInfo() {
  const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
  const bool stale = !(peer_info_cache_ms_ > 0 && nowMs - peer_info_cache_ms_ < 3000);
  if (stale) {
    bool expected = false;
    if (peer_info_refreshing_.compare_exchange_strong(expected, true)) {
      QPointer<WalletService> self(this);
      const QString nodeRpc = node_rpc_;
      const QString rpcToken = rpc_token_;
      const QString network = network_;
      std::thread([self, nodeRpc, rpcToken, network]() {
        QVariantList list;
        bool ok = false;
        try {
          phantomx::wallet::Wallet w({}, nodeRpc.toStdString());
          w.set_network(network.toStdString());
          w.set_rpc_token(rpcToken.toStdString());
          auto r = w.call_rpc("getpeerinfo", {});
          ok = r.ok() && r.value().ok;
          if (ok) {
            const auto& res = r.value().result;
            const auto it = res.find("peers_json");
            if (it != res.end()) {
              QJsonParseError pe;
              const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(it->second), &pe);
              if (pe.error == QJsonParseError::NoError && doc.isArray()) {
                const QJsonArray arr = doc.array();
                for (const auto& v : arr) {
                  if (!v.isObject()) continue;
                  const QJsonObject o = v.toObject();
                  QVariantMap m;
                  m["id"] = o.value("id").toVariant();
                  m["host"] = o.value("host").toString();
                  m["port"] = o.value("port").toInt();
                  m["inbound"] = o.value("inbound").toBool();
                  m["state"] = o.value("state").toInt();
                  list.push_back(m);
                }
              }
            }
          }
        } catch (...) {
          ok = false;
        }
        QMetaObject::invokeMethod(self.data(), [self, list = std::move(list), ok]() {
          if (!self) return;
          self->peer_info_refreshing_.store(false);
          if (ok) {
            self->peer_info_cache_ = list;
            self->peer_info_cache_ms_ = QDateTime::currentMSecsSinceEpoch();
            emit self->rpcStatusChanged();
          }
        }, Qt::QueuedConnection);
      }).detach();
    }
  }
  return peer_info_cache_;
}

QVariantMap WalletService::rpcCall(const QString& method, const QVariantMap& params) {
  QVariantMap out;
  const std::string m = method.trimmed().toStdString();
  if (m.empty()) {
    out["ok"] = false;
    out["error"] = tr("Method is empty.");
    out["text"] = tr("error: method is empty");
    return out;
  }
  std::unordered_map<std::string, std::string> p;
  for (auto it = params.constBegin(); it != params.constEnd(); ++it) {
    p[it.key().toStdString()] = it.value().toString().toStdString();
  }
  auto r = nodeCall(m, std::move(p));
  if (!r.ok()) {
    out["ok"] = false;
    out["method"] = method.trimmed();
    out["error"] = QString::fromStdString(r.error().to_string());
    out["text"] = QStringLiteral("error: %1").arg(out["error"].toString());
    return out;
  }
  const auto& resp = r.value();
  out["ok"] = resp.ok;
  out["method"] = method.trimmed();
  out["id"] = QString::fromStdString(resp.id);
  if (!resp.ok) {
    out["error"] = QString::fromStdString(resp.error_message);
    out["error_code"] = static_cast<int>(resp.code);
  }
  QVariantMap result;
  for (const auto& kv : resp.result) {
    result[QString::fromStdString(kv.first)] = QString::fromStdString(kv.second);
  }
  out["result"] = result;
  // A compact text form for console display.
  QStringList lines;
  if (!resp.ok) {
    lines << QStringLiteral("error(%1): %2").arg(static_cast<int>(resp.code)).arg(QString::fromStdString(resp.error_message));
  } else {
    for (const auto& kv : resp.result) {
      lines << QStringLiteral("%1 = %2").arg(QString::fromStdString(kv.first), QString::fromStdString(kv.second));
    }
    if (lines.isEmpty()) lines << QStringLiteral("(empty result)");
  }
  out["text"] = lines.join("\n");
  return out;
}
