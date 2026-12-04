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
    minimumWidth: 860
    minimumHeight: 560
    title: "PhantomX Wallet"
    color: Theme.bg
    font.family: Theme.fontFamily

    property int currentPage: 0
    property bool compactSidebar: width < 1000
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
            id: sidebar
            Layout.preferredWidth: window.compactSidebar ? Theme.sidebarCollapsedWidth : Theme.sidebarWidth
            Layout.fillHeight: true
            currentIndex: window.currentPage
            navModel: window.navItems
            compact: window.compactSidebar
            onNavigate: function(index) { window.currentPage = index }

            Behavior on Layout.preferredWidth {
                enabled: Theme.animationsEnabled
                NumberAnimation { duration: Theme.animNormal; easing.type: Easing.OutCubic }
            }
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

            Item {
                id: pageHost
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true

                Loader {
                    id: pageLoader
                    anchors.fill: parent
                    sourceComponent: window.navItems[window.currentPage].component

                    // Same baseline behavior: switching sourceComponent destroys the old
                    // page and creates a new one. Transition animates only the new item.
                    onLoaded: {
                        if (!item) return
                        pageFadeIn.stop()
                        if (!Theme.animationsEnabled) {
                            item.opacity = 1
                            item.transform = []
                            return
                        }
                        item.opacity = 0
                        pageTranslate.y = 8
                        item.transform = [pageTranslate]
                        pageFadeIn.restart()
                    }
                }

                // Applied to the newly loaded item only; old page is not kept alive.
                Translate { id: pageTranslate; y: 0 }

                ParallelAnimation {
                    id: pageFadeIn
                    NumberAnimation { target: pageLoader.item; property: "opacity"; to: 1; duration: Theme.animPage; easing.type: Easing.OutCubic }
                    NumberAnimation { target: pageTranslate; property: "y"; to: 0; duration: Theme.animPage; easing.type: Easing.OutCubic }
                }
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
