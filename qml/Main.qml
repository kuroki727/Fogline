pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs as NativeDialogs
import Fogline
import "components"

ApplicationWindow {
    id: win
    required property Controller backend
    required property ThemeManager theme
    readonly property var colors: theme.palette
    readonly property bool animated: backend.settings.animations
    property int page: 0

    width: 1000
    height: 680
    minimumWidth: 620
    minimumHeight: 470
    visible: true
    title: backend.appName
    color: colors.background
    font.family: theme.font
    font.pixelSize: 13
    palette.window: colors.background
    palette.windowText: colors.text
    palette.base: colors.surface
    palette.text: colors.text
    palette.button: colors.surfaceAlt
    palette.buttonText: colors.text
    palette.highlight: colors.selection
    palette.highlightedText: colors.text
    onClosing: (event) => {
        event.accepted = false
        if (backend.active)
            quitDialog.open()
        else
            backend.requestQuit()
    }

    component Copy : Text {
        textFormat: Text.PlainText
        color: win.colors.text
        font.family: win.theme.font
        font.pixelSize: 13
        wrapMode: Text.Wrap
    }

    component Card : Rectangle {
        color: win.colors.surface
        border.color: win.colors.border
        border.width: 1
        radius: 5
    }

    component Metric : Card {
        id: metric
        required property string label
        required property string value
        Layout.fillWidth: true
        Layout.preferredWidth: 1
        implicitHeight: 78
        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 11
            Copy {
                Layout.fillWidth: true
                text: metric.label
                color: win.colors.textSecondary
            }
            Copy {
                Layout.fillWidth: true
                text: metric.value
                font.bold: true
                elide: Text.ElideRight
                wrapMode: Text.NoWrap
            }
        }
    }

    component Button : Action {
        colors: win.colors
        animated: win.animated
    }

    component Input : Field {
        colors: win.colors
        font.family: win.theme.font
        font.pixelSize: 13
    }

    component Toggle : CheckBox {
        id: toggle
        leftPadding: 1
        spacing: 9
        indicator: Rectangle {
            x: toggle.leftPadding
            y: (toggle.height - height) / 2
            width: 18
            height: 18
            radius: 3
            color: toggle.checked ? win.colors.accent : win.colors.surface
            border.color: toggle.hovered || toggle.activeFocus ? win.colors.borderFocused : win.colors.border
            Copy {
                anchors.centerIn: parent
                text: toggle.checked ? "✓" : ""
                color: win.colors.accentForeground
                font.bold: true
            }
        }
        contentItem: Copy {
            text: toggle.text
            leftPadding: toggle.indicator.width + toggle.spacing
            verticalAlignment: Text.AlignVCenter
        }
    }

    component Choice : ComboBox {
        id: choice
        implicitHeight: 40
        padding: 10
        rightPadding: 29
        font.family: win.theme.font
        font.pixelSize: 13
        contentItem: Copy {
            text: choice.displayText
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
            wrapMode: Text.NoWrap
        }
        indicator: Copy {
            x: choice.width - width - 10
            y: (choice.height - height) / 2
            text: "⌄"
            color: win.colors.accent
        }
        background: Rectangle {
            radius: 4
            border.width: 1
            color: choice.down ? win.colors.surfacePressed : choice.hovered ? win.colors.surfaceHover
                                : win.colors.surface
            border.color: choice.activeFocus ? win.colors.borderFocused : win.colors.border
        }
    }

    component OverlayDialog : Dialog {
        id: overlayDialog
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(540, win.width - 48)
        padding: 22
        modal: true
        background: Card {}
        header: Copy {
            text: overlayDialog.title
            padding: 22
            bottomPadding: 0
            font.pixelSize: 20
            font.bold: true
        }
        enter: Transition {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: win.animated ? 160 : 0 }
        }
    }

    OverlayDialog {
        id: quitDialog
        title: qsTr("Quit Fogline?")
        contentItem: ColumnLayout {
            spacing: 16
            Copy {
                Layout.fillWidth: true
                text: qsTr("Quitting will stop the local proxy and disconnect its clients.")
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                Button { text: qsTr("Cancel"); onClicked: quitDialog.close() }
                Button {
                    text: qsTr("Disconnect and quit")
                    primary: true
                    onClicked: {
                        quitDialog.close()
                        win.backend.requestQuit()
                    }
                }
            }
        }
    }

    OverlayDialog {
        id: importer
        title: qsTr("Import profiles")
        property string diagnostic: ""
        onOpened: link.forceActiveFocus()
        onClosed: {
            link.clear()
            diagnostic = ""
        }
        function submit() {
            diagnostic = win.backend.importLink(link.text)
            if (diagnostic === "")
                close()
        }
        contentItem: ColumnLayout {
            spacing: 13
            Copy {
                Layout.fillWidth: true
                text: win.backend.settings.keyring ? qsTr("Profiles are saved in Secret Service.")
                    : qsTr("Profiles contain credentials and are saved in a private local file (0600).")
                color: win.colors.textSecondary
            }
            Input {
                id: link
                Layout.fillWidth: true
                placeholderText: qsTr("Server URI")
                echoMode: TextInput.Password
                onAccepted: importer.submit()
            }
            Copy {
                visible: text.length > 0
                Layout.fillWidth: true
                text: importer.diagnostic
                color: win.colors.error
            }
            RowLayout {
                Button {
                    text: qsTr("From file")
                    onClicked: {
                        importer.close()
                        importFileDialog.open()
                    }
                }
                Button {
                    text: qsTr("Manual configuration")
                    onClicked: {
                        importer.close()
                        manualProxy.open()
                    }
                }
                Button {
                    text: qsTr("Subscription URL")
                    onClicked: {
                        importer.close()
                        subscriptionDialog.open()
                    }
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Button {
                    text: qsTr("From clipboard")
                    onClicked: {
                        win.backend.importList(win.backend.clipboardText())
                        importer.close()
                    }
                }
                Item { Layout.fillWidth: true }
                Button { text: qsTr("Cancel"); onClicked: importer.close() }
                Button {
                    primary: true
                    text: qsTr("Import")
                    enabled: link.length > 0 && !win.backend.busy
                    onClicked: importer.submit()
                }
            }
        }
    }

    OverlayDialog {
        id: manualProxy
        title: qsTr("Add HTTP or SOCKS5 proxy")
        property string diagnostic: ""
        onClosed: {
            proxyPassword.clear()
            proxyUser.clear()
            diagnostic = ""
        }
        contentItem: ColumnLayout {
            spacing: 9
            Input { id: proxyName; placeholderText: qsTr("Name"); Layout.fillWidth: true }
            RowLayout {
                Choice { id: proxyKind; model: ["socks5", "http", "https"] }
                Input { id: proxyHost; placeholderText: qsTr("Host"); Layout.fillWidth: true }
                Input {
                    id: proxyPort
                    placeholderText: qsTr("Port")
                    Layout.preferredWidth: 75
                    validator: IntValidator { bottom: 1; top: 65535 }
                }
            }
            Input { id: proxyUser; placeholderText: qsTr("Username (optional)"); Layout.fillWidth: true }
            Input {
                id: proxyPassword
                placeholderText: qsTr("Password (optional)")
                echoMode: TextInput.Password
                Layout.fillWidth: true
            }
            Copy { Layout.fillWidth: true; text: manualProxy.diagnostic; visible: text.length > 0; color: win.colors.error }
            Button {
                text: qsTr("Add proxy")
                primary: true
                enabled: proxyHost.length > 0 && proxyPort.acceptableInput
                onClicked: {
                    manualProxy.diagnostic = win.backend.importManual(proxyKind.currentText, proxyHost.text,
                        Number(proxyPort.text), proxyUser.text, proxyPassword.text, proxyName.text)
                    if (manualProxy.diagnostic === "")
                        manualProxy.close()
                }
            }
        }
    }

    NativeDialogs.FileDialog {
        id: importFileDialog
        title: qsTr("Choose a subscription or URI list")
        onAccepted: win.backend.importFile(selectedFile)
    }

    OverlayDialog {
        id: subscriptionDialog
        title: qsTr("Add subscription")
        onClosed: {
            subscriptionName.clear()
            subscriptionUrl.clear()
        }
        contentItem: ColumnLayout {
            spacing: 10
            Input { id: subscriptionName; Layout.fillWidth: true; placeholderText: qsTr("Name") }
            Input {
                id: subscriptionUrl
                Layout.fillWidth: true
                placeholderText: qsTr("HTTP or HTTPS URL")
                echoMode: TextInput.Password
            }
            RowLayout {
                Button { text: qsTr("Paste URL"); onClicked: subscriptionUrl.text = win.backend.clipboardText() }
                Button {
                    text: qsTr("Add")
                    primary: true
                    enabled: subscriptionName.length > 0 && subscriptionUrl.length > 0
                    onClicked: {
                        win.backend.addSubscription(subscriptionName.text, subscriptionUrl.text)
                        subscriptionDialog.close()
                    }
                }
            }
        }
    }

    OverlayDialog {
        id: editSubscription
        title: qsTr("Edit subscription")
        property string subscriptionId
        onClosed: replacementUrl.clear()
        function edit(item) {
            subscriptionId = item.id
            editName.text = item.name
            interval.text = String(item.minutes)
            open()
        }
        contentItem: ColumnLayout {
            spacing: 10
            Input { id: editName; Layout.fillWidth: true; placeholderText: qsTr("Name") }
            Input {
                id: replacementUrl
                Layout.fillWidth: true
                placeholderText: qsTr("Replacement URL (optional)")
                echoMode: TextInput.Password
            }
            Copy { Layout.fillWidth: true; text: qsTr("Auto-update interval in minutes. Enter 0 to disable or 15–10080.") }
            Input {
                id: interval
                Layout.fillWidth: true
                validator: IntValidator { bottom: 0; top: 10080 }
            }
            Button {
                text: qsTr("Save")
                primary: true
                enabled: editName.text.trim().length > 0 && interval.acceptableInput
                    && (Number(interval.text) === 0 || Number(interval.text) >= 15)
                onClicked: {
                    win.backend.changeSubscription(editSubscription.subscriptionId, editName.text, Number(interval.text), replacementUrl.text)
                    editSubscription.close()
                }
            }
        }
    }

    OverlayDialog {
        id: deleteSubscription
        title: qsTr("Delete subscription and its servers?")
        property string subscriptionId
        contentItem: RowLayout {
            Button { text: qsTr("Cancel"); onClicked: deleteSubscription.close() }
            Button {
                text: qsTr("Delete")
                primary: true
                onClicked: {
                    win.backend.removeSubscription(deleteSubscription.subscriptionId)
                    deleteSubscription.close()
                }
            }
        }
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        Rectangle {
            Layout.fillHeight: true
            Layout.preferredWidth: win.width < 760 ? 147 : 208
            color: win.colors.surface
            Rectangle {
                anchors.right: parent.right
                width: 1
                height: parent.height
                color: win.colors.border
            }

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 16
                spacing: 7

                RowLayout {
                    Layout.topMargin: 13
                    Layout.bottomMargin: 29
                    spacing: 10
                    Rectangle {
                        implicitWidth: 9
                        implicitHeight: 9
                        rotation: 45
                        color: win.colors.accent
                    }
                    Copy {
                        text: win.backend.appName
                        font.pixelSize: 23
                        font.bold: true
                    }
                }

                Repeater {
                    model: [qsTr("Overview"), qsTr("Servers"), qsTr("Logs"), qsTr("Settings"), qsTr("Subscriptions")]
                    delegate: ItemDelegate {
                        id: nav
                        required property int index
                        required property string modelData
                        Layout.fillWidth: true
                        implicitHeight: 42
                        text: modelData
                        font.family: win.theme.font
                        font.pixelSize: 13
                        highlighted: index === win.page
                        onClicked: win.page = index
                        contentItem: Copy {
                            text: nav.text
                            leftPadding: 13
                            verticalAlignment: Text.AlignVCenter
                            color: nav.highlighted ? win.colors.accent : win.colors.textSecondary
                        }
                        background: Rectangle {
                            radius: 4
                            color: nav.down ? win.colors.surfacePressed : nav.highlighted ? win.colors.selection
                                            : nav.hovered ? win.colors.surfaceHover : win.colors.surface
                            border.color: nav.activeFocus ? win.colors.borderFocused : color
                        }
                    }
                }

                Item { Layout.fillHeight: true }

                Copy {
                    text: "v" + win.backend.version
                    color: win.colors.textMuted
                }
                RowLayout {
                    spacing: 8
                    Rectangle {
                        implicitWidth: 7
                        implicitHeight: 7
                        radius: 4
                        color: win.backend.connected ? win.colors.success : win.backend.active ? win.colors.warning
                                                     : win.backend.error.length > 0 ? win.colors.error : win.colors.textMuted
                    }
                    Copy {
                        text: win.backend.status
                        color: win.colors.textSecondary
                        font.pixelSize: 11
                    }
                }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.margins: win.width < 760 ? 18 : 30
            spacing: 15

            Copy {
                Layout.fillWidth: true
                text: [qsTr("Overview"), qsTr("Servers"), qsTr("Logs"), qsTr("Settings"), qsTr("Subscriptions")][win.page]
                font.bold: true
                font.pixelSize: 31
            }
            Copy {
                Layout.fillWidth: true
                visible: text.length > 0
                text: win.backend.error
                color: win.colors.error
            }
            Loader {
                Layout.fillWidth: true
                Layout.fillHeight: true
                sourceComponent: [overview, servers, logs, settings, subscriptionsPage][win.page]
                onLoaded: if (win.animated) pageIn.restart()
                NumberAnimation on opacity {
                    id: pageIn
                    running: false
                    from: 0.65
                    to: 1
                    duration: 160
                }
            }
        }
    }

    Component {
        id: overview
        ScrollView {
            id: overviewView
            contentWidth: availableWidth
            clip: true
            ColumnLayout {
                width: overviewView.availableWidth
                spacing: 12
                Card {
                    Layout.fillWidth: true
                    implicitHeight: hero.implicitHeight + 44
                    ColumnLayout {
                        id: hero
                        anchors.fill: parent
                        anchors.margins: 22
                        spacing: 13
                        Copy {
                            Layout.fillWidth: true
                            text: qsTr("LOCAL HTTP / SOCKS5 PROXY")
                            color: win.colors.accent
                            font.letterSpacing: 1.3
                            font.pixelSize: 11
                        }
                        Copy {
                            text: win.backend.status
                            color: win.backend.connected ? win.colors.success : win.colors.text
                            font.pixelSize: 29
                            font.bold: true
                            Behavior on color { enabled: win.animated; ColorAnimation { duration: 160 } }
                        }
                        Copy {
                            Layout.fillWidth: true
                            text: win.backend.selectedName || qsTr("Select a server to start")
                            color: win.colors.textSecondary
                        }
                        RowLayout {
                            Layout.topMargin: 8
                            Button {
                                text: win.backend.active ? qsTr("Disconnect") : qsTr("Connect")
                                enabled: !win.backend.stopping && (win.backend.active
                                    || (!win.backend.busy && win.backend.selected.length > 0))
                                primary: true
                                onClicked: win.backend.toggle()
                            }
                            Button {
                                text: qsTr("Servers")
                                onClicked: win.page = 1
                            }
                        }
                    }
                }
                RowLayout {
                    spacing: 12
                    Metric {
                        label: qsTr("Network core")
                        value: win.backend.activeCore || "—"
                    }
                    Metric {
                        label: qsTr("HTTPS check")
                        value: win.backend.latency < 0 ? "—" : win.backend.latency + " ms"
                    }
                    Metric {
                        label: qsTr("Session time")
                        value: win.backend.elapsed
                    }
                }
                Copy {
                    Layout.fillWidth: true
                    visible: win.backend.proxyEndpoints.length > 0
                    text: win.backend.proxyEndpoints
                    font.bold: true
                }
                Copy {
                    Layout.topMargin: 5
                    Layout.fillWidth: true
                    text: qsTr("Connect checks %1 through the selected server. Configure apps to use the local proxy.")
                          .arg(win.backend.settings.probe)
                    color: win.colors.textMuted
                }
            }
        }
    }

    Component {
        id: servers
        ColumnLayout {
            id: serverPage
            spacing: 10
            readonly property var results: {
                const query = search.text.trim().toLowerCase()
                return win.backend.profiles.filter(item =>
                    (item.name + " " + item.server + " " + item.protocol + " " + item.core + " " + item.transport + " " + item.group).toLowerCase().includes(query)
                    && (groups.currentIndex === 0 || item.subscription === groups.currentValue)
                    && (!favoritesOnly.checked || item.favorite))
                    .sort((a, b) => a.name.localeCompare(b.name))
            }
            RowLayout {
                Layout.fillWidth: true
                Input {
                    id: search
                    Layout.fillWidth: true
                    placeholderText: qsTr("Search servers")
                }
                Button {
                    text: qsTr("Import")
                    primary: true
                    enabled: !win.backend.active && !win.backend.busy
                    onClicked: importer.open()
                }
            }
            RowLayout {
                Choice {
                    id: groups
                    Layout.fillWidth: true
                    textRole: "name"
                    valueRole: "id"
                    model: [{id: "", name: qsTr("All groups")}].concat(win.backend.subscriptions)
                    onModelChanged: currentIndex = 0
                }
                Toggle { id: favoritesOnly; text: qsTr("Favorites") }
            }
            ListView {
                id: serverList
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                spacing: 7
                model: serverPage.results
                ScrollBar.vertical: ScrollBar {}
                delegate: Card {
                    id: server
                    required property var modelData
                    readonly property bool chosen: modelData.id === win.backend.selected
                    width: ListView.view.width - 12
                    height: 70
                    color: chosen ? win.colors.selection : win.colors.surface
                    border.color: chosen ? win.colors.borderFocused : win.colors.border
                    RowLayout {
                        anchors.fill: parent
                        anchors.margins: 11
                        ColumnLayout {
                            Layout.fillWidth: true
                            Copy {
                                Layout.fillWidth: true
                                text: server.modelData.name
                                wrapMode: Text.NoWrap
                                elide: Text.ElideRight
                                font.bold: true
                            }
                            Copy {
                                Layout.fillWidth: true
                                text: server.modelData.core + "  ·  " + server.modelData.protocol + "  ·  " + server.modelData.transport
                                      + (server.modelData.outboundCount > 1 ? "  ·  " + qsTr("%1 outbounds").arg(server.modelData.outboundCount) : "")
                                      + (server.modelData.server ? "  ·  " + server.modelData.server + ":" + server.modelData.port : "")
                                      + "  ·  " + (server.modelData.group || qsTr("Manual"))
                                color: win.colors.textSecondary
                                wrapMode: Text.NoWrap
                                elide: Text.ElideRight
                            }
                        }
                        Button {
                            text: server.modelData.favorite ? "★" : "☆"
                            Accessible.name: server.modelData.favorite ? qsTr("Remove from favorites") : qsTr("Add to favorites")
                            enabled: !win.backend.active && !win.backend.busy
                            onClicked: win.backend.favorite(server.modelData.id)
                        }
                        Button {
                            text: server.chosen ? qsTr("Selected") : qsTr("Select")
                            enabled: !server.chosen && !win.backend.active && !win.backend.busy
                            onClicked: win.backend.select(server.modelData.id)
                        }
                        Button {
                            text: qsTr("Remove")
                            enabled: !win.backend.active && !win.backend.busy
                            onClicked: {
                                removeDialog.serverId = server.modelData.id
                                removeDialog.serverName = server.modelData.name
                                removeDialog.open()
                            }
                        }
                    }
                }
                Copy {
                    anchors.centerIn: parent
                    visible: serverList.count === 0 && !win.backend.busy
                    text: search.text.length > 0 ? qsTr("No matching servers") : qsTr("Import a link or subscription to add your first server")
                    color: win.colors.textMuted
                }
            }
        }
    }

    OverlayDialog {
        id: removeDialog
        title: qsTr("Remove server?")
        property string serverId
        property string serverName
        contentItem: ColumnLayout {
            Copy { Layout.fillWidth: true; text: removeDialog.serverName }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                Button { text: qsTr("Cancel"); onClicked: removeDialog.close() }
                Button {
                    primary: true
                    text: qsTr("Remove")
                    onClicked: {
                        win.backend.remove(removeDialog.serverId)
                        removeDialog.close()
                    }
                }
            }
        }
    }

    Component {
        id: subscriptionsPage
        ColumnLayout {
            spacing: 10
            RowLayout {
                Button {
                    text: qsTr("Add subscription")
                    primary: true
                    enabled: !win.backend.busy && !win.backend.active
                    onClicked: subscriptionDialog.open()
                }
                Button {
                    text: qsTr("Update all")
                    enabled: win.backend.subscriptions.length > 0 && !win.backend.busy && !win.backend.active
                    onClicked: win.backend.refreshSubscription("")
                }
            }
            Copy {
                visible: win.backend.active || win.backend.busy
                Layout.fillWidth: true
                color: win.colors.textMuted
                text: win.backend.active ? qsTr("Disconnect the proxy to manage subscriptions.") : qsTr("Working…")
            }
            ListView {
                id: subscriptionsList
                Layout.fillWidth: true
                Layout.fillHeight: true
                model: win.backend.subscriptions
                spacing: 8
                clip: true
                ScrollBar.vertical: ScrollBar {}
                delegate: Card {
                    id: subscriptionCard
                    required property var modelData
                    readonly property var usage: modelData.usage || ({})
                    width: ListView.view.width - 12
                    height: subscriptionInfo.implicitHeight + 24
                    ColumnLayout {
                        id: subscriptionInfo
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 12
                        Copy {
                            Layout.fillWidth: true
                            font.bold: true
                            text: subscriptionCard.modelData.name
                        }
                        Copy {
                            Layout.fillWidth: true
                            color: win.colors.textSecondary
                            text: qsTr("%1 servers · %2").arg(subscriptionCard.modelData.count)
                                .arg(subscriptionCard.modelData.lastUpdate || qsTr("Never updated"))
                        }
                        Copy {
                            Layout.fillWidth: true
                            color: win.colors.error
                            visible: text.length > 0
                            text: subscriptionCard.modelData.error || ""
                        }
                        Copy {
                            Layout.fillWidth: true
                            visible: subscriptionCard.usage.upload !== undefined || subscriptionCard.usage.download !== undefined
                                || subscriptionCard.usage.total !== undefined || subscriptionCard.usage.expire !== undefined
                            text: [
                                subscriptionCard.usage.download !== undefined ? qsTr("Download: %1 B").arg(subscriptionCard.usage.download) : "",
                                subscriptionCard.usage.upload !== undefined ? qsTr("Upload: %1 B").arg(subscriptionCard.usage.upload) : "",
                                subscriptionCard.usage.total !== undefined ? qsTr("Limit: %1 B").arg(subscriptionCard.usage.total) : "",
                                subscriptionCard.usage.expire !== undefined && Number(subscriptionCard.usage.expire) > 0
                                    && Number(subscriptionCard.usage.expire) <= 8640000000000
                                    ? qsTr("Expires: %1").arg(new Date(Number(subscriptionCard.usage.expire) * 1000).toLocaleDateString()) : ""
                            ].filter(value => value.length > 0).join(" · ")
                        }
                        ProgressBar {
                            Layout.fillWidth: true
                            visible: Number(subscriptionCard.usage.total) > 0
                                && subscriptionCard.usage.upload !== undefined && subscriptionCard.usage.download !== undefined
                            value: visible ? Math.min(1, (Number(subscriptionCard.usage.upload)
                                + Number(subscriptionCard.usage.download)) / Number(subscriptionCard.usage.total)) : 0
                        }
                        Copy {
                            Layout.fillWidth: true
                            color: win.colors.textMuted
                            text: subscriptionCard.modelData.minutes > 0 ? qsTr("Auto-update every %1 min").arg(subscriptionCard.modelData.minutes)
                                : qsTr("Auto-update off")
                        }
                        RowLayout {
                            enabled: !win.backend.busy && !win.backend.active
                            Button { text: qsTr("Update"); onClicked: win.backend.refreshSubscription(subscriptionCard.modelData.id) }
                            Button { text: qsTr("Edit"); onClicked: editSubscription.edit(subscriptionCard.modelData) }
                            Button {
                                text: qsTr("Delete")
                                onClicked: {
                                    deleteSubscription.subscriptionId = subscriptionCard.modelData.id
                                    deleteSubscription.open()
                                }
                            }
                        }
                    }
                }
                Copy {
                    anchors.centerIn: parent
                    visible: subscriptionsList.count === 0
                    text: qsTr("Add a subscription to keep its server list up to date.")
                    color: win.colors.textMuted
                }
            }
        }
    }

    Component {
        id: logs
        ColumnLayout {
            id: logPage
            readonly property var filtered: win.backend.logs.filter(entry =>
                (levels.currentIndex === 0 || entry.level === levels.currentText)
                && entry.text.toLowerCase().includes(filter.text.toLowerCase()))
            RowLayout {
                Input { id: filter; Layout.fillWidth: true; placeholderText: qsTr("Search logs") }
                Choice { id: levels; model: [qsTr("All levels"), "Info", "Warning", "Error"] }
                Button {
                    text: qsTr("Copy")
                    enabled: logPage.filtered.length > 0
                    onClicked: win.backend.copyText(logPage.filtered.map(entry => entry.text).join("\n"))
                }
                Button {
                    text: qsTr("Clear")
                    enabled: win.backend.logs.length > 0
                    onClicked: win.backend.clearLogs()
                }
            }
            Card {
                Layout.fillWidth: true
                Layout.fillHeight: true
                ListView {
                    id: logView
                    anchors.fill: parent
                    anchors.margins: 12
                    clip: true
                    spacing: 6
                    model: logPage.filtered
                    onModelChanged: if (follow.checked) Qt.callLater(logView.positionViewAtEnd)
                    ScrollBar.vertical: ScrollBar {}
                    delegate: Copy {
                        required property var modelData
                        width: ListView.view.width - 12
                        text: modelData.text
                        color: modelData.level === "Error" ? win.colors.error
                            : modelData.level === "Warning" ? win.colors.warning : win.colors.textSecondary
                    }
                    Copy {
                        anchors.centerIn: parent
                        visible: logView.count === 0
                        text: qsTr("No log entries")
                        color: win.colors.textMuted
                    }
                }
            }
            Toggle {
                id: follow
                text: qsTr("Follow log")
                checked: true
                onToggled: if (checked) logView.positionViewAtEnd()
            }
        }
    }

    Component {
        id: settings
        ScrollView {
            id: settingsView
            contentWidth: availableWidth
            clip: true
            ColumnLayout {
                width: settingsView.availableWidth
                spacing: 9
                enabled: !win.backend.busy && !win.backend.active
                Copy { text: qsTr("Network Cores"); font.bold: true; font.pixelSize: 18 }
                Copy { text: qsTr("sing-box executable") }
                Input {
                    id: executable
                    Layout.fillWidth: true
                    text: win.backend.settings.path
                    placeholderText: qsTr("Search PATH")
                }
                Copy { text: qsTr("Xray-core executable") }
                Input {
                    id: xrayExecutable
                    Layout.fillWidth: true
                    text: win.backend.settings.xrayPath
                    placeholderText: qsTr("Search PATH")
                }
                Choice {
                    id: coreChoice
                    model: [qsTr("Automatic"), "sing-box", "Xray-core"]
                    readonly property var keys: ["auto", "sing-box", "xray"]
                    readonly property bool compatible: currentIndex === 0 || !win.backend.selectedCore
                                                       || keys[currentIndex] === win.backend.selectedCore
                    currentIndex: keys.indexOf(win.backend.settings.coreChoice)
                }
                Copy {
                    Layout.fillWidth: true
                    visible: !coreChoice.compatible
                    text: qsTr("The current profile requires a different core.")
                    color: win.colors.error
                }
                Button {
                    text: qsTr("Check cores")
                    onClicked: win.backend.checkCores(executable.text, xrayExecutable.text)
                }
                Repeater {
                    model: win.backend.cores
                    delegate: Copy {
                        required property var modelData
                        Layout.fillWidth: true
                        text: modelData.name + (modelData.version ? " " + modelData.version : "")
                              + (modelData.path ? "  ·  " + modelData.path : "")
                              + (modelData.error ? "  ·  " + modelData.error : "")
                    }
                }
                Copy {
                    Layout.fillWidth: true
                    text: qsTr("Xray uses the profile's local listeners when provided. Otherwise SOCKS5 uses the base port and HTTP uses the next port.")
                    color: win.colors.textMuted
                }
                RowLayout {
                    ColumnLayout {
                        Layout.fillWidth: true
                        Copy { text: qsTr("Loopback address") }
                        Input { id: listen; Layout.fillWidth: true; text: win.backend.settings.bind }
                    }
                    ColumnLayout {
                        Copy { text: qsTr("Port") }
                        Input {
                            id: port
                            Layout.preferredWidth: 86
                            text: String(win.backend.settings.port)
                            validator: IntValidator { bottom: 1024; top: 65535 }
                        }
                    }
                }
                Copy { text: qsTr("HTTPS readiness URL") }
                Input { id: endpoint; Layout.fillWidth: true; text: win.backend.settings.probe }
                Copy {
                    Layout.fillWidth: true
                    text: qsTr("Fogline sends a HEAD request to this URL through the proxy when connecting.")
                    color: win.colors.textMuted
                }
                Copy { text: qsTr("Appearance"); font.bold: true; font.pixelSize: 18; Layout.topMargin: 10 }
                RowLayout {
                    Choice {
                        id: themes
                        model: win.theme.names
                        currentIndex: win.theme.names.indexOf(win.backend.settings.theme)
                    }
                    Toggle { id: motion; checked: win.animated; text: qsTr("Animations") }
                }
                Button {
                    primary: true
                    text: qsTr("Save settings")
                    enabled: port.acceptableInput && coreChoice.compatible
                    onClicked: win.backend.save(executable.text, listen.text, Number(port.text),
                                               endpoint.text, themes.currentText, motion.checked,
                                               xrayExecutable.text, coreChoice.keys[coreChoice.currentIndex])
                }
            }
        }
    }
}
