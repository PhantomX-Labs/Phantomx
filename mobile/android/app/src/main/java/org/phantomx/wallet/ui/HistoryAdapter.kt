package org.phantomx.wallet.ui

import android.content.res.ColorStateList
import android.view.LayoutInflater
import android.view.View
import android.view.ViewGroup
import android.widget.ImageView
import android.widget.TextView
import androidx.core.content.ContextCompat
import androidx.recyclerview.widget.RecyclerView
import org.phantomx.wallet.R
import org.phantomx.wallet.data.HistoryEntry
import org.phantomx.wallet.data.formatPhx

/** Binds one history row; shared by the History list and the Overview preview. */
object HistoryRowBinder {
    fun bind(view: View, entry: HistoryEntry) {
        val context = view.context
        val type = view.findViewById<TextView>(R.id.typeText)
        val amount = view.findViewById<TextView>(R.id.amountText)
        val meta = view.findViewById<TextView>(R.id.metaText)
        val status = view.findViewById<TextView>(R.id.statusText)
        val icon = view.findViewById<ImageView>(R.id.dirIcon)

        type.text = context.getString(if (entry.spent) R.string.history_sent else R.string.history_received)
        icon.setImageResource(if (entry.spent) R.drawable.ic_tx_sent else R.drawable.ic_tx_received)
        icon.imageTintList = ColorStateList.valueOf(
            ContextCompat.getColor(
                context,
                if (entry.spent) R.color.phx_accent_hover else R.color.phx_success
            )
        )
        val sign = if (entry.spent) "-" else "+"
        amount.text = "$sign${formatPhx(entry.amountAtoms)} PHX"
        amount.setTextColor(
            ContextCompat.getColor(
                context,
                if (entry.spent) R.color.phx_text else R.color.phx_success
            )
        )
        meta.text = "${entry.txid.take(16)}…"
        status.text = if (entry.inMempool) {
            context.getString(R.string.history_pending)
        } else {
            context.getString(R.string.history_confirmed, entry.confirmations)
        }
    }
}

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
        HistoryRowBinder.bind(holder.itemView, entries[position])
    }

    class ViewHolder(view: View) : RecyclerView.ViewHolder(view)
}
