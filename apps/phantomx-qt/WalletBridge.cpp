#include "WalletBridge.hpp"

#include <algorithm>

#include <QClipboard>
#include <QDateTime>
#include <QFileDialog>
#include <QGuiApplication>
#include <QTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QtGlobal>

#include "WalletService.hpp"

#include "phantomx/common/types.hpp"

namespace {
QString atomsToPhx(quint64 atoms) {
  const quint64 whole = atoms / 100000000ULL;
  quint64 frac = atoms % 100000000ULL;
  QString fracStr = QString::number(frac).rightJustified(8, '0');
  while (fracStr.endsWith('0')) fracStr.chop(1);
  if (fracStr.isEmpty()) fracStr = "0";
  return QString::number(whole) + "." + fracStr + " PHX";
}
}  // namespace

WalletBridge::WalletBridge(WalletService* service, QObject* parent) : QObject(parent), service_(service) {
  if (!service_) return;
  connect(service_, &WalletService::rpcStatusChanged, this, [this]() { refreshPoiState(); emit stateChanged(); });
  connect(service_, &WalletService::walletChanged, this, [this]() { emit stateChanged(); });
  connect(service_, &WalletService::networkChanged, this, [this]() { emit stateChanged(); });
  connect(service_, &WalletService::miningChanged, this, [this]() { refreshPoiState(); emit poiChanged(); });
  connect(service_, &WalletService::message, this, &WalletBridge::message);
  // Advance the displayed Core measurement age once per second without an RPC
  // call. Only Core's observed sample timestamp is used as the baseline.
  poiAgeTimer_ = new QTimer(this);
  poiAgeTimer_->setInterval(1000);
  connect(poiAgeTimer_, &QTimer::timeout, this, &WalletBridge::tickPoiAge);
  poiAgeTimer_->start();
  refreshPoiState();
}

bool WalletBridge::online() const { return service_ && service_->nodeOnline(); }
bool WalletBridge::usingLocalData() const { return service_ && service_->usingLocalData(); }
bool WalletBridge::syncing() const { return service_ && service_->syncing(); }

QString WalletBridge::syncText() const {
  if (!service_) return QStringLiteral("Not Available");
  if (service_->nodeOnline()) return service_->syncing() ? QStringLiteral("Downloading") : QStringLiteral("Synced");
  if (service_->usingLocalData()) return QStringLiteral("Synced");
  return QStringLiteral("Not Available");
}

double WalletBridge::syncProgress() const { return service_ ? service_->syncProgress() : 0.0; }
int WalletBridge::chainHeight() const { return service_ ? static_cast<int>(service_->chainHeight()) : 0; }
int WalletBridge::headerHeight() const { return service_ ? static_cast<int>(service_->headerHeight()) : 0; }
int WalletBridge::connectionCount() const { return service_ ? static_cast<int>(service_->connectionCount()) : 0; }

bool WalletBridge::walletSyncAvailable() const { return service_ && service_->walletScanAvailable(); }
bool WalletBridge::walletSyncing() const { return service_ && service_->nodeOnline() && service_->syncing(); }

double WalletBridge::walletSyncProgress() const {
  if (!service_ || !service_->walletScanAvailable() || !service_->nodeOnline()) return -1.0;
  // The wallet queries the node UTXO set at the current tip on demand. It does
  // not maintain a block-by-block scan cursor, so a successful query is current
  // with the node; node IBD progress is reported separately.
  return service_->syncing() ? -1.0 : 1.0;
}

int WalletBridge::walletScanHeight() const { return service_ ? static_cast<int>(service_->walletScanHeight()) : 0; }
int WalletBridge::walletScanTargetHeight() const { return service_ ? static_cast<int>(service_->walletScanTargetHeight()) : 0; }
double WalletBridge::walletBlocksPerSecond() const { return service_ ? service_->walletScanBlocksPerSecond() : -1.0; }
qint64 WalletBridge::walletEtaSeconds() const { return service_ ? service_->walletScanEtaSeconds() : -1; }
qint64 WalletBridge::walletLastScanMs() const { return service_ ? service_->lastWalletScanMs() : 0; }

bool WalletBridge::nodeSyncing() const { return service_ && service_->syncing(); }
double WalletBridge::nodeSyncProgress() const { return service_ && service_->nodeOnline() ? service_->syncProgress() : -1.0; }
int WalletBridge::nodeHeight() const { return service_ ? static_cast<int>(service_->nodeHeight()) : 0; }
int WalletBridge::networkHeight() const { return service_ ? static_cast<int>(service_->networkHeight()) : 0; }
double WalletBridge::nodeBlocksPerSecond() const { return service_ ? service_->nodeBlocksPerSecond() : -1.0; }
qint64 WalletBridge::nodeEtaSeconds() const { return service_ ? service_->nodeEtaSeconds() : -1; }
qint64 WalletBridge::nodeLastBlockMs() const { return service_ ? service_->lastNodeBlockMs() : 0; }
qint64 WalletBridge::nodeLastSyncMs() const { return service_ ? service_->lastSuccessfulSyncMs() : 0; }

bool WalletBridge::resyncRequired() const { return service_ && service_->resyncRequired(); }
QString WalletBridge::checkpointState() const { return service_ ? service_->checkpointState() : QStringLiteral("disabled"); }
QString WalletBridge::resyncReason() const { return service_ ? service_->resyncReason() : QString(); }

bool WalletBridge::hideBalance() const { return hideBalance_; }

void WalletBridge::setHideBalance(bool hide) {
  if (hideBalance_ == hide) return;
  hideBalance_ = hide;
  emit hideBalanceChanged();
}

QString WalletBridge::balanceDisplay() const {
  if (!service_) return QStringLiteral("—");
  // "Balance" in the UI is the spendable (available) amount. Immature coinbase
  // outputs are reported separately and are never spendable.
  if (service_->nodeOnline() || service_->usingLocalData()) return atomsToPhx(service_->spendableBalanceAtoms());
  return QStringLiteral("—");
}

QString WalletBridge::spendableBalanceDisplay() const {
  if (!service_) return QStringLiteral("—");
  if (service_->nodeOnline() || service_->usingLocalData()) return atomsToPhx(service_->spendableBalanceAtoms());
  return QStringLiteral("—");
}

QString WalletBridge::immatureBalanceDisplay() const {
  if (!service_) return QStringLiteral("—");
  if (service_->nodeOnline() || service_->usingLocalData()) return atomsToPhx(service_->immatureBalanceAtoms());
  return QStringLiteral("—");
}

bool WalletBridge::hasImmatureBalance() const {
  return service_ && (service_->nodeOnline() || service_->usingLocalData()) && service_->immatureBalanceAtoms() > 0;
}

QString WalletBridge::address() const {
  if (!service_ || !service_->hasWallet()) return {};
  return service_->address();
}

QString WalletBridge::heightDisplay() const {
  if (!service_) return QStringLiteral("—");
  if (service_->nodeOnline() || service_->usingLocalData()) return QString::number(service_->chainHeight());
  return QStringLiteral("—");
}

QString WalletBridge::peersDisplay() const {
  if (!service_ || !service_->nodeOnline()) return QStringLiteral("—");
  return QString::number(service_->connectionCount());
}

QString WalletBridge::network() const { return service_ ? service_->network() : QString(); }
QString WalletBridge::dataSourceNote() const { return service_ ? service_->dataSourceNote() : QString(); }

bool WalletBridge::poiEnabled() const { return service_ && service_->miningSettings().enabled; }
bool WalletBridge::poiRunning() const { return service_ && service_->poiRunning(); }
bool WalletBridge::cpuMiningActive() const { return service_ && service_->cpuMiningActive(); }
int WalletBridge::poiBandwidthValue() const { return service_ ? static_cast<int>(service_->miningSettings().bandwidthValue) : 100; }
QString WalletBridge::poiBandwidthUnit() const { return service_ ? service_->miningSettings().bandwidthUnit.toUpper() : QStringLiteral("MB"); }
QString WalletBridge::poiDomain() const { return service_ ? service_->miningSettings().domain : QString(); }
QString WalletBridge::poiPoolApiUrl() const { return service_ ? service_->miningSettings().poolApiUrl : QString(); }
QString WalletBridge::poiWorkerName() const { return service_ ? service_->miningSettings().workerName : QString(); }
QString WalletBridge::poiWorkerId() const { return poiStatus_.value(QStringLiteral("pool_worker_id")).toString(); }
QString WalletBridge::poiPoolStatus() const { return na(poiStatus_.value(QStringLiteral("pool_status")).toString()); }
QString WalletBridge::poiPoolError() const { return na(poiStatus_.value(QStringLiteral("pool_error")).toString()); }
int WalletBridge::poiPoolShares() const { return poiStatus_.value(QStringLiteral("pool_shares")).toInt(); }
qlonglong WalletBridge::poiPoolUnits() const { return poiStatus_.value(QStringLiteral("pool_units")).toLongLong(); }

QString WalletBridge::poiPeersDisplay() const {
  if (!service_ || !service_->nodeOnline()) return QStringLiteral("—");
  return QString::number(service_->connectionCount());
}

bool WalletBridge::poiBackendSupported() const { return poiStatus_.value("backend_supported").toBool(); }

QString WalletBridge::poiBackendNote() const {
  const auto note = poiStatus_.value("backend_note").toString();
  return note.isEmpty() ? QStringLiteral("—") : note;
}

QString WalletBridge::na(const QString& value) const {
  const auto v = value.trimmed();
  if (v.isEmpty() || v == QStringLiteral("Not Available")) return QStringLiteral("—");
  return v;
}

QVariantList WalletBridge::poiStatusRows() const {
  QVariantList rows;
  const bool on = online();
  const auto s = poiStatus_;
  const auto m = service_ ? service_->miningSettings() : MiningSettings{};
  auto add = [&rows](const QString& group, const QString& label, const QString& value, const QString& badge = QString(), const QString& badgeTone = QString()) {
    QVariantMap r;
    r["group"] = group;
    r["label"] = label;
    r["value"] = value;
    r["badge"] = badge;
    r["badgeTone"] = badgeTone; // success/warning/error/info/muted
    rows.push_back(r);
  };

  const bool running = service_ && service_->poiRunning();
  const bool enabled = m.enabled;
  const QString unavailable = QStringLiteral("not_available");
  const QString measurementStatus = s.value("measurement_status").toString();
  const bool verified = running && enabled && measurementStatus == QStringLiteral("pool_verified");
  // Before the first verified sample say so explicitly. After Stop the same
  // rows show "Not Available" so no stale value can survive.
  const QString awaiting = running && enabled ? QStringLiteral("Measuring...")
                                              : QStringLiteral("Not Available");
  const auto verifiedValue = [&s, &unavailable, &verified, &awaiting](const char* key) {
    if (!verified) return awaiting;
    const QString value = s.value(QString::fromLatin1(key)).toString().trimmed();
    return value.isEmpty() || value == unavailable ? awaiting : value;
  };
  add(QStringLiteral("Connection"), QStringLiteral("Node"), on ? QStringLiteral("Online") : QStringLiteral("Offline"), on ? QStringLiteral("Online") : QStringLiteral("Offline"), on ? QStringLiteral("success") : QStringLiteral("warning"));
  add(QStringLiteral("Connection"), QStringLiteral("Connected Peers"), on ? QString::number(service_->connectionCount()) : QStringLiteral("—"));
  add(QStringLiteral("Connection"), QStringLiteral("PoI RPC"), na(s.value("poi_status").toString()), s.value("poi_available").toBool() ? QStringLiteral("Available") : QStringLiteral("Not Available"), s.value("poi_available").toBool() ? QStringLiteral("success") : QStringLiteral("muted"));

  // Pool section shown by PoiPage.qml. Every value is derived from observed
  // pool responses or this wallet's own accounting; nothing is inferred from
  // declared bandwidth and no unavailable value is presented as live PoI.
  const QString poolApi = s.value(QStringLiteral("pool_api_url")).toString().trimmed();
  const QString workerId = s.value(QStringLiteral("pool_worker_id")).toString().trimmed();
  const QString registration = s.value(QStringLiteral("pool_status")).toString().trimmed();
  const QString session = s.value(QStringLiteral("pool_session_status")).toString().trimmed();
  const qint64 lastSeen = s.value(QStringLiteral("pool_last_seen_ms")).toLongLong();
  const qint64 poolAgeSeconds = lastSeen > 0 ? std::max<qint64>(0, (QDateTime::currentMSecsSinceEpoch() - lastSeen) / 1000) : -1;
  const bool registered = registration == QStringLiteral("Registered") || registration == QStringLiteral("Session authorized");
  const bool authorized = session == QStringLiteral("Authorized");
  const bool recentShare = poolAgeSeconds >= 0 && poolAgeSeconds <= 120;
  const bool connected = running && enabled && !workerId.isEmpty() && (authorized || (registered && (recentShare || poolAgeSeconds < 300)));
  add(QStringLiteral("Pool"), QStringLiteral("Connection"), connected ? QStringLiteral("Connected") : QStringLiteral("Not connected"),
      connected ? QStringLiteral("Connected") : QStringLiteral("Not connected"), connected ? QStringLiteral("success") : QStringLiteral("warning"));
  add(QStringLiteral("Pool"), QStringLiteral("Pool API"), poolApi.isEmpty() ? unavailable : poolApi, QStringLiteral("HTTP"), QStringLiteral("info"));
  add(QStringLiteral("Pool"), QStringLiteral("Worker ID"), workerId.isEmpty() ? unavailable : workerId);
  add(QStringLiteral("Pool"), QStringLiteral("Registration"), na(registration), registered ? QStringLiteral("Registered") : QStringLiteral("Not registered"), registered ? QStringLiteral("success") : QStringLiteral("warning"));
  add(QStringLiteral("Pool"), QStringLiteral("Session"), na(session), authorized ? QStringLiteral("Authorized") : QStringLiteral("Not authorized"), authorized ? QStringLiteral("success") : QStringLiteral("muted"));
  add(QStringLiteral("Pool"), QStringLiteral("Accepted Shares"), running && enabled ? QString::number(s.value(QStringLiteral("pool_shares")).toLongLong()) : unavailable);
  add(QStringLiteral("Pool"), QStringLiteral("Last Accepted Share"), poolAgeSeconds >= 0 ? QString::number(poolAgeSeconds) + QStringLiteral(" s ago") : unavailable,
      poolAgeSeconds >= 0 && poolAgeSeconds <= 120 ? QStringLiteral("Recent") : QStringLiteral("No recent share"), poolAgeSeconds >= 0 && poolAgeSeconds <= 120 ? QStringLiteral("success") : QStringLiteral("muted"));
  const QString localProbe = s.value(QStringLiteral("local_probe_status")).toString();
  add(QStringLiteral("Pool"), QStringLiteral("Measurement"), na(localProbe), localProbe == QStringLiteral("measured") ? QStringLiteral("Pool observed") : QStringLiteral("Not available"),
      localProbe == QStringLiteral("measured") ? QStringLiteral("success") : QStringLiteral("muted"));
  const QString poolError = !s.value(QStringLiteral("pool_error")).toString().trimmed().isEmpty()
      ? s.value(QStringLiteral("pool_error")).toString().trimmed()
      : s.value(QStringLiteral("pool_session_error")).toString().trimmed();
  if (!poolError.isEmpty()) {
    add(QStringLiteral("Pool"), QStringLiteral("Pool Error"), poolError, QStringLiteral("Error"), QStringLiteral("error"));
  }

  // Authoritative values from Core getpoiinfo. Declared bandwidth is never
  // used here: it is configuration, not measured PoI Power.
  const QString age = verifiedValue("measurement_age_seconds");
  const bool numericAge = verified && !age.isEmpty() && age == QString::number(age.toDouble());
  add(QStringLiteral("Verified PoI"), QStringLiteral("Verified PoI Power"), verifiedValue("poi_power_display"),
      verified ? QStringLiteral("pool_verified") : QStringLiteral("Not Available"), verified ? QStringLiteral("success") : QStringLiteral("muted"));
  add(QStringLiteral("Verified PoI"), QStringLiteral("Verified Download"), verifiedValue("measured_download_display"));
  add(QStringLiteral("Verified PoI"), QStringLiteral("Verified Upload"), verifiedValue("measured_upload_display"));
  add(QStringLiteral("Verified PoI"), QStringLiteral("Measurement age"), numericAge ? age + QStringLiteral(" s") : age);
  add(QStringLiteral("Verified PoI"), QStringLiteral("Measurement source"), verifiedValue("measurement_source"));

  add(QStringLiteral("Performance"), QStringLiteral("Running"), running ? QStringLiteral("Yes") : QStringLiteral("No"), running ? QStringLiteral("Running") : QStringLiteral("Stopped"), running ? QStringLiteral("success") : QStringLiteral("muted"));
  add(QStringLiteral("Performance"), QStringLiteral("PoI Contribution Rate"), QString::number(s.value("poi_contribution_rate").toDouble(), 'f', 2));
  add(QStringLiteral("Performance"), QStringLiteral("Share Rate"), QString::number(s.value("share_rate").toDouble(), 'f', 2));
  add(QStringLiteral("Performance"), QStringLiteral("Network Contribution Rate"), QString::number(s.value("network_poi_rate").toDouble(), 'f', 2));
  add(QStringLiteral("Performance"), QStringLiteral("Network Contribution Target"), QString::number(s.value("network_poi_target").toDouble(), 'f', 2));
  add(QStringLiteral("Performance"), QStringLiteral("Cumulative Units (accounting only, not a live speed)"), QString::number(s.value("cumulative_units").toULongLong()));
  add(QStringLiteral("Performance"), QStringLiteral("Cumulative Shares (accounting only, not a live speed)"), QString::number(s.value("cumulative_shares").toULongLong()));
  add(QStringLiteral("Performance"), QStringLiteral("Score"), na(s.value("poi_score").toString()));
  add(QStringLiteral("Performance"), QStringLiteral("Bandwidth Score"), na(s.value("poi_score_bandwidth").toString()) == QStringLiteral("—") ? QStringLiteral("—") : na(s.value("poi_score_bandwidth").toString()) + QStringLiteral("%"));
  add(QStringLiteral("Performance"), QStringLiteral("Uptime Score"), na(s.value("poi_score_uptime").toString()) == QStringLiteral("—") ? QStringLiteral("—") : na(s.value("poi_score_uptime").toString()) + QStringLiteral("%"));
  // Prefer the pool-issued ping echo RTT. Core P2P RTT is only a fallback;
  // declared latency is never used for this displayed value.
  const QString poolRtt = na(s.value("measured_rtt_ms").toString());
  const QString coreRtt = na(s.value("poi_latency_ms").toString());
  const QString latency = poolRtt != QStringLiteral("—") ? poolRtt + QStringLiteral(" ms")
                        : (coreRtt != QStringLiteral("—") ? coreRtt + QStringLiteral(" ms") : QStringLiteral("—"));
  add(QStringLiteral("Performance"), QStringLiteral("Latency"), latency);
  add(QStringLiteral("Performance"), QStringLiteral("Network declared bandwidth (configuration only)"), na(s.value("poi_network_bandwidth_display").toString()));
  add(QStringLiteral("Performance"), QStringLiteral("Epoch"), na(s.value("poi_epoch").toString()));
  add(QStringLiteral("Performance"), QStringLiteral("Active Miners"), na(s.value("poi_active_miners").toString()));
  add(QStringLiteral("Performance"), QStringLiteral("Target Block Interval"), na(s.value("poi_target_block_interval_ms").toString()) == QStringLiteral("—") ? QStringLiteral("—") : na(s.value("poi_target_block_interval_ms").toString()) + QStringLiteral(" ms"));
  add(QStringLiteral("Capacity"), QStringLiteral("Total declared capacity (configuration only)"), na(s.value("poi_total_verified_capacity_mbps").toString()) == QStringLiteral("—") ? QStringLiteral("—") : na(s.value("poi_total_verified_capacity_mbps").toString()) + QStringLiteral(" Mbps"));
  add(QStringLiteral("Capacity"), QStringLiteral("Difficulty"), na(s.value("poi_difficulty").toString()));
  add(QStringLiteral("Verifier"), QStringLiteral("Verifiers Total"), na(s.value("poi_verifiers_total").toString()));
  add(QStringLiteral("Verifier"), QStringLiteral("Verifiers Online"), na(s.value("poi_verifiers_online").toString()));
  add(QStringLiteral("Verifier"), QStringLiteral("Finality Status"), na(s.value("poi_finality_status").toString()));
  add(QStringLiteral("Verifier"), QStringLiteral("Finalized Height"), na(s.value("poi_finalized_height").toString()));
  add(QStringLiteral("Verifier"), QStringLiteral("Finality Quorum"), na(s.value("poi_finality_quorum").toString()));
  add(QStringLiteral("Aggregator"), QStringLiteral("Certificate Hash"), na(s.value("poi_aggregator_cert_hash").toString()));
  add(QStringLiteral("Aggregator"), QStringLiteral("Verified"), na(s.value("poi_aggregator_verified").toString()));
  add(QStringLiteral("BFT"), QStringLiteral("Finalized"), na(s.value("poi_bft_finalized").toString()));
  add(QStringLiteral("BFT"), QStringLiteral("Finalized Height"), na(s.value("poi_bft_finalized_height").toString()));
  add(QStringLiteral("BFT"), QStringLiteral("Finalized Hash"), na(s.value("poi_bft_finalized_hash").toString()));

  add(QStringLiteral("Configuration"), QStringLiteral("Enabled Setting"), enabled ? QStringLiteral("Yes") : QStringLiteral("No"), enabled ? QStringLiteral("Enabled") : QStringLiteral("Disabled"), enabled ? QStringLiteral("info") : QStringLiteral("muted"));
  // This is a configured limit only. It is not PoI Power and not a live speed.
  add(QStringLiteral("Configuration"), QStringLiteral("Declared limit (configuration only)"), m.displayLimit(), QStringLiteral("Declared"), QStringLiteral("muted"));
  // Informational local probe results are kept separate from Core's verified
  // values so a probe cannot be mistaken for authoritative PoI Power.
  const auto speedValue = [&s](const char* key) {
    const QVariant v = s.value(QString::fromLatin1(key));
    return v.isValid() && v.toDouble() >= 0.0 ? QString::number(v.toDouble(), 'f', 2) + QStringLiteral(" Mbps") : QStringLiteral("—");
  };
  const auto latencyValue = [&s](const char* key) {
    const QVariant v = s.value(QString::fromLatin1(key));
    return v.isValid() && v.toDouble() >= 0.0 ? QString::number(v.toDouble(), 'f', 2) + QStringLiteral(" ms") : QStringLiteral("—");
  };
  add(QStringLiteral("Configuration"), QStringLiteral("Local probe download (informational)"), speedValue("measured_download_mbps"), QStringLiteral("Local probe"), QStringLiteral("muted"));
  add(QStringLiteral("Configuration"), QStringLiteral("Local probe upload (informational)"), speedValue("measured_upload_mbps"), QStringLiteral("Local probe"), QStringLiteral("muted"));
  add(QStringLiteral("Configuration"), QStringLiteral("Local probe RTT (informational)"), latencyValue("measured_rtt_ms"), QStringLiteral("Local probe"), QStringLiteral("muted"));
  add(QStringLiteral("Configuration"), QStringLiteral("Local probe jitter (informational)"), latencyValue("measured_jitter_ms"), QStringLiteral("Local probe"), QStringLiteral("muted"));
  if (!s.value("measurement_error").toString().isEmpty()) {
    add(QStringLiteral("Configuration"), QStringLiteral("Local probe error"),
        s.value("measurement_error").toString(), QStringLiteral("Probe failed"), QStringLiteral("warning"));
  }
  if (!s.value("capacity_warning").toString().isEmpty()) {
    add(QStringLiteral("Configuration"), QStringLiteral("Declared capacity note (informational)"),
        s.value("capacity_warning").toString(), QStringLiteral("Warning"), QStringLiteral("warning"));
  }
  add(QStringLiteral("Configuration"), QStringLiteral("Domain"), m.domain.trimmed().isEmpty() ? QStringLiteral("—") : m.domain.trimmed());
  return rows;
}

void WalletBridge::refreshPoiState() {
  if (!service_) return;
  poiStatus_ = service_->miningStatus();
}

void WalletBridge::tickPoiAge() {
  const QString status = poiStatus_.value(QStringLiteral("measurement_status")).toString();
  if (status != QStringLiteral("pool_verified")) return;
  bool ok = false;
  const qint64 sampleAt = poiStatus_.value(QStringLiteral("measurement_sample_at_ms")).toLongLong(&ok);
  if (!ok || sampleAt <= 0) return;
  const qint64 age = std::max<qint64>(0, (QDateTime::currentMSecsSinceEpoch() - sampleAt) / 1000);
  const QString ageText = QString::number(age);
  if (poiStatus_.value(QStringLiteral("measurement_age_seconds")).toString() == ageText) return;
  poiStatus_[QStringLiteral("measurement_age_seconds")] = ageText;
  emit poiChanged();
}

void WalletBridge::refresh() {
  if (!service_) return;
  service_->refreshNodeStatus();
  refreshPoiState();
  emit stateChanged();
  emit poiChanged();
}

void WalletBridge::startPoi() {
  if (!service_) return;
  service_->startPoi();
  refreshPoiState();
  emit stateChanged();
  emit poiChanged();
}

void WalletBridge::mineCpuBlock() {
  if (!service_) return;
  const auto r = service_->mineCpuBlock();
  if (!r.value("ok").toBool()) {
    emit message(r.value("error").toString(), true);
  }
  refreshPoiState();
  emit stateChanged();
  emit poiChanged();
}

void WalletBridge::stopPoi() {
  if (!service_) return;
  service_->stopPoi();
  refreshPoiState();
  emit stateChanged();
  emit poiChanged();
}

void WalletBridge::applyPoiSettings(bool enabled, int bandwidthValue, const QString& bandwidthUnit, const QString& domain,
                                    const QString& workerName) {
  if (!service_) return;
  MiningSettings s = service_->miningSettings();
  s.enabled = enabled;
  s.bandwidthValue = static_cast<quint64>(qMax(1, bandwidthValue));
  s.bandwidthUnit = bandwidthUnit.toUpper();
  // Only the pool domain is user-configurable; the API URL is derived.
  s.domain = domain.trimmed();
  s.workerName = workerName.trimmed();
  service_->setMiningSettings(s);
  refreshPoiState();
  emit stateChanged();
  emit poiChanged();
}

void WalletBridge::copyAddress() {
  if (!service_ || !service_->hasWallet()) return;
  QGuiApplication::clipboard()->setText(service_->address());
  emit message(QStringLiteral("Address copied."), false);
}

bool WalletBridge::hasWallet() const { return service_ && service_->hasWallet(); }
QString WalletBridge::treasuryAddress() const { return service_ ? service_->treasuryAddress() : QString(); }
QString WalletBridge::keystorePath() const { return service_ ? service_->keystorePath() : QString(); }
QString WalletBridge::datadir() const { return service_ ? service_->datadir() : QString(); }
QString WalletBridge::nodeRpc() const { return service_ ? service_->nodeRpc() : QString(); }
bool WalletBridge::autoSweep() const { return service_ && service_->autoSweepToTreasury(); }

QVariantList WalletBridge::addressList() const {
  QVariantList out;
  if (!service_) return out;
  for (const auto& lbl : service_->accountLabels()) {
    QVariantMap m;
    m["label"] = lbl;
    m["address"] = service_->addressFor(lbl);
    out.push_back(m);
  }
  return out;
}

QVariantList WalletBridge::transactions() const {
  QVariantList out;
  if (!service_) return out;
  const auto rows = service_->transactionHistory();
  for (const auto& v : rows) {
    const auto m = v.toMap();
    QVariantMap r;
    const bool sent = m.value("spent").toBool();
    const bool pending = m.value("in_mempool").toBool();
    r["txid"] = m.value("txid").toString();
    r["vout"] = m.value("vout").toString();
    r["amount"] = atomsToPhx(m.value("amount_atoms").toULongLong());
    r["fee"] = m.value("fee_atoms").toULongLong() > 0 ? atomsToPhx(m.value("fee_atoms").toULongLong()) : QStringLiteral("—");
    r["height"] = m.value("height").toString();
    r["spent"] = sent ? QStringLiteral("yes") : QStringLiteral("no");
    r["direction"] = sent ? QStringLiteral("sent") : QStringLiteral("received");
    r["in_mempool"] = pending;
    r["account"] = m.value("account").toString();
    out.push_back(r);
  }
  // Pending transactions are newest; confirmed transactions follow by block
  // height descending. vout is only a stable tie-breaker for the same block.
  std::stable_sort(out.begin(), out.end(), [](const QVariant& lhs, const QVariant& rhs) {
    const auto a = lhs.toMap();
    const auto b = rhs.toMap();
    const bool a_pending = a.value("in_mempool").toBool();
    const bool b_pending = b.value("in_mempool").toBool();
    if (a_pending != b_pending) return a_pending;
    bool a_ok = false;
    bool b_ok = false;
    const int a_height = a.value("height").toString().toInt(&a_ok);
    const int b_height = b.value("height").toString().toInt(&b_ok);
    const int ha = a_ok ? a_height : -1;
    const int hb = b_ok ? b_height : -1;
    if (ha != hb) return ha > hb;
    bool a_vout_ok = false;
    bool b_vout_ok = false;
    const int a_vout = a.value("vout").toString().toInt(&a_vout_ok);
    const int b_vout = b.value("vout").toString().toInt(&b_vout_ok);
    return (a_vout_ok ? a_vout : -1) > (b_vout_ok ? b_vout : -1);
  });
  return out;
}

void WalletBridge::copyText(const QString& text) {
  QGuiApplication::clipboard()->setText(text);
  emit message(QStringLiteral("Copied."), false);
}

QString WalletBridge::sendToAddress(const QString& destination, const QString& amountPhx, int feePresetIndex) {
  if (!service_) return QStringLiteral("ERR:No service");
  std::uint64_t amountAtoms = 0;
  if (!phantomx::parse_phx_atoms(amountPhx.trimmed().toStdString(), amountAtoms) || amountAtoms == 0) {
    return QStringLiteral("ERR:Amount must be a valid PHX amount, for example 10 or 0.5.");
  }
  const quint64 fee = feePresetIndex == 0 ? 5000ULL : (feePresetIndex == 2 ? 1000ULL : 2000ULL);
  const auto r = service_->sendToAddress(destination.trimmed(), amountAtoms, fee);
  if (r.value("ok").toBool()) return QStringLiteral("OK:") + r.value("txid").toString();
  return QStringLiteral("ERR:") + r.value("error").toString();
}

void WalletBridge::generateNewAddress() {
  if (!service_) return;
  QString err;
  const QString a = service_->generateNewAddress(QString(), &err);
  if (a.isEmpty()) { emit message(err, true); return; }
  QGuiApplication::clipboard()->setText(a);
  emit message(QStringLiteral("New address created and copied."), false);
  emit stateChanged();
}

void WalletBridge::generateBatchAddresses(int count) {
  if (!service_) return;
  int n = qMax(1, qMin(count, 20));
  int ok = 0;
  for (int i = 0; i < n; ++i) {
    QString err;
    const QString a = service_->generateNewAddress(QString(), &err);
    if (a.isEmpty()) { emit message(err, true); break; }
    ++ok;
  }
  if (ok > 0) { emit message(QStringLiteral("%1 new addresses created.").arg(ok), false); emit stateChanged(); }
}

void WalletBridge::createWallet() {
  if (!service_) return;
  QString err;
  if (service_->createWallet(&err)) emit message(QStringLiteral("Wallet created."), false);
  else emit message(err, true);
  emit stateChanged();
}

void WalletBridge::loadWallet() {
  if (!service_) return;
  QString err;
  if (service_->loadWallet(&err)) emit message(QStringLiteral("Wallet loaded."), false);
  else emit message(err, true);
  emit stateChanged();
}

void WalletBridge::importWallet(const QString& secretHex) {
  if (!service_) return;
  QString err;
  if (service_->importWallet(secretHex, &err)) emit message(QStringLiteral("Wallet imported."), false);
  else emit message(err, true);
  emit stateChanged();
}

void WalletBridge::importWalletFile() {
  if (!service_) return;
  const QString path = QFileDialog::getOpenFileName(
      nullptr, QStringLiteral("Import PhantomX Keystore"), QString(),
      QStringLiteral("PhantomX Keystore (*.keystore *.json *.bak);;All Files (*)"));
  if (path.isEmpty()) return;
  QString err;
  if (service_->importWalletFile(path, &err)) emit message(QStringLiteral("Keystore file imported."), false);
  else emit message(err, true);
  emit stateChanged();
}

void WalletBridge::backupWalletFile() {
  if (!service_) return;
  const QString path = QFileDialog::getSaveFileName(
      nullptr, QStringLiteral("Backup PhantomX Keystore"),
      QStringLiteral("phantomx-wallet.keystore.bak"),
      QStringLiteral("PhantomX Keystore (*.keystore *.bak);;All Files (*)"));
  if (path.isEmpty()) return;
  QString err;
  if (service_->backupWallet(path, &err)) emit message(QStringLiteral("Backup saved."), false);
  else emit message(err, true);
}

void WalletBridge::backupWallet(const QString& destinationPath) {
  if (!service_) return;
  QString err;
  if (service_->backupWallet(destinationPath, &err)) emit message(QStringLiteral("Backup saved."), false);
  else emit message(err, true);
}

void WalletBridge::applySettings(const QString& network, const QString& datadir, const QString& rpc) {
  if (!service_) return;
  const QString oldNet = service_->network();
  const QString oldDatadir = service_->datadir();
  const QString oldRpc = service_->nodeRpc();
  if (!network.trimmed().isEmpty() && network.trimmed() != oldNet) service_->setNetwork(network.trimmed());
  if (!datadir.trimmed().isEmpty() && datadir.trimmed() != oldDatadir) service_->setDatadir(datadir.trimmed());
  if (!rpc.trimmed().isEmpty() && rpc.trimmed() != oldRpc) service_->setNodeRpc(rpc.trimmed());
  emit message(QStringLiteral("Settings applied."), false);
  refresh();
}

void WalletBridge::setTreasuryAddress(const QString& address) {
  if (!service_) return;
  service_->setTreasuryAddress(address.trimmed());
  emit message(QStringLiteral("Treasury saved."), false);
  emit stateChanged();
}

void WalletBridge::setAutoSweep(bool enabled) {
  if (!service_) return;
  service_->setAutoSweepToTreasury(enabled);
  emit stateChanged();
}

QVariantList WalletBridge::getPeerInfo() {
  if (!service_) return {};
  return service_->getPeerInfo();
}

static QVariantMap parseRpcCommand(const QString& command) {
  QVariantMap out;
  const QString trimmed = command.trimmed();
  if (trimmed.isEmpty()) {
    out["error"] = QStringLiteral("Command is empty.");
    return out;
  }
  // Split method from rest (first whitespace).
  int i = 0;
  while (i < trimmed.size() && !trimmed.at(i).isSpace()) ++i;
  const QString method = trimmed.left(i).trimmed();
  const QString rest = trimmed.mid(i).trimmed();
  out["method"] = method;
  QVariantMap params;
  if (!rest.isEmpty()) {
    if (rest.startsWith('{')) {
      QJsonParseError pe;
      const QJsonDocument doc = QJsonDocument::fromJson(rest.toUtf8(), &pe);
      if (pe.error == QJsonParseError::NoError && doc.isObject()) {
        const QJsonObject obj = doc.object();
        for (auto it = obj.begin(); it != obj.end(); ++it) {
          const QJsonValue v = it.value();
          if (v.isString()) params[it.key()] = v.toString();
          else if (v.isBool()) params[it.key()] = v.toBool() ? QStringLiteral("true") : QStringLiteral("false");
          else if (v.isDouble()) {
            const double d = v.toDouble();
            const qint64 n = static_cast<qint64>(d);
            if (static_cast<double>(n) == d) params[it.key()] = QString::number(n);
            else params[it.key()] = QString::number(d, 'f', 8);
          } else if (v.isNull()) params[it.key()] = QString();
          else params[it.key()] = QString::fromUtf8(QJsonDocument(QJsonObject{{it.key(), v}}).toJson(QJsonDocument::Compact));
        }
      } else {
        out["error"] = QStringLiteral("Invalid JSON params: %1").arg(pe.errorString());
        return out;
      }
    } else {
      // key=value pairs (space separated). Values may be quoted.
      int p = 0;
      while (p < rest.size()) {
        while (p < rest.size() && rest.at(p).isSpace()) ++p;
        if (p >= rest.size()) break;
        int eq = -1;
        int q = p;
        bool inQuote = false;
        QChar quoteChar;
        while (q < rest.size()) {
          const QChar c = rest.at(q);
          if (inQuote) {
            if (c == quoteChar) inQuote = false;
            ++q;
            continue;
          }
          if (c == '"' || c == '\'') { inQuote = true; quoteChar = c; ++q; continue; }
          if (c == '=' && eq < 0) { eq = q; ++q; continue; }
          if (c.isSpace()) break;
          ++q;
        }
        const QString token = rest.mid(p, q - p);
        if (eq > p) {
          QString key = rest.mid(p, eq - p).trimmed();
          QString val = rest.mid(eq + 1, q - (eq + 1)).trimmed();
          if (val.size() >= 2 && ((val.startsWith('"') && val.endsWith('"')) || (val.startsWith('\'') && val.endsWith('\''))))
            val = val.mid(1, val.size() - 2);
          if (!key.isEmpty()) params[key] = val;
        } else if (!token.trimmed().isEmpty()) {
          // Single positional arg: pass as common names? No - ambiguous. Return error.
          out["error"] = QStringLiteral("Invalid parameter '%1'. Use key=value or JSON object.").arg(token.trimmed());
          return out;
        }
        p = q;
      }
    }
  }
  out["params"] = params;
  return out;
}

QVariantMap WalletBridge::executeRpcCommand(const QString& command) {
  QVariantMap out;
  if (!service_) {
    out["ok"] = false;
    out["error"] = QStringLiteral("Wallet service unavailable.");
    out["text"] = QStringLiteral("error: wallet service unavailable");
    return out;
  }
  const QVariantMap parsed = parseRpcCommand(command);
  if (parsed.contains("error")) {
    out["ok"] = false;
    out["error"] = parsed.value("error").toString();
    out["text"] = QStringLiteral("error: %1").arg(out["error"].toString());
    out["method"] = parsed.value("method").toString();
    return out;
  }
  const QString method = parsed.value("method").toString();
  const QVariantMap params = parsed.value("params").toMap();
  QVariantMap res = service_->rpcCall(method, params);
  // Ensure display text includes method context.
  const QString text = res.value("text").toString();
  res["command"] = command.trimmed();
  if (!text.isEmpty()) res["text"] = text;
  return res;
}
