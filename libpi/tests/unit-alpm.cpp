// SPDX-License-Identifier: GPL-3.0-or-later
#include "doctest_compatibility.h"

#include "pi/alpm.hpp"
#include "pi/file_utils.hpp"
#include "pi/process.hpp"
#include "test_temp_root.hpp"

#include <algorithm>
#include <format>
#include <vector>
#include <string>
#include <string_view>

namespace {

void add_package(const std::filesystem::path& database, std::string_view name, std::string_view version, std::string_view depends,
    std::int64_t install_date = 0) {
    const auto dir = database / std::format("{}-{}", name, version);
    REQUIRE(pi::file_utils::create_directories(dir.native()));
    std::string desc = std::format("%NAME%\n{}\n\n%VERSION%\n{}\n\n%DESC%\nThe {} package\n\n%URL%\nhttps://example.org/{}\n\n%LICENSE%\nGPL-3.0-or-later\n\n"
                                   "%DEPENDS%\n{}\n\n%SIZE%\n1024\n\n",
        name, version, name, name, depends);
    if (install_date > 0) {
        desc += std::format("%INSTALLDATE%\n{}\n\n", install_date);
    }
    REQUIRE(pi::file_utils::write_file((dir / "desc").native(), desc));
}

auto make_db(const std::filesystem::path& root) -> pi::pacman_conf::Config {
    const auto db = root / "db";
    REQUIRE(pi::file_utils::create_directories((db / "local").native()));
    REQUIRE(pi::file_utils::write_file((db / "local" / "ALPM_DB_VERSION").native(), "9\n"));
    add_package(db / "local", "foo", "1.0-1", "bar>=1", 1700000000);
    add_package(db / "local", "bar", "2.0-1", "glibc", 1700000100);
    return {.db_path = db.native() + '/', .repos = {}, .ignore_pkg = {"bar"}, .ignore_group = {}};
}

}  // namespace

TEST_CASE("vercmp")
{
    CHECK(pi::alpm::vercmp("1.0-1", "1.0-2") < 0);
    CHECK(pi::alpm::vercmp("1:0.1-1", "9.9-1") > 0);
    CHECK(pi::alpm::vercmp("1.0", "1.0") == 0);
    CHECK(pi::alpm::vercmp("1.0a", "1.0") < 0);
}

TEST_CASE("for_each_package")
{
    const pi::tests::TempRoot root{"pi-alpm"};
    const auto handle = pi::alpm::Handle::open(make_db(root.path()));
    REQUIRE(handle);
    std::vector<std::string> names;
    handle->for_each_package([&](const pi::alpm::PackageView& pkg) {
        names.emplace_back(pkg.name);
        CHECK_EQ(pkg.repo, pi::alpm::kLocal);
        if (pkg.name == "bar") {
            CHECK(pkg.ignored);
            return;
        }
        CHECK_EQ(pkg.version, "1.0-1");
        CHECK_EQ(pkg.installed_version, "1.0-1");
        CHECK_EQ(pkg.description, "The foo package");
        CHECK_EQ(pkg.url, "https://example.org/foo");
        CHECK_EQ(pkg.depends.to<std::vector<std::string>>(), std::vector<std::string>{"bar"});
        CHECK_EQ(pkg.licenses.to<std::vector<std::string>>(), std::vector<std::string>{"GPL-3.0-or-later"});
        CHECK_EQ(pkg.install_size, 1024);
        CHECK_EQ(pkg.install_date, 1700000000);
        CHECK_FALSE(pkg.ignored);
        CHECK_FALSE(pkg.upgradable);
    });
    std::ranges::sort(names);
    CHECK_EQ(names, std::vector<std::string>{"bar", "foo"});
}

TEST_CASE("the first sync repository wins and foreign packages follow")
{
    const pi::tests::TempRoot root{"pi-alpm"};
    auto config = make_db(root.path());
    config.repos = {"preferred", "fallback"};
    const auto sync = std::filesystem::path(config.db_path) / "sync";
    REQUIRE(pi::file_utils::create_directories(sync.native()));
    for (const auto& repo : config.repos) {
        const auto dir = root.path() / repo;
        const std::string version = repo == "preferred" ? "2-1" : "3-1";
        add_package(dir, "foo", version, "bar");
        REQUIRE(pi::utils::run({"tar", "-cf", (sync / (repo + ".db")).native(), "-C", dir.native(), "foo-" + version}).ok());
    }

    const auto handle = pi::alpm::Handle::open(config);
    REQUIRE(handle);
    std::vector<std::string> names;
    handle->for_each_package([&](const pi::alpm::PackageView& pkg) {
        names.emplace_back(pkg.name);
        if (pkg.name == "foo") {
            CHECK_EQ(pkg.repo, "preferred");
            CHECK_EQ(pkg.version, "2-1");
            CHECK_EQ(pkg.installed_version, "1.0-1");
            CHECK_EQ(pkg.install_date, 1700000000);
            CHECK(pkg.upgradable);
        } else {
            CHECK(pkg.repo == pi::alpm::kLocal);
            CHECK_EQ(pkg.install_date, 1700000100);
        }
    });
    CHECK_EQ(names, std::vector<std::string>{"foo", "bar"});
}

TEST_CASE("TextList")
{
    CHECK(pi::alpm::TextList<const char>{}.to<std::vector<std::string>>().empty());
}

TEST_CASE("unsatisfied")
{
    const pi::tests::TempRoot root{"pi-alpm"};
    const auto handle = pi::alpm::Handle::open(make_db(root.path()));
    REQUIRE(handle);
    const std::vector<std::string> depends{"foo", "bar>=2", "bar>=3", "nope"};
    CHECK_EQ(handle->unsatisfied(depends), std::vector<std::string>{"bar>=3", "nope"});
}

TEST_CASE("a database that cannot be opened")
{
    const auto handle = pi::alpm::Handle::open({.db_path = "relative/path", .repos = {}, .ignore_pkg = {}, .ignore_group = {}});
    REQUIRE_FALSE(handle);
    CHECK_FALSE(handle.error().context.empty());
}
