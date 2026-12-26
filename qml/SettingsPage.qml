pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import CachyOS.PackageInstaller

ScrollPage {
    id: root

    inset: Look.pagePadding - 6

    /// Scrolls to the switches for the AUR and Flatpak.
    function revealSources(): void {
        contentY = Math.max(0, Math.min(sources.y + inset - 16, contentHeight - height));
    }

    component Section: Column {
        property alias title: heading.text
        property alias actions: actionRow.data

        width: root.width - 2 * Look.pagePadding
        spacing: 10

        Row {
            spacing: 12

            SectionTitle {
                id: heading
                anchors.verticalCenter: parent.verticalCenter
            }

            Row {
                id: actionRow
            }
        }
    }

    Heading {
        text: qsTr("Settings")
    }

    Section {
        id: appearance
        width: Math.min(root.width - 2 * Look.pagePadding, 914)
        title: qsTr("Appearance")

        Row {
            spacing: 8

            Repeater {
                model: ListModel {
                    ListElement { mode: "system"; label: qsTr("Follow the desktop") }
                    ListElement { mode: "light"; label: qsTr("Light") }
                    ListElement { mode: "dark"; label: qsTr("Dark") }
                }

                PillButton {
                    required property string mode
                    required property string label
                    readonly property bool current: Look.settings.mode === mode

                    text: label
                    tone: current ? "primary" : "soft"
                    Accessible.checkable: true
                    Accessible.checked: current
                    onClicked: Look.settings.mode = mode
                }
            }
        }

        ToggleCard {
            width: appearance.width
            title: qsTr("Transparent background")
            description: qsTr("Show the desktop through the window and sidebar. Your compositor controls the blur.")
            warning: active && !Look.translucentAtStartup ? qsTr("Restart the app to enable transparency.") : ""
            active: Look.settings.translucent
            onToggled: Look.settings.translucent = !active
        }

        SettingCard {
            id: opacityCard
            width: appearance.width
            title: qsTr("Background opacity")
            description: qsTr("Drag the slider or enter a percentage. Lower values show more of the desktop.")
            enabled: Look.settings.translucent
            opacity: enabled ? 1 : 0.5

            Row {
                spacing: 12

                Slider {
                    anchors.verticalCenter: parent.verticalCenter
                    width: Math.min(220, opacityCard.width * 0.3)
                    from: percent.from
                    to: percent.to
                    stepSize: 1
                    snapMode: Slider.SnapAlways
                    value: Look.opacityPercent
                    onMoved: Look.settings.backgroundOpacity = value / 100
                    Accessible.name: opacityCard.title
                    palette.window: Look.accent
                    palette.light: Look.accentHover
                    palette.dark: Look.accent
                    palette.highlight: Look.text
                    palette.mid: Look.border
                    palette.midlight: Look.surfaceAlt
                }

                SpinBox {
                    id: percent
                    anchors.verticalCenter: parent.verticalCenter
                    width: 68
                    height: 36
                    rightPadding: 22
                    editable: true
                    live: true
                    from: Look.minimumOpacity
                    to: 100
                    value: Look.opacityPercent
                    onValueChanged: if (value !== Look.opacityPercent) Look.settings.backgroundOpacity = value / 100
                    Accessible.name: qsTr("Background opacity in percent")
                    font.pixelSize: Look.fontBody
                    palette.text: Look.text
                    palette.highlight: Look.accent
                    palette.highlightedText: Look.accentInk
                    // Allow out-of-range input so the spin box can clamp it on commit.
                    validator: IntValidator { bottom: 0; top: 999; locale: percent.locale.name }
                    up.indicator: Item {}
                    down.indicator: Item {}

                    background: Rectangle {
                        color: Look.surface
                        radius: Look.radiusSmall
                        border.width: 1
                        border.color: percent.activeFocus ? Look.accent : Look.border

                        Muted {
                            anchors.right: parent.right
                            anchors.rightMargin: 8
                            anchors.verticalCenter: parent.verticalCenter
                            text: "%"
                        }
                    }
                }
            }
        }
    }

    Section {
        id: colours
        title: qsTr("Colours")
        actions: PillButton {
            size: "small"
            tone: "soft"
            text: qsTr("Reload themes")
            onClicked: Look.reloadThemes()
        }

        Notice {
            width: colours.width
            tone: Notice.Warning
            text: Look.catalog.diagnostics
        }

        Flow {
            id: themeFlow
            width: colours.width
            spacing: 14

            Repeater {
                model: Look.catalog.entries

                AbstractButton {
                    id: card

                    required property themeEntry modelData
                    readonly property bool current: Look.theme.themeId === modelData.themeId
                    readonly property string description: Look.themeHint(modelData)

                    width: Math.max(220, Math.min(300, (themeFlow.width - 14) / 2))
                    height: 196
                    text: Look.themeName(modelData)
                    Accessible.description: description
                    Accessible.checkable: true
                    Accessible.checked: current
                    onClicked: Look.settings.theme = modelData.themeId

                    HoverHandler {
                        cursorShape: Qt.PointingHandCursor
                    }

                    background: Card {
                        hovered: card.hovered
                        focused: card.current || card.visualFocus
                    }

                    contentItem: Item {
                        id: cardContent

                        ThemePreview {
                            id: preview
                            x: 12
                            y: 12
                            width: cardContent.width - 24
                            entry: card.modelData
                        }

                        PlainText {
                            x: 14
                            width: cardContent.width - 28
                            anchors.top: preview.bottom
                            anchors.topMargin: 10
                            text: card.text
                            elide: Text.ElideRight
                            font.pixelSize: Look.fontLead
                            font.weight: Font.DemiBold
                        }

                        Muted {
                            x: 14
                            width: cardContent.width - 28
                            anchors.bottom: cardContent.bottom
                            anchors.bottomMargin: 12
                            text: card.description
                            font.pixelSize: Look.fontSmall
                            elide: Text.ElideRight
                        }
                    }
                }
            }
        }
    }

    Section {
        id: sources
        width: appearance.width
        title: qsTr("Sources")

        ToggleCard {
            width: sources.width
            title: qsTr("Arch User Repository (AUR)")
            description: qsTr("Build recipes written by the community. They are not reviewed by CachyOS, are built on your machine and can run any code while doing so, so read the PKGBUILD before installing.")
            warning: Backend.paruAvailable ? "" : qsTr("Building AUR packages needs “paru”, which is not installed. You can still search and review packages.")
            active: Backend.aurEnabled
            onToggled: Backend.aurEnabled = !Backend.aurEnabled
        }

        SettingCard {
            width: sources.width
            title: qsTr("AUR address")
            description: qsTr("The service that recipes and package information are downloaded from.")
            warning: addressField.text.length > 0 && Backend.normalizeAurAddress(addressField.text).length === 0
                ? qsTr("Not a valid address. Only https without a user name, password, path, query or fragment is accepted.") : ""

            Row {
                spacing: 8

                TextField {
                    id: addressField
                    anchors.verticalCenter: parent.verticalCenter
                    width: 300
                    height: 36
                    font.pixelSize: Look.fontBody
                    color: Look.text
                    placeholderTextColor: Look.textMuted
                    selectionColor: Look.accent
                    selectedTextColor: Look.accentInk
                    selectByMouse: true
                    text: Backend.aurAddress
                    Accessible.name: qsTr("AUR address")

                    background: Rectangle {
                        color: Look.surface
                        radius: Look.radiusSmall
                        border.width: 1
                        border.color: addressField.activeFocus ? Look.accent : Look.border
                    }
                }

                PillButton {
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("Apply")
                    enabled: {
                        const normalized = Backend.normalizeAurAddress(addressField.text)
                        return normalized.length > 0 && normalized !== Backend.aurAddress
                    }
                    // typing broke the binding to Backend.aurAddress: put the field back
                    // on the address that is now in use
                    onClicked: {
                        Backend.setAurAddress(addressField.text)
                        addressField.text = Backend.aurAddress
                    }
                }

                PillButton {
                    anchors.verticalCenter: parent.verticalCenter
                    tone: "soft"
                    text: qsTr("Default")
                    enabled: Backend.aurAddress !== Backend.defaultAurAddress
                    onClicked: {
                        Backend.setAurAddress(Backend.defaultAurAddress)
                        addressField.text = Backend.aurAddress
                    }
                }
            }
        }

        ToggleCard {
            width: sources.width
            title: qsTr("Flatpak")
            description: qsTr("Sandboxed apps from Flathub and other Flatpak remotes. They are packaged by their developers or the Flathub community, not by CachyOS, and bring their own libraries.")
            warning: Backend.flatpakEnabled && !Backend.flatpak.loading && !Backend.flatpak.available
                ? qsTr("Flatpak is not installed. You can install it from the Flatpak page.") : ""
            active: Backend.flatpakEnabled
            onToggled: Backend.flatpakEnabled = !Backend.flatpakEnabled
        }

        ToggleCard {
            width: sources.width
            title: qsTr("AppImage")
            description: qsTr("Single-file apps that you downloaded yourself. They get a menu entry and an icon. They are not checked or sandboxed, and they are not updated for you.")
            active: Backend.appImagesEnabled
            onToggled: Backend.appImagesEnabled = !Backend.appImagesEnabled
        }
    }

    Section {
        id: mirrors
        width: sources.width
        title: qsTr("Mirrors")

        SettingCard {
            width: mirrors.width
            title: qsTr("Rank the mirrors by speed")
            description: qsTr("Packages are downloaded from the first mirror that answers. Ranking measures the Arch and CachyOS mirrors from your connection and rewrites the mirror lists to prefer the fast ones. Worth doing when downloads are slow or fail.")
            warning: Backend.canRateMirrors ? "" : qsTr("Ranking needs the “cachyos-rate-mirrors” package, which is not installed.")

            PillButton {
                tone: "soft"
                text: Backend.canRateMirrors ? qsTr("Rank mirrors") : qsTr("Install cachyos-rate-mirrors")
                onClicked: Backend.canRateMirrors ? Backend.rateMirrors() : Backend.install("cachyos-rate-mirrors")
            }
        }
    }
}
