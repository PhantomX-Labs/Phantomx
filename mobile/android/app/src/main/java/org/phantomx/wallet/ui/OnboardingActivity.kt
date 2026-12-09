package org.phantomx.wallet.ui

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.os.Bundle
import android.view.View
import android.widget.CheckBox
import android.widget.LinearLayout
import android.widget.TextView
import android.widget.Toast
import androidx.appcompat.app.AppCompatActivity
import com.google.android.material.button.MaterialButton
import com.google.android.material.textfield.TextInputEditText
import com.google.android.material.textfield.TextInputLayout
import org.phantomx.wallet.MainActivity
import org.phantomx.wallet.R
import org.phantomx.wallet.config.AppConfig
import org.phantomx.wallet.data.SecureWalletStore
import org.phantomx.wallet.data.WalletRepository

/**
 * First-run flow: create a wallet (one-time hex backup) or import an
 * existing 64-byte secret hex. The secret is stored encrypted only.
 *
 * If the activity is recreated after the wallet was written (for example on
 * rotation), the backup screen is shown again instead of skipping the
 * one-time backup. Only a fresh launch goes straight to the main screen.
 */
class OnboardingActivity : AppCompatActivity() {
    private lateinit var repository: WalletRepository

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        repository = WalletRepository(SecureWalletStore(this), AppConfig(this))
        if (repository.hasWallet() && savedInstanceState == null) {
            openMain()
            return
        }
        setContentView(R.layout.activity_onboarding)

        val choiceContainer = findViewById<LinearLayout>(R.id.choiceContainer)
        val backupContainer = findViewById<LinearLayout>(R.id.backupContainer)
        val importContainer = findViewById<LinearLayout>(R.id.importContainer)
        val backupHex = findViewById<TextView>(R.id.backupHex)
        val savedCheckbox = findViewById<CheckBox>(R.id.savedCheckbox)
        val continueButton = findViewById<MaterialButton>(R.id.continueButton)
        val importLayout = findViewById<TextInputLayout>(R.id.importLayout)
        val importHex = findViewById<TextInputEditText>(R.id.importHex)

        fun showBackup(secret: String) {
            backupHex.text = secret
            choiceContainer.visibility = View.GONE
            importContainer.visibility = View.GONE
            backupContainer.visibility = View.VISIBLE
        }

        // Recreated while the backup was on screen: show the stored secret again.
        val existing = repository.secretHex()
        if (repository.hasWallet() && existing != null) showBackup(existing)

        findViewById<MaterialButton>(R.id.createButton).setOnClickListener {
            showBackup(repository.create())
        }

        findViewById<MaterialButton>(R.id.copyButton).setOnClickListener {
            val clipboard = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
            clipboard.setPrimaryClip(ClipData.newPlainText("PhantomX backup", backupHex.text))
            Toast.makeText(this, R.string.onboarding_copied, Toast.LENGTH_SHORT).show()
        }

        savedCheckbox.setOnCheckedChangeListener { _, checked ->
            continueButton.isEnabled = checked
        }

        continueButton.setOnClickListener { openMain() }

        findViewById<MaterialButton>(R.id.importModeButton).setOnClickListener {
            choiceContainer.visibility = View.GONE
            backupContainer.visibility = View.GONE
            importContainer.visibility = View.VISIBLE
        }

        findViewById<MaterialButton>(R.id.importButton).setOnClickListener {
            importLayout.error = null
            repository.importSecretHex(importHex.text.toString())
                .onSuccess { openMain() }
                .onFailure { error ->
                    importLayout.error = error.message ?: getString(R.string.onboarding_import_failed)
                }
        }
    }

    private fun openMain() {
        startActivity(Intent(this, MainActivity::class.java))
        finish()
    }
}
