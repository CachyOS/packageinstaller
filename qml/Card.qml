import QtQuick

Rectangle {
    property bool hovered: false
    property bool focused: false
    /// Picked for a batch; tinted so that it stands apart from merely hovered.
    property bool selected: false
    /// The item is installed, so selecting it means removing it.
    property bool forRemoval: false
    /// The selection box is hovered: the border shows what a click would select it for.
    property bool marking: false

    radius: Look.radius
    color: {
        const fill = selected ? (forRemoval ? Look.dangerSoft : Look.accentSoft) : hovered ? Look.surfaceHover : Look.surface
        return fill.alpha(fill.a * Look.cardOpacity)
    }
    border.width: focused || selected ? 2 : 1
    border.color: selected || marking ? Look.selectionInk(forRemoval) : focused || hovered ? Look.accent : Look.border
}
