package org.phantomx.wallet

import android.content.Intent
import android.os.Bundle
import android.widget.TextView
import androidx.appcompat.app.AppCompatActivity
import org.phantomx.wallet.config.AppConfig
import org.phantomx.wallet.data.SecureWalletStore
import org.phantomx.wallet.data.WalletRepository
import org.phantomx.wallet.ui.OnboardingActivity

class MainActivity : AppCompatActivity() {
    private lateinit var repository: WalletRepository

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        repository = WalletRepository(SecureWalletStore(this), AppConfig(this))
        if (!repository.hasWallet()) {
            startActivity(Intent(this, OnboardingActivity::class.java))
            finish()
            return
        }
        setContentView(R.layout.activity_main)
        findViewById<TextView>(R.id.subtitle).text = repository.address() ?: getString(R.string.status_no_wallet)
        findViewById<TextView>(R.id.status).text =
            getString(R.string.status_network, repository.network().displayName)
        // Foundation skeleton: wire to secure keystore, RPC light-client, storage API.
    }
}
