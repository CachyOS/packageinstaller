pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import CachyOS.PackageInstaller

Rectangle {
    id: root

    readonly property int total: Backend.selectedCount
    readonly property int installCount: Backend.selectedInstall.length
    readonly property int removeCount: Backend.selectedRemove.length
    readonly property int aurCount: Backend.selectedAur.length
    readonly property string names: Backend.selectedInstall.concat(Backend.selectedAur.map(pkg => pkg.name),
        Backend.selectedRemove).join(", ")

    // AUR packages are built only after each of them was reviewed.
    signal reviewAur(items: list<aurPackage>)
    // false while a review is open, which has its own build button
    property bool canReview: true
    readonly property bool showReview: aurCount > 0 && canReview
    // Keep each action's count visible when several different operations are queued.
    readonly property bool compact: (installCount > 0 && removeCount > 0)
        || (showReview && (installCount > 0 || removeCount > 0))

    visible: total > 0
    implicitHeight: Look.selectionBarHeight
    radius: Look.radiusLarge
    color: Look.surface
    border.width: 1.5
    border.color: installCount === 0 && aurCount === 0 && removeCount > 0 ? Look.danger : Look.accent

    // The summary and the gaps between buttons cover clickable package cards.
    MouseArea {
        anchors.fill: parent
    }

    Column {
        id: summary
        visible: width >= countLabel.implicitWidth
        anchors.left: root.left
        anchors.leftMargin: 20
        width: Math.max(0, root.width - x - actions.anchors.rightMargin - actions.implicitWidth - 16)
        anchors.verticalCenter: root.verticalCenter
        spacing: 2

        PlainText {
            id: countLabel
            width: parent.width
            text: qsTr("%n package(s) selected", "", root.total)
            font.pixelSize: Look.fontLead
            font.weight: Font.DemiBold
            elide: Text.ElideRight
        }

        Muted {
            width: parent.width
            text: root.names
            font.pixelSize: Look.fontSmall
            elide: Text.ElideRight
        }
    }

    component ActionButton: PillButton {
        Layout.fillWidth: true
        size: "small"
        leftPadding: root.compact ? 10 : 18
        rightPadding: leftPadding
    }

    RowLayout {
        id: actions
        width: summary.visible ? implicitWidth : root.width - 2 * anchors.rightMargin
        anchors.right: root.right
        anchors.rightMargin: 14
        anchors.verticalCenter: root.verticalCenter
        spacing: 8

        ActionButton {
            tone: "soft"
            text: qsTr("Clear")
            onClicked: Backend.clearSelection()
        }

        ActionButton {
            visible: root.removeCount > 0
            enabled: Backend.error.length === 0
            tone: "danger"
            text: root.compact ? qsTr("Remove (%1)").arg(root.removeCount)
                : qsTr("Remove %n package(s)", "", root.removeCount)
            onClicked: Backend.removeSelected()
        }

        ActionButton {
            visible: root.installCount > 0
            enabled: Backend.error.length === 0
            tone: "primary"
            text: root.compact ? qsTr("Install (%1)").arg(root.installCount)
                : qsTr("Install %n package(s)", "", root.installCount)
            onClicked: Backend.installSelected()
        }

        ActionButton {
            visible: root.showReview
            tone: "primary"
            text: root.compact ? qsTr("Review AUR (%1)").arg(root.aurCount)
                : qsTr("Review %n AUR package(s)", "", root.aurCount)
            onClicked: root.reviewAur(Backend.selectedAur)
        }
    }
}
