package org.phantomx.wallet.ui

import android.os.Bundle
import android.widget.ArrayAdapter
import android.widget.Button
import android.widget.EditText
import android.widget.Spinner
import android.widget.TextView
import androidx.appcompat.app.AppCompatActivity
import org.phantomx.wallet.R
import org.phantomx.wallet.config.AppConfig
import org.phantomx.wallet.config.PhantomXNetwork

/** Node endpoint, RPC token, and network selection. */
class SettingsActivity : AppCompatActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_settings)

        val config = AppConfig(this)
        val nodeUrl = findViewById<EditText>(R.id.nodeUrl)
        val rpcToken = findViewById<EditText>(R.id.rpcToken)
        val spinner = findViewById<Spinner>(R.id.networkSpinner)
        val status = findViewById<TextView>(R.id.settingsStatus)

        nodeUrl.setText(config.nodeUrl)
        rpcToken.setText(config.rpcToken)
        spinner.adapter = ArrayAdapter(
            this,
            android.R.layout.simple_spinner_dropdown_item,
            PhantomXNetwork.entries.map { it.displayName }
        )
        spinner.setSelection(PhantomXNetwork.entries.indexOf(config.network))

        findViewById<Button>(R.id.saveButton).setOnClickListener {
            val url = nodeUrl.text.toString().trim()
            if (!url.startsWith("http://") && !url.startsWith("https://")) {
                nodeUrl.error = getString(R.string.settings_invalid_url)
                return@setOnClickListener
            }
            config.nodeUrl = url
            config.rpcToken = rpcToken.text.toString()
            config.network = PhantomXNetwork.entries[spinner.selectedItemPosition]
            status.text = getString(R.string.settings_saved)
        }
    }
}
