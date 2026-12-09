package org.phantomx.wallet

import android.content.Intent
import android.os.Bundle
import android.widget.Button
import android.widget.TextView
import androidx.appcompat.app.AppCompatActivity
import androidx.lifecycle.lifecycleScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.phantomx.wallet.config.AppConfig
import org.phantomx.wallet.data.SecureWalletStore
import org.phantomx.wallet.data.WalletRepository
import org.phantomx.wallet.rpc.PhantomXRpc
import org.phantomx.wallet.ui.OnboardingActivity
import org.phantomx.wallet.ui.SettingsActivity

class MainActivity : AppCompatActivity() {
    private lateinit var repository: WalletRepository
    private lateinit var config: AppConfig
    private lateinit var status: TextView

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        config = AppConfig(this)
        repository = WalletRepository(SecureWalletStore(this), config)
        if (!repository.hasWallet()) {
            startActivity(Intent(this, OnboardingActivity::class.java))
            finish()
            return
        }
        setContentView(R.layout.activity_main)
        status = findViewById(R.id.status)
        findViewById<TextView>(R.id.subtitle).text = repository.address() ?: getString(R.string.status_no_wallet)
        findViewById<Button>(R.id.settingsButton).setOnClickListener {
            startActivity(Intent(this, SettingsActivity::class.java))
        }
    }

    override fun onResume() {
        super.onResume()
        if (::repository.isInitialized && repository.hasWallet()) refreshStatus()
    }

    private fun refreshStatus() {
        status.text = getString(R.string.status_connecting)
        lifecycleScope.launch {
            val result = withContext(Dispatchers.IO) {
                runCatching {
                    val rpc = PhantomXRpc({ config.nodeUrl }, { config.rpcToken })
                    rpc.blockCount() to rpc.connectionCount()
                }
            }
            result.onSuccess { (height, peers) ->
                status.text = getString(R.string.status_connected, height, peers)
            }.onFailure { error ->
                status.text = getString(R.string.status_rpc_error, error.message ?: "")
            }
        }
    }
}
