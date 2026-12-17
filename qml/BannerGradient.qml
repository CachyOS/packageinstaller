import QtQuick
import CachyOS.PackageInstaller

Gradient {
    id: root

    required property themeEntry entry

    orientation: Gradient.Horizontal
    GradientStop { position: 0; color: root.entry.stop(0) }
    GradientStop { position: 0.55; color: root.entry.stop(1) }
    GradientStop { position: 1; color: root.entry.stop(2) }
}
