package org.phantomx.wallet.ui

import android.os.Bundle
import android.view.View
import android.widget.Button
import android.widget.TextView
import androidx.fragment.app.Fragment
import androidx.lifecycle.lifecycleScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.phantomx.wallet.R
import org.phantomx.wallet.config.AppConfig
import org.phantomx.wallet.crypto.Hex
import org.phantomx.wallet.data.SecureWalletStore
import org.phantomx.wallet.data.WalletRepository
import org.phantomx.wallet.data.formatPhx
import org.phantomx.wallet.rpc.PhantomXRpc
import org.phantomx.wallet.rpc.WalletRpc

/** Balance, address, and node status for the single mobile account. */
class OverviewFragment : Fragment(R.layout.fragment_overview) {
    private lateinit var repository: WalletRepository
    private lateinit var config: AppConfig

    override fun onViewCreated(view: View, savedInstanceState: Bundle?) {
        super.onViewCreated(view, savedInstanceState)
        config = AppConfig(requireContext())
        repository = WalletRepository(SecureWalletStore(requireContext()), config)
        view.findViewById<TextView>(R.id.addressText).text = repository.address()
        view.findViewById<Button>(R.id.refreshButton).setOnClickListener { refresh() }
    }

    override fun onResume() {
        super.onResume()
        if (::repository.isInitialized) refresh()
    }

    private fun refresh() {
        val publicKey = repository.publicKey() ?: return
        val status = view?.findViewById<TextView>(R.id.overviewStatus) ?: return
        val balanceText = view?.findViewById<TextView>(R.id.balanceText) ?: return
        val balanceDetail = view?.findViewById<TextView>(R.id.balanceDetail) ?: return
        status.text = getString(R.string.status_connecting)
        viewLifecycleOwner.lifecycleScope.launch {
            val result = withContext(Dispatchers.IO) {
                runCatching {
                    val rpc = PhantomXRpc({ config.nodeUrl }, { config.rpcToken })
                    val wallet = WalletRpc(rpc)
                    ResultData(wallet.balance(Hex.encode(publicKey)), rpc.blockCount(), rpc.connectionCount())
                }
            }
            result.onSuccess { data ->
                balanceText.text = getString(R.string.overview_balance, formatPhx(data.balance.atoms))
                balanceDetail.text = getString(
                    R.string.overview_balance_detail,
                    formatPhx(data.balance.spendableAtoms),
                    formatPhx(data.balance.immatureAtoms)
                )
                status.text = getString(R.string.status_connected, data.height, data.peers)
            }.onFailure { error ->
                status.text = getString(R.string.status_rpc_error, error.message ?: "")
            }
        }
    }

    private data class ResultData(
        val balance: org.phantomx.wallet.data.Balance,
        val height: Long,
        val peers: Long
    )
}
