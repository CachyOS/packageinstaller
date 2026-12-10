pragma ComponentBehavior: Bound
import QtQuick
import CachyOS.PackageInstaller

Rectangle {
    id: root

    readonly property int total: Backend.selectedCount
    readonly property int installCount: Backend.selectedInstall.length
    readonly property int removeCount: Backend.selectedRemove.length
    readonly property string names: Backend.selectedInstall.concat(Backend.selectedRemove).join(", ")

    visible: total > 0
    implicitHeight: Look.selectionBarHeight
    radius: Look.radiusLarge
    color: Look.surface
    border.width: 1.5
    border.color: installCount === 0 && removeCount > 0 ? Look.danger : Look.accent

    Column {
        anchors.left: root.left
        anchors.leftMargin: 20
        anchors.right: actions.left
        anchors.rightMargin: 16
        anchors.verticalCenter: root.verticalCenter
        spacing: 2

        PlainText {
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

    Row {
        id: actions
        anchors.right: root.right
        anchors.rightMargin: 14
        anchors.verticalCenter: root.verticalCenter
        spacing: 8

        PillButton {
            tone: "soft"
            size: "small"
            text: qsTr("Clear")
            onClicked: Backend.clearSelection()
        }

        PillButton {
            visible: root.removeCount > 0
            tone: "danger"
            size: "small"
            text: qsTr("Remove %n package(s)", "", root.removeCount)
            onClicked: Backend.removeSelected()
        }

        PillButton {
            visible: root.installCount > 0
            tone: "primary"
            size: "small"
            text: qsTr("Install %n package(s)", "", root.installCount)
            onClicked: Backend.installSelected()
        }
    }
}
