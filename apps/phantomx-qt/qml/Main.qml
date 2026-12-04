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

                StackLayout {
                    id: pageStack
                    anchors.fill: parent
                    currentIndex: window.currentPage

                    Repeater {
                        model: window.navItems
                        delegate: Item {
                            id: pageSlot
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            property bool loadedOnce: false
                            // Keep active once loaded so page state is preserved.
                            property bool shouldLoad: StackLayout.isCurrentItem || loadedOnce

                            Loader {
                                id: pageLoader
                                anchors.fill: parent
                                active: pageSlot.shouldLoad
                                sourceComponent: modelData.component
                                asynchronous: false
                                onLoaded: pageSlot.loadedOnce = true

                                opacity: pageSlot.StackLayout.isCurrentItem ? 1 : 0
                                transform: Translate {
                                    id: pageTranslate
                                    y: pageSlot.StackLayout.isCurrentItem ? 0 : 8
                                }

                                // Fade/slide in when page becomes current.
                                Behavior on opacity {
                                    enabled: Theme.animationsEnabled
                                    NumberAnimation { duration: Theme.animPage; easing.type: Easing.OutCubic }
                                }
                            }

                            // Reset translate on activation for subtle slide-in.
                            Connections {
                                target: pageStack
                                function onCurrentIndexChanged() {
                                    if (pageSlot.StackLayout.isCurrentItem && pageLoader.item) {
                                        pageLoader.opacity = 0
                                        pageTranslate.y = 8
                                        pageFadeIn.restart()
                                    }
                                }
                            }

                            ParallelAnimation {
                                id: pageFadeIn
                                NumberAnimation { target: pageLoader; property: "opacity"; to: 1; duration: Theme.animPage; easing.type: Easing.OutCubic }
                                NumberAnimation { target: pageTranslate; property: "y"; to: 0; duration: Theme.animPage; easing.type: Easing.OutCubic }
                            }
                        }
                    }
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
