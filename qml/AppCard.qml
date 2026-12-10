import QtQuick
import QtQuick.Controls.Basic
import CachyOS.PackageInstaller

AbstractButton {
    id: root

    required property string pkgName
    property string title
    property string summary
    property string source
    property bool installed: false
    property bool upgradable: false
    property bool selectMode: false

    // AppCard is only used for alpm packages, where foreign entries exist only when installed.
    readonly property bool selected: Backend.selectedCount > 0 && Backend.isSelected(pkgName)

    implicitWidth: 300
    implicitHeight: 104
    Accessible.name: title
    Accessible.description: summary

    Keys.onPressed: event => {
        if (event.key === Qt.Key_Space && (event.modifiers & Qt.ControlModifier)) {
            Backend.toggleSelected(root.pkgName);
            event.accepted = true;
        }
    }

    background: Card {
        hovered: root.hovered || selectButton.hovered
        focused: root.selected || root.visualFocus
        border.color: root.selected && root.installed ? Look.danger
            : root.selected || root.visualFocus || root.hovered || selectButton.hovered ? Look.accent : Look.border
    }

    contentItem: Item {
        id: content

        AppIcon {
            id: icon
            x: 14
            anchors.verticalCenter: content.verticalCenter
            pkgName: root.pkgName
            size: 60
        }

        Column {
            id: texts
            anchors.left: icon.right
            anchors.leftMargin: 14
            anchors.right: content.right
            anchors.rightMargin: 14
            anchors.verticalCenter: content.verticalCenter
            spacing: 4

            SectionTitle {
                width: texts.width - (selectButton.visible ? 26 : 0)
                text: root.title
                elide: Text.ElideRight
            }

            Muted {
                width: texts.width
                text: root.summary
                wrapMode: Text.WordWrap
                maximumLineCount: 2
                elide: Text.ElideRight
                lineHeight: 1.1
            }

            Row {
                spacing: 6
                topPadding: 2

                SourceBadge {
                    source: root.source
                }

                Pill {
                    visible: root.installed
                    text: root.upgradable ? qsTr("Update available") : qsTr("Installed")
                    glyph: root.upgradable ? "M12 19V5M6 11l6-6l6 6" : "M5 12.5l4.5 4.5L19 7"
                    ink: root.upgradable ? Look.warning : Look.text
                    glyphInk: root.upgradable ? Look.warning : Look.accent
                    color: root.upgradable ? Look.warningSoft : Look.surfaceAlt
                }
            }
        }

        AbstractButton {
            id: selectButton
            anchors.top: content.top
            anchors.topMargin: 8
            anchors.right: content.right
            anchors.rightMargin: 8
            width: 28
            height: 28
            focusPolicy: Qt.NoFocus
            visible: root.selectMode || root.selected || root.hovered || root.visualFocus || hovered || Backend.selectedCount > 0
            Accessible.name: root.selected ? qsTr("Deselect %1").arg(root.title) : qsTr("Select %1").arg(root.title)
            Accessible.checkable: true
            Accessible.checked: root.selected
            onClicked: Backend.toggleSelected(root.pkgName)

            background: Rectangle {
                width: 24
                height: 24
                anchors.centerIn: parent
                radius: 12
                color: root.selected ? (root.installed ? Look.dangerSoft : Look.accent)
                    : selectButton.hovered ? Look.border : Look.surfaceAlt
                border.width: root.selected && !root.installed ? 0 : root.selected ? 1.5 : 1
                border.color: root.selected ? Look.danger
                    : selectButton.hovered ? (root.installed ? Look.danger : Look.accent) : Look.border
            }

            contentItem: Item {
                Glyph {
                    anchors.centerIn: parent
                    size: 14
                    strokeWidth: 2.2
                    path: root.selected ? "M5 12.5l4.5 4.5L19 7"
                        : root.installed ? "M6 12h12" : "M12 6v12M6 12h12"
                    color: root.selected ? (root.installed ? Look.danger : Look.onAccent)
                        : selectButton.hovered ? (root.installed ? Look.danger : Look.accent) : Look.textMuted
                }
            }

            HoverHandler {
                cursorShape: Qt.PointingHandCursor
            }
        }
    }

    HoverHandler {
        cursorShape: Qt.PointingHandCursor
    }
}
