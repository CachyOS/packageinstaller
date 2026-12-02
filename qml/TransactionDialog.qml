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
    property bool optionalsExpanded: false
    property bool optionalsInitialized: false

    visible: phase !== Transaction.Idle
    onVisibleChanged: if (visible) showLog = false
    closePolicy: Popup.NoAutoClose
    maxWidth: 640

    Connections {
        target: root.tx
        function onStateChanged() {
            if (root.phase === Transaction.Idle) {
                root.optionalsInitialized = false
            } else if (root.phase === Transaction.Confirm) {
                root.showLog = false
                middleScroll.contentY = 0
                if (!root.optionalsInitialized) {
                    root.optionalsExpanded = root.tx.hasPrecheckedOptionals
                    root.optionalsInitialized = true
                }
                body.forceActiveFocus()
            } else if (root.phase === Transaction.Finished) {
                body.forceActiveFocus()
            }
        }
    }

    contentItem: Column {
        id: body
        spacing: 16
        focus: true

        // Esc leaves the dialog where a button does so without harm: it cancels before the
        // start and closes the result. A running transaction is only stopped on purpose.
        Keys.onEscapePressed: {
            if (root.phase === Transaction.Planning || root.phase === Transaction.Confirm) {
                root.tx.cancel()
            } else if (root.phase === Transaction.Finished) {
                root.tx.dismiss()
            }
        }

        Heading {
            id: titleHeading
            width: body.width
            text: root.tx.title
            elide: Text.ElideRight
        }

        Flickable {
            id: middleScroll

            readonly property real availableHeight: Math.max(120,
                root.maxHeight - 2 * root.padding - titleHeading.height - buttonRow.height - 2 * body.spacing)

            width: body.width
            height: Math.min(middleContent.height, availableHeight)
            contentHeight: middleContent.height
            clip: true
            interactive: contentHeight > height
            boundsBehavior: Flickable.StopAtBounds

            ScrollBar.vertical: ScrollBar {
                policy: middleScroll.interactive ? ScrollBar.AsNeeded : ScrollBar.AlwaysOff
            }

            Column {
                id: middleContent
                width: middleScroll.width
                spacing: 16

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
                    width: middleContent.width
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

                    Notice {
                        visible: !root.hasPlanError && root.tx.hasConflicts
                        width: confirm.width
                        tone: root.tx.destructiveConflict ? Notice.Danger : Notice.Warning
                        text: root.tx.conflictNotice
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
                        height: Math.min(contentHeight, root.optionalsExpanded && root.tx.optionalCount > 0 ? 160 : 240)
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
                                color: planRow.modelData.removing && planRow.modelData.conflict ? Look.danger : Look.text
                                font.weight: planRow.modelData.requested ? Font.DemiBold : Font.Normal
                                elide: Text.ElideRight
                            }

                            Muted {
                                id: planVersion
                                anchors.right: planBadge.visible ? planBadge.left : planRow.right
                                anchors.rightMargin: planBadge.visible ? 10 : 14
                                anchors.verticalCenter: planRow.verticalCenter
                                text: planRow.modelData.version
                            }

                            Pill {
                                id: planBadge
                                visible: root.tx.mixedPlan && (planRow.modelData.removing || planRow.modelData.requested)
                                anchors.right: planRow.right
                                anchors.rightMargin: 14
                                anchors.verticalCenter: planRow.verticalCenter
                                text: planRow.modelData.removing
                                    ? (planRow.modelData.conflict ? qsTr("Remove") : qsTr("Replaced"))
                                    : (root.upgrade ? qsTr("Update") : qsTr("Install"))
                                color: planRow.modelData.removing
                                    ? (planRow.modelData.conflict ? Look.dangerSoft : Look.surfaceAlt)
                                    : Look.accentSoft
                                ink: planRow.modelData.removing
                                    ? (planRow.modelData.conflict ? Look.danger : Look.textMuted)
                                    : Look.accent
                            }
                        }
                    }

                    Column {
                        visible: root.tx.optionalCount > 0
                        width: confirm.width
                        spacing: 8

                        AbstractButton {
                            id: optHeader
                            width: confirm.width
                            height: 38
                            Accessible.role: Accessible.Button
                            Accessible.name: optHeaderLabel.text
                            onClicked: root.optionalsExpanded = !root.optionalsExpanded

                            HoverHandler {
                                cursorShape: Qt.PointingHandCursor
                            }

                            background: Rectangle {
                                radius: Look.radiusSmall
                                color: optHeader.hovered ? Look.surfaceHover : Look.surfaceAlt
                                border.width: optHeader.visualFocus ? 2 : 1
                                border.color: optHeader.visualFocus ? Look.accent : Look.border
                            }

                            Row {
                                anchors.left: parent.left
                                anchors.leftMargin: 12
                                anchors.right: optBusy.left
                                anchors.rightMargin: 8
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: 8

                                Glyph {
                                    anchors.verticalCenter: parent.verticalCenter
                                    size: 14
                                    color: Look.textMuted
                                    path: root.optionalsExpanded ? "M6 9l6 6 6-6" : "M9 6l6 6-6 6"
                                }

                                PlainText {
                                    id: optHeaderLabel
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: parent.width - 22
                                    text: root.tx.selectedOptionalCount > 0
                                        ? qsTr("Optional add-ons (%1 of %2 selected)").arg(root.tx.selectedOptionalCount).arg(root.tx.optionalCount)
                                        : qsTr("Optional add-ons (%1 available)").arg(root.tx.optionalCount)
                                    font.weight: Font.DemiBold
                                    elide: Text.ElideRight
                                }
                            }

                            BusyIndicator {
                                id: optBusy
                                anchors.right: parent.right
                                anchors.rightMargin: 10
                                anchors.verticalCenter: parent.verticalCenter
                                width: 16
                                height: 16
                                visible: root.tx.replanning
                                running: visible
                            }
                        }

                        Rectangle {
                            visible: root.optionalsExpanded
                            width: confirm.width
                            height: Math.min(optionalsList.contentHeight + 8, 184)
                            radius: Look.radiusSmall
                            color: Look.surface
                            border.width: 1
                            border.color: Look.border

                            ListView {
                                id: optionalsList
                                anchors.fill: parent
                                anchors.margins: 4
                                clip: true
                                boundsBehavior: Flickable.StopAtBounds
                                model: root.tx.optionals

                                ScrollBar.vertical: ScrollBar {}

                                delegate: AbstractButton {
                                    id: optRow

                                    required property string name
                                    required property string description
                                    required property bool selected
                                    required property bool companion

                                    width: ListView.view.width
                                    height: optRow.description.length > 0 ? 48 : 34
                                    Accessible.role: Accessible.CheckBox
                                    Accessible.name: optRow.name
                                    Accessible.checkable: true
                                    Accessible.checked: optRow.selected
                                    onClicked: root.tx.toggleOptional(optRow.name)

                                    HoverHandler {
                                        cursorShape: Qt.PointingHandCursor
                                    }

                                    background: Rectangle {
                                        radius: Look.radiusSmall - 2
                                        color: optRow.hovered ? Look.surfaceHover : "transparent"
                                        border.width: optRow.visualFocus ? 1 : 0
                                        border.color: Look.accent
                                    }

                                    Rectangle {
                                        id: optBox
                                        x: 10
                                        y: optRow.description.length > 0 ? 10 : (optRow.height - height) / 2
                                        width: 18
                                        height: 18
                                        radius: 4
                                        color: optRow.selected ? Look.accent : Look.surface
                                        border.width: optRow.selected ? 0 : 1
                                        border.color: Look.textMuted

                                        Glyph {
                                            anchors.centerIn: parent
                                            visible: optRow.selected
                                            size: 14
                                            strokeWidth: 2.6
                                            color: Look.onAccent
                                            path: "M5 12.5l4.5 4.5L19 7"
                                        }
                                    }

                                    Column {
                                        anchors.left: optBox.right
                                        anchors.leftMargin: 10
                                        anchors.right: optRow.right
                                        anchors.rightMargin: 12
                                        anchors.verticalCenter: optRow.verticalCenter
                                        spacing: 2

                                        Row {
                                            id: optNameRow
                                            width: parent.width
                                            spacing: 8

                                            PlainText {
                                                anchors.verticalCenter: parent.verticalCenter
                                                width: Math.min(implicitWidth, optNameRow.width - (optRecPill.visible ? optRecPill.width + 8 : 0))
                                                text: optRow.name
                                                font.weight: Font.DemiBold
                                                elide: Text.ElideRight
                                            }

                                            Pill {
                                                id: optRecPill
                                                anchors.verticalCenter: parent.verticalCenter
                                                visible: optRow.companion
                                                text: qsTr("Recommended")
                                                color: Look.accentSoft
                                                ink: Look.accent
                                            }
                                        }

                                        Muted {
                                            visible: optRow.description.length > 0
                                            width: parent.width
                                            text: optRow.description
                                            font.pixelSize: Look.fontSmall
                                            elide: Text.ElideRight
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                Column {
                    id: progressArea
                    visible: root.phase === Transaction.Running || root.phase === Transaction.Finished
                    width: middleContent.width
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
                }

                Rectangle {
                    id: logBox
                    // open by default only when the log is the sole explanation of a failure
                    visible: (root.phase === Transaction.Running || root.phase === Transaction.Finished || root.phase === Transaction.Confirm)
                        && (root.showLog || root.failedSilently)
                    width: middleContent.width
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
            }
        }

        Row {
            id: buttonRow
            anchors.right: body.right
            spacing: 10

            PillButton {
                visible: root.phase === Transaction.Running
                    || (root.phase === Transaction.Finished && !root.failedSilently)
                    || (root.phase === Transaction.Confirm && logView.count > 0)
                tone: "soft"
                text: root.showLog ? qsTr("Hide details") : qsTr("Show details")
                onClicked: root.showLog = !root.showLog
            }

            PillButton {
                visible: logBox.visible && logView.count > 0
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
                tone: (root.removes || root.tx.destructiveConflict) ? "danger" : "primary"
                text: root.tx.confirmLabel
                enabled: !root.awaitsNotice && !root.tx.replanning
                onClicked: root.tx.confirm()
            }

            PillButton {
                visible: root.phase === Transaction.Finished
                text: qsTr("Close")
                onClicked: root.tx.dismiss()
            }
        }
    }
}
