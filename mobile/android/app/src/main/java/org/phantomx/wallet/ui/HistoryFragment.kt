package org.phantomx.wallet.ui

import android.os.Bundle
import android.view.View
import androidx.fragment.app.Fragment
import androidx.lifecycle.lifecycleScope
import androidx.recyclerview.widget.LinearLayoutManager
import androidx.recyclerview.widget.RecyclerView
import androidx.swiperefreshlayout.widget.SwipeRefreshLayout
import com.google.android.material.snackbar.Snackbar
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.phantomx.wallet.R
import org.phantomx.wallet.config.AppConfig
import org.phantomx.wallet.crypto.Hex
import org.phantomx.wallet.data.SecureWalletStore
import org.phantomx.wallet.data.WalletRepository
import org.phantomx.wallet.rpc.PhantomXRpc
import org.phantomx.wallet.rpc.WalletRpc

/** Wallet transaction history from the node (`listtransactions`). */
class HistoryFragment : Fragment(R.layout.fragment_history) {
    private lateinit var repository: WalletRepository
    private lateinit var config: AppConfig
    private val adapter = HistoryAdapter()

    override fun onViewCreated(view: View, savedInstanceState: Bundle?) {
        super.onViewCreated(view, savedInstanceState)
        config = AppConfig(requireContext())
        repository = WalletRepository(SecureWalletStore(requireContext()), config)
        view.findViewById<RecyclerView>(R.id.historyList).apply {
            layoutManager = LinearLayoutManager(requireContext())
            adapter = this@HistoryFragment.adapter
        }
        view.findViewById<SwipeRefreshLayout>(R.id.swipeRefresh).setOnRefreshListener { refresh() }
    }

    override fun onResume() {
        super.onResume()
        if (::repository.isInitialized) refresh()
    }

    private fun refresh() {
        val publicKey = repository.publicKey() ?: return
        val view = view ?: return
        val swipe = view.findViewById<SwipeRefreshLayout>(R.id.swipeRefresh)
        swipe.isRefreshing = true
        viewLifecycleOwner.lifecycleScope.launch {
            val result = withContext(Dispatchers.IO) {
                runCatching {
                    val rpc = PhantomXRpc({ config.nodeUrl }, { config.rpcToken })
                    WalletRpc(rpc).history(Hex.encode(publicKey))
                }
            }
            swipe.isRefreshing = false
            result.onSuccess { entries ->
                adapter.submit(entries)
                view.findViewById<View>(R.id.emptyState).visibility =
                    if (entries.isEmpty()) View.VISIBLE else View.GONE
            }.onFailure { error ->
                Snackbar.make(view, error.message ?: getString(R.string.status_rpc_error, ""), Snackbar.LENGTH_LONG).show()
            }
        }
    }
}
