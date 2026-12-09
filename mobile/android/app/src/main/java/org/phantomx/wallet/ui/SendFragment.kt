package org.phantomx.wallet.ui

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.os.Bundle
import android.view.View
import android.widget.TextView
import android.widget.Toast
import androidx.fragment.app.Fragment
import androidx.lifecycle.lifecycleScope
import com.google.android.material.bottomsheet.BottomSheetDialog
import com.google.android.material.button.MaterialButtonToggleGroup
import com.google.android.material.snackbar.Snackbar
import com.google.android.material.textfield.TextInputEditText
import com.google.android.material.textfield.TextInputLayout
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
    private lateinit var destinationLayout: TextInputLayout
    private lateinit var destinationInput: TextInputEditText
    private lateinit var amountLayout: TextInputLayout
    private lateinit var amountInput: TextInputEditText
    private lateinit var feeToggle: MaterialButtonToggleGroup
    private lateinit var sendButton: com.google.android.material.button.MaterialButton

    private val scanLauncher = registerForActivityResult(ScanContract()) { result ->
        if (result.contents != null && ::destinationInput.isInitialized) {
            destinationInput.setText(result.contents)
        }
    }

    override fun onViewCreated(view: View, savedInstanceState: Bundle?) {
        super.onViewCreated(view, savedInstanceState)
        config = AppConfig(requireContext())
        repository = WalletRepository(SecureWalletStore(requireContext()), config)
        destinationLayout = view.findViewById(R.id.destinationLayout)
        destinationInput = view.findViewById(R.id.destinationInput)
        amountLayout = view.findViewById(R.id.amountLayout)
        amountInput = view.findViewById(R.id.amountInput)
        feeToggle = view.findViewById(R.id.feeToggle)
        feeToggle.check(R.id.btnConf4)
        sendButton = view.findViewById(R.id.sendButton)

        destinationLayout.setEndIconOnClickListener { launchScanner() }
        view.findViewById<com.google.android.material.button.MaterialButton>(R.id.maxButton)
            .setOnClickListener { fillMax() }
        sendButton.setOnClickListener { review() }
    }

    private fun launchScanner() {
        scanLauncher.launch(
            ScanOptions().apply {
                setDesiredBarcodeFormats(ScanOptions.QR_CODE)
                setPrompt(getString(R.string.send_scan_prompt))
                setBeepEnabled(false)
                setOrientationLocked(true)
            }
        )
    }

    /**
     * App-level convenience presets. The protocol fee is a flat amount, not a
     * rate, so a faster confirmation target simply pays more.
     */
    private fun feeAtoms(): Long = when (feeToggle.checkedButtonId) {
        R.id.btnConf2 -> 200_000L   // 0.002 PHX - fastest
        R.id.btnConf6 -> 50_000L    // 0.0005 PHX - cheapest
        else -> 100_000L           // 0.001 PHX - default
    }

    private fun fillMax() {
        val publicKey = repository.publicKey() ?: return
        viewLifecycleOwner.lifecycleScope.launch {
            val max = withContext(Dispatchers.IO) {
                runCatching {
                    val rpc = PhantomXRpc({ config.nodeUrl }, { config.rpcToken })
                    WalletRpc(rpc).balance(Hex.encode(publicKey)).spendableAtoms
                }
            }
            max.onSuccess { spendable ->
                val value = spendable - feeAtoms()
                if (value > 0) amountInput.setText(formatPhx(value))
            }.onFailure { error ->
                Snackbar.make(requireView(), error.message ?: getString(R.string.send_failed), Snackbar.LENGTH_LONG).show()
            }
        }
    }

    private fun review() {
        destinationLayout.error = null
        amountLayout.error = null

        val destination = destinationInput.text.toString().trim()
        val amount = parsePhxToAtoms(amountInput.text.toString())
        if (amount == null || amount <= 0) {
            amountLayout.error = getString(R.string.send_invalid_amount)
            return
        }
        val fee = feeAtoms()
        val destinationScript = try {
            Address.scriptPubkey(config.network, destination)
        } catch (e: Exception) {
            destinationLayout.error = getString(R.string.send_invalid_address)
            return
        }
        val secretHex = repository.secretHex() ?: return
        val secretKey = Hex.decode(secretHex) ?: return
        val publicKey = Ed25519.publicKeyFromSecretKey(secretKey)
        val ownScript = Address.scriptPubkey(publicKey)

        sendButton.isEnabled = false
        sendButton.text = getString(R.string.send_preparing)
        viewLifecycleOwner.lifecycleScope.launch {
            val prepared = withContext(Dispatchers.IO) {
                runCatching {
                    val rpc = PhantomXRpc({ config.nodeUrl }, { config.rpcToken })
                    val utxos = WalletRpc(rpc).utxos(Hex.encode(publicKey))
                    WalletTxBuilder.build(utxos, destinationScript, amount, fee, ownScript, secretKey)
                }
            }
            sendButton.isEnabled = true
            sendButton.text = getString(R.string.send_review)
            prepared.onSuccess { built -> showReview(built, destination, amount, fee) }
                .onFailure { error ->
                    Snackbar.make(requireView(), error.message ?: getString(R.string.send_failed), Snackbar.LENGTH_LONG).show()
                }
        }
    }

    private fun showReview(built: WalletTxBuilder.BuiltTx, destination: String, amount: Long, fee: Long) {
        val sheet = BottomSheetDialog(requireContext())
        val content = layoutInflater.inflate(R.layout.sheet_review, null)
        content.findViewById<TextView>(R.id.reviewTo).text = destination
        content.findViewById<TextView>(R.id.reviewAmount).text = "${formatPhx(amount)} PHX"
        content.findViewById<TextView>(R.id.reviewFee).text = "${formatPhx(fee)} PHX"
        content.findViewById<TextView>(R.id.reviewTotal).text = "${formatPhx(amount + fee)} PHX"
        content.findViewById<View>(R.id.cancelButton).setOnClickListener { sheet.dismiss() }
        content.findViewById<View>(R.id.confirmButton).setOnClickListener {
            sheet.dismiss()
            submit(built.rawHex)
        }
        sheet.setContentView(content)
        sheet.show()
    }

    private fun submit(rawHex: String) {
        sendButton.isEnabled = false
        sendButton.text = getString(R.string.send_submitting)
        viewLifecycleOwner.lifecycleScope.launch {
            val result = withContext(Dispatchers.IO) {
                runCatching {
                    PhantomXRpc({ config.nodeUrl }, { config.rpcToken })
                        .call("sendrawtransaction", mapOf("hex" to rawHex))
                        .optString("txid")
                }
            }
            sendButton.isEnabled = true
            sendButton.text = getString(R.string.send_review)
            result.onSuccess { txid ->
                val view = view ?: return@onSuccess
                view.findViewById<View>(R.id.resultCard).visibility = View.VISIBLE
                view.findViewById<TextView>(R.id.resultTxid).text = txid
                view.findViewById<View>(R.id.copyTxidButton).setOnClickListener {
                    val clipboard = requireContext().getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
                    clipboard.setPrimaryClip(ClipData.newPlainText("PhantomX txid", txid))
                    Toast.makeText(requireContext(), R.string.common_copied, Toast.LENGTH_SHORT).show()
                }
                destinationInput.text?.clear()
                amountInput.text?.clear()
            }.onFailure { error ->
                Snackbar.make(requireView(), error.message ?: getString(R.string.send_failed), Snackbar.LENGTH_LONG).show()
            }
        }
    }
}
