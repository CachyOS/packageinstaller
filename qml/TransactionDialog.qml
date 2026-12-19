pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import CachyOS.PackageInstaller

Dialog {
    id: root

    readonly property Transaction tx: Backend.transaction
    readonly property int phase: tx.state
    readonly property bool hasPlanError: tx.planError.length > 0
    readonly property bool reviewing: phase === Transaction.Confirm || tx.replanning
    readonly property bool replacing: tx.replacements.length > 0
    readonly property bool removes: tx.kind === Transaction.Remove || tx.kind === Transaction.FlatpakRemove
    /// pacman accepts an update notice by itself, so an upgrade waits until it can be read here
    readonly property bool upgrade: tx.kind === Transaction.Upgrade
    readonly property bool awaitsNotice: upgrade && Backend.updateNotice.checking
    readonly property bool failedSilently: phase === Transaction.Finished && !tx.success && tx.failureReason.length === 0
    property bool showLog: false

    visible: phase !== Transaction.Idle
    onVisibleChanged: if (visible) showLog = false
    closePolicy: Popup.NoAutoClose
    maxWidth: 640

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
            width: body.width
            text: root.tx.title
            elide: Text.ElideRight
        }

        Row {
            id: planning
            visible: root.phase === Transaction.Planning && !root.tx.replanning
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

        // Keep removals visible even when an add-on changes the plan below the fold.
        ScrollView {
            id: warning
            visible: root.reviewing && root.replacing
            width: body.width
            height: Math.min(contentHeight, 100)
            contentWidth: availableWidth
            clip: true

            Notice {
                width: warning.availableWidth
                tone: Notice.Danger
                text: qsTr("Conflicting packages to remove: %1").arg(root.tx.replacements.join(", "))
            }
        }

        ScrollView {
            id: preview
            visible: root.reviewing
            width: body.width
            height: Math.min(contentHeight, Math.max(100, (root.Overlay.overlay?.height ?? 520)
                - 200 - (warning.visible ? warning.height + body.spacing : 0)))
            contentWidth: availableWidth
            clip: true

            Confirmation { width: preview.availableWidth }
        }

        component Fold: AbstractButton {
            id: fold
            required property string countText
            implicitHeight: 32
            checkable: true
            checked: true
            Accessible.description: countText
            background: Rectangle {
                radius: Look.radiusSmall
                color: fold.hovered ? Look.surfaceAlt : "transparent"
                border.color: fold.visualFocus ? Look.accent : "transparent"
            }
            contentItem: Item {
                Glyph {
                    // Keep the software renderer from painting shapes past the scroll clip.
                    layer.enabled: GraphicsInfo.api === GraphicsInfo.Software
                    size: 16
                    anchors.verticalCenter: parent.verticalCenter
                    path: fold.checked ? "M6 9l6 6 6-6" : "M9 6l6 6-6 6"
                    color: Look.textMuted
                }
                SectionTitle {
                    x: 24
                    width: Math.max(0, total.x - 32)
                    anchors.verticalCenter: parent.verticalCenter
                    text: fold.text
                    elide: Text.ElideRight
                }
                Muted {
                    id: total
                    anchors.right: parent.right
                    anchors.rightMargin: Look.gutter
                    anchors.verticalCenter: parent.verticalCenter
                    text: fold.countText
                }
            }
        }

        component Confirmation: Column {
            id: confirm
            spacing: 12

            Connections {
                target: root
                function onOpened() {
                    extras.checked = changes.checked = true
                }
            }

            Fold {
                id: extras
                width: confirm.width
                visible: extraList.count > 0
                text: qsTr("Optional add-ons")
                countText: qsTr("%1 of %2 selected").arg(root.tx.selectedOptionals.length).arg(extraList.count)
            }

            ListView {
                id: extraList
                visible: extras.visible && extras.checked
                width: confirm.width
                height: Math.min(contentHeight, 168)
                clip: true
                model: root.tx.optionals
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar {}

                delegate: AbstractButton {
                    id: choice
                    required property addon modelData
                    readonly property bool selected: root.tx.selectedOptionals.includes(modelData.name)
                    width: ListView.view.width - Look.gutter
                    height: 56
                    enabled: !root.tx.replanning
                    Accessible.role: Accessible.CheckBox
                    Accessible.name: modelData.name
                    Accessible.description: modelData.description
                    Accessible.checkable: true
                    Accessible.checked: selected
                    onClicked: root.tx.toggleOptional(modelData.name)
                    background: Rectangle {
                        radius: Look.radiusSmall
                        color: choice.hovered ? Look.surfaceAlt : "transparent"
                        border.color: choice.visualFocus ? Look.accent : "transparent"
                    }
                    contentItem: Item {
                        SelectToggle {
                            layer.enabled: GraphicsInfo.api === GraphicsInfo.Software
                            anchors.verticalCenter: parent.verticalCenter
                            selected: choice.selected
                            itemName: choice.modelData.name
                            enabled: false
                            Accessible.ignored: true
                        }
                        Column {
                            id: caption
                            x: 36
                            width: parent.width - x - 6
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 3
                            Row {
                                spacing: 8
                                PlainText {
                                    width: Math.min(implicitWidth, Math.max(0, caption.width - (badge.visible ? badge.width + 8 : 0)))
                                    text: choice.modelData.name
                                    font.weight: Font.DemiBold
                                    elide: Text.ElideRight
                                }
                                Pill {
                                    id: badge
                                    visible: choice.modelData.recommended
                                    text: qsTr("Recommended")
                                    color: Look.accentSoft
                                    ink: Look.accent
                                }
                            }
                            Muted {
                                id: details
                                width: parent.width
                                visible: text.length > 0
                                text: choice.modelData.description
                                elide: Text.ElideRight
                            }
                        }
                    }
                    ToolTip {
                        visible: choice.hovered && details.truncated
                        delay: 600
                        width: choice.width
                        contentItem: PlainText {
                            color: Look.text
                            text: choice.modelData.description
                            wrapMode: Text.Wrap
                        }
                        background: Rectangle { color: Look.surfaceAlt; radius: Look.radiusSmall }
                    }
                }
            }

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

            Fold {
                id: changes
                width: confirm.width
                visible: root.tx.planCount > 0
                text: qsTr("Package changes")
                countText: root.tx.replanning ? qsTr("Updating…") : "" + root.tx.planCount
            }

            ListView {
                visible: changes.visible && changes.checked
                width: confirm.width
                height: Math.min(contentHeight, 224)
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                model: root.tx.plan

                ScrollBar.vertical: ScrollBar {}

                delegate: Item {
                    id: planRow

                    required property planEntry modelData

                    width: ListView.view.width
                    height: 32

                    Pill {
                        id: action
                        anchors.verticalCenter: parent.verticalCenter
                        text: planRow.modelData.removing ? (root.replacing ? qsTr("Replaced") : qsTr("Remove"))
                            : planRow.modelData.installed ? qsTr("Update") : qsTr("Install")
                        ink: planRow.modelData.removing ? Look.danger : Look.accent
                        color: planRow.modelData.removing ? Look.dangerSoft : Look.accentSoft
                    }
                    PlainText {
                        anchors.left: action.right
                        anchors.leftMargin: 10
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.right: planVersion.left
                        anchors.rightMargin: 12
                        text: planRow.modelData.name
                        font.weight: planRow.modelData.requested ? Font.DemiBold : Font.Normal
                        elide: Text.ElideRight
                    }

                    Muted {
                        id: planVersion
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.right: planRow.right
                        anchors.rightMargin: 14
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

            Item {
                visible: progress.visible && phaseLabel.text.length > 0
                width: progressArea.width
                height: phaseLabel.implicitHeight

                PlainText {
                    id: phaseLabel
                    width: Math.max(0, parent.width - percentage.width - 12)
                    text: root.tx.progressLabel
                    elide: Text.ElideRight
                    font.weight: Font.DemiBold
                }

                PlainText {
                    id: percentage
                    anchors.right: parent.right
                    text: progress.indeterminate ? "" : qsTr("%1%").arg(root.tx.progress)
                    font.weight: Font.DemiBold
                    color: Look.accent
                }
            }

            ProgressBar {
                id: progress
                visible: root.phase === Transaction.Running
                width: progressArea.width
                indeterminate: root.tx.progress < 0
                to: 100
                value: indeterminate ? 0 : root.tx.progress
                Accessible.name: phaseLabel.text

                background: Rectangle {
                    implicitHeight: 6
                    radius: 3
                    color: Look.surfaceAlt
                }

                contentItem: Item {
                    implicitHeight: 6
                    clip: true

                    Rectangle {
                        width: progress.width * progress.position
                        height: 6
                        radius: 3
                        color: Look.accent
                    }

                    Rectangle {
                        id: pulse
                        visible: progress.indeterminate
                        width: progress.width * 0.3
                        height: 6
                        radius: 3
                        color: Look.accent

                        XAnimator on x {
                            from: -pulse.width
                            to: progress.width
                            duration: 1400
                            loops: Animation.Infinite
                            running: pulse.visible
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
        }

        Row {
            anchors.right: body.right
            spacing: 10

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
                visible: root.reviewing && !root.hasPlanError
                tone: root.removes || root.replacing ? "danger" : "primary"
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
