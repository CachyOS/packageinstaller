pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import CachyOS.PackageInstaller

ScrollPage {
    id: root

    inset: Look.pagePadding - 8

    required property string pkgName

    signal back
    signal openPackage(string name)
    signal showUpdates

    readonly property packageInfo pkg: lookup(pkgName, Backend.revision)
    readonly property bool known: pkg.name.length > 0
    readonly property bool selected: Backend.selectedCount > 0 && Backend.isSelected(pkgName)
    readonly property string singleConflict: pkg.conflictsInstalled.length === 1 ? pkg.conflictsInstalled[0] : ""
    readonly property list<optionalDep> addOns: lookupAddOns(pkgName, Backend.revision)

    // `revision` only makes the binding look the package up again after a reload.
    function lookup(name: string, revision: int): packageInfo {
        return Backend.package(name)
    }

    function lookupAddOns(name: string, revision: int): list<optionalDep> {
        return Backend.optionalAddOns(name)
    }

    function size(bytes: real): string {
        return bytes > 0 ? Look.formatSize(bytes) : ""
    }

    DetailsHero {
        width: parent.width
        iconName: root.pkgName
        title: root.pkg.title
        summary: root.pkg.summary
        source: root.pkg.source
        byline: root.pkg.developer.length > 0 ? root.pkg.developer : root.pkgName
        unavailable: root.known ? "" : qsTr("“%1” is not available in the repositories.").arg(root.pkgName)
        screenshots: root.pkg.screenshots
        // without an AppStream entry the summary is the description already
        description: root.pkg.longDescription.length > 0 ? root.pkg.longDescription
            : root.pkg.description !== root.pkg.summary ? root.pkg.description : ""
        onBack: root.back()

        PillButton {
            visible: !root.pkg.installed
            implicitWidth: 164
            size: "large"
            text: qsTr("Install")
            onClicked: Backend.install(root.pkgName)
        }

        PillButton {
            visible: root.pkg.installed && root.pkg.upgradable
            implicitWidth: 164
            size: "large"
            text: qsTr("Update system")
            onClicked: root.showUpdates()
        }

        PillButton {
            visible: root.pkg.installed
            implicitWidth: 164
            tone: "danger"
            text: qsTr("Remove")
            onClicked: Backend.remove(root.pkgName)
        }

        PillButton {
            visible: root.known && (root.pkg.installed || !root.pkg.foreign)
            implicitWidth: 164
            tone: root.selected && root.pkg.installed ? "danger" : "soft"
            text: root.pkg.installed
                ? (root.selected ? qsTr("In removal") : qsTr("Add to removal"))
                : (root.selected ? qsTr("Selected") : qsTr("Add to install"))
            onClicked: Backend.toggleSelected(root.pkgName)
        }
    }

    Notice {
        visible: root.known && !root.pkg.installed && root.pkg.conflictsInstalled.length > 0
        width: parent.width
        tone: root.pkg.replacesInstalled ? Notice.Info : Notice.Warning
        text: {
            const names = root.pkg.conflictsInstalled.join(", ");
            return root.pkg.replacesInstalled
                ? qsTr("Replaces %1, which is currently installed.").arg(names)
                : qsTr("Conflicts with %1, which is currently installed.").arg(names);
        }

        PillButton {
            visible: root.singleConflict.length > 0
            tone: "soft"
            size: "small"
            text: qsTr("Open %1").arg(root.singleConflict)
            onClicked: root.openPackage(root.singleConflict)
        }
    }

    FactsCard {
        visible: root.known
        width: parent.width

        InfoItem {
            label: qsTr("Package")
            value: root.pkgName
        }
        InfoItem {
            label: qsTr("Version")
            value: root.pkg.version
        }
        InfoItem {
            label: qsTr("Installed version")
            value: root.pkg.installedVersion
        }
        InfoItem {
            label: qsTr("Repository")
            value: root.pkg.repo
        }
        InfoItem {
            label: qsTr("Download size")
            value: root.size(root.pkg.downloadSize)
        }
        InfoItem {
            label: qsTr("Installed size")
            value: root.size(root.pkg.installSize)
        }
        InfoItem {
            label: qsTr("License")
            value: root.pkg.licenses.join(", ")
        }
        InfoItem {
            label: qsTr("Website")
            value: root.pkg.url
            link: true
        }
    }

    Column {
        visible: root.pkg.depends.length > 0
        width: parent.width
        spacing: 10

        SectionTitle {
            text: qsTr("Depends on")
        }

        Flow {
            width: parent.width
            spacing: 8

            Repeater {
                model: root.pkg.depends

                Chip {
                    required property string modelData

                    small: true
                    text: modelData
                    onClicked: root.openPackage(modelData)
                }
            }
        }
    }

    Column {
        visible: root.addOns.length > 0
        width: parent.width
        spacing: 10

        SectionTitle {
            text: qsTr("Optional add-ons")
        }

        Card {
            width: parent.width
            height: addOnList.height

            Column {
                id: addOnList
                width: parent.width

                Repeater {
                    model: root.addOns

                    Item {
                        id: addOnRow

                        required property optionalDep modelData
                        required property int index
                        readonly property string targetPkg: modelData.packageName
                        readonly property bool canOpen: targetPkg.length > 0 && (modelData.installed || modelData.available)
                        readonly property string displayName: modelData.packageName.length > 0 && modelData.packageName !== modelData.name
                            ? modelData.name + " (" + modelData.packageName + ")"
                            : modelData.name

                        width: addOnList.width
                        height: Math.max(addOnText.height + 24, 52)

                        AbstractButton {
                            id: addOnOpenBtn
                            anchors.fill: addOnRow
                            enabled: addOnRow.canOpen
                            focusPolicy: addOnRow.canOpen ? Qt.StrongFocus : Qt.NoFocus
                            Accessible.name: qsTr("Open %1").arg(addOnRow.displayName)
                            onClicked: root.openPackage(addOnRow.targetPkg)

                            background: Rectangle {
                                radius: Look.radiusSmall
                                color: addOnOpenBtn.hovered && addOnRow.canOpen ? Look.surfaceHover : "transparent"
                                border.width: addOnOpenBtn.visualFocus ? 1 : 0
                                border.color: Look.accent
                            }

                            HoverHandler {
                                enabled: addOnRow.canOpen
                                cursorShape: Qt.PointingHandCursor
                            }
                        }

                        Rectangle {
                            visible: addOnRow.index > 0
                            x: 16
                            width: addOnRow.width - 32
                            height: 1
                            color: Look.border
                        }

                        Column {
                            id: addOnText
                            anchors.left: addOnRow.left
                            anchors.leftMargin: 16
                            anchors.right: addOnAction.left
                            anchors.rightMargin: 16
                            anchors.verticalCenter: addOnRow.verticalCenter
                            spacing: 2

                            PlainText {
                                width: addOnText.width
                                text: addOnRow.displayName
                                font.weight: Font.DemiBold
                                wrapMode: Text.WordWrap
                            }

                            Muted {
                                visible: addOnRow.modelData.description.length > 0
                                width: addOnText.width
                                text: addOnRow.modelData.description
                                font.pixelSize: Look.fontSmall
                                wrapMode: Text.WordWrap
                            }
                        }

                        Item {
                            id: addOnAction
                            anchors.right: addOnRow.right
                            anchors.rightMargin: 16
                            anchors.verticalCenter: addOnRow.verticalCenter
                            width: addOnInstallBtn.visible ? addOnInstallBtn.implicitWidth : addOnStatusPill.implicitWidth
                            height: Math.max(addOnStatusPill.implicitHeight, addOnInstallBtn.implicitHeight)

                            Pill {
                                id: addOnStatusPill
                                anchors.centerIn: parent
                                visible: !addOnInstallBtn.visible
                                text: addOnRow.modelData.installed ? qsTr("Installed") : qsTr("Unavailable")
                                color: addOnRow.modelData.installed ? Look.accentSoft : Look.surfaceAlt
                                ink: addOnRow.modelData.installed ? Look.accent : Look.textMuted
                            }

                            PillButton {
                                id: addOnInstallBtn
                                anchors.centerIn: parent
                                visible: !addOnRow.modelData.installed && addOnRow.modelData.available
                                tone: "soft"
                                size: "small"
                                text: qsTr("Install")
                                enabled: Backend.transaction.state === Transaction.Idle
                                onClicked: Backend.installAddon(addOnRow.modelData.packageName)
                            }
                        }
                    }
                }
            }
        }
    }
}
