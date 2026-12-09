package org.phantomx.wallet.ui

import android.view.LayoutInflater
import android.view.View
import android.view.ViewGroup
import android.widget.TextView
import androidx.recyclerview.widget.RecyclerView
import org.phantomx.wallet.R
import org.phantomx.wallet.data.HistoryEntry
import org.phantomx.wallet.data.formatPhx

class HistoryAdapter : RecyclerView.Adapter<HistoryAdapter.ViewHolder>() {
    private var entries: List<HistoryEntry> = emptyList()

    fun submit(list: List<HistoryEntry>) {
        entries = list
        notifyDataSetChanged()
    }

    override fun onCreateViewHolder(parent: ViewGroup, viewType: Int): ViewHolder {
        val view = LayoutInflater.from(parent.context).inflate(R.layout.item_history, parent, false)
        return ViewHolder(view)
    }

    override fun getItemCount(): Int = entries.size

    override fun onBindViewHolder(holder: ViewHolder, position: Int) {
        val entry = entries[position]
        val context = holder.itemView.context
        holder.typeText.text = context.getString(
            if (entry.spent) R.string.history_sent else R.string.history_received
        )
        val sign = if (entry.spent) "-" else "+"
        holder.amountText.text = "$sign${formatPhx(entry.amountAtoms)} PHX"
        val status = when {
            entry.inMempool -> context.getString(R.string.history_pending)
            else -> context.getString(R.string.history_confirmed, entry.confirmations)
        }
        holder.metaText.text = context.getString(
            R.string.history_meta,
            status,
            entry.txid.take(16)
        )
    }

    class ViewHolder(view: View) : RecyclerView.ViewHolder(view) {
        val typeText: TextView = view.findViewById(R.id.typeText)
        val amountText: TextView = view.findViewById(R.id.amountText)
        val metaText: TextView = view.findViewById(R.id.metaText)
    }
}
