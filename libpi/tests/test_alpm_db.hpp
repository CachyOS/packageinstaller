// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "doctest_compatibility.h"
#include "pi/file_utils.hpp"
#include "pi/pacman_conf.hpp"
#include "pi/process.hpp"
#include "test_temp_root.hpp"

#include <filesystem>
#include <format>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pi::tests {

struct DbPackage {
    std::string_view name;
    std::string_view version{"1-1"};
    std::string_view description{};
    std::string_view url{};
    std::string_view licenses{};
    std::string_view depends{};
    std::string_view provides{};
    std::string_view optdepends{};
    std::string_view conflicts{};
    std::string_view replaces{};
    std::string_view groups{};
    std::int32_t download_size{1024};
    std::int32_t install_size{4096};
    std::int64_t build_date{};
    std::int64_t install_date{};
    std::string_view architecture{"any"};
    std::string_view installed_repo{};
};

struct AlpmDb {
    TempRoot root{"pi-alpm"};
    pacman_conf::Config config{};

    AlpmDb() {
        config.root_dir  = root.path().native();
        config.db_path   = root.path().native() + '/';
        const auto cache = root.path() / "cache";
        REQUIRE(file_utils::create_directories(cache.native()));
        config.cache_dirs = {cache.native()};
        REQUIRE(file_utils::create_directories((root.path() / "local").native()));
        REQUIRE(file_utils::create_directories((root.path() / "sync").native()));
        REQUIRE(file_utils::write_file((root.path() / "local/ALPM_DB_VERSION").native(), "9\n"));
    }

    void local(const DbPackage& pkg) const {
        const auto dir = root.path() / "local" / entry(pkg);
        auto desc = std::format("%SIZE%\n{}\n\n", pkg.install_size);
        if (!pkg.installed_repo.empty()) {
            desc += std::format("%INSTALLED_DB%\n{}\n\n", pkg.installed_repo);
        }
        if (pkg.install_date > 0) {
            desc += std::format("%INSTALLDATE%\n{}\n\n", pkg.install_date);
        }
        write_desc(dir, pkg, std::move(desc));
        REQUIRE(file_utils::write_file((dir / "files").native(), "%FILES%\n\n"));
    }

    void repo(const std::string& name, std::initializer_list<DbPackage> packages) {
        config.repos.emplace_back(name);
        const auto stage = root.path() / name;
        std::vector<std::string> tar{"tar", "-cf", (root.path() / "sync" / (name + ".db")).native(), "-C", stage.native()};
        for (const auto& pkg : packages) {
            const auto& dirname = tar.emplace_back(entry(pkg));
            write_desc(stage / dirname, pkg, std::format("%FILENAME%\n{}-any.pkg.tar.zst\n\n%CSIZE%\n{}\n\n%ISIZE%\n{}\n\n", dirname, pkg.download_size, pkg.install_size));
        }
        REQUIRE(utils::run(tar).ok());
    }

 private:
    static auto entry(const DbPackage& pkg) -> std::string {
        return std::format("{}-{}", pkg.name, pkg.version);
    }

    static void write_desc(const std::filesystem::path& dir, const DbPackage& pkg, std::string desc) {
        const auto section = [&](std::string_view key, std::string_view values) {
            if (!values.empty()) {
                desc += std::format("%{}%\n{}\n\n", key, values);
            }
        };
        section("NAME", pkg.name);
        section("VERSION", pkg.version);
        section("ARCH", pkg.architecture);
        if (pkg.build_date > 0) {
            section("BUILDDATE", std::to_string(pkg.build_date));
        }
        section("DESC", pkg.description);
        section("URL", pkg.url);
        section("LICENSE", pkg.licenses);
        section("DEPENDS", pkg.depends);
        section("PROVIDES", pkg.provides);
        section("OPTDEPENDS", pkg.optdepends);
        section("CONFLICTS", pkg.conflicts);
        section("REPLACES", pkg.replaces);
        section("GROUPS", pkg.groups);
        REQUIRE(file_utils::create_directories(dir.native()));
        REQUIRE(file_utils::write_file((dir / "desc").native(), desc));
    }
};

}  // namespace pi::tests
