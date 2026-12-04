import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import PhantomXWallet 1.0
import "shell"
import "pages"

ApplicationWindow {
    id: window
    visible: false
    width: 1100
    height: 800
    minimumWidth: 940
    minimumHeight: 700
    title: "PhantomX Wallet"
    color: Theme.bg
    font.family: Theme.fontFamily

    property int currentPage: 0
    property var navItems: [
        { label: qsTr("Overview"), icon: "overview", component: overviewComp },
        { label: qsTr("Send"), icon: "send", component: sendComp },
        { label: qsTr("Receive"), icon: "receive", component: receiveComp },
        { label: qsTr("Transactions"), icon: "transactions", component: transactionsComp },
        { label: qsTr("PoI"), icon: "poi", tooltip: qsTr("Proof of Internet"), component: poiComp },
        { label: qsTr("Info"), icon: "info", component: infoComp },
        { label: qsTr("Settings"), icon: "settings", component: settingsComp }
    ]

    RowLayout {
        anchors.fill: parent
        spacing: 0

        Sidebar {
            Layout.preferredWidth: Theme.sidebarWidth
            Layout.fillHeight: true
            currentIndex: window.currentPage
            navModel: window.navItems
            onNavigate: function(index) { window.currentPage = index }
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            TopBar {
                Layout.fillWidth: true
                Layout.preferredHeight: Theme.titleBarHeight
                pageTitle: window.navItems[window.currentPage].label
                online: walletBridge ? walletBridge.online : false
                usingLocalData: walletBridge ? walletBridge.usingLocalData : false
            }

            Loader {
                Layout.fillWidth: true
                Layout.fillHeight: true
                sourceComponent: window.navItems[window.currentPage].component
            }
        }
    }

    Component { id: overviewComp; OverviewPage {} }
    Component { id: sendComp; SendPage {} }
    Component { id: receiveComp; ReceivePage {} }
    Component { id: transactionsComp; TransactionsPage {} }
    Component { id: poiComp; PoiPage {} }
    Component { id: infoComp; InfoPage {} }
    Component { id: settingsComp; SettingsPage {} }
}
