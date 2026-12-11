import QtQuick
import QtQuick.Controls.Basic

// A dense single-line entry, used for updates, AUR results and Flatpak apps.
AbstractButton {
    id: root

    required property string pkgName
    property string title
    property string summary
    property string source
    property string trailing
    property color trailingColor: Look.textMuted
    /// Shows a selection box at the end of the row; a click on it emits toggleSelection().
    property bool selectable: false
    property bool selected: false
    /// The entry is installed, so selecting it means removing it.
    property bool forRemoval: false

    signal toggleSelection

    implicitHeight: 64
    Accessible.name: title

    Keys.onPressed: event => {
        if (root.selectable && event.key === Qt.Key_Space && (event.modifiers & Qt.ControlModifier)) {
            root.toggleSelection();
            event.accepted = true;
        }
    }

    background: Card {
        radius: Look.radiusSmall + 2
        hovered: root.hovered || selectButton.hovered
        focused: root.visualFocus
        selected: root.selected
        forRemoval: root.forRemoval
        marking: selectButton.hovered
    }

    contentItem: Item {
        id: content

        AppIcon {
            id: icon
            x: 12
            anchors.verticalCenter: content.verticalCenter
            pkgName: root.pkgName
            size: 40
        }

        Column {
            id: texts
            anchors.left: icon.right
            anchors.leftMargin: 12
            anchors.right: trailingText.left
            anchors.rightMargin: 12
            anchors.verticalCenter: content.verticalCenter
            spacing: 2

            Row {
                id: titleRow
                width: texts.width
                spacing: 8

                PlainText {
                    width: Math.min(implicitWidth, texts.width - badge.width - 8)
                    text: root.title
                    font.pixelSize: Look.fontLead
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                }

                SourceBadge {
                    id: badge
                    anchors.verticalCenter: titleRow.verticalCenter
                    source: root.source
                }
            }

            Muted {
                width: texts.width
                text: root.summary
                elide: Text.ElideRight
            }
        }

        Muted {
            id: trailingText
            anchors.right: selectButton.visible ? selectButton.left : content.right
            anchors.rightMargin: selectButton.visible ? 8 : 14
            anchors.verticalCenter: content.verticalCenter
            width: Math.min(implicitWidth, content.width * 0.42)
            horizontalAlignment: Text.AlignRight
            text: !root.selected ? root.trailing : root.forRemoval ? qsTr("Will be removed") : qsTr("Will be installed")
            color: root.selected ? selectButton.ink : root.trailingColor
            elide: Text.ElideMiddle
        }

        SelectToggle {
            id: selectButton
            visible: root.selectable
            anchors.right: content.right
            anchors.rightMargin: 10
            anchors.verticalCenter: content.verticalCenter
            selected: root.selected
            forRemoval: root.forRemoval
            itemName: root.title
            onClicked: root.toggleSelection()
        }
    }

    HoverHandler {
        cursorShape: Qt.PointingHandCursor
    }
}
