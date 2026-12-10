// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>    // for all_of
#include <functional>   // for function, identity, invoke
#include <ranges>       // for ranges::*
#include <string>       // for string
#include <string_view>  // for string_view
#include <utility>      // for exchange, forward, move
#include <vector>       // for vector

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QLocale>
#include <QString>
#include <QStringList>
#include <QStringView>

namespace qt_utils {

[[nodiscard]] inline auto to_qstring(std::string_view str) -> QString {
    return QString::fromUtf8(str);
}

[[nodiscard]] inline auto to_std(QStringView str) -> std::string {
    return str.toUtf8().toStdString();
}

/// Valid only as long as @p bytes is.
[[nodiscard]] inline auto to_std_view(const QByteArray& bytes) noexcept -> std::string_view {
    return bytes;
}

/// Strings or string views, read as UTF-8.
template <std::ranges::input_range R>
[[nodiscard]] inline auto to_qstring_list(R&& strings) -> QStringList {
    return std::forward<R>(strings) | std::views::transform(&to_qstring) | std::ranges::to<QStringList>();
}

[[nodiscard]] inline auto to_std_strings(const QStringList& strings) -> std::vector<std::string> {
    return strings | std::views::transform(&QString::toStdString) | std::ranges::to<std::vector>();
}

/// A file or download size the way the UI shows it.
[[nodiscard]] inline auto format_size(qint64 bytes) -> QString {
    return QLocale().formattedDataSize(bytes, 1, QLocale::DataSizeIecFormat);
}

/// Parts of some work that are still running. @p changed is called when the first part
/// starts and when the last one ends.
class Counter {
 public:
    explicit Counter(std::function<void()> changed) : m_changed(std::move(changed)) { }

    [[nodiscard]] auto busy() const noexcept -> bool { return m_count > 0; }

    void add(int parts = 1) {
        if (std::exchange(m_count, m_count + parts) == 0) {
            m_changed();
        }
    }
    /// Returns whether that was the last part.
    auto done() -> bool {
        if (--m_count > 0) {
            return false;
        }
        m_changed();
        return true;
    }

 private:
    std::function<void()> m_changed;
    std::int32_t m_count = 0;
};

}  // namespace qt_utils
