import QtQuick
import QtQuick.Controls.Basic
import CachyOS.PackageInstaller

ListView {
    readonly property real rowWidth: width - Look.gutter

    x: Look.pagePadding
    width: (parent?.width ?? 0) - 2 * Look.pagePadding
    spacing: 8
    bottomMargin: Backend.selectedCount > 0 ? Look.selectionBarInset : 0
    boundsBehavior: Flickable.StopAtBounds
    reuseItems: true
    clip: true

    ScrollBar.vertical: ScrollBar {}

    WheelScroll {}
}
