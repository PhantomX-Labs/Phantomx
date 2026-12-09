package org.phantomx.wallet

import android.content.Intent
import android.os.Bundle
import android.view.Menu
import android.view.MenuItem
import androidx.appcompat.app.AppCompatActivity
import androidx.fragment.app.Fragment
import com.google.android.material.bottomnavigation.BottomNavigationView
import org.phantomx.wallet.config.AppConfig
import org.phantomx.wallet.data.SecureWalletStore
import org.phantomx.wallet.data.WalletRepository
import org.phantomx.wallet.ui.HistoryFragment
import org.phantomx.wallet.ui.OnboardingActivity
import org.phantomx.wallet.ui.OverviewFragment
import org.phantomx.wallet.ui.ReceiveFragment
import org.phantomx.wallet.ui.SendFragment
import org.phantomx.wallet.ui.SettingsActivity

class MainActivity : AppCompatActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val repository = WalletRepository(SecureWalletStore(this), AppConfig(this))
        if (!repository.hasWallet()) {
            startActivity(Intent(this, OnboardingActivity::class.java))
            finish()
            return
        }
        setContentView(R.layout.activity_main)
        findViewById<BottomNavigationView>(R.id.bottomNav).setOnItemSelectedListener { item ->
            val fragment: Fragment = when (item.itemId) {
                R.id.nav_overview -> OverviewFragment()
                R.id.nav_receive -> ReceiveFragment()
                R.id.nav_send -> SendFragment()
                R.id.nav_history -> HistoryFragment()
                else -> return@setOnItemSelectedListener false
            }
            supportFragmentManager.beginTransaction()
                .replace(R.id.fragmentContainer, fragment)
                .commit()
            true
        }
    }

    override fun onCreateOptionsMenu(menu: Menu): Boolean {
        menuInflater.inflate(R.menu.main_menu, menu)
        return true
    }

    override fun onOptionsItemSelected(item: MenuItem): Boolean {
        if (item.itemId == R.id.action_settings) {
            startActivity(Intent(this, SettingsActivity::class.java))
            return true
        }
        return super.onOptionsItemSelected(item)
    }
}
