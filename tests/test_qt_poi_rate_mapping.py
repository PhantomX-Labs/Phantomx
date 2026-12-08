import pathlib, sys

p = pathlib.Path(__file__).resolve().parents[1] / 'apps/phantomx-qt/WalletService.cpp'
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
