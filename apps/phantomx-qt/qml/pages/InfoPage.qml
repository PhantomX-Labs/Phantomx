import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import PhantomXWallet 1.0
import "../components"

Item {
    id: page

    property int activeTab: 0
    property var peerRows: []
    property string peerError: ""
    property bool peerLoading: false
    property double lastPeerRefreshMs: 0

    function verifierStatusText() { return qsTr("Not available") }
    function verifierActive() { return false }
    function poiRowValue(section, key) { return qsTr("Not available") }
    function refreshPeers() {
        peerLoading = true
        peerError = ""
        try {
            if (typeof bridge !== "undefined" && bridge && bridge.refreshPeers) bridge.refreshPeers()
            if (typeof walletBridge !== "undefined" && walletBridge && walletBridge.refreshPeers) walletBridge.refreshPeers()
        } catch (e) { peerError = String(e) }
        peerLoading = false
        lastPeerRefreshMs = Date.now()
    }


    // RPC console state
    property var consoleLines: []
    property bool rpcBusy: false
    property int rpcHistoryIndex: -1
    property var rpcHistory: []
    property var rpcSuggestions: []
    property int rpcSuggestionIndex: -1
    property bool rpcSuggestionsVisible: false

    readonly property var rpcCatalog: [
        { name: "help", category: "General", description: "Display available commands and usage help.", params: [], example: "help" },

        { name: "getnodeinfo", category: "General", description: "Display general node information.", params: [], example: "getnodeinfo" },
        { name: "getnetworkinfo", category: "Network", description: "Display network/P2P information.", params: [], example: "getnetworkinfo" },
        { name: "getblockchaininfo", category: "Blockchain", description: "Display blockchain state and sync information.", params: [], example: "getblockchaininfo" },
        { name: "getconnectioncount", category: "Network", description: "Return number of connected peers.", params: [], example: "getconnectioncount" },
        { name: "getpeerinfo", category: "Network", description: "Display connected peer information.", params: [], example: "getpeerinfo" },
        { name: "addnode", category: "Network", description: "Add or manage a node connection target.", params: [{name:"node", desc:"Node address (host:port)"}, {name:"command", desc:"Action, e.g. add/remove/onetry"}], example: "addnode node=127.0.0.1:19750 command=onetry" },
        { name: "disconnectnode", category: "Network", description: "Disconnect a connected peer.", params: [{name:"address", desc:"Peer address/target"}], example: "disconnectnode address=127.0.0.1:19750" },

        { name: "getblockcount", category: "Blockchain", description: "Get current block height.", params: [], example: "getblockcount" },
        { name: "getbestblockhash", category: "Blockchain", description: "Get best (tip) block hash.", params: [], example: "getbestblockhash" },
        { name: "getblockhash", category: "Blockchain", description: "Get block hash by height.", params: [{name:"height", desc:"Block height"}], example: "getblockhash height=1" },
        { name: "getblock", category: "Blockchain", description: "Get block information by hash.", params: [{name:"hash", desc:"Block hash"}], example: "getblock hash=<blockhash>" },
        { name: "getblockreward", category: "Blockchain", description: "Get reward information for a block.", params: [{name:"hash", desc:"Block hash (or as supported)"}], example: "getblockreward hash=<blockhash>" },
        { name: "getchaintips", category: "Blockchain", description: "Display known chain tips.", params: [], example: "getchaintips" },
        { name: "getcheckpointstatus", category: "Blockchain", description: "Display checkpoint/resync status.", params: [], example: "getcheckpointstatus" },
        { name: "getmempoolinfo", category: "Blockchain", description: "Display mempool information.", params: [], example: "getmempoolinfo" },
        { name: "getrawmempool", category: "Blockchain", description: "List transactions in mempool.", params: [], example: "getrawmempool" },
        { name: "getrawtransaction", category: "Blockchain", description: "Get raw transaction data.", params: [{name:"txid", desc:"Transaction ID"}], example: "getrawtransaction txid=<txid>" },
        { name: "gettransaction", category: "Blockchain", description: "Get transaction details.", params: [{name:"txid", desc:"Transaction ID"}], example: "gettransaction txid=<txid>" },
        { name: "gettxout", category: "Blockchain", description: "Get UTXO/output information.", params: [{name:"txid", desc:"Transaction ID"}, {name:"vout", desc:"Output index"}], example: "gettxout txid=<txid> vout=0" },
        { name: "sendrawtransaction", category: "Blockchain", description: "Broadcast a raw transaction.", params: [{name:"hex", desc:"Raw transaction hex"}], example: "sendrawtransaction hex=<rawtxhex>" },
        { name: "submitblock", category: "Blockchain", description: "Submit a block to the node.", params: [{name:"block", desc:"Block payload/hex (as supported)"}], example: "submitblock block=<hex>" },
        { name: "verifycheckpoints", category: "Blockchain", description: "Verify configured checkpoints.", params: [], example: "verifycheckpoints" },

        { name: "getnewaddress", category: "Wallet", description: "Create or return a wallet address.", params: [{name:"label", desc:"Optional label"}], example: "getnewaddress label=main" },
        { name: "getbalance", category: "Wallet", description: "Display wallet balance (RPC context).", params: [], example: "getbalance" },
        { name: "getutxos", category: "Wallet", description: "List UTXOs for a public key.", params: [{name:"public_key_hex", desc:"Wallet public key hex"}], example: "getutxos public_key_hex=<pubkeyhex>" },
        { name: "listtransactions", category: "Wallet", description: "List wallet transactions (RPC context).", params: [], example: "listtransactions" },
        { name: "sendtoaddress", category: "Wallet", description: "Send funds to an address.", params: [{name:"address", desc:"Destination address"}, {name:"amount", desc:"Amount"}], example: "sendtoaddress address=<tphx...> amount=1.0" },
        { name: "sendmany", category: "Wallet", description: "Send funds to multiple recipients.", params: [], example: "sendmany" },
        { name: "backupwallet", category: "Wallet", description: "Backup wallet data (RPC context).", params: [{name:"destination", desc:"Backup destination"}], example: "backupwallet destination=/path/to/backup" },

        { name: "getmininginfo", category: "Mining/PoI", description: "Display mining-related node information.", params: [], example: "getmininginfo" },
        { name: "getblocktemplate", category: "Mining/PoI", description: "Get block template for mining.", params: [], example: "getblocktemplate" },
        { name: "getpoiinfo", category: "Mining/PoI", description: "Display PoI status and metrics.", params: [], example: "getpoiinfo" },
        { name: "getpoiscore", category: "Mining/PoI", description: "Display PoI score information.", params: [], example: "getpoiscore" },
        { name: "startpoi", category: "Mining/PoI", description: "Start PoI participation.", params: [], example: "startpoi" },
        { name: "stoppoi", category: "Mining/PoI", description: "Stop PoI participation.", params: [], example: "stoppoi" },
        { name: "poi_heartbeat", category: "Mining/PoI", description: "Send PoI heartbeat (node RPC).", params: [], example: "poi_heartbeat" },
        { name: "poicapacitysubmit", category: "Mining/PoI", description: "Submit PoI capacity declaration/proof data.", params: [], example: "poicapacitysubmit" },
        { name: "submitpoievidence", category: "Mining/PoI", description: "Submit PoI evidence payload.", params: [], example: "submitpoievidence" },
        { name: "getpoiblockbinding", category: "Mining/PoI", description: "Get PoI block binding information.", params: [{name:"height", desc:"Block height"}], example: "getpoiblockbinding height=1" },

        { name: "getverifierinfo", category: "Verifier", description: "Display verifier information.", params: [], example: "getverifierinfo" },
        { name: "verifier_list", category: "Verifier", description: "List registered verifiers.", params: [], example: "verifier_list" },
        { name: "verifier_register", category: "Verifier", description: "Register verifier (authorized).", params: [], example: "verifier_register" },
        { name: "verifier_set_status", category: "Verifier", description: "Set verifier status (authorized).", params: [], example: "verifier_set_status" },
        { name: "verifier_heartbeat", category: "Verifier", description: "Send verifier heartbeat.", params: [], example: "verifier_heartbeat" },
        { name: "registerverifier", category: "Verifier", description: "Register verifier identity (RPC).", params: [], example: "registerverifier" },

        { name: "getpoolinfo", category: "Pool", description: "Display pool information.", params: [], example: "getpoolinfo" },
        { name: "getpoolworkers", category: "Pool", description: "Display pool workers.", params: [], example: "getpoolworkers" },
        { name: "getpoolrewards", category: "Pool", description: "Display pool rewards.", params: [], example: "getpoolrewards" },
        { name: "pool_getdashboard", category: "Pool", description: "Get pool dashboard status.", params: [], example: "pool_getdashboard" },
        { name: "pool_getworker", category: "Pool", description: "Get pool worker status.", params: [{name:"worker_id", desc:"Worker ID"}], example: "pool_getworker worker_id=<id>" },

        { name: "getconsensusinfo", category: "Consensus/Finality", description: "Display consensus information.", params: [], example: "getconsensusinfo" },
        { name: "getfinalityinfo", category: "Finality", description: "Display finality status.", params: [], example: "getfinalityinfo" },
        { name: "getepochrewards", category: "Consensus/Finality", description: "Display epoch reward information.", params: [], example: "getepochrewards" },
        { name: "getrewardinfo", category: "Consensus/Finality", description: "Display reward information.", params: [], example: "getrewardinfo" },
        { name: "getvalidatorinfo", category: "Consensus/Finality", description: "Display validator/BFT info.", params: [], example: "getvalidatorinfo" },
        { name: "bft_status", category: "Consensus/Finality", description: "Display BFT engine status.", params: [], example: "bft_status" },

        { name: "getantisibylstatus", category: "Anti-Sybil", description: "Display anti-sybil status.", params: [], example: "getantisibylstatus" },
        { name: "getantisybilrecords", category: "Anti-Sybil", description: "List anti-sybil records.", params: [], example: "getantisybilrecords" }
    ]

    function normalizeCmdName(s) {
        return (s || "").trim().toLowerCase()
    }

    function catalogEntry(name) {
        var n = normalizeCmdName(name)
        for (var i = 0; i < rpcCatalog.length; i++) {
            if (rpcCatalog[i].name === n) return rpcCatalog[i]
        }
        return null
    }

    function allCatalogNames() {
        var out = []
        for (var i = 0; i < rpcCatalog.length; i++) out.push(rpcCatalog[i].name)
        return out
    }

    function commandSuggestions(prefix) {
        var p = normalizeCmdName(prefix)
        if (p.length === 0) return []
        var starts = []
        var contains = []
        for (var i = 0; i < rpcCatalog.length; i++) {
            var n = rpcCatalog[i].name
            if (n.indexOf(p) === 0) starts.push(rpcCatalog[i])
            else if (n.indexOf(p) !== -1) contains.push(rpcCatalog[i])
        }
        return starts.concat(contains).slice(0, 12)
    }

    function updateRpcSuggestions() {
        var text = rpcInput.text || ""
        var trimmed = text.trimLeft()
        // Only suggest for the first token (method name), and only when user hasn't started params.
        var hasSpace = trimmed.indexOf(" ") !== -1 || trimmed.indexOf("\t") !== -1
        if (hasSpace) {
            rpcSuggestions = []
            rpcSuggestionsVisible = false
            rpcSuggestionIndex = -1
            return
        }
        var token = trimmed.trim()
        if (token.length === 0) {
            rpcSuggestions = []
            rpcSuggestionsVisible = false
            rpcSuggestionIndex = -1
            return
        }
        var sugg = commandSuggestions(token)
        // Hide if it's an exact single match and same text.
        if (sugg.length === 1 && sugg[0].name === normalizeCmdName(token)) {
            rpcSuggestions = sugg
            rpcSuggestionsVisible = false
            rpcSuggestionIndex = 0
            return
        }
        rpcSuggestions = sugg
        rpcSuggestionsVisible = sugg.length > 0
        rpcSuggestionIndex = sugg.length > 0 ? 0 : -1
    }

    function applySuggestion(name) {
        rpcInput.text = name + " "
        rpcSuggestionsVisible = false
        rpcSuggestionIndex = -1
        rpcInput.forceActiveFocus()
        updateRpcSuggestions()
    }

    function levenshtein(a, b) {
        a = normalizeCmdName(a); b = normalizeCmdName(b)
        if (a === b) return 0
        if (!a.length) return b.length
        if (!b.length) return a.length
        var dp = []
        for (var i = 0; i <= b.length; i++) dp[i] = i
        for (var i = 1; i <= a.length; i++) {
            var prev = dp[0]
            dp[0] = i
            for (var j = 1; j <= b.length; j++) {
                var tmp = dp[j]
                dp[j] = Math.min(dp[j] + 1, dp[j - 1] + 1, prev + (a[i - 1] === b[j - 1] ? 0 : 1))
                prev = tmp
            }
        }
        return dp[b.length]
    }

    function similarCommands(name) {
        var n = normalizeCmdName(name)
        var scored = []
        for (var i = 0; i < rpcCatalog.length; i++) {
            var cand = rpcCatalog[i].name
            var score = levenshtein(n, cand)
            if (cand.indexOf(n) === 0 || n.indexOf(cand) === 0) score = Math.min(score, 1)
            if (cand.indexOf(n) !== -1 || n.indexOf(cand) !== -1) score = Math.min(score, 2)
            scored.push({ name: cand, score: score })
        }
        scored.sort(function(a,b){ return a.score - b.score || a.name.localeCompare(b.name) })
        var out = []
        for (var i = 0; i < scored.length && out.length < 5; i++) {
            if (scored[i].score <= Math.max(3, Math.floor(n.length / 2))) out.push(scored[i].name)
        }
        if (out.length === 0) {
            var sug = commandSuggestions(n)
            for (var i = 0; i < sug.length && out.length < 5; i++) out.push(sug[i].name)
        }
        return out
    }

    function printHelpAll() {
        var groups = {}
        var order = []
        for (var i = 0; i < rpcCatalog.length; i++) {
            var e = rpcCatalog[i]
            if (!groups[e.category]) { groups[e.category] = []; order.push(e.category) }
            groups[e.category].push(e)
        }
        appendConsole("AVAILABLE RPC COMMANDS", "ok")
        appendConsole("", "normal")
        for (var gi = 0; gi < order.length; gi++) {
            var cat = order[gi]
            appendConsole(cat.toUpperCase() + ":", "cmd")
            var items = groups[cat]
            for (var j = 0; j < items.length; j++) {
                var it = items[j]
                var pad = it.name + "                    "
                pad = pad.substring(0, 28)
                appendConsole("  " + pad + "- " + it.description, "normal")
            }
            appendConsole("", "normal")
        }
        appendConsole("Type '<command> help' or 'help <command>' to see usage details.", "muted")
        appendConsole("Only commands from the known node RPC interface are listed.", "muted")
    }

    function printCommandHelp(name) {
        var e = catalogEntry(name)
        if (!e) {
            appendConsole("Error: Unknown command '" + name + "'.", "error")
            var did = similarCommands(name)
            if (did.length > 0) {
                appendConsole("", "normal")
                appendConsole("Did you mean:", "muted")
                for (var i = 0; i < did.length; i++) appendConsole("  " + did[i], "ok")
            }
            appendConsole("", "normal")
            appendConsole("Type 'help' to see all available commands.", "muted")
            return
        }
        appendConsole("COMMAND: " + e.name, "ok")
        appendConsole("", "normal")
        appendConsole("Description:", "cmd")
        appendConsole("  " + e.description, "normal")
        appendConsole("", "normal")
        appendConsole("Usage:", "cmd")
        if (!e.params || e.params.length === 0) {
            appendConsole("  " + e.name, "normal")
        } else {
            var usage = "  " + e.name
            for (var i = 0; i < e.params.length; i++) usage += " <" + e.params[i].name + ">"
            appendConsole(usage, "normal")
        }
        appendConsole("", "normal")
        appendConsole("Parameters:", "cmd")
        if (!e.params || e.params.length === 0) {
            appendConsole("  None", "normal")
        } else {
            for (var i = 0; i < e.params.length; i++) {
                appendConsole("  " + e.params[i].name + " - " + e.params[i].desc, "normal")
            }
        }
        if (e.example) {
            appendConsole("", "normal")
            appendConsole("Example:", "cmd")
            appendConsole("  " + e.example, "normal")
        }
    }

    function isHelpRequest(cmd, rest) {
        var c = normalizeCmdName(cmd)
        var r = (rest || "").trim().toLowerCase()
        if (c === "help") return true
        if (r === "help" || r === "--help" || r === "-h" || r === "?") return true
        return false
    }

    function handleLocalHelp(cmd, rest) {
        var c = normalizeCmdName(cmd)
        var r = (rest || "").trim()
        if (c === "help") {
            if (r.length === 0) { printHelpAll(); return true }
            printCommandHelp(r.split(/\s+/)[0])
            return true
        }
        if (r.toLowerCase() === "help" || r === "--help" || r === "-h" || r === "?") {
            printCommandHelp(c)
            return true
        }
        return false
    }

    function appendConsole(line, tone) {
        var next = consoleLines.slice(-399)
        next.push({ text: String(line), tone: tone || "normal" })
        consoleLines = next
        Qt.callLater(function() {
            consoleFlick.contentY = Math.max(0, consoleFlick.contentHeight - consoleFlick.height)
        })
    }

    function runRpcCommand() {
        var cmd = (rpcInput.text || "").trim()
        if (cmd.length === 0 || rpcBusy || !walletBridge) return
        rpcBusy = true
        appendConsole("> " + cmd, "cmd")
        var nextHistory = rpcHistory.slice(0)
        nextHistory.push(cmd)
        rpcHistory = nextHistory
        rpcHistoryIndex = rpcHistory.length
        rpcInput.text = ""
        rpcSuggestions = []
        rpcSuggestionsVisible = false
        rpcSuggestionIndex = -1

        var firstSpace = cmd.search(/\s/)
        var method = firstSpace === -1 ? cmd : cmd.substring(0, firstSpace)
        var rest = firstSpace === -1 ? "" : cmd.substring(firstSpace).trim()

        // Local help handling (UI-level; does not change RPC backend).
        if (handleLocalHelp(method, rest)) {
            rpcBusy = false
            Qt.callLater(function() { rpcInput.forceActiveFocus() })
            return
        }

        // Friendly local unknown-command hint before sending to RPC.
        var known = catalogEntry(method) !== null
        if (!known) {
            // Still try RPC in case node supports a command not in local catalog.
            // We'll enhance error after response.
        }

        try {
            var res = walletBridge.executeRpcCommand(cmd)
            if (res && res.ok) {
                appendConsole(res.text || "(empty result)", "ok")
            } else {
                var err = (res && (res.error || res.text)) ? (res.error || res.text) : "Unknown error"
                var errText = String(err)
                var lower = errText.toLowerCase()
                var methodName = normalizeCmdName(method)
                var isMethodMissing = lower.indexOf("method not found") !== -1 || lower.indexOf("unknown method") !== -1 || lower.indexOf("method_not_found") !== -1
                var isParamError = lower.indexOf("missing param") !== -1 || lower.indexOf("invalid params") !== -1 || lower.indexOf("invalid param") !== -1 || lower.indexOf("missing required") !== -1

                if (isMethodMissing) {
                    appendConsole("Error: Unknown command '" + methodName + "'.", "error")
                    var did = similarCommands(methodName)
                    if (did.length > 0) {
                        appendConsole("", "normal")
                        appendConsole("Did you mean:", "muted")
                        for (var i = 0; i < did.length; i++) appendConsole("  " + did[i], "ok")
                    }
                    appendConsole("", "normal")
                    appendConsole("Type 'help' to see all available commands.", "muted")
                } else if (isParamError) {
                    appendConsole("Error: " + errText, "error")
                    var entry = catalogEntry(methodName)
                    if (entry) {
                        appendConsole("", "normal")
                        appendConsole("Usage:", "cmd")
                        if (!entry.params || entry.params.length === 0) {
                            appendConsole("  " + entry.name, "normal")
                        } else {
                            var usage = "  " + entry.name
                            for (var i = 0; i < entry.params.length; i++) usage += " <" + entry.params[i].name + ">"
                            appendConsole(usage, "normal")
                        }
                        appendConsole("", "normal")
                        appendConsole("Description:", "cmd")
                        appendConsole("  " + entry.description, "normal")
                        if (entry.example) {
                            appendConsole("", "normal")
                            appendConsole("Example:", "cmd")
                            appendConsole("  " + entry.example, "normal")
                        }
                    } else {
                        appendConsole("Type 'help' to see available commands.", "muted")
                    }
                } else {
                    appendConsole("error: " + errText, "error")
                }
            }
        } catch (e) {
            appendConsole("error: " + String(e), "error")
        }
        rpcBusy = false
        Qt.callLater(function() { rpcInput.forceActiveFocus() })
    }
    readonly property bool online: walletBridge ? walletBridge.online : false
    readonly property bool usingLocalData: walletBridge ? walletBridge.usingLocalData : false
    readonly property string nodeRpc: walletBridge ? (walletBridge.nodeRpc || "") : ""
    readonly property string nodeHost: endpointHost(nodeRpc)
    readonly property string nodePort: endpointPort(nodeRpc)

    Component.onCompleted: refreshPeers()

    Timer {
        interval: 5000
        running: page.visible && page.activeTab === 0
        repeat: true
        triggeredOnStart: true
        onTriggered: page.refreshPeers()
    }

    Connections {
        target: walletBridge
        function onStateChanged() {
            if (page.visible && page.activeTab === 0) page.refreshPeers()
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.leftMargin: Theme.pageMargin
        anchors.rightMargin: Theme.pageMargin
        anchors.topMargin: Theme.pageMargin
        anchors.bottomMargin: Theme.pageMargin
        spacing: Theme.spacing12

        // Internal tab bar
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacing8

            Repeater {
                model: [
                    { label: qsTr("Node Connector"), idx: 0 },
                    { label: qsTr("RPC CLI"), idx: 1 },
                    { label: qsTr("Verifier"), idx: 2 }
                ]
                delegate: Rectangle {
                    Layout.preferredHeight: 34
                    Layout.preferredWidth: tabLabel.implicitWidth + 28
                    radius: Theme.radiusSmall
                    color: page.activeTab === modelData.idx ? Theme.withAlpha(Theme.accent, 0.18) : (tabMouse.containsMouse ? Theme.surfaceRaised : Theme.surface)
                    border.width: Theme.borderWidth
                    border.color: page.activeTab === modelData.idx ? Theme.accent : Theme.border

                    Text {
                        id: tabLabel
                        anchors.centerIn: parent
                        text: modelData.label
                        color: page.activeTab === modelData.idx ? "#FFFFFF" : Theme.textMuted
                        font.pixelSize: Theme.fontBody
                        font.weight: page.activeTab === modelData.idx ? Theme.weightDemi : Theme.weightNormal
                    }

                    MouseArea {
                        id: tabMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: page.activeTab = modelData.idx
                    }
                }
            }

            Item { Layout.fillWidth: true }

            Text {
                visible: page.activeTab === 0
                text: page.lastPeerRefreshMs > 0 ? qsTr("Updated %1").arg(fmtAgeMs(page.lastPeerRefreshMs)) : ""
                color: Theme.textSubtle
                font.pixelSize: Theme.fontCaption
            }
        }

        Rectangle { Layout.fillWidth: true; height: Theme.borderWidth; color: Theme.dividerColor }

        // ==================== NODE CONNECTOR TAB ====================
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: page.activeTab === 0

            ColumnLayout {
                anchors.fill: parent
                spacing: Theme.spacing12

                AppCard {
                    Layout.fillWidth: true
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 0
                        StatusRow {
                            label: qsTr("Connection status")
                            value: page.online ? qsTr("Connected") : (page.usingLocalData ? qsTr("Offline (local data available)") : qsTr("Disconnected"))
                            badge: page.online ? qsTr("Online") : (page.usingLocalData ? qsTr("Local Data") : qsTr("Offline"))
                            badgeTone: page.online ? "success" : (page.usingLocalData ? "warning" : "error")
                        }
                        StatusRow {
                            label: qsTr("Connected node (RPC endpoint)")
                            value: page.nodeRpc.length > 0 ? page.nodeRpc : "—"
                        }
                        StatusRow {
                            label: qsTr("Node IP / host")
                            value: page.nodeHost
                        }
                        StatusRow {
                            label: qsTr("Current block height (local node)")
                            value: walletBridge ? walletBridge.heightDisplay : "—"
                        }
                        StatusRow {
                            label: qsTr("Connected peers")
                            value: walletBridge ? walletBridge.peersDisplay : "—"
                        }
                        StatusRow {
                            label: qsTr("Sync status")
                            value: walletBridge ? (walletBridge.syncText || "—") : "—"
                            badge: walletBridge && walletBridge.syncing ? qsTr("Syncing") : (page.online ? qsTr("Live") : "—")
                            badgeTone: walletBridge && walletBridge.syncing ? "warning" : (page.online ? "success" : "muted")
                        }
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacing8
                    SectionHeader { Layout.fillWidth: true; text: qsTr("Connected Peers") }
                    AppButton {
                        text: qsTr("Refresh")
                        variant: "secondary"
                        size: "S"
                        enabled: !page.peerLoading
                        onClicked: page.refreshPeers()
                    }
                }

                AppCard {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    compact: true

                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        spacing: 0

                        // Table header
                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 30
                            color: "transparent"

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 4
                                anchors.rightMargin: 4
                                spacing: 8
                                Text { Layout.preferredWidth: 180; text: qsTr("Peer Address"); color: Theme.textMuted; font.pixelSize: Theme.fontCaption; font.weight: Theme.weightDemi; elide: Text.ElideRight }
                                Text { Layout.preferredWidth: 90; text: qsTr("Direction"); color: Theme.textMuted; font.pixelSize: Theme.fontCaption; font.weight: Theme.weightDemi; elide: Text.ElideRight }
                                Text { Layout.preferredWidth: 90; text: qsTr("Status"); color: Theme.textMuted; font.pixelSize: Theme.fontCaption; font.weight: Theme.weightDemi; elide: Text.ElideRight }
                                Text { Layout.preferredWidth: 70; text: qsTr("Peer ID"); color: Theme.textMuted; font.pixelSize: Theme.fontCaption; font.weight: Theme.weightDemi; elide: Text.ElideRight }
                                Text { Layout.preferredWidth: 110; text: qsTr("Local Height"); color: Theme.textMuted; font.pixelSize: Theme.fontCaption; font.weight: Theme.weightDemi; elide: Text.ElideRight }
                                Text { Layout.fillWidth: true; text: qsTr("Peer Height / Sync"); color: Theme.textMuted; font.pixelSize: Theme.fontCaption; font.weight: Theme.weightDemi; elide: Text.ElideRight }
                            }

                            Rectangle {
                                anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom
                                height: Theme.borderWidth; color: Theme.border
                            }
                        }

                        ListView {
                            id: peerList
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            Layout.minimumHeight: 120
                            clip: true
                            boundsBehavior: Flickable.StopAtBounds
                            reuseItems: true
                            model: page.peerRows
                            ScrollBar.vertical: StyledScrollBar { policy: ScrollBar.AsNeeded }

                            delegate: Rectangle {
                                width: peerList.width
                                height: 34
                                color: index % 2 === 0 ? "transparent" : Theme.withAlpha(Theme.surfaceRaised, 0.35)

                                property var row: modelData || {}

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 4
                                    anchors.rightMargin: 4
                                    spacing: 8

                                    Text {
                                        Layout.preferredWidth: 180
                                        text: ((row.host || "—") + (row.port ? (":" + row.port) : ""))
                                        color: Theme.text
                                        font.pixelSize: Theme.fontCaption
                                        font.family: Theme.fontMono
                                        elide: Text.ElideRight
                                    }
                                    Text {
                                        Layout.preferredWidth: 90
                                        text: row.inbound ? qsTr("Inbound") : qsTr("Outbound")
                                        color: Theme.textMuted
                                        font.pixelSize: Theme.fontCaption
                                        elide: Text.ElideRight
                                    }
                                    RowLayout {
                                        Layout.preferredWidth: 90
                                        spacing: 6
                                        Rectangle {
                                            width: 7; height: 7; radius: 4
                                            color: Number(row.state) === 1 ? Theme.success : (Number(row.state) === 0 ? Theme.warning : Theme.textSubtle)
                                        }
                                        Text {
                                            text: peerStateText(row.state)
                                            color: Number(row.state) === 1 ? Theme.success : Theme.textMuted
                                            font.pixelSize: Theme.fontCaption
                                            elide: Text.ElideRight
                                        }
                                    }
                                    Text {
                                        Layout.preferredWidth: 70
                                        text: (row.id !== undefined && row.id !== null) ? String(row.id) : "—"
                                        color: Theme.textMuted
                                        font.pixelSize: Theme.fontCaption
                                        elide: Text.ElideRight
                                    }
                                    Text {
                                        Layout.preferredWidth: 110
                                        text: walletBridge ? walletBridge.heightDisplay : "—"
                                        color: Theme.textMuted
                                        font.pixelSize: Theme.fontCaption
                                        elide: Text.ElideRight
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: (row.height !== undefined && row.height !== null && row.height !== "") ? String(row.height) : "—"
                                        color: Theme.textMuted
                                        font.pixelSize: Theme.fontCaption
                                        elide: Text.ElideRight
                                    }
                                }
                            }

                            Label {
                                anchors.centerIn: parent
                                visible: peerList.count === 0
                                text: !page.online ? qsTr("Node is offline. No live peer data available.") : qsTr("No connected peers.")
                                color: Theme.textSubtle
                                font.pixelSize: Theme.fontBody
                            }
                        }
                    }
                }
            }
        }

        // ==================== RPC CLI TAB ====================
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: page.activeTab === 1

            ColumnLayout {
                anchors.fill: parent
                spacing: Theme.spacing12

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacing8
                    Text {
                        Layout.fillWidth: true
                        text: qsTr("Execute node RPC commands through the existing wallet RPC connection. Credentials are not shown.")
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontCaption
                        wrapMode: Text.WordWrap
                    }
                    AppButton {
                        text: qsTr("Clear")
                        variant: "secondary"
                        size: "S"
                        onClicked: { page.consoleLines = [] }
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.minimumHeight: 220
                    radius: Theme.radiusSmall
                    color: "#0F1116"
                    border.width: Theme.borderWidth
                    border.color: Theme.borderStrong

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: 10
                        spacing: 8

                        SmoothFlickable {
                            id: consoleFlick
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            contentWidth: width
                            contentHeight: consoleCol.implicitHeight
                            ScrollBar.vertical: StyledScrollBar { policy: ScrollBar.AsNeeded }

                            Column {
                                id: consoleCol
                                width: consoleFlick.width
                                spacing: 4

                                Text {
                                    width: parent.width
                                    visible: page.consoleLines.length === 0
                                    text: "PhantomX RPC console\nType a method name, e.g. getblockchaininfo\nUse key=value params or JSON object, e.g. getblock hash=<hash>\nType 'help' to see available commands."
                                    color: "#7C8698"
                                    font.family: Theme.fontMono
                                    font.pixelSize: Theme.fontCaption
                                    wrapMode: Text.WrapAnywhere
                                }

                                Repeater {
                                    model: page.consoleLines
                                    delegate: Text {
                                        width: consoleCol.width
                                        text: modelData.text
                                        wrapMode: Text.WrapAnywhere
                                        font.family: Theme.fontMono
                                        font.pixelSize: Theme.fontCaption
                                        color: modelData.tone === "cmd" ? "#D7B7FF"
                                              : modelData.tone === "error" ? "#FF7B93"
                                              : modelData.tone === "ok" ? "#9BE3B6"
                                              : modelData.tone === "muted" ? "#8A93A5"
                                              : "#D6D9E0"
                                    }
                                }
                            }
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            height: Theme.borderWidth
                            color: "#2A3140"
                        }

                        // Suggestions
                        Rectangle {
                            Layout.fillWidth: true
                            visible: page.rpcSuggestionsVisible && page.rpcSuggestions.length > 0
                            implicitHeight: suggCol.implicitHeight + 8
                            radius: 4
                            color: "#151A24"
                            border.width: 1
                            border.color: "#33405A"

                            Column {
                                id: suggCol
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.margins: 4
                                spacing: 0

                                Text {
                                    x: 8
                                    height: 20
                                    verticalAlignment: Text.AlignVCenter
                                    text: qsTr("Available commands:")
                                    color: "#8A93A5"
                                    font.pixelSize: Theme.fontCaption
                                    font.family: Theme.fontMono
                                }

                                Repeater {
                                    model: page.rpcSuggestions
                                    delegate: Rectangle {
                                        width: suggCol.width
                                        height: 24
                                        radius: 3
                                        color: index === page.rpcSuggestionIndex ? Theme.withAlpha(Theme.accent, 0.22) : (suggMouse.containsMouse ? "#1D2432" : "transparent")

                                        RowLayout {
                                            anchors.fill: parent
                                            anchors.leftMargin: 8
                                            anchors.rightMargin: 8
                                            spacing: 10
                                            Text {
                                                Layout.preferredWidth: 220
                                                text: modelData.name
                                                color: index === page.rpcSuggestionIndex ? "#EBDDFF" : "#C9D2E3"
                                                font.family: Theme.fontMono
                                                font.pixelSize: Theme.fontCaption
                                                elide: Text.ElideRight
                                            }
                                            Text {
                                                Layout.fillWidth: true
                                                text: modelData.description || ""
                                                color: "#8A93A5"
                                                font.pixelSize: Theme.fontCaption
                                                elide: Text.ElideRight
                                            }
                                        }

                                        MouseArea {
                                            id: suggMouse
                                            anchors.fill: parent
                                            hoverEnabled: true
                                            onClicked: {
                                                page.rpcSuggestionIndex = index
                                                page.applySuggestion(modelData.name)
                                            }
                                        }
                                    }
                                }

                                Text {
                                    x: 8
                                    height: 18
                                    verticalAlignment: Text.AlignVCenter
                                    text: qsTr("Tab: complete  •  ↑/↓: navigate  •  Enter: execute")
                                    color: "#667085"
                                    font.pixelSize: 11
                                }
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8

                            Text {
                                text: "rpc>"
                                color: "#C69AFF"
                                font.family: Theme.fontMono
                                font.pixelSize: Theme.fontBody
                                font.weight: Theme.weightDemi
                            }

                            TextField {
                                id: rpcInput
                                Layout.fillWidth: true
                                Layout.preferredHeight: 34
                                placeholderText: qsTr("Enter RPC method (e.g. getblockchaininfo)")
                                color: "#F2F4F8"
                                placeholderTextColor: "#6F7A8D"
                                selectionColor: Theme.accent
                                selectedTextColor: "#FFFFFF"
                                font.family: Theme.fontMono
                                font.pixelSize: Theme.fontCaption
                                selectByMouse: true
                                enabled: !page.rpcBusy
                                background: Rectangle {
                                    radius: 4
                                    color: "#161A22"
                                    border.width: 1
                                    border.color: rpcInput.activeFocus ? Theme.accent : "#2A3140"
                                }
                                onTextChanged: page.updateRpcSuggestions()
                                Keys.onReturnPressed: {
                                    if (page.rpcSuggestionsVisible && page.rpcSuggestionIndex >= 0 && page.rpcSuggestionIndex < page.rpcSuggestions.length) {
                                        // If the typed text is exactly the selected suggestion with no args, execute it.
                                        var typed = rpcInput.text.trim().toLowerCase()
                                        var sel = page.rpcSuggestions[page.rpcSuggestionIndex].name
                                        if (typed === sel) { page.runRpcCommand(); return }
                                        // Otherwise complete it (don't execute).
                                        page.applySuggestion(sel)
                                        return
                                    }
                                    page.runRpcCommand()
                                }
                                Keys.onEnterPressed: {
                                    if (page.rpcSuggestionsVisible && page.rpcSuggestionIndex >= 0 && page.rpcSuggestionIndex < page.rpcSuggestions.length) {
                                        var typed = rpcInput.text.trim().toLowerCase()
                                        var sel = page.rpcSuggestions[page.rpcSuggestionIndex].name
                                        if (typed === sel) { page.runRpcCommand(); return }
                                        page.applySuggestion(sel)
                                        return
                                    }
                                    page.runRpcCommand()
                                }
                                Keys.onTabPressed: {
                                    if (page.rpcSuggestions.length > 0) {
                                        var idx = page.rpcSuggestionIndex >= 0 ? page.rpcSuggestionIndex : 0
                                        if (idx < page.rpcSuggestions.length) page.applySuggestion(page.rpcSuggestions[idx].name)
                                    }
                                }
                                Keys.onUpPressed: {
                                    if (page.rpcSuggestionsVisible && page.rpcSuggestions.length > 0) {
                                        page.rpcSuggestionIndex = Math.max(0, page.rpcSuggestionIndex - 1)
                                        return
                                    }
                                    if (page.rpcHistory.length === 0) return
                                    page.rpcHistoryIndex = Math.max(0, page.rpcHistoryIndex - 1)
                                    rpcInput.text = page.rpcHistory[page.rpcHistoryIndex] || ""
                                }
                                Keys.onDownPressed: {
                                    if (page.rpcSuggestionsVisible && page.rpcSuggestions.length > 0) {
                                        page.rpcSuggestionIndex = Math.min(page.rpcSuggestions.length - 1, page.rpcSuggestionIndex + 1)
                                        return
                                    }
                                    if (page.rpcHistory.length === 0) return
                                    page.rpcHistoryIndex = Math.min(page.rpcHistory.length, page.rpcHistoryIndex + 1)
                                    rpcInput.text = page.rpcHistoryIndex < page.rpcHistory.length ? (page.rpcHistory[page.rpcHistoryIndex] || "") : ""
                                }
                                Keys.onEscapePressed: {
                                    page.rpcSuggestionsVisible = false
                                }
                            }

                            AppButton {
                                text: page.rpcBusy ? qsTr("Running...") : qsTr("Execute")
                                variant: "primary"
                                size: "S"
                                enabled: !page.rpcBusy && rpcInput.text.trim().length > 0
                                onClicked: page.runRpcCommand()
                            }
                        }
                    }
                }
            }
        }

        // ==================== VERIFIER TAB ====================
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: page.activeTab === 2

            SmoothFlickable {
                anchors.fill: parent
                contentWidth: width
                contentHeight: verifierCol.implicitHeight
                ScrollBar.vertical: StyledScrollBar { policy: ScrollBar.AsNeeded }

                ColumnLayout {
                    id: verifierCol
                    width: parent.width
                    spacing: Theme.spacing12

                    AppCard {
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Theme.spacing12

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: Theme.spacing12

                                Rectangle {
                                    width: 10; height: 10; radius: 5
                                    color: verifierActive() ? Theme.success : Theme.textSubtle
                                }
                                Text {
                                    text: verifierStatusText()
                                    color: verifierActive() ? Theme.success : Theme.textMuted
                                    font.pixelSize: 18
                                    font.weight: Theme.weightDemi
                                }
                                AppBadge {
                                    text: verifierActive() ? qsTr("Active") : qsTr("Inactive")
                                    tone: verifierActive() ? "success" : "muted"
                                }
                                Item { Layout.fillWidth: true }
                            }

                            Text {
                                Layout.fillWidth: true
                                text: qsTr("Status is based on live node/PoI data exposed by the current RPC status.")
                                color: Theme.textSubtle
                                font.pixelSize: Theme.fontCaption
                                wrapMode: Text.WordWrap
                            }
                        }
                    }

                    SectionHeader { text: qsTr("Verifier Details") }

                    AppCard {
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 0

                            StatusRow {
                                label: qsTr("Verifier status")
                                value: verifierStatusText()
                                badge: verifierActive() ? qsTr("Active") : qsTr("Inactive")
                                badgeTone: verifierActive() ? "success" : "muted"
                            }
                            StatusRow {
                                label: qsTr("Verifiers online")
                                value: poiRowValue("Verifier", "Verifiers Online")
                            }
                            StatusRow {
                                label: qsTr("Verifiers total")
                                value: poiRowValue("Verifier", "Verifiers Total")
                            }
                            StatusRow {
                                label: qsTr("Finality status")
                                value: poiRowValue("Verifier", "Finality Status")
                            }
                            StatusRow {
                                label: qsTr("Finalized height")
                                value: poiRowValue("Verifier", "Finalized Height")
                            }
                            StatusRow {
                                label: qsTr("Finality quorum")
                                value: poiRowValue("Verifier", "Finality Quorum")
                            }
                        }
                    }

                    SectionHeader { text: qsTr("Verification / Aggregation Activity") }

                    AppCard {
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 0

                            StatusRow {
                                label: qsTr("Aggregator verified")
                                value: poiRowValue("Aggregator", "Verified")
                            }
                            StatusRow {
                                label: qsTr("Aggregator certificate hash")
                                value: poiRowValue("Aggregator", "Certificate Hash")
                            }
                            StatusRow {
                                label: qsTr("BFT finalized")
                                value: poiRowValue("BFT", "Finalized")
                            }
                            StatusRow {
                                label: qsTr("BFT finalized height")
                                value: poiRowValue("BFT", "Finalized Height")
                            }
                            StatusRow {
                                label: qsTr("BFT finalized hash")
                                value: poiRowValue("BFT", "Finalized Hash")
                            }
                            StatusRow {
                                label: qsTr("PoI RPC status")
                                value: poiRowValue("Connection", "PoI RPC")
                            }
                        }
                    }

                    Item { Layout.preferredHeight: Theme.spacing8 }
                }
            }
        }
    }
}
