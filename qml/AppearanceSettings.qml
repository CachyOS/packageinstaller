import QtCore

Settings {
    category: "appearance"
    property string theme: "classic"
    /// "system", "light" or "dark"
    property string mode: "system"
    property bool translucent: false
    property real backgroundOpacity: 0.85
}
