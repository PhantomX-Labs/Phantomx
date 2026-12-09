package org.phantomx.wallet.ui

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.os.Bundle
import android.view.View
import android.widget.ImageButton
import android.widget.LinearLayout
import android.widget.TextView
import android.widget.Toast
import androidx.core.content.ContextCompat
import androidx.fragment.app.Fragment
import androidx.lifecycle.lifecycleScope
import androidx.swiperefreshlayout.widget.SwipeRefreshLayout
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.phantomx.wallet.MainActivity
import org.phantomx.wallet.R
import org.phantomx.wallet.config.AppConfig
import org.phantomx.wallet.crypto.Hex
import org.phantomx.wallet.data.Balance
import org.phantomx.wallet.data.HistoryEntry
import org.phantomx.wallet.data.SecureWalletStore
import org.phantomx.wallet.data.WalletRepository
import org.phantomx.wallet.data.formatPhx
import org.phantomx.wallet.rpc.PhantomXRpc
import org.phantomx.wallet.rpc.WalletRpc

/**
 * Overview: balance hero, address, quick actions, wallet status, and a
 * short recent-activity list. Detailed status lives in Settings/History.
 */
class OverviewFragment : Fragment(R.layout.fragment_overview) {
    private lateinit var repository: WalletRepository
    private lateinit var config: AppConfig

    override fun onViewCreated(view: View, savedInstanceState: Bundle?) {
        super.onViewCreated(view, savedInstanceState)
        config = AppConfig(requireContext())
        repository = WalletRepository(SecureWalletStore(requireContext()), config)

        val address = repository.address().orEmpty()
        view.findViewById<TextView>(R.id.addressText).text = middleEllipsis(address, 12, 8)
        view.findViewById<TextView>(R.id.networkValue).text = config.network.displayName

        view.findViewById<ImageButton>(R.id.copyAddressButton).setOnClickListener {
            val clipboard = requireContext().getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
            clipboard.setPrimaryClip(ClipData.newPlainText("PhantomX address", address))
            Toast.makeText(requireContext(), R.string.common_copied, Toast.LENGTH_SHORT).show()
        }
        view.findViewById<android.widget.Button>(R.id.receiveButton).setOnClickListener {
            (activity as? MainActivity)?.selectTab(R.id.nav_receive)
        }
        view.findViewById<android.widget.Button>(R.id.sendButton).setOnClickListener {
            (activity as? MainActivity)?.selectTab(R.id.nav_send)
        }
        view.findViewById<TextView>(R.id.viewAllButton).setOnClickListener {
            (activity as? MainActivity)?.selectTab(R.id.nav_history)
        }
        view.findViewById<SwipeRefreshLayout>(R.id.swipeRefresh).setOnRefreshListener { refresh() }
    }

    override fun onResume() {
        super.onResume()
        if (::repository.isInitialized) refresh()
    }

    private fun refresh() {
        val publicKey = repository.publicKey() ?: return
        val swipe = view?.findViewById<SwipeRefreshLayout>(R.id.swipeRefresh) ?: return
        swipe.isRefreshing = true
        viewLifecycleOwner.lifecycleScope.launch {
            val result = withContext(Dispatchers.IO) {
                runCatching {
                    val rpc = PhantomXRpc({ config.nodeUrl }, { config.rpcToken })
                    val wallet = WalletRpc(rpc)
                    val publicHex = Hex.encode(publicKey)
                    OverviewData(
                        balance = wallet.balance(publicHex),
                        height = rpc.blockCount(),
                        peers = rpc.connectionCount(),
                        recent = wallet.history(publicHex).take(3)
                    )
                }
            }
            swipe.isRefreshing = false
            result.onSuccess { bind(it) }.onFailure { bindOffline(it) }
        }
    }

    private fun bind(data: OverviewData) {
        val view = view ?: return
        view.findViewById<TextView>(R.id.balanceText).text =
            getString(R.string.overview_balance, formatPhx(data.balance.atoms))
        view.findViewById<TextView>(R.id.balanceDetail).text = getString(
            R.string.overview_balance_detail,
            formatPhx(data.balance.spendableAtoms),
            formatPhx(data.balance.immatureAtoms)
        )
        val node = view.findViewById<TextView>(R.id.nodeValue)
        node.text = getString(R.string.overview_node_online)
        node.setTextColor(ContextCompat.getColor(requireContext(), R.color.phx_success))
        view.findViewById<TextView>(R.id.heightValue).text = data.height.toString()
        view.findViewById<TextView>(R.id.peersValue).text = data.peers.toString()
        bindRecent(data.recent)
    }

    private fun bindOffline(error: Throwable) {
        val view = view ?: return
        val node = view.findViewById<TextView>(R.id.nodeValue)
        node.text = getString(R.string.overview_node_offline)
        node.setTextColor(ContextCompat.getColor(requireContext(), R.color.phx_error))
        view.findViewById<TextView>(R.id.heightValue).text = getString(R.string.overview_dash)
        view.findViewById<TextView>(R.id.peersValue).text = getString(R.string.overview_dash)
        bindRecent(emptyList())
    }

    private fun bindRecent(entries: List<HistoryEntry>) {
        val view = view ?: return
        val container = view.findViewById<LinearLayout>(R.id.recentContainer)
        container.removeAllViews()
        view.findViewById<TextView>(R.id.recentEmpty).visibility =
            if (entries.isEmpty()) View.VISIBLE else View.GONE
        for (entry in entries) {
            val row = layoutInflater.inflate(R.layout.item_history, container, false)
            HistoryRowBinder.bind(row, entry)
            container.addView(row)
        }
    }

    private data class OverviewData(
        val balance: Balance,
        val height: Long,
        val peers: Long,
        val recent: List<HistoryEntry>
    )
}
