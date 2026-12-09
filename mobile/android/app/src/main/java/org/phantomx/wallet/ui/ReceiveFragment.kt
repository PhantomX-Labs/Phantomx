package org.phantomx.wallet.ui

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.os.Bundle
import android.view.View
import android.widget.ImageView
import android.widget.TextView
import android.widget.Toast
import androidx.fragment.app.Fragment
import org.phantomx.wallet.R
import org.phantomx.wallet.config.AppConfig
import org.phantomx.wallet.data.SecureWalletStore
import org.phantomx.wallet.data.WalletRepository

/** Shows the account address and a QR code for receiving payments. */
class ReceiveFragment : Fragment(R.layout.fragment_receive) {
    override fun onViewCreated(view: View, savedInstanceState: Bundle?) {
        super.onViewCreated(view, savedInstanceState)
        val config = AppConfig(requireContext())
        val repository = WalletRepository(SecureWalletStore(requireContext()), config)
        val address = repository.address().orEmpty()
        view.findViewById<TextView>(R.id.addressText).text = address
        view.findViewById<TextView>(R.id.networkChip).text = config.network.displayName
        if (address.isNotEmpty()) {
            view.findViewById<ImageView>(R.id.qrImage).setImageBitmap(QrCode.bitmap(address, 720))
        }
        view.findViewById<android.widget.Button>(R.id.copyButton).setOnClickListener {
            val clipboard = requireContext().getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
            clipboard.setPrimaryClip(ClipData.newPlainText("PhantomX address", address))
            Toast.makeText(requireContext(), R.string.common_copied, Toast.LENGTH_SHORT).show()
        }
        view.findViewById<android.widget.Button>(R.id.shareButton).setOnClickListener {
            val share = Intent(Intent.ACTION_SEND).apply {
                type = "text/plain"
                putExtra(Intent.EXTRA_TEXT, address)
            }
            startActivity(Intent.createChooser(share, getString(R.string.common_share)))
        }
    }
}
