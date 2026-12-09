import pathlib, sys

root = pathlib.Path(__file__).resolve().parents[1]
p = root / 'apps/phantomx-qt/WalletService.cpp'
s = p.read_text()

# Bug: refreshPoolStatus read poi_rate/share_rate only from top-level /api/poi/worker response body,
# but the API returns these inside body.worker (and cumulative in worker/totals). That produced 0.00 in UI.
old_bug = 'self->pool_poi_rate_ = body.value(QStringLiteral("poi_rate")).toDouble();'
assert old_bug not in s, "regression: Qt poll reads poi_rate from top-level body (worker.poi_rate is ignored)"

# Fixed mapping must read from worker/totals source.
assert 'const QVariantMap rateSrc = !worker.isEmpty() ? worker : body;' in s, "missing worker-aware rate source"
assert 'QStringLiteral("cumulative_shares")' in s
assert 'self->local_cumulative_shares_ = cumShares;' in s
print('ok')

# The Qt mining action follows consensus height: Start/Stop PoI before CPU
# activation, a single "Mine CPU" action after it.
qml = (root / 'apps/phantomx-qt/qml/pages/PoiPage.qml').read_text()
assert 'walletBridge.cpuMiningActive' in qml, "Qt action does not follow CPU mode"
assert qml.count('visible: walletBridge ? !walletBridge.cpuMiningActive') == 2, "Start/Stop PoI must hide in CPU mode"
assert 'visible: walletBridge ? walletBridge.cpuMiningActive' in qml, "Mine CPU action must appear only in CPU mode"
assert 'text: qsTr("Mine CPU")' in qml
assert 'text: qsTr("Mine CPU Block")' not in qml, "only one CPU mining action is allowed"

hpp = (root / 'apps/phantomx-qt/WalletService.hpp').read_text()
assert 'bool cpuMiningActive() const' in hpp
assert 'refreshCpuMiningMode' in s and 'refreshCpuMiningMode();' in s, "mode is not refreshed from the node"
assert 'cpu_mining_active' in s, "mode is not read from getpoiinfo"
print('ok')
