package org.phantomx.wallet.ui

import android.os.Bundle
import android.view.View
import android.widget.Button
import android.widget.TextView
import androidx.fragment.app.Fragment
import androidx.lifecycle.lifecycleScope
import androidx.recyclerview.widget.LinearLayoutManager
import androidx.recyclerview.widget.RecyclerView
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
        view.findViewById<Button>(R.id.refreshButton).setOnClickListener { refresh() }
    }

    override fun onResume() {
        super.onResume()
        if (::repository.isInitialized) refresh()
    }

    private fun refresh() {
        val publicKey = repository.publicKey() ?: return
        val status = view?.findViewById<TextView>(R.id.historyStatus) ?: return
        val empty = view?.findViewById<TextView>(R.id.emptyText) ?: return
        status.text = getString(R.string.status_connecting)
        viewLifecycleOwner.lifecycleScope.launch {
            val result = withContext(Dispatchers.IO) {
                runCatching {
                    val rpc = PhantomXRpc({ config.nodeUrl }, { config.rpcToken })
                    WalletRpc(rpc).history(Hex.encode(publicKey))
                }
            }
            result.onSuccess { entries ->
                adapter.submit(entries)
                empty.visibility = if (entries.isEmpty()) View.VISIBLE else View.GONE
                status.text = getString(R.string.history_count, entries.size)
            }.onFailure { error ->
                status.text = getString(R.string.status_rpc_error, error.message ?: "")
            }
        }
    }
}
