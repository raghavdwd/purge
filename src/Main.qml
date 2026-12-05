import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 1000
    height: 680
    minimumWidth: 720
    minimumHeight: 480
    visible: true
    title: "Purge"
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    // This is an app you type into, so the bare keys stay free while searching.
    readonly property bool typing: search.activeFocus || confirm.opened || help.opened
    readonly property bool hasSelection: list.currentIndex >= 0 && list.count > 0
    // The model can change while the row stays selected, so details follow its
    // revision too, not only the selection.
    property int modelRevision: backend.revision
    readonly property var current: win.hasSelection && modelRevision >= 0 ? backend.details(list.currentIndex) : null

    Shortcut { sequence: "F1"; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Ctrl+?"; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Ctrl+Q"; onActivated: Qt.quit() }
    Shortcut { sequence: "Ctrl+R"; enabled: !win.typing; onActivated: backend.refresh() }
    Shortcut {
        sequence: "Escape"
        enabled: !confirm.opened && !help.opened
        onActivated: {
            search.text = ""
            list.forceActiveFocus()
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
            anchors.margins: 16
            spacing: 12

            RowLayout {
                Layout.fillWidth: true
                spacing: 12

                Label {
                    text: "Purge"
                    font.pixelSize: 22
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
                spacing: 12

                // The list of installed applications.
                Rectangle {
                    Layout.preferredWidth: 340
                    Layout.fillHeight: true
                    color: theme.colors.lighter_background || theme.background
                    border.color: theme.colors.selection
                    radius: theme.radius

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: 8
                        spacing: 4

                        Label {
                            objectName: "count"
                            Layout.fillWidth: true
                            text: qsTr("%Ln applications", "", list.count)
                            color: theme.colors.muted || theme.foreground
                        }

                        ListView {
                            id: list
                            objectName: "list"
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            clip: true
                            model: backend.apps
                            onCountChanged: if (count > 0 && currentIndex < 0) currentIndex = 0
                            delegate: Rectangle {
                                required property string name
                                required property string icon
                                required property string packageName
                                required property int source
                                required property int index

                                width: ListView.view.width
                                height: 56
                                radius: Math.min(4, theme.radius)
                                color: ListView.isCurrentItem ? theme.colors.selection : "transparent"

                                Rectangle {
                                    id: avatar
                                    anchors.left: parent.left
                                    anchors.leftMargin: 10
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 34
                                    height: 34
                                    radius: Math.min(8, theme.radius)
                                    color: theme.accent
                                    Label {
                                        anchors.centerIn: parent
                                        text: name.charAt(0).toUpperCase()
                                        color: theme.accentForeground
                                        font.bold: true
                                    }
                                }

                                ColumnLayout {
                                    anchors.left: avatar.right
                                    anchors.leftMargin: 10
                                    anchors.right: parent.right
                                    anchors.rightMargin: 10
                                    anchors.verticalCenter: parent.verticalCenter
                                    spacing: 0
                                    Label {
                                        Layout.fillWidth: true
                                        text: name
                                        elide: Text.ElideRight
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        text: source === 0 ? qsTr("Arch package") : qsTr("Flatpak")
                                        color: theme.colors.muted || theme.foreground
                                        font.pixelSize: 12
                                        elide: Text.ElideRight
                                    }
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    preventStealing: true
                                    onClicked: list.currentIndex = index
                                    onDoubleClicked: confirm.open()
                                }
                            }
                        }

                        Label {
                            Layout.fillWidth: true
                            Layout.alignment: Qt.AlignHCenter
                            visible: list.count === 0 && !backend.busy
                            horizontalAlignment: Text.AlignHCenter
                            wrapMode: Text.Wrap
                            text: qsTr("No applications found")
                            color: theme.colors.muted || theme.foreground
                        }
                    }
                }

                // What the selection will remove.
                Rectangle {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    color: theme.colors.lighter_background || theme.background
                    border.color: theme.colors.selection
                    radius: theme.radius

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: 24
                        spacing: 10

                        Label {
                            objectName: "detailName"
                            visible: win.hasSelection
                            Layout.fillWidth: true
                            text: win.current ? win.current.name : ""
                            font.pixelSize: 28
                            font.bold: true
                            elide: Text.ElideRight
                        }
                        Label {
                            objectName: "detailSource"
                            visible: win.hasSelection
                            Layout.fillWidth: true
                            text: win.current && win.current.source === 0 ? qsTr("Arch package") : qsTr("Flatpak")
                            color: theme.accent
                        }
                        Label {
                            objectName: "detailPackage"
                            visible: win.hasSelection
                            Layout.fillWidth: true
                            text: qsTr("Package: %1").arg(win.current ? win.current.package : "")
                            color: theme.colors.muted || theme.foreground
                            wrapMode: Text.Wrap
                        }
                        Label {
                            objectName: "detailHint"
                            visible: !win.hasSelection
                            Layout.fillWidth: true
                            Layout.alignment: Qt.AlignHCenter
                            horizontalAlignment: Text.AlignHCenter
                            wrapMode: Text.Wrap
                            text: qsTr("Select an application")
                            color: theme.colors.muted || theme.foreground
                        }

                        Item { Layout.fillHeight: true }

                        Label {
                            objectName: "status"
                            Layout.fillWidth: true
                            text: backend.status
                            color: theme.colors.muted || theme.foreground
                            wrapMode: Text.Wrap
                        }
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
            spacing: 16
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Label {
                objectName: "confirmTitle"
                Layout.fillWidth: true
                text: qsTr("Remove %1?").arg(win.current ? win.current.name : "")
                font.pixelSize: 20
                font.bold: true
                wrapMode: Text.Wrap
            }
            Label {
                Layout.fillWidth: true
                text: qsTr("This uninstalls %1 and any packages only it needs. This cannot be undone.")
                      .arg(win.current ? win.current.package : "")
                wrapMode: Text.Wrap
                color: theme.colors.muted || theme.foreground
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
                    { keys: "Up / Down", action: qsTr("Move the selection") },
                    { keys: "Return", action: qsTr("Remove the selected app") }
                ]
                delegate: RowLayout {
                    required property var modelData
                    spacing: 24
                    Label {
                        Layout.preferredWidth: 88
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
