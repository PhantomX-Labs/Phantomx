package org.phantomx.wallet.ui

import android.os.Bundle
import android.view.View
import android.widget.Button
import android.widget.EditText
import android.widget.TextView
import androidx.appcompat.app.AlertDialog
import androidx.fragment.app.Fragment
import androidx.lifecycle.lifecycleScope
import com.journeyapps.barcodescanner.ScanContract
import com.journeyapps.barcodescanner.ScanOptions
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.phantomx.wallet.R
import org.phantomx.wallet.config.AppConfig
import org.phantomx.wallet.crypto.Address
import org.phantomx.wallet.crypto.Ed25519
import org.phantomx.wallet.crypto.Hex
import org.phantomx.wallet.data.SecureWalletStore
import org.phantomx.wallet.data.WalletRepository
import org.phantomx.wallet.data.formatPhx
import org.phantomx.wallet.data.parsePhxToAtoms
import org.phantomx.wallet.rpc.PhantomXRpc
import org.phantomx.wallet.rpc.WalletRpc
import org.phantomx.wallet.tx.WalletTxBuilder

/** Builds, signs, and submits a transaction for the single mobile account. */
class SendFragment : Fragment(R.layout.fragment_send) {
    private lateinit var repository: WalletRepository
    private lateinit var config: AppConfig
    private lateinit var destinationInput: EditText
    private lateinit var amountInput: EditText
    private lateinit var feeInput: EditText
    private lateinit var sendButton: Button
    private lateinit var status: TextView

    private val scanLauncher = registerForActivityResult(ScanContract()) { result ->
        if (result.contents != null && ::destinationInput.isInitialized) {
            destinationInput.setText(result.contents)
        }
    }

    override fun onViewCreated(view: View, savedInstanceState: Bundle?) {
        super.onViewCreated(view, savedInstanceState)
        config = AppConfig(requireContext())
        repository = WalletRepository(SecureWalletStore(requireContext()), config)
        destinationInput = view.findViewById(R.id.destinationInput)
        amountInput = view.findViewById(R.id.amountInput)
        feeInput = view.findViewById(R.id.feeInput)
        sendButton = view.findViewById(R.id.sendButton)
        status = view.findViewById(R.id.sendStatus)

        view.findViewById<Button>(R.id.scanButton).setOnClickListener {
            scanLauncher.launch(
                ScanOptions().apply {
                    setDesiredBarcodeFormats(ScanOptions.QR_CODE)
                    setPrompt(getString(R.string.send_scan_prompt))
                    setBeepEnabled(false)
                    setOrientationLocked(true)
                }
            )
        }
        sendButton.setOnClickListener { prepareSend() }
    }

    private fun showError(message: String) {
        status.text = message
    }

    private fun prepareSend() {
        val destination = destinationInput.text.toString().trim()
        val amount = parsePhxToAtoms(amountInput.text.toString())
            ?: return showError(getString(R.string.send_invalid_amount))
        val fee = parsePhxToAtoms(feeInput.text.toString())
            ?: return showError(getString(R.string.send_invalid_fee))
        if (amount <= 0) return showError(getString(R.string.send_invalid_amount))
        if (fee <= 0) return showError(getString(R.string.send_invalid_fee))

        val destinationScript = try {
            Address.scriptPubkey(config.network, destination)
        } catch (e: Exception) {
            return showError(getString(R.string.send_invalid_address))
        }
        val secretHex = repository.secretHex() ?: return showError(getString(R.string.send_no_wallet))
        val secretKey = Hex.decode(secretHex) ?: return showError(getString(R.string.send_no_wallet))
        val publicKey = Ed25519.publicKeyFromSecretKey(secretKey)
        val ownScript = Address.scriptPubkey(publicKey)

        sendButton.isEnabled = false
        status.text = getString(R.string.send_preparing)
        viewLifecycleOwner.lifecycleScope.launch {
            val prepared = withContext(Dispatchers.IO) {
                runCatching {
                    val rpc = PhantomXRpc({ config.nodeUrl }, { config.rpcToken })
                    val utxos = WalletRpc(rpc).utxos(Hex.encode(publicKey))
                    WalletTxBuilder.build(utxos, destinationScript, amount, fee, ownScript, secretKey)
                }
            }
            prepared.onSuccess { built ->
                status.text = getString(
                    R.string.send_summary,
                    formatPhx(amount),
                    formatPhx(fee),
                    destination.take(20)
                )
                AlertDialog.Builder(requireContext())
                    .setTitle(R.string.send_confirm_title)
                    .setMessage(
                        getString(
                            R.string.send_confirm_message,
                            formatPhx(amount),
                            formatPhx(fee),
                            destination
                        )
                    )
                    .setPositiveButton(R.string.send_confirm_action) { _, _ -> submit(built.rawHex) }
                    .setNegativeButton(R.string.send_cancel, null)
                    .setOnDismissListener { sendButton.isEnabled = true }
                    .show()
            }.onFailure { error ->
                sendButton.isEnabled = true
                showError(error.message ?: getString(R.string.send_failed))
            }
        }
    }

    private fun submit(rawHex: String) {
        status.text = getString(R.string.send_submitting)
        viewLifecycleOwner.lifecycleScope.launch {
            val result = withContext(Dispatchers.IO) {
                runCatching {
                    PhantomXRpc({ config.nodeUrl }, { config.rpcToken })
                        .call("sendrawtransaction", mapOf("hex" to rawHex))
                        .optString("txid")
                }
            }
            sendButton.isEnabled = true
            result.onSuccess { txid ->
                status.text = getString(R.string.send_submitted, txid)
                destinationInput.text.clear()
                amountInput.text.clear()
            }.onFailure { error ->
                showError(error.message ?: getString(R.string.send_failed))
            }
        }
    }
}
