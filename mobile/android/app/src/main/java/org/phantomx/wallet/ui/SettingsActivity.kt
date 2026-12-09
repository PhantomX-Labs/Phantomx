package org.phantomx.wallet.ui

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.os.Bundle
import android.widget.ArrayAdapter
import android.widget.AutoCompleteTextView
import android.widget.ImageButton
import android.widget.TextView
import android.widget.Toast
import androidx.appcompat.app.AppCompatActivity
import com.google.android.material.appbar.MaterialToolbar
import com.google.android.material.button.MaterialButton
import com.google.android.material.textfield.TextInputEditText
import com.google.android.material.textfield.TextInputLayout
import org.phantomx.wallet.BuildConfig
import org.phantomx.wallet.R
import org.phantomx.wallet.config.AppConfig
import org.phantomx.wallet.config.PhantomXNetwork
import org.phantomx.wallet.data.SecureWalletStore
import org.phantomx.wallet.data.WalletRepository

/** Node endpoint, RPC token, network selection, wallet address, and version. */
class SettingsActivity : AppCompatActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_settings)

        val config = AppConfig(this)
        val repository = WalletRepository(SecureWalletStore(this), config)
        val toolbar = findViewById<MaterialToolbar>(R.id.toolbar)
        toolbar.setNavigationOnClickListener { finish() }

        val nodeUrlLayout = findViewById<TextInputLayout>(R.id.nodeUrlLayout)
        val nodeUrl = findViewById<TextInputEditText>(R.id.nodeUrl)
        val rpcToken = findViewById<TextInputEditText>(R.id.rpcToken)
        val networkDropdown = findViewById<AutoCompleteTextView>(R.id.networkDropdown)
        val status = findViewById<TextView>(R.id.settingsStatus)

        nodeUrl.setText(config.nodeUrl)
        rpcToken.setText(config.rpcToken)
        networkDropdown.setAdapter(
            ArrayAdapter(
                this,
                android.R.layout.simple_dropdown_item_1line,
                PhantomXNetwork.entries.map { it.displayName }
            )
        )
        networkDropdown.setText(config.network.displayName, false)

        val address = repository.address().orEmpty()
        findViewById<TextView>(R.id.addressText).text = middleEllipsis(address, 12, 8)
        findViewById<ImageButton>(R.id.copyAddressButton).setOnClickListener {
            val clipboard = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
            clipboard.setPrimaryClip(ClipData.newPlainText("PhantomX address", address))
            Toast.makeText(this, R.string.common_copied, Toast.LENGTH_SHORT).show()
        }
        findViewById<TextView>(R.id.versionText).text = BuildConfig.VERSION_NAME

        findViewById<MaterialButton>(R.id.saveButton).setOnClickListener {
            val url = nodeUrl.text.toString().trim()
            if (!url.startsWith("http://") && !url.startsWith("https://")) {
                nodeUrlLayout.error = getString(R.string.settings_invalid_url)
                return@setOnClickListener
            }
            nodeUrlLayout.error = null
            config.nodeUrl = url
            config.rpcToken = rpcToken.text.toString()
            config.network = PhantomXNetwork.entries.firstOrNull {
                it.displayName == networkDropdown.text.toString()
            } ?: config.network
            status.text = getString(R.string.settings_saved)
        }
    }
}
