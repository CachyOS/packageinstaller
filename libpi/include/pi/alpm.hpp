// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "pi/error.hpp"
#include "pi/pacman_conf.hpp"
#include "pi/string_utils.hpp"

#include <cstdint>  // for int32_t, int64_t, uint8_t

#include <functional>   // for function_ref, identity
#include <memory>       // for unique_ptr
#include <span>         // for span
#include <string>       // for string
#include <string_view>  // for string_view
#include <utility>      // for move, pair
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

/// One optional dependency (`optdepends`) of a package, borrowed while Handle is open.
struct OptionalDepView {
    std::string_view name;
    std::string_view package_name;
    std::string_view description;
    bool installed{};
    bool available{};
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
    /// Seconds since the epoch, 0 when not installed.
    std::int64_t install_date{};
    bool upgradable{};
    /// Held back by IgnorePkg or IgnoreGroup.
    bool ignored{};
    /// Recorded source of the installed version. Empty when unknown or uninstalled.
    std::string_view installed_repo{};
    /// Installed packages this uninstalled package conflicts with.
    std::vector<std::string_view> conflicts_installed{};
    /// True when every conflict in conflicts_installed is a drop-in variant swap.
    bool replaces_installed{};
    std::vector<OptionalDepView> opt_depends{};
};

enum class PlanOp : std::uint8_t {
    Install,
    Remove,
    Upgrade,
};

struct OptionalCandidate {
    std::string name{};
    std::string description{};
    bool companion{};

    bool operator==(const OptionalCandidate&) const = default;
};

struct ConflictPair {
    std::string incoming{};
    std::string removing{};
    std::string removing_version{};
    bool drop_in{};

    bool operator==(const ConflictPair&) const = default;
};

struct PlanItem {
    std::string name{};
    std::string version{};
    /// Non-empty when upgrading an already-installed package.
    std::string installed_version{};
    bool requested{};
    bool removing{};
    bool conflict{};
};

enum class PlanErrorKind : std::uint8_t {
    None,
    NotFound,
    NotInstalled,
    RemoveBlocked,
    ConflictBlocked,
    MissingDeps,
    ConflictingTargets,
    AlpmError,
};

struct PlanError {
    PlanErrorKind kind{PlanErrorKind::None};
    std::string target{};
    std::string causing_incoming{};
    std::string causing_removing{};
    std::vector<std::string> blocked_removals{};
    std::vector<std::string> dependents{};
    /// (target, depstring) for MissingDeps, or (pkg1, pkg2) for ConflictingTargets.
    std::vector<std::pair<std::string, std::string>> pairs{};
    std::string detail{};

    [[nodiscard]] explicit operator bool() const noexcept { return kind != PlanErrorKind::None; }
};

struct PlanResult {
    std::vector<PlanItem> items{};
    std::vector<ConflictPair> conflicts{};
    std::vector<std::string> replaced{};
    std::vector<std::string> added_optionals{};
    std::int64_t download_size{};
    PlanError error{};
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

    /// Unsatisfied optional add-ons (`companions` first, then `optdepends` of `targets`),
    /// checked with `alpm_find_satisfier` against `localdb` (minus conflict removals) and
    /// the base planned install set of `targets`.
    [[nodiscard]] auto discover_optionals(std::span<const std::string> targets,
        std::span<const std::string> companions = {}) const -> std::vector<OptionalCandidate>;

    /// Lock-free dry-run transaction preparation to preview changes, conflicts, replacements,
    /// and download sizes.
    [[nodiscard]] auto plan(PlanOp op, std::span<const std::string> targets,
        std::span<const std::string> optional_targets = {}) const -> PlanResult;

 private:
    using Raw = std::unique_ptr<alpm_handle_t, decltype(&alpm_release)>;
    explicit Handle(Raw raw) noexcept : m_raw(std::move(raw)) { }

    Raw m_raw;
};

[[nodiscard]] auto vercmp(const char* lhs, const char* rhs) noexcept -> std::int32_t;

}  // namespace pi::alpm
