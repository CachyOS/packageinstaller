import QtQuick
import QtQuick.Controls.Basic

// The selection box of a card or row. An empty ring while not selected, so it reads as a
// box to tick rather than an install or remove button; filled once selected: a check to
// install, a cross to remove.
AbstractButton {
    id: root

    property bool selected: false
    /// The item is installed, so selecting it means removing it.
    property bool forRemoval: false
    /// What the item is called, for screen readers.
    property string itemName
    readonly property color ink: Look.selectionInk(forRemoval)

    width: 28
    height: 28
    focusPolicy: Qt.NoFocus
    Accessible.name: selected ? qsTr("Deselect %1").arg(itemName) : qsTr("Select %1").arg(itemName)
    Accessible.checkable: true
    Accessible.checked: selected

    ToolTip.visible: hovered
    ToolTip.delay: 500
    ToolTip.text: selected ? qsTr("Remove from selection") : forRemoval ? qsTr("Add to removal") : qsTr("Add to install")

    background: Rectangle {
        width: 24
        height: 24
        anchors.centerIn: parent
        radius: 12
        color: root.selected ? root.ink : Look.surface
        border.width: root.selected ? 0 : 1.5
        border.color: root.hovered ? root.ink : Look.textMuted
    }

    contentItem: Item {
        Glyph {
            visible: root.selected
            anchors.centerIn: parent
            size: 14
            strokeWidth: 2.4
            path: root.forRemoval ? "M7 7l10 10M17 7L7 17" : "M5 12.5l4.5 4.5L19 7"
            color: root.forRemoval ? Look.surface : Look.accentInk
        }
    }

    HoverHandler {
        cursorShape: Qt.PointingHandCursor
    }
}
