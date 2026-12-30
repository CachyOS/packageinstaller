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

    readonly property bool removing: selected && installed

    background: Card {
        hovered: root.hovered || selectButton.hovered
        focused: root.visualFocus
        selected: root.selected
        forRemoval: root.installed
        marking: selectButton.hovered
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
                    text: root.upgradable
                        //: Short badge on a narrow app card; keep short so it does not overflow
                        ? qsTr("Update available")
                        //: Short badge on a narrow app card; keep short so it does not overflow
                        : qsTr("Installed")
                    glyph: root.upgradable ? "M12 19V5M6 11l6-6l6 6" : "M5 12.5l4.5 4.5L19 7"
                    ink: root.upgradable ? Look.warning : Look.text
                    glyphInk: root.upgradable ? Look.warning : Look.accent
                    color: root.upgradable ? Look.warningSoft : Look.surfaceAlt
                }

                Pill {
                    visible: root.selected
                    text: root.removing
                        //: Short badge on a narrow app card; keep short so it does not overflow
                        ? qsTr("Will be removed")
                        //: Short badge on a narrow app card; keep short so it does not overflow
                        : qsTr("Will be installed")
                    glyph: root.removing ? "M6 12h12" : "M12 6v12M6 12h12"
                    ink: selectButton.ink
                    color: Look.surface
                }
            }
        }

        SelectToggle {
            id: selectButton
            anchors.top: content.top
            anchors.topMargin: 8
            anchors.right: content.right
            anchors.rightMargin: 8
            visible: root.selectMode || root.selected || root.hovered || root.visualFocus || hovered || Backend.selectedCount > 0
            selected: root.selected
            forRemoval: root.installed
            itemName: root.title
            onClicked: Backend.toggleSelected(root.pkgName)
        }
    }

    HoverHandler {
        cursorShape: Qt.PointingHandCursor
    }
}
