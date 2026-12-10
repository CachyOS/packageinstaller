// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "pi/error.hpp"
#include "pi/pacman_conf.hpp"
#include "pi/string_utils.hpp"

#include <cstdint>  // for int32_t, int64_t

#include <functional>   // for function_ref, identity
#include <memory>       // for unique_ptr
#include <span>         // for span
#include <string>       // for string
#include <string_view>  // for string_view
#include <utility>      // for move
#include <vector>       // for vector

#include <alpm.h>
#include <alpm_list.h>

namespace pi::alpm::detail {

template <typename T>
void for_each_item(const alpm_list_t* nodes, auto visit) {
    for (auto* node = nodes; node != nullptr; node = node->next) {
        visit(static_cast<T*>(node->data));
    }
}

[[nodiscard]] inline auto text_of(const char* text) noexcept -> std::string_view {
    return utils::view_or_empty(text);
}

[[nodiscard]] inline auto text_of(const alpm_depend_t* dep) noexcept -> std::string_view {
    return utils::view_or_empty(dep->name);
}

}  // namespace pi::alpm::detail

namespace pi::alpm {

/// The repository of a package that no sync database has.
inline constexpr std::string_view kLocal = "local";

/// Converts a borrowed libalpm list directly into the caller's string list.
template <typename T>
struct TextList {
    const alpm_list_t* nodes{};

    template <typename List, typename Project = std::identity>
    [[nodiscard]] auto to(Project project = {}) const -> List {
        List result;
        result.reserve(static_cast<typename List::size_type>(alpm_list_count(nodes)));
        detail::for_each_item<const T>(nodes, [&](const T* item) {
            result.emplace_back(project(detail::text_of(item)));
        });
        return result;
    }
};

struct PackageView {
    std::string_view name;
    /// In the sync databases, or the installed one for foreign packages.
    std::string_view version;
    /// Empty when not installed.
    std::string_view installed_version;
    std::string_view description;
    std::string_view url;
    /// Sync repository, or kLocal.
    std::string_view repo;
    TextList<const char> licenses{nullptr};
    /// Names only, without version constraints.
    TextList<alpm_depend_t> depends{nullptr};
    std::int64_t install_size{};
    std::int64_t download_size{};
    /// Seconds since the epoch.
    std::int64_t build_date{};
    /// Seconds since the epoch, 0 when not installed.
    std::int64_t install_date{};
    bool upgradable{};
    /// Held back by IgnorePkg or IgnoreGroup.
    bool ignored{};
    /// Recorded source of the installed version. Empty when unknown or uninstalled.
    std::string_view installed_repo{};
};

/// A read-only libalpm handle.
class Handle final {
 public:
    /// Open the databases from the system pacman configuration.
    [[nodiscard]] static auto open() noexcept -> Result<Handle>;

    /// Opens no lock. The error context from libalpm.
    [[nodiscard]] static auto open(const pacman_conf::Config& config) noexcept -> Result<Handle>;

    /// Visit each name once in repository and cache order, with its installed state.
    /// The first repository wins. Foreign packages follow in local cache order.
    void for_each_package(std::function_ref<void(const PackageView&)> visit) const;

    /// Dependencies unresolved by installed packages, configured repositories or AssumeInstalled.
    [[nodiscard]] auto unsatisfied(std::span<const std::string> depends) const -> std::vector<std::string>;

 private:
    using Raw = std::unique_ptr<alpm_handle_t, decltype(&alpm_release)>;
    explicit Handle(Raw raw) noexcept : m_raw(std::move(raw)) { }

    Raw m_raw;
};

[[nodiscard]] auto vercmp(const char* lhs, const char* rhs) noexcept -> std::int32_t;

}  // namespace pi::alpm
