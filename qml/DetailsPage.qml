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
    signal openAur(item: aurPackage)
    signal showUpdates

    readonly property packageInfo pkg: lookup(pkgName, Backend.revision)
    readonly property bool known: pkg.name.length > 0
    readonly property bool selected: Backend.selectedCount > 0 && Backend.isSelected(pkgName)
    // `revision` and `status` only make the binding ask for the sources again after a
    // reload and when the page shows again after another one covered it.
    readonly property bool sourcesFetched: fetchSources(pkgName, Backend.revision, StackView.status)

    // `revision` only makes the binding look the package up again after a reload.
    function lookup(name: string, revision: int): packageInfo {
        return Backend.package(name)
    }

    function fetchSources(name: string, revision: int, status: int): bool {
        if (status === StackView.Active) {
            Backend.requestSources(name)
        }
        return true
    }

    function size(bytes: real): string {
        return bytes > 0 ? Look.formatSize(bytes) : ""
    }

    function date(seconds: real): string {
        return seconds > 0 ? Qt.formatDate(new Date(seconds * 1000)) : ""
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
            label: qsTr("Build date")
            value: root.date(root.pkg.buildDate)
        }
        InfoItem {
            label: qsTr("Install date")
            value: root.date(root.pkg.installDate)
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

    // One suggestion only, never an automatic choice: the newest version another
    // enabled source offers. The full list stays behind the toggle below.
    Notice {
        id: suggestion
        visible: root.known && root.sourcesFetched && Backend.sourcesFor === root.pkgName && source !== null
        width: parent.width

        // does not depend on `visible`: the bindings below may run before this one follows it
        readonly property var source: Backend.sources[Backend.suggestedSource] ?? null

        text: source !== null ? qsTr("%1 has a newer version: %2").arg(source.aur ? qsTr("The AUR") : source.repo).arg(source.version) : ""

        PillButton {
            size: "small"
            text: suggestion.source?.aur ? qsTr("Review") : root.pkg.installed ? qsTr("Switch") : qsTr("Install this version")
            onClicked: suggestion.source.aur ? root.openAur(Backend.sourceAur) : Backend.installFromRepo(suggestion.source.repo, root.pkgName)
        }
    }

    Column {
        visible: root.known && root.sourcesFetched && Backend.sourcesFor === root.pkgName && Backend.sources.length > 1
        width: parent.width
        spacing: 10

        property bool expanded: false

        PillButton {
            size: "small"
            tone: "soft"
            text: qsTr("All sources (%1)").arg(Backend.sources.length)
            Accessible.expanded: parent.expanded
            onClicked: parent.expanded = !parent.expanded
        }

        Column {
            visible: parent.expanded
            width: parent.width
            spacing: 8

            Repeater {
                model: Backend.sourcesFor === root.pkgName ? Backend.sources : []

                delegate: Item {
                    id: sourceRow

                    required property packageSource modelData

                    width: parent.width
                    height: Math.max(row.height, action.height)

                    Row {
                        id: row
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 8

                        Pill {
                            text: sourceRow.modelData.aur ? qsTr("AUR") : sourceRow.modelData.repo
                            ink: sourceRow.modelData.aur ? Look.warning : Look.textMuted
                            color: sourceRow.modelData.aur ? Look.warningSoft : Look.surfaceAlt
                        }

                        PlainText {
                            anchors.verticalCenter: row.verticalCenter
                            text: sourceRow.modelData.version
                        }

                        Pill {
                            visible: sourceRow.modelData.newest
                            text: qsTr("Newest")
                            ink: Look.accent
                            color: Look.accentSoft
                        }
                    }

                    PillButton {
                        id: action
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        size: "small"
                        // the hero buttons already cover the repository the package list shows,
                        // and switching to an older version is not offered. The AUR is only
                        // listed: its review page does not build what the repositories have.
                        visible: !sourceRow.modelData.aur && !sourceRow.modelData.preferred && (!root.pkg.installed || sourceRow.modelData.newer)
                        text: root.pkg.installed ? qsTr("Switch") : qsTr("Install")
                        onClicked: Backend.installFromRepo(sourceRow.modelData.repo, root.pkgName)
                    }
                }
            }

            Muted {
                width: parent.width
                wrapMode: Text.WordWrap
                text: qsTr("A system update keeps following the first of these sources; it does not switch to a newer one by itself.")
            }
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
}
