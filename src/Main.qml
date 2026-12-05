import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 1040
    height: 700
    minimumWidth: 760
    minimumHeight: 520
    visible: true
    title: "Purge"
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    // This is an app you type into, so the bare keys stay free while searching.
    readonly property bool typing: search.activeFocus || confirm.opened || help.opened || installDialog.opened
    property bool dragging: false
    property bool installWasRunning: false
    readonly property bool hasSelection: list.currentIndex >= 0 && list.count > 0
    // The model can change while the row stays selected, so details follow its
    // revision too, not only the selection.
    property int modelRevision: backend.revision
    readonly property var current: win.hasSelection && modelRevision >= 0 ? backend.details(list.currentIndex) : null

    // The facts worth knowing before an uninstall, as label/value rows.
    // A row other packages depend on is flagged, because pacman will refuse.
    function specRows() {
        if (!win.current)
            return []
        const rows = []
        const add = (label, value, warn) => {
            if (value)
                rows.push({ label: label, value: value, warn: warn || false })
        }
        add(qsTr("Version"), win.current.version)
        add(qsTr("Installed size"), win.current.size)
        add(qsTr("Installed"), win.current.installed)
        add(qsTr("Package"), win.current.package)
        if (win.current.source === 3) {
            add(qsTr("Source"), qsTr("Archive"))
            add(qsTr("File"), win.current.archiveDir)
        } else if (win.current.source === 2) {
            add(qsTr("Source"), qsTr("AppImage"))
            add(qsTr("File"), win.current.appImage)
        } else if (win.current.source === 1) {
            add(qsTr("Source"), qsTr("Flatpak"))
            add(qsTr("Installation"), win.current.installation === "system" ? qsTr("System") : qsTr("User"))
        } else {
            add(qsTr("Source"), qsTr("Arch package"))
        }
        add(qsTr("Required by"), win.current.requiredBy, true)
        return rows
    }

    Shortcut { sequence: "F1"; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Ctrl+?"; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Ctrl+Q"; onActivated: Qt.quit() }
    Shortcut { sequence: "Ctrl+R"; enabled: !win.typing; onActivated: backend.refresh() }
    Shortcut {
        sequence: "Ctrl+I"
        enabled: !confirm.opened && !help.opened && !installDialog.opened
        onActivated: backend.pickInstallFile()
    }
    Shortcut {
        sequence: "Escape"
        enabled: !confirm.opened && !help.opened && !installDialog.opened
        onActivated: {
            search.text = ""
            list.forceActiveFocus()
        }
    }
    Shortcut {
        sequence: "Escape"
        enabled: installDialog.opened && !backend.installing
        onActivated: {
            backend.cancelInstall()
            installDialog.close()
        }
    }
    Shortcut { sequence: "Up"; enabled: !win.typing && list.count > 0; onActivated: list.decrementCurrentIndex() }
    Shortcut { sequence: "Down"; enabled: !win.typing && list.count > 0; onActivated: list.incrementCurrentIndex() }
    Shortcut { sequence: "Return"; enabled: !win.typing && win.hasSelection; onActivated: confirm.open() }
    Shortcut { sequence: "Delete"; enabled: !win.typing && win.hasSelection; onActivated: confirm.open() }

    // The window's content mirrors for Arabic, Hebrew, Persian and Urdu.
    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            // Header: the mark, search, refresh.
            RowLayout {
                Layout.fillWidth: true
                Layout.margins: 16
                Layout.bottomMargin: 12
                spacing: 12

                Image {
                    source: "qrc:/purge.svg"
                    Layout.preferredWidth: 26
                    Layout.preferredHeight: 26
                    fillMode: Image.PreserveAspectFit
                    smooth: true
                }
                Label {
                    text: "Purge"
                    font.pixelSize: 20
                    font.bold: true
                }
                TextField {
                    id: search
                    objectName: "search"
                    Layout.fillWidth: true
                    placeholderText: qsTr("Search applications")
                    text: backend.query
                    onTextChanged: backend.query = text
                    onAccepted: if (win.hasSelection) confirm.open()
                    Component.onCompleted: forceActiveFocus()
                }
                Button {
                    text: "×"
                    visible: search.text !== ""
                    Layout.preferredWidth: 36
                    focusPolicy: Qt.NoFocus
                    Material.roundedScale: theme.radius
                    onClicked: search.text = ""
                }
                Button {
                    objectName: "installButton"
                    text: qsTr("Install…")
                    focusPolicy: Qt.NoFocus
                    Material.roundedScale: theme.radius
                    onClicked: backend.pickInstallFile()
                }
                Button {
                    objectName: "refreshButton"
                    text: qsTr("Refresh")
                    enabled: !backend.busy
                    focusPolicy: Qt.NoFocus
                    Material.roundedScale: theme.radius
                    onClicked: backend.refresh()
                }
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 0

                // The list of installed applications.
                ColumnLayout {
                    Layout.preferredWidth: 360
                    Layout.fillHeight: true
                    Layout.leftMargin: 16
                    Layout.rightMargin: 16
                    spacing: 8

                    Label {
                        objectName: "count"
                        text: qsTr("%Ln applications", "", list.count)
                        color: theme.colors.muted || theme.foreground
                        font.pixelSize: 13
                    }

                    Item {
                        Layout.fillWidth: true
                        Layout.fillHeight: true

                        ListView {
                            id: list
                            objectName: "list"
                            anchors.fill: parent
                            clip: true
                            model: backend.apps
                            spacing: 2
                            highlightMoveDuration: 90
                            onCountChanged: if (count > 0 && currentIndex < 0) currentIndex = 0
                            delegate: Rectangle {
                                required property string name
                                required property string iconUrl
                                required property string packageName
                                required property int source
                                required property int index

                                width: ListView.view.width
                                height: 62
                                radius: Math.min(6, theme.radius)
                                // A tone step over the background, never a solid
                                // fill: a solid selection can outshine the text
                                // on it in some themes.
                                color: ListView.isCurrentItem ? Qt.rgba(theme.colors.selection.r, theme.colors.selection.g, theme.colors.selection.b, 0.5) : rowMouse.containsMouse ? Qt.rgba(theme.colors.selection.r, theme.colors.selection.g, theme.colors.selection.b, 0.2) : "transparent"

                                Rectangle {
                                    visible: ListView.isCurrentItem
                                    anchors.left: parent.left
                                    anchors.leftMargin: 2
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 3
                                    height: 28
                                    radius: 1.5
                                    color: theme.accent
                                }

                                Item {
                                    id: rowIconBox
                                    anchors.left: parent.left
                                    anchors.leftMargin: 14
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 42
                                    height: 42

                                    Image {
                                        id: rowIcon
                                        anchors.fill: parent
                                        source: iconUrl
                                        fillMode: Image.PreserveAspectFit
                                        smooth: true
                                    }
                                    Rectangle {
                                        anchors.fill: parent
                                        radius: Math.min(10, theme.radius)
                                        color: theme.accent
                                        visible: rowIcon.status !== Image.Ready
                                        Label {
                                            anchors.centerIn: parent
                                            text: name.charAt(0).toUpperCase()
                                            color: theme.accentForeground
                                            font.pixelSize: 18
                                            font.bold: true
                                        }
                                    }
                                }

                                ColumnLayout {
                                    anchors.left: rowIconBox.right
                                    anchors.leftMargin: 12
                                    anchors.right: parent.right
                                    anchors.rightMargin: 12
                                    anchors.verticalCenter: parent.verticalCenter
                                    spacing: 1
                                    Label {
                                        Layout.fillWidth: true
                                        text: name
                                        color: theme.foreground
                                        font.pixelSize: 15
                                        font.bold: ListView.isCurrentItem
                                        horizontalAlignment: Text.AlignLeft
                                        elide: Text.ElideRight
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        text: source === 0 ? qsTr("Arch package") : source === 1 ? qsTr("Flatpak") : source === 2 ? qsTr("AppImage") : qsTr("Archive")
                                        color: theme.colors.muted || theme.foreground
                                        font.pixelSize: 12
                                        horizontalAlignment: Text.AlignLeft
                                        elide: Text.ElideRight
                                    }
                                }

                                MouseArea {
                                    id: rowMouse
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    preventStealing: true
                                    onClicked: list.currentIndex = index
                                    onDoubleClicked: confirm.open()
                                }
                            }
                        }

                        ColumnLayout {
                            anchors.centerIn: parent
                            spacing: 6
                            visible: list.count === 0 && !backend.busy
                            Label {
                                Layout.alignment: Qt.AlignHCenter
                                horizontalAlignment: Text.AlignHCenter
                                text: backend.query !== "" ? qsTr("No applications match your search") : qsTr("No applications found")
                                color: theme.colors.muted || theme.foreground
                                font.pixelSize: 16
                            }
                            Label {
                                Layout.alignment: Qt.AlignHCenter
                                horizontalAlignment: Text.AlignHCenter
                                visible: backend.query !== ""
                                text: qsTr("Press Esc to clear the search")
                                color: theme.colors.muted || theme.foreground
                                font.pixelSize: 12
                            }
                        }
                    }
                }

                // One hairline is the whole separation between the panes.
                Rectangle {
                    Layout.preferredWidth: 1
                    Layout.fillHeight: true
                    color: Qt.rgba(theme.colors.selection.r, theme.colors.selection.g, theme.colors.selection.b, 0.5)
                }

                // The selected app, as its own page.
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.leftMargin: 28
                    Layout.rightMargin: 28
                    Layout.topMargin: 20
                    Layout.bottomMargin: 16
                    spacing: 10

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 20
                        visible: win.hasSelection

                        Item {
                            Layout.preferredWidth: 104
                            Layout.preferredHeight: 104

                            Image {
                                id: detailIcon
                                anchors.fill: parent
                                source: win.current ? win.current.iconUrl : ""
                                fillMode: Image.PreserveAspectFit
                                smooth: true
                            }
                            Rectangle {
                                anchors.fill: parent
                                radius: Math.min(20, theme.radius)
                                color: theme.accent
                                visible: detailIcon.status !== Image.Ready
                                Label {
                                    anchors.centerIn: parent
                                    text: win.current ? win.current.name.charAt(0).toUpperCase() : ""
                                    color: theme.accentForeground
                                    font.pixelSize: 40
                                    font.bold: true
                                }
                            }
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 4
                            Label {
                                objectName: "detailName"
                                Layout.fillWidth: true
                                text: win.current ? win.current.name : ""
                                color: theme.foreground
                                font.pixelSize: 32
                                font.bold: true
                                horizontalAlignment: Text.AlignLeft
                                elide: Text.ElideRight
                            }
                            Label {
                                objectName: "detailSource"
                                Layout.fillWidth: true
                                text: win.current && win.current.source === 0 ? qsTr("Arch package") : win.current && win.current.source === 1 ? qsTr("Flatpak") : win.current && win.current.source === 2 ? qsTr("AppImage") : qsTr("Archive")
                                color: theme.accent
                                font.pixelSize: 14
                                horizontalAlignment: Text.AlignLeft
                                elide: Text.ElideRight
                            }
                        }
                    }

                    Label {
                        objectName: "detailDescription"
                        visible: win.hasSelection && text !== ""
                        Layout.fillWidth: true
                        text: win.current ? win.current.description : ""
                        color: theme.foreground
                        opacity: 0.78
                        font.pixelSize: 15
                        horizontalAlignment: Text.AlignLeft
                        wrapMode: Text.Wrap
                    }

                    ColumnLayout {
                        Layout.topMargin: 14
                        spacing: 8
                        visible: win.hasSelection

                        Repeater {
                            model: win.specRows()
                            delegate: RowLayout {
                                required property var modelData
                                spacing: 16
                                Label {
                                    Layout.preferredWidth: 150
                                    text: modelData.label
                                    color: theme.foreground
                                    opacity: 0.55
                                    font.pixelSize: 13
                                    horizontalAlignment: Text.AlignLeft
                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: modelData.value
                                    color: modelData.warn ? theme.colors.red || theme.foreground : theme.foreground
                                    font.pixelSize: 14
                                    horizontalAlignment: Text.AlignLeft
                                    wrapMode: Text.Wrap
                                }
                            }
                        }
                    }

                    Label {
                        objectName: "detailEmpty"
                        visible: !win.hasSelection
                        Layout.fillWidth: true
                        Layout.alignment: Qt.AlignHCenter
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        text: qsTr("Select an application")
                        color: theme.colors.muted || theme.foreground
                        font.pixelSize: 16
                    }

                    Item { Layout.fillHeight: true }

                    Label {
                        objectName: "error"
                        Layout.fillWidth: true
                        visible: text !== ""
                        text: backend.error
                        color: theme.colors.red || theme.foreground
                        wrapMode: Text.Wrap
                    }
                    Button {
                        id: removeButton
                        objectName: "removeButton"
                        Layout.alignment: Qt.AlignRight
                        enabled: win.hasSelection && !backend.busy
                        highlighted: true
                        focusPolicy: Qt.NoFocus
                        text: qsTr("Remove")
                        Material.roundedScale: theme.radius
                        onClicked: confirm.open()
                        // A highlighted button's caption ignores Material.foreground.
                        contentItem: Label {
                            text: removeButton.text
                            font: removeButton.font
                            color: theme.accentForeground
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                    }
                }
            }

            // Footer: what is happening, and the keys that matter.
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 1
                color: Qt.rgba(theme.colors.selection.r, theme.colors.selection.g, theme.colors.selection.b, 0.5)
            }
            RowLayout {
                Layout.fillWidth: true
                Layout.margins: 16
                Layout.topMargin: 8
                Layout.bottomMargin: 10
                spacing: 16
                Label {
                    objectName: "status"
                    text: backend.status
                    color: theme.colors.muted || theme.foreground
                    font.pixelSize: 12
                    elide: Text.ElideRight
                }
                Item { Layout.fillWidth: true }
                Label {
                    text: qsTr("Return remove · Ctrl+I install · F1 shortcuts")
                    color: theme.colors.muted || theme.foreground
                    font.pixelSize: 12
                }
            }
        }

        // Dropping a file onto the window installs it, through the same
        // confirm sheet the file picker uses.
        DropArea {
            anchors.fill: parent
            keys: ["text/uri-list"]
            onEntered: win.dragging = true
            onExited: win.dragging = false
            onDropped: (drag) => {
                win.dragging = false
                backend.prepareInstall(drag.urls.length === 1 ? drag.urls[0].toLocalFile() : "")
            }
        }
        Rectangle {
            anchors.fill: parent
            anchors.margins: 10
            visible: win.dragging
            color: Qt.rgba(theme.background.r, theme.background.g, theme.background.b, 0.88)
            border.color: theme.accent
            border.width: 2
            radius: theme.radius
            Label {
                anchors.centerIn: parent
                text: qsTr("Drop to install")
                color: theme.foreground
                font.pixelSize: 24
                font.bold: true
            }
        }
    }

    Connections {
        target: backend
        function onPendingInstallChanged() {
            if (backend.installPending)
                installDialog.open()
        }
        // Success and cancel close the popup; failure leaves it open on
        // the log so the installer’s own words can be read.
        function onInstallingChanged() {
            if (backend.installing) {
                win.installWasRunning = true
                if (!installDialog.opened)
                    installDialog.open()
            } else if (win.installWasRunning && !backend.installFailed) {
                win.installWasRunning = false
                installDialog.close()
            }
        }
    }

    // Asking before anything is removed; Escape and Cancel lose nothing.
    Popup {
        id: confirm
        objectName: "confirm"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 24
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius
        }
        ColumnLayout {
            spacing: 14
            implicitWidth: 560
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            RowLayout {
                Layout.fillWidth: true
                spacing: 16

                Item {
                    Layout.preferredWidth: 52
                    Layout.preferredHeight: 52

                    Image {
                        id: confirmIcon
                        anchors.fill: parent
                        source: win.current ? win.current.iconUrl : ""
                        fillMode: Image.PreserveAspectFit
                        smooth: true
                    }
                    Rectangle {
                        anchors.fill: parent
                        radius: Math.min(12, theme.radius)
                        color: theme.accent
                        visible: confirmIcon.status !== Image.Ready
                        Label {
                            anchors.centerIn: parent
                            text: win.current ? win.current.name.charAt(0).toUpperCase() : ""
                            color: theme.accentForeground
                            font.pixelSize: 24
                            font.bold: true
                        }
                    }
                }

                Label {
                    objectName: "confirmTitle"
                    Layout.fillWidth: true
                    text: qsTr("Remove %1?").arg(win.current ? win.current.name : "")
                    color: theme.foreground
                    font.pixelSize: 20
                    font.bold: true
                    horizontalAlignment: Text.AlignLeft
                    wrapMode: Text.Wrap
                }
            }

            Label {
                Layout.fillWidth: true
                text: win.current && (win.current.source === 2 || win.current.source === 3)
                      ? qsTr("This deletes %1 from this computer. This cannot be undone.")
                        .arg(win.current.source === 3 ? win.current.name : win.current.package)
                      : qsTr("This uninstalls %1 and any packages only it needs. This cannot be undone.")
                        .arg(win.current ? win.current.package : "")
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignLeft
                color: theme.colors.muted || theme.foreground
            }
            Label {
                objectName: "confirmSize"
                Layout.fillWidth: true
                visible: win.current && win.current.size !== ""
                text: qsTr("You will free %1.").arg(win.current ? win.current.size : "")
                color: theme.foreground
                horizontalAlignment: Text.AlignLeft
                font.bold: true
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                spacing: 8
                Button {
                    objectName: "cancelRemove"
                    text: qsTr("Cancel")
                    focusPolicy: Qt.NoFocus
                    Material.roundedScale: theme.radius
                    onClicked: confirm.close()
                }
                Button {
                    id: confirmRemove
                    objectName: "confirmRemove"
                    text: qsTr("Remove")
                    highlighted: true
                    focusPolicy: Qt.NoFocus
                    Material.roundedScale: theme.radius
                    onClicked: {
                        confirm.close()
                        backend.remove(list.currentIndex)
                    }
                    contentItem: Label {
                        text: confirmRemove.text
                        font: confirmRemove.font
                        color: theme.accentForeground
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }
        }
    }

    // What will be installed, decided before any file is touched.
    Popup {
        id: installDialog
        objectName: "installDialog"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        // While an install runs, Escape must not strand it behind a
        // closed popup; the Cancel button is the way out.
        closePolicy: Popup.NoAutoClose
        onClosed: {
            win.installWasRunning = false
            if (backend.installFailed)
                backend.dismissInstallResult()
        }
        padding: 30
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius
        }
        ColumnLayout {
            spacing: 18
            implicitWidth: 640
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            ColumnLayout {
                id: confirmSection
                visible: !backend.installing && !backend.installFailed
                spacing: 14

            RowLayout {
                Layout.fillWidth: true
                spacing: 16

                Rectangle {
                    Layout.preferredWidth: 52
                    Layout.preferredHeight: 52
                    radius: Math.min(12, theme.radius)
                    color: theme.accent
                    Label {
                        anchors.centerIn: parent
                        text: (backend.pendingInstall.name || "").charAt(0).toUpperCase()
                        color: theme.accentForeground
                        font.pixelSize: 24
                        font.bold: true
                    }
                }

                Label {
                    objectName: "installTitle"
                    Layout.fillWidth: true
                    text: qsTr("Install %1?").arg(backend.pendingInstall.name || "")
                    color: theme.foreground
                    font.pixelSize: 20
                    font.bold: true
                    horizontalAlignment: Text.AlignLeft
                    wrapMode: Text.Wrap
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 8
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 16
                    Label {
                        Layout.preferredWidth: 110
                        text: qsTr("Format")
                        color: theme.foreground
                        opacity: 0.55
                        font.pixelSize: 13
                        horizontalAlignment: Text.AlignLeft
                    }
                    Label {
                        Layout.fillWidth: true
                        text: backend.pendingInstall.type === 0 ? qsTr("AppImage") : backend.pendingInstall.type === 1 ? qsTr("Flatpak") : qsTr("Archive")
                        color: theme.foreground
                        font.pixelSize: 14
                        horizontalAlignment: Text.AlignLeft
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 16
                    visible: (backend.pendingInstall.size || "") !== ""
                    Label {
                        Layout.preferredWidth: 110
                        text: qsTr("Installed size")
                        color: theme.foreground
                        opacity: 0.55
                        font.pixelSize: 13
                        horizontalAlignment: Text.AlignLeft
                    }
                    Label {
                        Layout.fillWidth: true
                        text: backend.pendingInstall.size || ""
                        color: theme.foreground
                        font.pixelSize: 14
                        horizontalAlignment: Text.AlignLeft
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 16
                    Label {
                        Layout.preferredWidth: 110
                        text: qsTr("Destination")
                        color: theme.foreground
                        opacity: 0.55
                        font.pixelSize: 13
                        horizontalAlignment: Text.AlignLeft
                    }
                    Label {
                        Layout.fillWidth: true
                        text: backend.pendingInstall.type === 1 ? qsTr("Flatpak user installation") : backend.pendingInstall.destination || ""
                        color: theme.foreground
                        font.pixelSize: 14
                        horizontalAlignment: Text.AlignLeft
                        wrapMode: Text.Wrap
                    }
                }
            }

            Label {
                Layout.fillWidth: true
                visible: backend.pendingInstall.replace === true
                text: qsTr("It will replace the app already installed there.")
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignLeft
                color: theme.colors.muted || theme.foreground
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                spacing: 8
                Button {
                    objectName: "cancelInstall"
                    Layout.preferredHeight: 42
                    Layout.minimumWidth: 118
                    text: qsTr("Cancel")
                    focusPolicy: Qt.NoFocus
                    Material.roundedScale: theme.radius
                    onClicked: {
                        backend.cancelInstall()
                        installDialog.close()
                    }
                }
                Button {
                    id: confirmInstallButton
                    objectName: "confirmInstall"
                    Layout.preferredHeight: 42
                    Layout.minimumWidth: 118
                    text: qsTr("Install")
                    highlighted: true
                    focusPolicy: Qt.NoFocus
                    Material.roundedScale: theme.radius
                    onClicked: backend.install()
                    contentItem: Label {
                        text: confirmInstallButton.text
                        font: confirmInstallButton.font
                        color: theme.accentForeground
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }
            }

            ColumnLayout {
                visible: backend.installing || backend.installFailed
                spacing: 12

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 16
                    Rectangle {
                        Layout.preferredWidth: 56
                        Layout.preferredHeight: 56
                        radius: Math.min(14, theme.radius)
                        color: theme.accent
                        Label {
                            anchors.centerIn: parent
                            text: backend.installName.charAt(0).toUpperCase()
                            color: theme.accentForeground
                            font.pixelSize: 26
                            font.bold: true
                        }
                    }
                    Label {
                        objectName: "installStatus"
                        Layout.fillWidth: true
                        text: backend.status
                        color: theme.foreground
                        font.pixelSize: 20
                        font.bold: true
                        horizontalAlignment: Text.AlignLeft
                        wrapMode: Text.Wrap
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 12
                    Rectangle {
                        id: progressTrack
                        objectName: "installProgressBar"
                        Layout.fillWidth: true
                        Layout.preferredHeight: 12
                        radius: Math.min(6, theme.radius)
                        color: Qt.rgba(theme.colors.selection.r, theme.colors.selection.g, theme.colors.selection.b, 0.45)
                        clip: true
                        Rectangle {
                            anchors.left: parent.left
                            anchors.top: parent.top
                            anchors.bottom: parent.bottom
                            width: backend.installProgress >= 0 ? progressTrack.width * backend.installProgress : progressTrack.width * 0.35
                            radius: Math.min(6, theme.radius)
                            color: theme.accent
                            Behavior on width {
                                NumberAnimation {
                                    duration: 180
                                    easing.type: Easing.OutQuad
                                }
                            }
                            SequentialAnimation on x {
                                running: backend.installProgress < 0
                                loops: Animation.Infinite
                                NumberAnimation {
                                    from: -progressTrack.width * 0.35
                                    to: progressTrack.width
                                    duration: 1100
                                    easing.type: Easing.InOutQuad
                                }
                            }
                        }
                    }
                    Label {
                        visible: backend.installProgress >= 0
                        text: Math.round(backend.installProgress * 100) + "%"
                        color: theme.foreground
                        font.pixelSize: 14
                        font.bold: true
                    }
                }
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.max(140, Math.min(230, win.height * 0.3))
                    radius: Math.min(4, theme.radius)
                    color: "transparent"
                    border.color: theme.colors.selection
                    Flickable {
                        id: logFlick
                        anchors.fill: parent
                        anchors.margins: 10
                        clip: true
                        contentHeight: logText.paintedHeight
                        boundsBehavior: Flickable.StopAtBounds
                        Text {
                            id: logText
                            width: logFlick.width
                            text: backend.installLog
                            wrapMode: Text.Wrap
                            font.family: "monospace"
                            font.pixelSize: 13
                            color: theme.foreground
                            opacity: 0.8
                            onPaintedHeightChanged: logFlick.contentY = Math.max(0, logFlick.contentHeight - logFlick.height)
                        }
                    }
                }
                RowLayout {
                    Layout.alignment: Qt.AlignRight
                    spacing: 8
                    Button {
                        objectName: "cancelRunningInstall"
                        Layout.preferredHeight: 42
                        Layout.minimumWidth: 118
                        text: qsTr("Cancel")
                        visible: backend.installing
                        focusPolicy: Qt.NoFocus
                        Material.roundedScale: theme.radius
                        onClicked: backend.cancelInstall()
                    }
                    Button {
                        id: closeInstallButton
                        objectName: "closeInstall"
                        Layout.preferredHeight: 42
                        Layout.minimumWidth: 118
                        visible: backend.installFailed
                        text: qsTr("Close")
                        highlighted: true
                        focusPolicy: Qt.NoFocus
                        Material.roundedScale: theme.radius
                        onClicked: {
                            installDialog.close()
                            backend.dismissInstallResult()
                        }
                        contentItem: Label {
                            text: closeInstallButton.text
                            font: closeInstallButton.font
                            color: theme.accentForeground
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                    }
                }
            }
        }
    }

    Popup {
        id: help
        objectName: "help"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 24
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius
        }

        ColumnLayout {
            spacing: 8
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Label {
                text: qsTr("Shortcuts")
                font.pixelSize: 20
                font.bold: true
                Layout.bottomMargin: 8
            }
            Repeater {
                model: [
                    { keys: "F1 / Ctrl+?", action: qsTr("Show or hide the shortcuts") },
                    { keys: "Ctrl+Q", action: qsTr("Quit") },
                    { keys: "Ctrl+R", action: qsTr("Refresh the list") },
                    { keys: "Ctrl+I", action: qsTr("Install a file") },
                    { keys: "Up / Down", action: qsTr("Move the selection") },
                    { keys: "Return / Delete", action: qsTr("Remove the selected app") }
                ]
                delegate: RowLayout {
                    required property var modelData
                    spacing: 24
                    Label {
                        Layout.preferredWidth: 110
                        text: modelData.keys
                        color: theme.accent
                        font.bold: true
                    }
                    Label { text: modelData.action }
                }
            }
        }
    }
}
