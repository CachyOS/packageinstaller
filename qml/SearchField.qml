import QtQuick
import QtQuick.Controls.Basic

TextField {
    id: root

    implicitHeight: 40
    leftPadding: 40
    rightPadding: clearButton.visible ? clearButton.width + clearButton.anchors.rightMargin + 4 : 14
    font.pixelSize: Look.fontBody
    color: Look.text
    placeholderTextColor: Look.textMuted
    selectionColor: Look.accent
    selectedTextColor: Look.accentInk
    selectByMouse: true

    // Give the focused field first use of Escape before the window's Back shortcut.
    Keys.onShortcutOverride: event => {
        if (event.key === Qt.Key_Escape && root.activeFocus && root.length > 0)
            event.accepted = true;
    }
    Keys.onEscapePressed: event => {
        event.accepted = root.activeFocus && root.length > 0;
        if (event.accepted)
            root.clear();
    }

    background: Rectangle {
        id: frame
        radius: height / 2
        color: Look.surface
        border.width: root.activeFocus ? 2 : 1
        border.color: root.activeFocus ? Look.accent : Look.border

        Glyph {
            x: 13
            anchors.verticalCenter: frame.verticalCenter
            size: 17
            color: Look.textMuted
            path: "M11 4a7 7 0 1 0 0 14a7 7 0 0 0 0-14zM16 16l4.5 4.5"
        }
    }

    Button {
        id: clearButton
        anchors.right: root.right
        anchors.rightMargin: 6
        anchors.verticalCenter: root.verticalCenter
        width: 28
        height: 28
        padding: 0
        visible: root.length > 0
        focusPolicy: Qt.TabFocus
        Accessible.name: qsTr("Clear search")

        onClicked: {
            root.forceActiveFocus();
            root.clear();
        }

        contentItem: Item {
            Glyph {
                anchors.centerIn: parent
                size: 16
                color: clearButton.hovered || clearButton.visualFocus ? Look.text : Look.textMuted
                path: "M6 6l12 12M18 6L6 18"
            }
        }

        background: Rectangle {
            radius: height / 2
            color: clearButton.down ? Look.surfaceAlt : clearButton.hovered ? Look.surfaceHover : "transparent"
            border.width: clearButton.visualFocus ? 2 : 0
            border.color: Look.accent
        }

        HoverHandler {
            cursorShape: Qt.PointingHandCursor
        }
    }
}
