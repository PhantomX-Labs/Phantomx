#pragma once

#include <QDateTime>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <atomic>
#include <mutex>
#include <deque>
#include <utility>

#include "phantomx/wallet/wallet.hpp"

class QNetworkAccessManager;
class QTimer;

struct MiningSettings {
  bool enabled = false;
  quint64 bandwidthValue = 100;
  QString bandwidthUnit = QStringLiteral("MB"); // MB, GB, TB
  // `domain` is the user-facing pool domain and the only field that must be
  // changed to switch pools. `poolApiUrl` is derived from it at runtime and is
  // never a separate configuration choice.
  QString domain;
  QString poolApiUrl = QStringLiteral("http://127.0.0.1:3000");
  QString workerName = QStringLiteral("qt-wallet");
  [[nodiscard]] quint64 bandwidthBytes() const;
  [[nodiscard]] QString displayLimit() const;
  [[nodiscard]] double declaredMbps() const;
};

class WalletService final : public QObject {
  Q_OBJECT

 public:
  explicit WalletService(QObject* parent = nullptr);

  [[nodiscard]] bool hasWallet() const { return wallet_.has_wallet(); }
  [[nodiscard]] QString address() const { return QString::fromStdString(wallet_.address()); }
  [[nodiscard]] QString publicKeyHex() const { return QString::fromStdString(wallet_.public_key_hex()); }
  [[nodiscard]] QString network() const { return network_; }
  [[nodiscard]] QString nodeRpc() const { return node_rpc_; }
  [[nodiscard]] QString datadir() const { return datadir_; }
  [[nodiscard]] QString configPath() const { return config_path_; }
  [[nodiscard]] QString keystorePath() const;
  [[nodiscard]] QString rpcError() const { return rpc_error_; }
  [[nodiscard]] bool nodeOnline() const { return node_online_; }
  [[nodiscard]] uint32_t chainHeight() const { return chain_height_; }
  [[nodiscard]] uint32_t headerHeight() const { return header_height_; }
  [[nodiscard]] uint32_t connectionCount() const { return connection_count_; }
  [[nodiscard]] uint64_t balanceAtoms() const { return balance_atoms_; }
  [[nodiscard]] uint64_t spendableBalanceAtoms() const { return spendable_balance_atoms_; }
  [[nodiscard]] uint64_t immatureBalanceAtoms() const { return immature_balance_atoms_; }
  [[nodiscard]] double syncProgress() const { return sync_progress_; }
  [[nodiscard]] int etaMinutes() const { return eta_minutes_; }
  [[nodiscard]] bool syncing() const { return syncing_; }
  [[nodiscard]] uint32_t nodeHeight() const { return node_height_; }
  [[nodiscard]] uint32_t networkHeight() const { return network_height_; }
  [[nodiscard]] double nodeBlocksPerSecond() const { return node_blocks_per_second_; }
  [[nodiscard]] qint64 nodeEtaSeconds() const { return node_eta_seconds_; }
  [[nodiscard]] qint64 lastNodeBlockMs() const { return last_node_block_ms_; }
  [[nodiscard]] qint64 lastSuccessfulSyncMs() const { return last_successful_sync_ms_; }
  [[nodiscard]] uint32_t walletScanHeight() const { return wallet_scan_height_; }
  [[nodiscard]] uint32_t walletScanTargetHeight() const { return wallet_scan_target_height_; }
  [[nodiscard]] double walletScanBlocksPerSecond() const { return wallet_scan_blocks_per_second_; }
  [[nodiscard]] qint64 walletScanEtaSeconds() const { return wallet_scan_eta_seconds_; }
  [[nodiscard]] qint64 lastWalletScanMs() const { return last_wallet_scan_ms_; }
  [[nodiscard]] bool walletScanAvailable() const { return wallet_scan_available_; }
  [[nodiscard]] bool walletScanSyncing() const { return wallet_scan_syncing_; }
  [[nodiscard]] bool autoCreatedWallet() const { return auto_created_wallet_; }
  [[nodiscard]] bool poiRunning() const { return poi_running_; }
  [[nodiscard]] bool cpuMiningActive() const { return cpu_mining_active_; }
  [[nodiscard]] bool usingLocalData() const { return using_local_data_; }
  [[nodiscard]] QString dataSourceNote() const { return data_source_note_; }
  [[nodiscard]] bool resyncRequired() const { return resync_required_; }
  [[nodiscard]] QString checkpointState() const { return checkpoint_state_; }
  [[nodiscard]] QString resyncReason() const { return resync_reason_; }

  void setNetwork(const QString& network);
  void setNodeRpc(const QString& rpc);
  void setDatadir(const QString& datadir);

  [[nodiscard]] bool ensureWallet(QString* error = nullptr);
  [[nodiscard]] bool createWallet(QString* error = nullptr);
  [[nodiscard]] bool loadWallet(QString* error = nullptr);
  [[nodiscard]] bool importWallet(const QString& secret_hex, QString* error = nullptr);
  [[nodiscard]] bool importWalletFile(const QString& sourcePath, QString* error = nullptr);
  [[nodiscard]] bool backupWallet(const QString& destinationPath, QString* error = nullptr);
  [[nodiscard]] QString generateNewAddress(const QString& label = QString(), QString* error = nullptr);
  [[nodiscard]] QStringList accountLabels() const;
  [[nodiscard]] QString addressFor(const QString& label) const;
  [[nodiscard]] QString auditPath() const;
  void audit(const QString& action, const QString& details = QString()) const;
  [[nodiscard]] QString treasuryAddress() const;
  void setTreasuryAddress(const QString& address);
  [[nodiscard]] bool autoSweepToTreasury() const { return auto_sweep_treasury_; }
  void setAutoSweepToTreasury(bool enabled);

  QVariantMap refreshNodeStatus();
  QVariantMap sendToAddress(const QString& destination, quint64 amountAtoms, quint64 feeAtoms);
  QVariantList transactionHistory();

  [[nodiscard]] MiningSettings miningSettings() const { return mining_; }
  void setMiningSettings(const MiningSettings& settings);
  QVariantMap miningStatus();
  void refreshCpuMiningMode();
  QVariantMap startPoi();
  QVariantMap stopPoi();
  QVariantMap mineCpuBlock();

  QVariantList getPeerInfo();
  QVariantMap rpcCall(const QString& method, const QVariantMap& params = {});

 signals:
  void walletChanged();
  void networkChanged();
  void rpcStatusChanged();
  void miningChanged();
  void message(const QString& text, bool is_error);

 private:
  void initFromDefaults();
  void loadConfig(bool preserve_network = false);
  void applyNetworkDefaults();
  void rebuildWallet();
  void updateSyncEstimate();
  void updateWalletScanEstimate();
  void maybeAutoSweep();
  [[nodiscard]] phantomx::Result<phantomx::rpc::RpcResponse> nodeCall(
      const std::string& method,
      std::unordered_map<std::string, std::string> params = {}) const;
  void saveMiningConfig() const;
  void loadLocalChainFallback();

  [[nodiscard]] QString poolDomain() const;
  [[nodiscard]] QString poolApiUrlForDomain(const QString& poolDomain) const;
  [[nodiscard]] static QString poolIdForDomain(const QString& poolDomain);
  [[nodiscard]] QString poolWorkerId() const;
  void clearPoolSessionState();
  [[nodiscard]] QVariantMap poolRequest(const QString& method, const QString& path, const QJsonObject& body,
                                        const QString& baseUrl = QString());
  [[nodiscard]] QVariantMap registerPoolWorker();
  [[nodiscard]] QVariantMap submitPoolShare();
  [[nodiscard]] QVariantMap authorizePoolSession(const QVariantMap& submitResult, int epoch,
                                                 const QString& evidenceHash, double units);
  [[nodiscard]] QVariantMap markPoolWorkerOffline(const QString& workerId = QString(),
                                                  const QString& baseUrl = QString());
  void refreshPoolStatus();
  void runPoolMeasurement();
  [[nodiscard]] QVariantMap measurePoolThroughput();
  void startPoolShareTimer();
  void stopPoolShareTimer();
  [[nodiscard]] static int scoreMilli(const QString& value);
  [[nodiscard]] std::unordered_map<std::string, std::string> poiIdentityParams(const QString& reward) const;
  [[nodiscard]] std::unordered_map<std::string, std::string> poiStartParams() const;
  [[nodiscard]] bool staleGeneration(quint64 generation) const;

  QNetworkAccessManager* pool_network_ = nullptr;
  QTimer* pool_share_timer_ = nullptr;
  QTimer* pool_measurement_timer_ = nullptr;
  bool pool_measurement_running_ = false;
  qint64 pool_last_measurement_ms_ = 0;
  double measured_download_mbps_ = -1.0;
  double measured_upload_mbps_ = -1.0;
  double measured_rtt_ms_ = -1.0;
  double measured_jitter_ms_ = -1.0;
  QString measurement_status_ = QStringLiteral("not_available");
  QString measurement_warning_;
  QString measurement_error_;
  QString pool_worker_id_;
  QString pool_status_ = QStringLiteral("Not connected");
  QString pool_last_error_;
  int pool_shares_ = 0;
  qulonglong pool_units_ = 0;
  qint64 pool_last_seen_ms_ = 0;
  qint64 pool_last_refresh_ms_ = 0;

  bool pool_session_authorized_ = false;
  QString pool_session_status_ = QStringLiteral("Not authorized");
  QString pool_session_error_;
  QString pool_session_token_;
  QString pool_certificate_hash_;
  QString pool_evidence_hash_;
  QString pool_reward_address_;
  int pool_session_epoch_ = 0;
  double pool_poi_rate_ = 0.0;
  double pool_share_rate_ = 0.0;
  double pool_network_poi_rate_ = 0.0;
  double pool_network_poi_target_ = 0.0;
  // Local wallet accounting only. These are incremented by this wallet when a
  // contribution is actually submitted; the pool's cumulative counters are
  // never used as the Qt source and are never presented as a live speed.
  qulonglong local_cumulative_units_ = 0;
  qulonglong local_cumulative_shares_ = 0;
  // Incremented on every Start/Stop so an HTTP call that was in flight when
  // the state changed cannot re-authorize a session after Stop.
  quint64 mining_generation_ = 0;

  phantomx::wallet::Wallet wallet_;
  QString node_rpc_ = QStringLiteral("http://127.0.0.1:8741");
  QString rpc_token_;
  QString network_ = QStringLiteral("testnet");
  QString datadir_;
  QString config_path_;
  QString rpc_error_;
  std::atomic<bool> refresh_in_progress_{false};
  int rpc_fail_streak_ = 0;
  std::atomic<bool> pool_status_refreshing_{false};
  std::atomic<bool> pool_share_submitting_{false};
  QVariantMap mining_status_cache_;
  qint64 mining_status_cache_ms_ = 0;
  std::atomic_bool mining_status_refreshing_{false};
  std::mutex poi_info_mu_;
  std::unordered_map<std::string, std::string> cached_poi_info_;
  bool cached_poi_info_ok_ = false;
  QVariantList tx_history_cache_;
  qint64 tx_history_cache_ms_ = 0;
  std::atomic<bool> tx_history_refreshing_{false};
  QVariantList peer_info_cache_;
  qint64 peer_info_cache_ms_ = 0;
  std::atomic<bool> peer_info_refreshing_{false};
  bool node_online_ = false;
  uint32_t chain_height_ = 0;
  uint32_t header_height_ = 0;
  uint32_t connection_count_ = 0;
  uint64_t balance_atoms_ = 0;
  uint64_t spendable_balance_atoms_ = 0;
  uint64_t immature_balance_atoms_ = 0;
  double sync_progress_ = 0.0;
  int eta_minutes_ = -1;
  bool syncing_ = false;
  bool auto_created_wallet_ = false;
  bool poi_running_ = false;
  bool cpu_mining_active_ = false;
  bool auto_sweep_treasury_ = false;
  bool using_local_data_ = false;
  QString data_source_note_;
  bool resync_required_ = false;
  QString checkpoint_state_ = QStringLiteral("disabled");
  QString resync_reason_;
  QString treasury_address_;
  qint64 last_sweep_ms_ = 0;
  std::deque<std::pair<qint64, uint32_t>> sync_samples_;
  uint32_t node_height_ = 0;
  uint32_t network_height_ = 0;
  double node_blocks_per_second_ = -1.0;
  qint64 node_eta_seconds_ = -1;
  qint64 last_node_block_ms_ = 0;
  qint64 last_successful_sync_ms_ = 0;
  uint32_t wallet_scan_height_ = 0;
  uint32_t wallet_scan_target_height_ = 0;
  double wallet_scan_blocks_per_second_ = -1.0;
  qint64 wallet_scan_eta_seconds_ = -1;
  qint64 last_wallet_scan_ms_ = 0;
  bool wallet_scan_available_ = false;
  bool wallet_scan_syncing_ = false;
  std::deque<std::pair<qint64, uint32_t>> wallet_scan_samples_;
  QVariantList local_tx_history_;
  MiningSettings mining_;
};
