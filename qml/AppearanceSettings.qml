import QtCore

// Persisted as appearance/theme, appearance/mode and appearance/progressCorner.
Settings {
    category: "appearance"
    property string theme: "classic"
    /// "system", "light" or "dark"
    property string mode: "system"
    /// "right" or "left"
    property string progressCorner: "right"
}
