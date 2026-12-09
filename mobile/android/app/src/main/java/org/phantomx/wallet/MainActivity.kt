package org.phantomx.wallet

import android.content.Intent
import android.os.Bundle
import android.view.Menu
import android.view.MenuItem
import androidx.appcompat.app.AppCompatActivity
import androidx.fragment.app.Fragment
import com.google.android.material.appbar.MaterialToolbar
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
    private lateinit var bottomNav: BottomNavigationView
    private var currentTab = R.id.nav_overview

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val repository = WalletRepository(SecureWalletStore(this), AppConfig(this))
        if (!repository.hasWallet()) {
            startActivity(Intent(this, OnboardingActivity::class.java))
            finish()
            return
        }
        setContentView(R.layout.activity_main)
        setSupportActionBar(findViewById<MaterialToolbar>(R.id.toolbar))
        bottomNav = findViewById(R.id.bottomNav)
        bottomNav.setOnItemSelectedListener { item -> showTab(item.itemId) }
        if (savedInstanceState == null) {
            showTab(R.id.nav_overview)
        } else {
            // The FragmentManager restored the visible fragment; sync the
            // navigation selection and title to it without replacing it.
            currentTab = savedInstanceState.getInt(KEY_TAB, R.id.nav_overview)
            syncTab(currentTab)
        }
    }

    override fun onSaveInstanceState(outState: Bundle) {
        outState.putInt(KEY_TAB, currentTab)
        super.onSaveInstanceState(outState)
    }

    private fun syncTab(itemId: Int) {
        bottomNav.setOnItemSelectedListener(null)
        bottomNav.selectedItemId = itemId
        bottomNav.setOnItemSelectedListener { item -> showTab(item.itemId) }
        updateTitle(itemId)
    }

    fun selectTab(itemId: Int) {
        if (bottomNav.selectedItemId == itemId) {
            showTab(itemId)
        } else {
            bottomNav.selectedItemId = itemId
        }
    }

    private fun showTab(itemId: Int): Boolean {
        val fragment: Fragment = when (itemId) {
            R.id.nav_overview -> OverviewFragment()
            R.id.nav_receive -> ReceiveFragment()
            R.id.nav_send -> SendFragment()
            R.id.nav_history -> HistoryFragment()
            else -> return false
        }
        supportFragmentManager.beginTransaction()
            .replace(R.id.fragmentContainer, fragment)
            .commit()
        currentTab = itemId
        updateTitle(itemId)
        return true
    }

    private fun updateTitle(itemId: Int) {
        val title = when (itemId) {
            R.id.nav_receive -> R.string.nav_receive
            R.id.nav_send -> R.string.nav_send
            R.id.nav_history -> R.string.nav_history
            else -> R.string.nav_overview
        }
        supportActionBar?.setTitle(title)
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

    companion object {
        private const val KEY_TAB = "current_tab"
    }
}
