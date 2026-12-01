pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import CachyOS.PackageInstaller

Dialog {
    id: root

    readonly property Transaction tx: Backend.transaction
    readonly property int phase: tx.state
    readonly property bool hasPlanError: tx.planError.length > 0
    readonly property bool removes: tx.kind === Transaction.Remove || tx.kind === Transaction.FlatpakRemove
    /// pacman accepts an update notice by itself, so an upgrade waits until it can be read here
    readonly property bool upgrade: tx.kind === Transaction.Upgrade
    readonly property bool awaitsNotice: upgrade && Backend.updateNotice.checking
    readonly property bool failedSilently: phase === Transaction.Finished && !tx.success && tx.failureReason.length === 0
    property bool showLog: false
    property bool minimized: false

    function expand(withLog: bool): void {
        if (withLog)
            showLog = true;
        minimized = false;
    }

    visible: phase !== Transaction.Idle && !minimized
    onPhaseChanged: {
        if (phase === Transaction.Idle || phase === Transaction.Planning || phase === Transaction.Confirm) {
            minimized = false;
            showLog = false;
        } else if (phase === Transaction.Running) {
            minimized = true;
        }
    }
    closePolicy: Popup.NoAutoClose
    maxWidth: 640

    contentItem: Column {
        id: body
        spacing: 16
        focus: true

        // Esc leaves the dialog where a button does so without harm: it cancels before the
        // start, minimizes while running, and closes the result.
        Keys.onEscapePressed: {
            if (root.phase === Transaction.Planning || root.phase === Transaction.Confirm) {
                root.tx.cancel()
            } else if (root.phase === Transaction.Running) {
                root.minimized = true
            } else if (root.phase === Transaction.Finished) {
                root.tx.dismiss()
            }
        }

        Heading {
            width: body.width
            text: root.tx.title
            elide: Text.ElideRight
        }

        Row {
            id: planning
            visible: root.phase === Transaction.Planning
            spacing: 12

            BusyIndicator {
                width: 28
                height: 28
                running: planning.visible
            }

            Muted {
                anchors.verticalCenter: planning.verticalCenter
                text: qsTr("Working out what will change…")
                font.pixelSize: Look.fontBody
            }
        }

        Column {
            id: confirm
            visible: root.phase === Transaction.Confirm
            width: body.width
            spacing: 12

            // pacman can be verbose; never let the message push the buttons off the window
            Flickable {
                visible: root.hasPlanError
                width: confirm.width
                height: Math.min(planError.implicitHeight, 220)
                contentHeight: planError.implicitHeight
                clip: true
                boundsBehavior: Flickable.StopAtBounds

                ScrollBar.vertical: ScrollBar {}

                PlainText {
                    id: planError
                    width: confirm.width - Look.gutter
                    text: root.tx.planError
                    color: Look.danger
                    wrapMode: Text.WordWrap
                }
            }

            Muted {
                visible: !root.hasPlanError
                width: confirm.width
                text: root.awaitsNotice ? qsTr("Looking for an update notice…") : root.tx.summary
                font.pixelSize: Look.fontBody
                wrapMode: Text.WordWrap
            }

            Column {
                visible: root.upgrade && !root.hasPlanError
                width: confirm.width
                spacing: 12

                UpdateNoticeBox {
                    width: confirm.width
                    maxHeight: 260
                }

                Notice {
                    visible: !root.awaitsNotice && Backend.updateNotice.failed
                    width: confirm.width
                    text: qsTr("The update notices could not be checked. If CachyOS published one, it will only appear in the details of this update.")
                }
            }

            ListView {
                visible: count > 0
                width: confirm.width
                height: Math.min(contentHeight, 260)
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                model: root.tx.plan

                ScrollBar.vertical: ScrollBar {}

                delegate: Item {
                    id: planRow

                    required property planEntry modelData

                    width: ListView.view.width
                    height: 30

                    PlainText {
                        anchors.left: planRow.left
                        anchors.right: planVersion.left
                        anchors.rightMargin: 12
                        anchors.verticalCenter: planRow.verticalCenter
                        text: planRow.modelData.name
                        font.weight: planRow.modelData.requested ? Font.DemiBold : Font.Normal
                        elide: Text.ElideRight
                    }

                    Muted {
                        id: planVersion
                        anchors.right: planRow.right
                        anchors.rightMargin: 14
                        anchors.verticalCenter: planRow.verticalCenter
                        text: planRow.modelData.version
                    }
                }
            }
        }

        Column {
            id: progressArea
            visible: root.phase === Transaction.Running || root.phase === Transaction.Finished
            width: body.width
            spacing: 12

            ProgressBar {
                id: progress
                visible: root.phase === Transaction.Running
                width: progressArea.width
                indeterminate: true

                background: Rectangle {
                    implicitHeight: 6
                    radius: 3
                    color: Look.surfaceAlt
                }

                contentItem: Item {
                    implicitHeight: 6
                    clip: true

                    Rectangle {
                        width: progress.width * 0.3
                        height: 6
                        radius: 3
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

            PlainText {
                visible: root.phase === Transaction.Finished
                width: progressArea.width
                text: root.tx.success ? qsTr("Done.")
                    : root.tx.failureReason.length > 0 ? root.tx.failureReason : qsTr("The operation did not complete.")
                wrapMode: Text.WordWrap
                color: root.tx.success ? Look.accent : Look.danger
                font.pixelSize: Look.fontTitle
                font.weight: Font.DemiBold
            }

            Muted {
                visible: root.phase === Transaction.Running
                width: progressArea.width
                text: root.tx.lastLine
                elide: Text.ElideRight
            }

            Rectangle {
                // open by default only when the log is the sole explanation of a failure
                visible: root.showLog || root.failedSilently
                width: progressArea.width
                height: 240
                radius: Look.radiusSmall
                color: Look.window
                border.width: 1
                border.color: Look.border

                ListView {
                    id: logView
                    anchors.fill: parent
                    anchors.margins: 1
                    leftMargin: 10
                    rightMargin: 10
                    topMargin: 10
                    bottomMargin: 10
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    reuseItems: true
                    model: root.tx.log

                    ScrollBar.vertical: ScrollBar {}

                    delegate: PlainText {
                        required property string display

                        width: logView.width - 20
                        text: display
                        font.family: "monospace"
                        font.pixelSize: Look.fontSmall
                        wrapMode: Text.WrapAnywhere
                    }

                    // rows get their text only after they are inserted, so wait until they are laid out
                    onCountChanged: Qt.callLater(positionViewAtEnd)
                }
            }

            Rectangle {
                visible: root.tx.queueCount > 0
                width: progressArea.width
                implicitHeight: dialogQueueCol.implicitHeight + 20
                radius: Look.radiusSmall
                color: Look.window
                border.width: 1
                border.color: Look.border

                Column {
                    id: dialogQueueCol
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: 10
                    spacing: 6

                    Item {
                        width: dialogQueueCol.width
                        height: queueHeading.implicitHeight

                        Muted {
                            id: queueHeading
                            text: qsTr("Queued (%1)").arg(root.tx.queueCount)
                            font.pixelSize: Look.fontSmall
                            font.weight: Font.DemiBold
                        }

                        AbstractButton {
                            id: clearQueueBtn
                            anchors.right: parent.right
                            anchors.verticalCenter: queueHeading.verticalCenter
                            text: qsTr("Clear")
                            onClicked: root.tx.clearQueue()

                            contentItem: PlainText {
                                text: clearQueueBtn.text
                                font.pixelSize: Look.fontSmall
                                color: clearQueueBtn.hovered ? Look.text : Look.textMuted
                            }

                            HoverHandler {
                                cursorShape: Qt.PointingHandCursor
                            }
                        }
                    }

                    ListView {
                        width: dialogQueueCol.width
                        height: Math.min(contentHeight, 120)
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds
                        model: root.tx.queue

                        ScrollBar.vertical: ScrollBar {}

                        delegate: Item {
                            id: dialogQueueRow

                            required property queuedEntry modelData
                            required property int index

                            width: ListView.view.width
                            height: 28

                            PlainText {
                                anchors.left: dialogQueueRow.left
                                anchors.right: dialogRemoveQueuedBtn.left
                                anchors.rightMargin: 8
                                anchors.verticalCenter: dialogQueueRow.verticalCenter
                                text: dialogQueueRow.modelData.title
                                elide: Text.ElideRight
                            }

                            AbstractButton {
                                id: dialogRemoveQueuedBtn
                                width: 24
                                height: 24
                                anchors.right: dialogQueueRow.right
                                anchors.verticalCenter: dialogQueueRow.verticalCenter
                                Accessible.name: qsTr("Remove from queue")
                                onClicked: root.tx.removeQueued(dialogQueueRow.index)

                                background: Rectangle {
                                    radius: 12
                                    color: dialogRemoveQueuedBtn.hovered ? Look.surfaceAlt : "transparent"
                                }

                                contentItem: Glyph {
                                    anchors.centerIn: parent
                                    size: 14
                                    path: "M7 7l10 10M17 7L7 17"
                                    color: dialogRemoveQueuedBtn.hovered ? Look.text : Look.textMuted
                                }

                                HoverHandler {
                                    cursorShape: Qt.PointingHandCursor
                                }
                            }
                        }
                    }
                }
            }
        }

        Row {
            anchors.right: body.right
            spacing: 10

            PillButton {
                visible: root.phase === Transaction.Running
                tone: "soft"
                text: qsTr("Minimize")
                onClicked: root.minimized = true
            }

            PillButton {
                visible: root.phase === Transaction.Running || (root.phase === Transaction.Finished && !root.failedSilently)
                tone: "soft"
                text: root.showLog ? qsTr("Hide details") : qsTr("Show details")
                onClicked: root.showLog = !root.showLog
            }

            PillButton {
                visible: root.showLog && logView.count > 0
                tone: "soft"
                text: qsTr("Copy log")
                onClicked: root.tx.copyLog()
            }

            PillButton {
                visible: root.phase === Transaction.Planning || root.phase === Transaction.Confirm || root.tx.cancellable
                tone: "soft"
                text: root.phase !== Transaction.Running ? qsTr("Cancel")
                    : root.tx.kind === Transaction.AurInstall ? qsTr("Stop build") : qsTr("Stop")
                onClicked: root.tx.cancel()
            }

            PillButton {
                visible: root.phase === Transaction.Confirm && !root.hasPlanError
                tone: root.removes ? "danger" : "primary"
                text: root.tx.confirmLabel
                enabled: !root.awaitsNotice
                onClicked: root.tx.confirm()
            }

            PillButton {
                visible: root.phase === Transaction.Finished
                text: root.tx.queueCount > 0 ? qsTr("Continue queue") : qsTr("Close")
                onClicked: root.tx.dismiss()
            }
        }
    }
}
