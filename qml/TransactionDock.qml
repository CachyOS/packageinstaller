pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import CachyOS.PackageInstaller

Rectangle {
    id: root

    readonly property Transaction tx: Backend.transaction
    readonly property int phase: tx.state
    readonly property bool running: phase === Transaction.Running
    readonly property bool finished: phase === Transaction.Finished
    readonly property bool onLeft: Look.settings.progressCorner === "left"

    signal expandRequested(bool withLog)

    component IconButton: AbstractButton {
        id: btn

        required property string glyph
        property color ink: Look.textMuted

        implicitWidth: 28
        implicitHeight: 28

        background: Rectangle {
            radius: 14
            color: btn.hovered ? Look.surfaceAlt : "transparent"
            border.width: btn.visualFocus ? 2 : 0
            border.color: Look.text
        }

        contentItem: Glyph {
            anchors.centerIn: parent
            path: btn.glyph
            size: 15
            color: btn.hovered ? Look.text : btn.ink
        }

        HoverHandler {
            cursorShape: Qt.PointingHandCursor
        }
    }

    implicitHeight: body.implicitHeight + 28
    radius: Look.radius
    color: Look.surface
    border.width: finished ? 2 : 1
    border.color: finished ? (tx.success ? Look.accent : Look.danger)
        : bodyHover.hovered ? Look.accent : Look.border

    HoverHandler {
        id: bodyHover
    }

    // Consume pointer clicks so they do not fall through to the page below; clicking the card expands it.
    MouseArea {
        anchors.fill: parent
        cursorShape: Qt.PointingHandCursor
        onClicked: root.expandRequested(false)
    }

    Column {
        id: body
        anchors.left: root.left
        anchors.right: root.right
        anchors.top: root.top
        anchors.margins: 14
        spacing: 10

        Item {
            id: header
            width: body.width
            height: 28

            Item {
                id: statusIcon
                width: 20
                height: 20
                anchors.left: header.left
                anchors.verticalCenter: header.verticalCenter

                Glyph {
                    anchors.centerIn: parent
                    visible: root.running
                    size: 18
                    path: "M12 3a9 9 0 1 1-6.36 2.64"
                    color: Look.accent

                    RotationAnimator on rotation {
                        from: 0
                        to: 360
                        duration: 900
                        loops: Animation.Infinite
                        running: root.running
                    }
                }

                Glyph {
                    anchors.centerIn: parent
                    visible: root.finished
                    size: 18
                    path: root.tx.success
                        ? "M5 13l4 4L19 7"
                        : "M12 8v5M12 16.5v.5M12 3a9 9 0 1 0 0 18a9 9 0 0 0 0-18z"
                    color: root.tx.success ? Look.accent : Look.danger
                }
            }

            PlainText {
                anchors.left: statusIcon.right
                anchors.leftMargin: 10
                anchors.right: headerActions.left
                anchors.rightMargin: 8
                anchors.verticalCenter: header.verticalCenter
                text: root.tx.title
                font.weight: Font.DemiBold
                elide: Text.ElideRight
            }

            Row {
                id: headerActions
                anchors.right: header.right
                anchors.verticalCenter: header.verticalCenter
                spacing: 4

                IconButton {
                    glyph: root.onLeft
                        ? "M5 12h14M13 6l6 6l-6 6"
                        : "M19 12H5M11 6l-6 6l6 6"
                    Accessible.name: root.onLeft ? qsTr("Move to bottom right") : qsTr("Move to bottom left")
                    ToolTip.visible: hovered
                    ToolTip.delay: 500
                    ToolTip.text: Accessible.name
                    onClicked: Look.settings.progressCorner = root.onLeft ? "right" : "left"
                }

                IconButton {
                    glyph: "M15 3h6v6M9 21H3v-6M21 3l-7 7M3 21l7-7"
                    Accessible.name: qsTr("Expand")
                    ToolTip.visible: hovered
                    ToolTip.delay: 500
                    ToolTip.text: Accessible.name
                    onClicked: root.expandRequested(false)
                }

                IconButton {
                    visible: root.finished
                    glyph: "M6 6l12 12M18 6L6 18"
                    Accessible.name: qsTr("Close")
                    ToolTip.visible: hovered
                    ToolTip.delay: 500
                    ToolTip.text: Accessible.name
                    onClicked: root.tx.dismiss()
                }
            }
        }

        ProgressBar {
            id: progress
            visible: root.running
            width: body.width
            indeterminate: true

            background: Rectangle {
                implicitHeight: 5
                radius: 2.5
                color: Look.surfaceAlt
            }

            contentItem: Item {
                implicitHeight: 5
                clip: true

                Rectangle {
                    width: progress.width * 0.3
                    height: 5
                    radius: 2.5
                    color: Look.accent

                    XAnimator on x {
                        from: -progress.width * 0.3
                        to: progress.width
                        duration: 1400
                        loops: Animation.Infinite
                        running: progress.visible
                    }
                }
            }
        }

        Muted {
            visible: root.running
            width: body.width
            text: root.tx.lastLine.length > 0 ? root.tx.lastLine : qsTr("Running…")
            font.pixelSize: Look.fontSmall
            wrapMode: Text.Wrap
            maximumLineCount: 2
            elide: Text.ElideRight
        }

        PlainText {
            visible: root.finished
            width: body.width
            text: root.tx.success ? qsTr("Done.")
                : root.tx.failureReason.length > 0 ? root.tx.failureReason : qsTr("The operation did not complete.")
            color: root.tx.success ? Look.accent : Look.danger
            font.pixelSize: Look.fontLabel
            font.weight: Font.DemiBold
            wrapMode: Text.WordWrap
            maximumLineCount: 2
            elide: Text.ElideRight
        }

        Rectangle {
            visible: root.tx.queueCount > 0
            width: body.width
            implicitHeight: queueCol.implicitHeight + 16
            radius: Look.radiusSmall
            color: Look.window
            border.width: 1
            border.color: Look.border

            Column {
                id: queueCol
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 8
                spacing: 4

                Muted {
                    text: qsTr("Up next (%1)").arg(root.tx.queueCount)
                    font.pixelSize: Look.fontCaption
                    font.weight: Font.DemiBold
                }

                ListView {
                    width: queueCol.width
                    height: Math.min(contentHeight, 96)
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    model: root.tx.queue

                    ScrollBar.vertical: ScrollBar {}

                    delegate: Item {
                        id: queueRow

                        required property queuedEntry modelData
                        required property int index

                        width: ListView.view.width
                        height: 24

                        PlainText {
                            anchors.left: queueRow.left
                            anchors.right: removeQueuedBtn.left
                            anchors.rightMargin: 6
                            anchors.verticalCenter: queueRow.verticalCenter
                            text: queueRow.modelData.title
                            font.pixelSize: Look.fontSmall
                            elide: Text.ElideRight
                        }

                        IconButton {
                            id: removeQueuedBtn
                            implicitWidth: 22
                            implicitHeight: 22
                            anchors.right: queueRow.right
                            anchors.verticalCenter: queueRow.verticalCenter
                            glyph: "M7 7l10 10M17 7L7 17"
                            Accessible.name: qsTr("Remove from queue")
                            ToolTip.visible: hovered
                            ToolTip.delay: 500
                            ToolTip.text: Accessible.name
                            onClicked: root.tx.removeQueued(queueRow.index)
                        }
                    }
                }
            }
        }

        Row {
            anchors.right: body.right
            spacing: 8

            PillButton {
                size: "small"
                tone: "soft"
                text: qsTr("Details")
                onClicked: root.expandRequested(true)
            }

            PillButton {
                visible: root.tx.cancellable
                size: "small"
                tone: "soft"
                text: root.tx.kind === Transaction.AurInstall ? qsTr("Stop build") : qsTr("Stop")
                onClicked: root.tx.cancel()
            }

            PillButton {
                visible: root.finished
                size: "small"
                tone: "primary"
                text: root.tx.queueCount > 0 ? qsTr("Continue queue") : qsTr("Close")
                onClicked: root.tx.dismiss()
            }
        }
    }
}
