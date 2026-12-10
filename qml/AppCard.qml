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

    // a selected installed package is queued for removal, anything else for installation
    readonly property bool removing: selected && installed
    readonly property color selectionInk: installed ? Look.danger : Look.accent

    background: Card {
        hovered: root.hovered || selectButton.hovered
        focused: root.selected || root.visualFocus
        // a tinted card tells selected apart from merely hovered
        color: root.removing ? Look.dangerSoft : root.selected ? Look.accentSoft
            : hovered ? Look.surfaceHover : Look.surface
        border.color: root.selected || selectButton.hovered ? root.selectionInk
            : root.visualFocus || hovered ? Look.accent : Look.border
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
                    visible: root.installed && !root.removing
                    text: root.upgradable ? qsTr("Update available") : qsTr("Installed")
                    glyph: root.upgradable ? "M12 19V5M6 11l6-6l6 6" : "M5 12.5l4.5 4.5L19 7"
                    ink: root.upgradable ? Look.warning : Look.text
                    glyphInk: root.upgradable ? Look.warning : Look.accent
                    color: root.upgradable ? Look.warningSoft : Look.surfaceAlt
                }

                Pill {
                    visible: root.selected
                    text: root.removing ? qsTr("Will be removed") : qsTr("Will be installed")
                    glyph: root.removing ? "M6 12h12" : "M12 6v12M6 12h12"
                    ink: root.selectionInk
                    color: Look.surface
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

            ToolTip.visible: hovered
            ToolTip.delay: 500
            ToolTip.text: root.selected ? qsTr("Remove from selection")
                : root.installed ? qsTr("Add to removal") : qsTr("Add to install")

            // An empty ring while not selected, so it reads as a selection box rather than an
            // install or remove button; filled once selected: a check to install, a cross to remove.
            background: Rectangle {
                width: 24
                height: 24
                anchors.centerIn: parent
                radius: 12
                color: root.selected ? root.selectionInk : Look.surface
                border.width: root.selected ? 0 : 1.5
                border.color: selectButton.hovered ? root.selectionInk : Look.textMuted
            }

            contentItem: Item {
                Glyph {
                    visible: root.selected
                    anchors.centerIn: parent
                    size: 14
                    strokeWidth: 2.4
                    path: root.removing ? "M7 7l10 10M17 7L7 17" : "M5 12.5l4.5 4.5L19 7"
                    color: root.removing ? Look.surface : Look.onAccent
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
